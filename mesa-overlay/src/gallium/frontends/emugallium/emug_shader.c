/*
 * emugallium frontend — SPIR-V -> NIR -> Gallium shader CSO.
 *
 * Recipe:
 *   1. spirv_to_nir (Vulkan environment, same as Dolphin's Vulkan SPIR-V)
 *   2. the generic post-SPIR-V preamble the Vulkan runtime uses
 *   3. map Vulkan (set,binding) to Gallium slots
 *        uniform block binding N  -> constant buffer N+1
 *   4. lower explicit UBO/SSBO access to load_ubo(index, offset)
 *   5. assign driver locations to IO
 *   6. if the driver wants IO intrinsics (radeonsi, zink): nir_lower_io_passes
 *   7. screen->finalize_nir, then create_{vs,fs}_state with PIPE_SHADER_IR_NIR
 *
 * This mirrors what st/mesa (st_nir_finish_builtin_nir) and lavapipe do, but
 * without GL or Vulkan object models. Steps 3 and 6 are the parts that carry
 * driver-specific risk and must be validated on each real driver.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emugallium.h"
#include "util/u_simple_shaders.h"
#include "util/os_misc.h"
#include "util/log.h"
#include "pipe/p_shader_tokens.h"
#include "emug_priv.h"

#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"
#include "compiler/spirv/nir_spirv.h"
#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"

bool
emug_driver_wants_io_intrinsics(const struct nir_shader_compiler_options *o)
{
   return o && (o->io_options & nir_io_has_intrinsics);
}

struct emug_layout_state {
   unsigned max_ubo_slot;  /* highest Gallium const buffer index used + 1 */
   unsigned max_ssbo_slot; /* highest Gallium shader buffer index used + 1 */
};

/* Vulkan descriptor model -> Gallium flat slots (prototype: set 0 UBOs). */
static bool
emug_lower_resource_index(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   struct emug_layout_state *st = data;
   b->cursor = nir_before_instr(&intr->instr);

   switch (intr->intrinsic) {
   case nir_intrinsic_vulkan_resource_index: {
      unsigned binding = nir_intrinsic_binding(intr);
      unsigned slot;
      if (nir_intrinsic_desc_set(intr) == 2) {
         /* set 2 = storage buffers (SSBO_BINDING), shader buffer index = binding */
         slot = binding;
         if (slot + 1 > st->max_ssbo_slot)
            st->max_ssbo_slot = slot + 1;
      } else {
         slot = binding + 1;
         if (slot + 1 > st->max_ubo_slot)
            st->max_ubo_slot = slot + 1;
      }
      nir_def *idx = nir_iadd_imm(b, intr->src[0].ssa, slot);
      nir_def *res = nir_vec2(b, idx, nir_imm_int(b, 0));
      nir_def_replace(&intr->def, res);
      return true;
   }
   case nir_intrinsic_vulkan_resource_reindex: {
      nir_def *base = intr->src[0].ssa;
      nir_def *idx = nir_iadd(b, nir_channel(b, base, 0), intr->src[1].ssa);
      nir_def *res = nir_vec2(b, idx, nir_channel(b, base, 1));
      nir_def_replace(&intr->def, res);
      return true;
   }
   case nir_intrinsic_load_vulkan_descriptor: {
      nir_def_replace(&intr->def, intr->src[0].ssa);
      return true;
   }
   default:
      return false;
   }
}

/* ---- uniform records -------------------------------------------------------
 * A uniform block configured with emug_set_uniform_record is read from a storage
 * buffer of records: load_ubo(slot, off) -> load_ssbo(ssbo, off + index * size). The
 * vertex shader gets the index as gl_BaseInstance and hands it to the fragment shader
 * in a flat varying (VARYING_SLOT_VAR30). */
#define EMUG_RECORD_VARYING VARYING_SLOT_VAR30

struct emug_record_state {
   uint32_t ubo_slot[4], ssbo_slot[4], size[4];
   unsigned count;
   nir_def *index; /* built once at the top of the entry point */
   bool used;
};

