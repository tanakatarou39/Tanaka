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
   unsigned max_ubo_slot; /* highest Gallium const buffer index used + 1 */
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
      unsigned slot = binding + 1;
      if (slot + 1 > st->max_ubo_slot)
         st->max_ubo_slot = slot + 1;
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
      NIR_PASS(progress, nir, nir_copy_prop);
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

EMUG_EXPORT emug_shader *
emug_shader_create_spirv(emug_device *dev, emug_stage stage, const uint32_t *words,
                         size_t word_count, const char *entry_point, char **log)
{
   struct pipe_screen *screen = dev->screen;
   gl_shader_stage mstage;
   enum pipe_shader_type pstage;
   switch (stage) {
   case EMUG_STAGE_VERTEX: mstage = MESA_SHADER_VERTEX; pstage = PIPE_SHADER_VERTEX; break;
   case EMUG_STAGE_GEOMETRY: mstage = MESA_SHADER_GEOMETRY; pstage = PIPE_SHADER_GEOMETRY; break;
   default: mstage = MESA_SHADER_FRAGMENT; pstage = PIPE_SHADER_FRAGMENT; break;
   }
   if (log)
      *log = NULL;

   const nir_shader_compiler_options *nir_opts = screen->get_compiler_options(screen, pstage);

   const struct spirv_to_nir_options spirv_opts = {
      .environment = NIR_SPIRV_VULKAN,
      .ubo_addr_format = nir_address_format_32bit_index_offset,
      .ssbo_addr_format = nir_address_format_32bit_index_offset,
      .phys_ssbo_addr_format = nir_address_format_64bit_global,
      .push_const_addr_format = nir_address_format_logical,
      .shared_addr_format = nir_address_format_32bit_offset,
      .constant_addr_format = nir_address_format_64bit_global,
   };

   nir_shader *nir = spirv_to_nir(words, word_count, NULL, 0, mstage,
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
   NIR_PASS(_, nir, nir_copy_prop);
   NIR_PASS(_, nir, nir_opt_deref);
   nir_remove_non_entrypoints(nir);
   NIR_PASS(_, nir, nir_lower_variable_initializers, ~0);
   NIR_PASS(_, nir, nir_split_var_copies);
   NIR_PASS(_, nir, nir_split_per_member_structs);
   NIR_PASS(_, nir, nir_remove_dead_variables,
            nir_var_shader_in | nir_var_shader_out | nir_var_system_value, NULL);
   NIR_PASS(_, nir, nir_lower_clip_cull_distance_array_vars);
   NIR_PASS(_, nir, nir_propagate_invariant, false);

   NIR_PASS(_, nir, nir_lower_system_values);
   emug_optimize(nir);
   nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));

   NIR_PASS(_, nir, nir_lower_io_vars_to_temporaries, nir_shader_get_entrypoint(nir), true, true);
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
   nir->info.num_ubos = layout.max_ubo_slot > 0 ? layout.max_ubo_slot - 1 : 0;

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
      nir_assign_io_var_locations(nir, nir_var_shader_in, &nir->num_inputs, mstage);
   }
   nir_assign_io_var_locations(nir, nir_var_shader_out, &nir->num_outputs, mstage);

   if (emug_driver_wants_io_intrinsics(nir_opts)) {
      /* radeonsi / zink take lowered IO. Untested in the prototype. */
      nir_lower_io_passes(nir, false);
   }

   nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));
   emug_record_texture_use(nir);
   nir_sweep(nir);

   if (screen->finalize_nir) {
      char *msg = screen->finalize_nir(screen, nir);
      if (msg) {
         if (log)
            *log = msg;
         else
            free(msg);
      }
   }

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