static bool
emug_redirect_ubo(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   struct emug_record_state *st = data;
   if (intr->intrinsic != nir_intrinsic_load_ubo || !nir_src_is_const(intr->src[0]))
      return false;
   unsigned slot = nir_src_as_uint(intr->src[0]);
   for (unsigned i = 0; i < st->count; i++) {
      if (st->ubo_slot[i] != slot)
         continue;
      b->cursor = nir_before_instr(&intr->instr);
      nir_def *off = nir_iadd(b, intr->src[1].ssa, nir_imul_imm(b, st->index, st->size[i]));
      nir_def *res = nir_load_ssbo(b, intr->def.num_components, intr->def.bit_size,
                                   nir_imm_int(b, st->ssbo_slot[i]), off,
                                   .access = ACCESS_NON_WRITEABLE | ACCESS_CAN_REORDER,
                                   .align_mul = nir_intrinsic_align_mul(intr),
                                   .align_offset = nir_intrinsic_align_offset(intr));
      nir_def_replace(&intr->def, res);
      st->used = true;
      return true;
   }
   return false;
}

/* Which configured slots this shader declares with exactly the record size (utility
 * shaders reuse slot numbers for smaller blocks; those stay uniform buffers). */
static void
emug_find_record_blocks(struct emug_device *dev, nir_shader *nir, struct emug_record_state *st)
{
   st->count = 0;
   nir_foreach_variable_with_modes(var, nir, nir_var_mem_ubo) {
      if (var->data.descriptor_set != 0)
         continue;
      unsigned slot = var->data.binding + 1;
      unsigned size = glsl_get_explicit_size(var->interface_type ? var->interface_type
                                                                 : var->type, false);
      for (unsigned i = 0; i < dev->num_uniform_records; i++) {
         uint32_t rs = dev->uniform_records[i].size;
         if (dev->uniform_records[i].ubo_slot == slot && size <= rs && size + 16 > rs &&
             st->count < 4) {
            st->ubo_slot[st->count] = slot;
            st->ssbo_slot[st->count] = dev->uniform_records[i].ssbo_slot;
            st->size[st->count] = rs;
            st->count++;
         }
      }
   }
}

static void
emug_apply_uniform_records(struct emug_device *dev, nir_shader *nir, unsigned *max_ssbo_slot)
{
   if (!dev->num_uniform_records)
      return;
   mesa_shader_stage stage = nir->info.stage;
   if (stage != MESA_SHADER_VERTEX && stage != MESA_SHADER_FRAGMENT)
      return;
   nir_function_impl *impl = nir_shader_get_entrypoint(nir);
   nir_builder b = nir_builder_at(nir_before_impl(impl));

   struct emug_record_state st = {0};
   emug_find_record_blocks(dev, nir, &st);

   if (stage == MESA_SHADER_VERTEX) {
      /* Every vertex shader passes the index on, whatever fragment shader follows. */
      nir_variable *out = nir_variable_create(nir, nir_var_shader_out, glsl_uint_type(),
                                              "emug_record_index");
      out->data.location = EMUG_RECORD_VARYING;
      out->data.interpolation = INTERP_MODE_FLAT;
      st.index = nir_load_base_instance(&b);
      b.cursor = nir_after_impl(impl);
      nir_store_var(&b, out, nir_load_base_instance(&b), 0x1);
   } else {
      if (!st.count)
         return;
      nir_variable *in = nir_variable_create(nir, nir_var_shader_in, glsl_uint_type(),
                                             "emug_record_index");
      in->data.location = EMUG_RECORD_VARYING;
      in->data.interpolation = INTERP_MODE_FLAT;
      st.index = nir_load_var(&b, in);
   }
   if (!st.count)
      return;
   nir_shader_intrinsics_pass(nir, emug_redirect_ubo, nir_metadata_control_flow, &st);
   for (unsigned i = 0; i < st.count; i++) {
      if (st.ssbo_slot[i] + 1 > *max_ssbo_slot)
         *max_ssbo_slot = st.ssbo_slot[i] + 1;
   }
}

/* nir_shader_gather_info does not fill textures_used / samplers_used; GL and
 * Vulkan frontends do it themselves, and drivers size their state by it. */
static void
emug_record_texture_use(nir_shader *nir)
{
   BITSET_ZERO(nir->info.textures_used);
   BITSET_ZERO(nir->info.textures_used_by_txf);
   BITSET_ZERO(nir->info.samplers_used);
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_tex)
               continue;
            nir_tex_instr *tex = nir_instr_as_tex(instr);
            BITSET_SET(nir->info.textures_used, tex->texture_index);
            if (nir_tex_instr_need_sampler(tex))
               BITSET_SET(nir->info.samplers_used, tex->sampler_index);
            else
               BITSET_SET(nir->info.textures_used_by_txf, tex->texture_index);
         }
      }
   }
   nir->info.num_textures = BITSET_LAST_BIT(nir->info.textures_used);
}

static void
emug_optimize(nir_shader *nir)
{
   bool progress;
   do {
      progress = false;
      NIR_PASS(progress, nir, nir_split_array_vars, nir_var_function_temp);
      NIR_PASS(progress, nir, nir_opt_deref);
      NIR_PASS(progress, nir, nir_lower_vars_to_ssa);
      NIR_PASS(progress, nir, nir_opt_copy_prop_vars);
      NIR_PASS(progress, nir, nir_opt_copy_prop);
      NIR_PASS(progress, nir, nir_opt_dce);
      NIR_PASS(progress, nir, nir_opt_remove_phis);
      NIR_PASS(progress, nir, nir_opt_algebraic);
      NIR_PASS(progress, nir, nir_opt_constant_folding);
      NIR_PASS(progress, nir, nir_opt_dead_cf);
      NIR_PASS(progress, nir, nir_opt_cse);
      NIR_PASS(progress, nir, nir_opt_undef);
   } while (progress);
}

static char *
emug_strdup_printf(const char *msg)
{
   size_t n = strlen(msg) + 1;
   char *s = malloc(n);
   if (s)
      memcpy(s, msg, n);
   return s;
}

/* EMUG_BUILTIN_SHADERS=1 (diagnostics): ignore the SPIR-V and use Mesa's own
 * TGSI pass-through shaders instead (VS: input 0 -> position, input 1 -> generic 0;
 * FS: generic 0 -> colour). Uniforms are ignored. If a draw shows up with these but
 * not with the SPIR-V shaders, the problem is in our SPIR-V -> NIR path, not in the
 * driver's draw path. */
static emug_shader *
emug_builtin_shader(emug_device *dev, emug_stage stage)
{
   void *cso = NULL;
   uint32_t mask = 0;
   if (stage == EMUG_STAGE_VERTEX) {
      const enum tgsi_semantic names[] = {TGSI_SEMANTIC_POSITION, TGSI_SEMANTIC_GENERIC};
      const unsigned idx[] = {0, 0};
      cso = util_make_vertex_passthrough_shader(dev->ctx, 2, names, idx, false);
      mask = 0x3;
   } else if (stage == EMUG_STAGE_FRAGMENT) {
      cso = util_make_fragment_passthrough_shader(dev->ctx, TGSI_SEMANTIC_GENERIC,
                                                  TGSI_INTERPOLATE_PERSPECTIVE, false);
   }
   if (!cso)
      return NULL;
   emug_shader *sh = calloc(1, sizeof(*sh));
   sh->cso = cso;
   sh->stage = stage;
   sh->refcount = 1;
   sh->vs_input_mask = mask;
   mesa_logw("emugallium: EMUG_BUILTIN_SHADERS: using a built-in %s shader",
             stage == EMUG_STAGE_VERTEX ? "vertex" : "fragment");
   return sh;
}

EMUG_EXPORT emug_shader *
emug_shader_create_spirv(emug_device *dev, emug_stage stage, const uint32_t *words,
                         size_t word_count, const char *entry_point, char **log)
{
   {
      const char *bi = os_get_option("EMUG_BUILTIN_SHADERS");
      if (bi && atoi(bi) && stage != EMUG_STAGE_GEOMETRY)
         return emug_builtin_shader(dev, stage);
   }
   struct pipe_screen *screen = dev->screen;
   mesa_shader_stage mstage;
   mesa_shader_stage pstage;
   switch (stage) {
   case EMUG_STAGE_VERTEX: mstage = MESA_SHADER_VERTEX; pstage = MESA_SHADER_VERTEX; break;
   case EMUG_STAGE_GEOMETRY: mstage = MESA_SHADER_GEOMETRY; pstage = MESA_SHADER_GEOMETRY; break;
   default: mstage = MESA_SHADER_FRAGMENT; pstage = MESA_SHADER_FRAGMENT; break;
   }
   if (log)
      *log = NULL;

   const nir_shader_compiler_options *nir_opts = screen->nir_options[pstage];

   const struct spirv_to_nir_options spirv_opts = {
      .environment = NIR_SPIRV_VULKAN,
      .ubo_addr_format = nir_address_format_32bit_index_offset,
      .ssbo_addr_format = nir_address_format_32bit_index_offset,
      .phys_ssbo_addr_format = nir_address_format_64bit_global,
      .push_const_addr_format = nir_address_format_logical,
      .shared_addr_format = nir_address_format_32bit_offset,
      .constant_addr_format = nir_address_format_64bit_global,
   };

   nir_shader *nir = spirv_to_nir(words, word_count, NULL, mstage,
                                  entry_point ? entry_point : "main", &spirv_opts, nir_opts);
   if (!nir) {
      if (log)
         *log = emug_strdup_printf("spirv_to_nir failed");
      return NULL;
   }

   /* Generic post-SPIR-V preamble (same order as vk_spirv_to_nir). */
   NIR_PASS(_, nir, nir_lower_variable_initializers, nir_var_function_temp);
   NIR_PASS(_, nir, nir_lower_returns);
   NIR_PASS(_, nir, nir_inline_functions);
   NIR_PASS(_, nir, nir_opt_copy_prop);
   NIR_PASS(_, nir, nir_opt_deref);
   nir_remove_non_entrypoints(nir);
   NIR_PASS(_, nir, nir_lower_variable_initializers, ~0);
   NIR_PASS(_, nir, nir_split_var_copies);
   NIR_PASS(_, nir, nir_split_per_member_structs);
   NIR_PASS(_, nir, nir_remove_dead_variables,
            nir_var_shader_in | nir_var_shader_out | nir_var_system_value, NULL);
   nir_gather_clip_cull_distance_sizes_from_vars(nir);
   NIR_PASS(_, nir, nir_merge_clip_cull_distance_vars);
   NIR_PASS(_, nir, nir_propagate_invariant, false);

   NIR_PASS(_, nir, nir_lower_system_values);
   emug_optimize(nir);
   nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));

   NIR_PASS(_, nir, nir_lower_io_vars_to_temporaries, nir_shader_get_entrypoint(nir),
            nir_var_shader_out | nir_var_shader_in);
   NIR_PASS(_, nir, nir_split_var_copies);
   NIR_PASS(_, nir, nir_lower_global_vars_to_local);

   /* Descriptor model -> Gallium slots, then explicit buffer access. */
   struct emug_layout_state layout = {0};
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, emug_lower_resource_index,
            nir_metadata_control_flow, &layout);
   NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_ubo | nir_var_mem_ssbo,
            nir_address_format_32bit_index_offset);
   NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_mem_push_const,
            nir_address_format_32bit_offset);
   NIR_PASS(_, nir, nir_opt_copy_prop);
   NIR_PASS(_, nir, nir_opt_constant_folding);
   emug_apply_uniform_records(dev, nir, &layout.max_ssbo_slot);
   nir->info.num_ubos = layout.max_ubo_slot > 0 ? layout.max_ubo_slot - 1 : 0;
   nir->info.num_ssbos = layout.max_ssbo_slot;

   /* Combined image samplers: texture/sampler index = binding (+ array
    * index). Dolphin declares "SAMPLER_BINDING(0) uniform sampler2DArray
    * samp[8]" in set 1, so index 0..7 lines up with emug_cmd_set_texture. */
   NIR_PASS(_, nir, nir_lower_samplers);

   NIR_PASS(_, nir, nir_remove_dead_variables, nir_var_shader_temp | nir_var_mem_ubo, NULL);
   if (mstage == MESA_SHADER_VERTEX)
      NIR_PASS(_, nir, nir_lower_io_array_vars_to_elements_no_indirects, false);
   else
      NIR_PASS(_, nir, nir_lower_io_array_vars_to_elements_no_indirects, true);

   emug_optimize(nir);
   NIR_PASS(_, nir, nir_lower_var_copies);
   NIR_PASS(_, nir, nir_remove_dead_variables, nir_var_function_temp, NULL);
   NIR_PASS(_, nir, nir_opt_dce);

   /* IO locations. VS inputs: Gallium vertex element i feeds the i-th input
    * the shader actually reads, in location order (what st/mesa does, and
    * what iris/brw assume: brw packs attributes by inputs_read and puts the
    * vertex-id/instance-id element right after them). */
   uint32_t vs_input_mask = 0;
   if (mstage == MESA_SHADER_VERTEX) {
      nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));
      const uint64_t read = nir->info.inputs_read;
      nir->num_inputs = 0;
      nir_foreach_shader_in_variable(var, nir) {
         int loc = var->data.location;
         if (loc < VERT_ATTRIB_GENERIC0 || !(read & BITFIELD64_BIT(loc)))
            continue;
         unsigned generic = loc - VERT_ATTRIB_GENERIC0;
         if (generic < 32)
            vs_input_mask |= 1u << generic;
      }
      nir_foreach_shader_in_variable(var, nir) {
         int loc = var->data.location;
         unsigned generic = loc >= VERT_ATTRIB_GENERIC0 ? loc - VERT_ATTRIB_GENERIC0 : 0;
         var->data.driver_location =
            generic < 32 ? util_bitcount(vs_input_mask & ((1u << generic) - 1)) : 0;
      }
      nir->num_inputs = util_bitcount(vs_input_mask);
   } else {
      nir_assign_io_var_locations(nir, nir_var_shader_in);
   }
   nir_assign_io_var_locations(nir, nir_var_shader_out);

   if (emug_driver_wants_io_intrinsics(nir_opts)) {
      /* radeonsi / zink take lowered IO. Untested in the prototype. */
      nir_lower_io_passes(nir, false);
   }

   nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));
   emug_record_texture_use(nir);
   nir_sweep(nir);

   if (screen->finalize_nir)
      screen->finalize_nir(screen, nir, true);

   struct pipe_shader_state state = {0};
   state.type = PIPE_SHADER_IR_NIR;
   state.ir.nir = nir; /* the driver takes ownership */

   void *cso = mstage == MESA_SHADER_VERTEX     ? dev->ctx->create_vs_state(dev->ctx, &state)
               : mstage == MESA_SHADER_GEOMETRY ? dev->ctx->create_gs_state(dev->ctx, &state)
                                                : dev->ctx->create_fs_state(dev->ctx, &state);
   if (!cso) {
      if (log && !*log)
         *log = emug_strdup_printf("create_*_state failed");
      return NULL;
   }

   struct emug_shader *sh = calloc(1, sizeof(*sh));
   sh->cso = cso;
   sh->stage = stage;
   sh->refcount = 1;
   sh->vs_input_mask = vs_input_mask;
   return sh;
}

void
emug_shader_ref(struct emug_shader *sh)
{
   if (sh)
      sh->refcount++;
}

EMUG_EXPORT void
emug_shader_destroy(emug_device *dev, emug_shader *sh)
{
   emug_shader_unref(dev, sh);
}

void
emug_shader_unref(struct emug_device *dev, struct emug_shader *sh)
{
   if (!sh || --sh->refcount > 0)
      return;
   if (sh->stage == EMUG_STAGE_VERTEX) {
      if (dev->bound_vs == sh->cso) {
         dev->ctx->bind_vs_state(dev->ctx, NULL);
         dev->bound_vs = NULL;
      }
      dev->ctx->delete_vs_state(dev->ctx, sh->cso);
   } else if (sh->stage == EMUG_STAGE_GEOMETRY) {
      if (dev->bound_gs == sh->cso) {
         dev->ctx->bind_gs_state(dev->ctx, NULL);
         dev->bound_gs = NULL;
      }
      dev->ctx->delete_gs_state(dev->ctx, sh->cso);
   } else {
      if (dev->bound_fs == sh->cso) {
         dev->ctx->bind_fs_state(dev->ctx, NULL);
         dev->bound_fs = NULL;
      }
      dev->ctx->delete_fs_state(dev->ctx, sh->cso);
   }
   free(sh);
}
