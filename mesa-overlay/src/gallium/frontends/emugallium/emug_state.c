/*
 * emugallium frontend — API v2: formats, textures, framebuffers, render
 * state, samplers and streamed vertex/index/uniform data.
 *
 * Everything here is a thin translation into pipe_context calls. Streamed
 * data goes through the context's own upload managers (u_upload_mgr), so the
 * driver decides how to sub-allocate and avoid stalls, the same way st/mesa
 * streams client data.
 */
#include <stdlib.h>
#include <string.h>

#include "emugallium.h"
#include "emug_priv.h"

#include "pipe/p_context.h"
#include "pipe/p_defines.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "util/format/u_format.h"
#include "util/u_inlines.h"
#include "util/box.h"
#include "util/u_sampler.h"
#include "util/u_upload_mgr.h"

_Static_assert(sizeof(struct pipe_sampler_state) <= 96, "sampler cache key too small");

struct emug_framebuffer {
   struct pipe_framebuffer_state state;
   struct emug_texture *colors[PIPE_MAX_COLOR_BUFS];
   struct emug_texture *depth;
};

/* ----------------------------------------------------------------- formats */

static enum pipe_format
emug_pick_format(struct pipe_screen *screen, emug_format f, unsigned bind, unsigned samples)
{
   static const enum pipe_format d24[] = {PIPE_FORMAT_Z24_UNORM_S8_UINT,
                                          PIPE_FORMAT_S8_UINT_Z24_UNORM,
                                          PIPE_FORMAT_Z32_FLOAT_S8X24_UINT};
   enum pipe_format pf;
   switch (f) {
   case EMUG_FORMAT_RGBA8: pf = PIPE_FORMAT_R8G8B8A8_UNORM; break;
   case EMUG_FORMAT_BGRA8: pf = PIPE_FORMAT_B8G8R8A8_UNORM; break;
   case EMUG_FORMAT_RGB10_A2: pf = PIPE_FORMAT_R10G10B10A2_UNORM; break;
   case EMUG_FORMAT_RGBA16F: pf = PIPE_FORMAT_R16G16B16A16_FLOAT; break;
   case EMUG_FORMAT_R16: pf = PIPE_FORMAT_R16_UNORM; break;
   case EMUG_FORMAT_R32F: pf = PIPE_FORMAT_R32_FLOAT; break;
   case EMUG_FORMAT_D16: pf = PIPE_FORMAT_Z16_UNORM; break;
   case EMUG_FORMAT_D32F: pf = PIPE_FORMAT_Z32_FLOAT; break;
   case EMUG_FORMAT_D32F_S8: pf = PIPE_FORMAT_Z32_FLOAT_S8X24_UINT; break;
   case EMUG_FORMAT_DXT1: pf = PIPE_FORMAT_DXT1_RGBA; break;
   case EMUG_FORMAT_DXT3: pf = PIPE_FORMAT_DXT3_RGBA; break;
   case EMUG_FORMAT_DXT5: pf = PIPE_FORMAT_DXT5_RGBA; break;
   case EMUG_FORMAT_BPTC: pf = PIPE_FORMAT_BPTC_RGBA_UNORM; break;
   case EMUG_FORMAT_D24_S8:
      for (unsigned i = 0; i < sizeof(d24) / sizeof(d24[0]); i++) {
         if (screen->is_format_supported(screen, d24[i], PIPE_TEXTURE_2D_ARRAY, samples, samples,
                                         bind))
            return d24[i];
      }
      return PIPE_FORMAT_NONE;
   default: return PIPE_FORMAT_NONE;
   }
   if (!screen->is_format_supported(screen, pf, PIPE_TEXTURE_2D_ARRAY, samples, samples, bind))
      return PIPE_FORMAT_NONE;
   return pf;
}

static unsigned
emug_bind_for(emug_format f, uint32_t usage)
{
   bool depth = f == EMUG_FORMAT_D16 || f == EMUG_FORMAT_D24_S8 || f == EMUG_FORMAT_D32F ||
                f == EMUG_FORMAT_D32F_S8;
   unsigned bind = 0;
   if (usage & EMUG_TEX_SAMPLED)
      bind |= PIPE_BIND_SAMPLER_VIEW;
   if (usage & EMUG_TEX_RENDER_TARGET)
      bind |= depth ? PIPE_BIND_DEPTH_STENCIL : PIPE_BIND_RENDER_TARGET;
   return bind;
}

EMUG_EXPORT int
emug_format_supported(emug_device *dev, emug_format format, uint32_t usage)
{
   return emug_pick_format(dev->screen, format, emug_bind_for(format, usage), 1) !=
          PIPE_FORMAT_NONE;
}

/* ---------------------------------------------------------------- textures */

EMUG_EXPORT emug_texture *
emug_texture_create2(emug_device *dev, const emug_texture_desc *d)
{
   unsigned samples = d->samples > 1 ? d->samples : 0;
   unsigned bind = emug_bind_for(d->format, d->usage);
   enum pipe_format pf = emug_pick_format(dev->screen, d->format, bind, samples);
   if (pf == PIPE_FORMAT_NONE)
      return NULL;

   struct pipe_resource templ = {0};
   templ.target = PIPE_TEXTURE_2D_ARRAY;
   templ.format = pf;
   templ.width0 = d->width;
   templ.height0 = d->height;
   templ.depth0 = 1;
   templ.array_size = d->layers ? d->layers : 1;
   templ.last_level = d->levels ? d->levels - 1 : 0;
   templ.nr_samples = samples;
   templ.nr_storage_samples = samples;
   templ.bind = bind;
   templ.usage = PIPE_USAGE_DEFAULT;

   struct emug_texture *t = calloc(1, sizeof(*t));
   t->res = dev->screen->resource_create(dev->screen, &templ);
   if (!t->res) {
      free(t);
      return NULL;
   }
   t->width = d->width;
   t->height = d->height;
   t->layers = templ.array_size;
   t->levels = templ.last_level + 1;
   return t;
}

EMUG_EXPORT void
emug_texture_upload(emug_device *dev, emug_texture *tex, uint32_t level, uint32_t layer,
                    uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data,
                    uint32_t row_stride)
{
   struct pipe_box box;
   u_box_3d(x, y, layer, w, h, 1, &box);
   dev->ctx->texture_subdata(dev->ctx, tex->res, level, PIPE_MAP_WRITE, &box, data, row_stride,
                             0);
}

EMUG_EXPORT int
emug_texture_download(emug_device *dev, emug_texture *tex, uint32_t level, uint32_t layer,
                      uint32_t x, uint32_t y, uint32_t w, uint32_t h, void *dst,
                      uint32_t dst_stride)
{
   struct pipe_transfer *xfer = NULL;
   const uint8_t *src =
      pipe_texture_map(dev->ctx, tex->res, level, layer, PIPE_MAP_READ, x, y, w, h, &xfer);
   if (!src) {
      EMUG_TRACE(dev, "download FAILED to map %ux%u\n", w, h);
      return -1;
   }
   enum pipe_format f = tex->res->format;
   unsigned rows = util_format_get_nblocksy(f, h);
   size_t row_bytes = util_format_get_stride(f, w);
   for (unsigned r = 0; r < rows; r++)
      memcpy((uint8_t *)dst + (size_t)r * dst_stride, src + (size_t)r * xfer->stride, row_bytes);
   pipe_texture_unmap(dev->ctx, xfer);
   EMUG_TRACE(dev, "download %s %ux%u at %u,%u first texel %02x%02x%02x%02x\n",
              util_format_short_name(f), w, h, x, y, ((uint8_t *)dst)[0], ((uint8_t *)dst)[1],
              ((uint8_t *)dst)[2], ((uint8_t *)dst)[3]);
   return 0;
}

EMUG_EXPORT void
emug_texture_copy(emug_device *dev, emug_texture *dst, uint32_t dst_level, uint32_t dst_layer,
                  uint32_t dst_x, uint32_t dst_y, emug_texture *src, uint32_t src_level,
                  uint32_t src_layer, uint32_t src_x, uint32_t src_y, uint32_t w, uint32_t h)
{
   struct pipe_box box;
   u_box_3d(src_x, src_y, src_layer, w, h, 1, &box);
   dev->ctx->resource_copy_region(dev->ctx, dst->res, dst_level, dst_x, dst_y, dst_layer,
                                  src->res, src_level, &box);
}

EMUG_EXPORT void
emug_texture_resolve(emug_device *dev, emug_texture *dst, emug_texture *src, uint32_t level,
                     uint32_t layer, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
   struct pipe_blit_info info;
   memset(&info, 0, sizeof(info));
   info.src.resource = src->res;
   info.src.level = level;
   info.src.format = src->res->format;
   u_box_3d(x, y, layer, w, h, 1, &info.src.box);
   info.dst.resource = dst->res;
   info.dst.level = level;
   info.dst.format = dst->res->format;
   u_box_3d(x, y, layer, w, h, 1, &info.dst.box);
   info.mask = util_format_get_mask(dst->res->format);
   info.filter = PIPE_TEX_FILTER_NEAREST;
   dev->ctx->blit(dev->ctx, &info);
}

void
emug_state_forget_texture(struct emug_device *dev, struct emug_texture *tex)
{
   for (unsigned i = 0; i < EMUG_MAX_SAMPLERS; i++) {
      if (dev->bound_tex[i] == tex) {
         dev->ctx->set_sampler_views(dev->ctx, MESA_SHADER_FRAGMENT, i, 0, 1, NULL);
         dev->bound_tex[i] = NULL;
      }
   }
   if (tex->view)
      pipe_sampler_view_release_ptr(&tex->view);
}

/* ------------------------------------------------------------ framebuffers */

static void
emug_fill_surface(struct pipe_surface *s, struct emug_texture *t)
{
   memset(s, 0, sizeof(*s));
   s->format = t->res->format;
   s->texture = t->res;
   s->level = 0;
   s->first_layer = 0;
   s->last_layer = t->layers - 1;
   s->nr_samples = 0;
}

EMUG_EXPORT emug_framebuffer *
emug_framebuffer_create(emug_device *dev, emug_texture *const *colors, uint32_t num_colors,
                        emug_texture *depth)
{
   (void)dev;
   if (num_colors > PIPE_MAX_COLOR_BUFS)
      return NULL;
   struct emug_framebuffer *fb = calloc(1, sizeof(*fb));
   struct emug_texture *any = num_colors ? colors[0] : depth;
   if (!any) {
      free(fb);
      return NULL;
   }
   fb->state.width = any->width;
   fb->state.height = any->height;
   fb->state.layers = any->layers;
   fb->state.samples = any->res->nr_samples;
   fb->state.nr_cbufs = num_colors;
   for (uint32_t i = 0; i < num_colors; i++) {
      fb->colors[i] = colors[i];
      emug_fill_surface(&fb->state.cbufs[i], colors[i]);
   }
   if (depth) {
      fb->depth = depth;
      emug_fill_surface(&fb->state.zsbuf, depth);
   }
   return fb;
}

EMUG_EXPORT void
emug_framebuffer_destroy(emug_device *dev, emug_framebuffer *fb)
{
   if (!fb)
      return;
   if (dev->cur_fb == fb) {
      struct pipe_framebuffer_state empty = {0};
      dev->ctx->set_framebuffer_state(dev->ctx, &empty);
      dev->cur_fb = NULL;
   }
   free(fb);
}

EMUG_EXPORT void
emug_cmd_set_framebuffer(emug_device *dev, emug_framebuffer *fb)
{
   struct pipe_context *ctx = dev->ctx;
   if (!fb) {
      struct pipe_framebuffer_state empty = {0};
      ctx->set_framebuffer_state(ctx, &empty);
      dev->cur_fb = NULL;
      return;
   }
   EMUG_TRACE(dev, "set_framebuffer %ux%u layers=%u colors=%u (%s) depth=%s\n", fb->state.width,
              fb->state.height, fb->state.layers, fb->state.nr_cbufs,
              fb->state.nr_cbufs ? util_format_short_name(fb->state.cbufs[0].format) : "-",
              fb->depth ? util_format_short_name(fb->state.zsbuf.format) : "-");
   ctx->set_framebuffer_state(ctx, &fb->state);
   ctx->set_sample_mask(ctx, ~0u);
   dev->cur_fb = fb;
   dev->fb_width = fb->state.width;
   dev->fb_height = fb->state.height;
   /* A texture we render into must not stay bound for sampling. */
   for (unsigned i = 0; i < EMUG_MAX_SAMPLERS; i++) {
      struct emug_texture *t = dev->bound_tex[i];
      if (!t)
         continue;
      bool conflict = t == fb->depth;
      for (unsigned c = 0; c < fb->state.nr_cbufs; c++)
         conflict |= t == fb->colors[c];
      if (conflict) {
         ctx->set_sampler_views(ctx, MESA_SHADER_FRAGMENT, i, 0, 1, NULL);
         dev->bound_tex[i] = NULL;
      }
   }
}

EMUG_EXPORT void
emug_cmd_clear(emug_device *dev, const int32_t *rect, uint32_t flags, const float rgba[4],
               double depth)
{
   unsigned buffers = 0;
   if (flags & EMUG_CLEAR_COLOR)
      buffers |= PIPE_CLEAR_COLOR;
   if (flags & EMUG_CLEAR_DEPTH)
      buffers |= PIPE_CLEAR_DEPTH;
   if (flags & EMUG_CLEAR_STENCIL)
      buffers |= PIPE_CLEAR_STENCIL;
   if (!buffers)
      return;
   EMUG_TRACE(dev, "clear flags=%u rect=%d,%d,%d,%d rgba=%.3f,%.3f,%.3f,%.3f depth=%.6f fb=%ux%u\n",
              flags, rect ? rect[0] : -1, rect ? rect[1] : -1, rect ? rect[2] : -1,
              rect ? rect[3] : -1, rgba ? rgba[0] : 0, rgba ? rgba[1] : 0, rgba ? rgba[2] : 0,
              rgba ? rgba[3] : 0, depth, dev->fb_width, dev->fb_height);
   union pipe_color_union c;
   memset(&c, 0, sizeof(c));
   if (rgba)
      memcpy(c.f, rgba, sizeof(c.f));
   struct pipe_scissor_state ss, *pss = NULL;
   if (rect) {
      int32_t x0 = rect[0] < 0 ? 0 : rect[0];
      int32_t y0 = rect[1] < 0 ? 0 : rect[1];
      int32_t x1 = rect[0] + rect[2], y1 = rect[1] + rect[3];
      if (x1 > (int32_t)dev->fb_width)
         x1 = dev->fb_width;
      if (y1 > (int32_t)dev->fb_height)
         y1 = dev->fb_height;
      if (x1 <= x0 || y1 <= y0)
         return;
      ss.minx = x0;
      ss.miny = y0;
      ss.maxx = x1;
      ss.maxy = y1;
      pss = &ss;
   }
   if (pss && !dev->screen->caps.clear_scissored && dev->cur_fb) {
      /* pipe->clear ignores the scissor on drivers without clear_scissored
       * (llvmpipe, softpipe): clear the rectangle surface by surface. */
      struct emug_framebuffer *fb = dev->cur_fb;
      unsigned w = ss.maxx - ss.minx, h = ss.maxy - ss.miny;
      if (buffers & PIPE_CLEAR_COLOR) {
         for (unsigned i = 0; i < fb->state.nr_cbufs; i++)
            dev->ctx->clear_render_target(dev->ctx, &fb->state.cbufs[i], &c, ss.minx, ss.miny, w,
                                          h, false);
      }
      unsigned zs = buffers & (PIPE_CLEAR_DEPTH | PIPE_CLEAR_STENCIL);
      if (zs && fb->depth)
         dev->ctx->clear_depth_stencil(dev->ctx, &fb->state.zsbuf, zs, depth, 0, ss.minx,
                                       ss.miny, w, h, false);
      return;
   }
   dev->ctx->clear(dev->ctx, buffers, 0xffffffffu, 0xff, pss, &c, depth, 0);
}

EMUG_EXPORT void
emug_cmd_set_viewport(emug_device *dev, float x, float y, float w, float h, float near_depth,
                      float far_depth)
{
   struct pipe_viewport_state vp;
   memset(&vp, 0, sizeof(vp));
   vp.scale[0] = w * 0.5f;
   vp.scale[1] = h * 0.5f; /* Vulkan convention: NDC y = -1 is the top row */
   vp.scale[2] = far_depth - near_depth;
   vp.translate[0] = x + w * 0.5f;
   vp.translate[1] = y + h * 0.5f;
   vp.translate[2] = near_depth;
   vp.swizzle_x = PIPE_VIEWPORT_SWIZZLE_POSITIVE_X;
   vp.swizzle_y = PIPE_VIEWPORT_SWIZZLE_POSITIVE_Y;
   vp.swizzle_z = PIPE_VIEWPORT_SWIZZLE_POSITIVE_Z;
   vp.swizzle_w = PIPE_VIEWPORT_SWIZZLE_POSITIVE_W;
   dev->ctx->set_viewport_states(dev->ctx, 0, 1, &vp);
   EMUG_TRACE(dev, "viewport %.1f,%.1f %.1fx%.1f depth %.3f..%.3f\n", x, y, w, h, near_depth,
              far_depth);
}

EMUG_EXPORT void
emug_cmd_set_scissor(emug_device *dev, int32_t x, int32_t y, int32_t w, int32_t h)
{
   struct pipe_scissor_state ss;
   int32_t x1 = x + w, y1 = y + h;
   ss.minx = x < 0 ? 0 : x;
   ss.miny = y < 0 ? 0 : y;
   ss.maxx = x1 < 0 ? 0 : x1;
   ss.maxy = y1 < 0 ? 0 : y1;
   if (ss.maxx < ss.minx)
      ss.maxx = ss.minx;
   if (ss.maxy < ss.miny)
      ss.maxy = ss.miny;
   dev->ctx->set_scissor_states(dev->ctx, 0, 1, &ss);
   EMUG_TRACE(dev, "scissor %u,%u..%u,%u\n", ss.minx, ss.miny, ss.maxx, ss.maxy);
}

/* --------------------------------------------------------------- pipelines */

static unsigned
emug_pipe_func(emug_compare c)
{
   /* emug_compare is in PIPE_FUNC order. */
   return (unsigned)c;
}

static unsigned
emug_pipe_bf(emug_blend_factor f)
{
   switch (f) {
   case EMUG_BF_ZERO: return PIPE_BLENDFACTOR_ZERO;
   case EMUG_BF_ONE: return PIPE_BLENDFACTOR_ONE;
   case EMUG_BF_SRC_COLOR: return PIPE_BLENDFACTOR_SRC_COLOR;
   case EMUG_BF_INV_SRC_COLOR: return PIPE_BLENDFACTOR_INV_SRC_COLOR;
   case EMUG_BF_DST_COLOR: return PIPE_BLENDFACTOR_DST_COLOR;
   case EMUG_BF_INV_DST_COLOR: return PIPE_BLENDFACTOR_INV_DST_COLOR;
   case EMUG_BF_SRC_ALPHA: return PIPE_BLENDFACTOR_SRC_ALPHA;
   case EMUG_BF_INV_SRC_ALPHA: return PIPE_BLENDFACTOR_INV_SRC_ALPHA;
   case EMUG_BF_DST_ALPHA: return PIPE_BLENDFACTOR_DST_ALPHA;
   case EMUG_BF_INV_DST_ALPHA: return PIPE_BLENDFACTOR_INV_DST_ALPHA;
   case EMUG_BF_SRC1_COLOR: return PIPE_BLENDFACTOR_SRC1_COLOR;
   case EMUG_BF_INV_SRC1_COLOR: return PIPE_BLENDFACTOR_INV_SRC1_COLOR;
   case EMUG_BF_SRC1_ALPHA: return PIPE_BLENDFACTOR_SRC1_ALPHA;
   case EMUG_BF_INV_SRC1_ALPHA: return PIPE_BLENDFACTOR_INV_SRC1_ALPHA;
   }
   return PIPE_BLENDFACTOR_ONE;
}

static enum pipe_format
emug_attr_format(const emug_attrib2 *a)
{
   static const enum pipe_format norm[5][4] = {
      {PIPE_FORMAT_R8_UNORM, PIPE_FORMAT_R8G8_UNORM, PIPE_FORMAT_R8G8B8_UNORM,
       PIPE_FORMAT_R8G8B8A8_UNORM},
      {PIPE_FORMAT_R8_SNORM, PIPE_FORMAT_R8G8_SNORM, PIPE_FORMAT_R8G8B8_SNORM,
       PIPE_FORMAT_R8G8B8A8_SNORM},
      {PIPE_FORMAT_R16_UNORM, PIPE_FORMAT_R16G16_UNORM, PIPE_FORMAT_R16G16B16_UNORM,
       PIPE_FORMAT_R16G16B16A16_UNORM},
      {PIPE_FORMAT_R16_SNORM, PIPE_FORMAT_R16G16_SNORM, PIPE_FORMAT_R16G16B16_SNORM,
       PIPE_FORMAT_R16G16B16A16_SNORM},
      {PIPE_FORMAT_R32_FLOAT, PIPE_FORMAT_R32G32_FLOAT, PIPE_FORMAT_R32G32B32_FLOAT,
       PIPE_FORMAT_R32G32B32A32_FLOAT},
   };
   static const enum pipe_format integer[5][4] = {
      {PIPE_FORMAT_R8_UINT, PIPE_FORMAT_R8G8_UINT, PIPE_FORMAT_R8G8B8_UINT,
       PIPE_FORMAT_R8G8B8A8_UINT},
      {PIPE_FORMAT_R8_SINT, PIPE_FORMAT_R8G8_SINT, PIPE_FORMAT_R8G8B8_SINT,
       PIPE_FORMAT_R8G8B8A8_SINT},
      {PIPE_FORMAT_R16_UINT, PIPE_FORMAT_R16G16_UINT, PIPE_FORMAT_R16G16B16_UINT,
       PIPE_FORMAT_R16G16B16A16_UINT},
      {PIPE_FORMAT_R16_SINT, PIPE_FORMAT_R16G16_SINT, PIPE_FORMAT_R16G16B16_SINT,
       PIPE_FORMAT_R16G16B16A16_SINT},
      {PIPE_FORMAT_R32_FLOAT, PIPE_FORMAT_R32G32_FLOAT, PIPE_FORMAT_R32G32B32_FLOAT,
       PIPE_FORMAT_R32G32B32A32_FLOAT},
   };
   unsigned t = a->type <= EMUG_ATTR_FLOAT ? a->type : EMUG_ATTR_FLOAT;
   unsigned c = a->components >= 1 && a->components <= 4 ? a->components - 1 : 3;
   return a->integer ? integer[t][c] : norm[t][c];
}


/* Gallium contract (and what st/mesa does): vertex element i feeds the i-th
 * input the vertex shader reads, in location order, and there are exactly as
 * many elements as inputs. iris/brw depend on it: brw packs the attributes by
 * inputs_read and iris places the vertex-id/instance-id element at index
 * "count", so an extra or missing element shifts every attribute. An input
 * the pipeline does not provide reads the first word of the vertex buffer. */
void *
emug_create_velems(struct emug_device *dev, const struct emug_shader *vs,
                   const struct pipe_vertex_element *by_location, uint32_t provided_mask)
{
   struct pipe_vertex_element out[PIPE_MAX_ATTRIBS];
   memset(out, 0, sizeof(out));
   unsigned count = 0;
   uint32_t mask = vs ? vs->vs_input_mask : 0;
   while (mask && count < PIPE_MAX_ATTRIBS) {
      unsigned loc = u_bit_scan(&mask);
      if (provided_mask & (1u << loc)) {
         out[count] = by_location[loc];
      } else {
         out[count].src_format = PIPE_FORMAT_R32_FLOAT;
         out[count].src_stride = 0;
      }
      count++;
   }
   EMUG_TRACE(dev, "vertex elements: vs reads 0x%x, provided 0x%x -> %u elements\n",
              vs ? vs->vs_input_mask : 0, provided_mask, count);
   return dev->ctx->create_vertex_elements_state(dev->ctx, count, out);
}

EMUG_EXPORT emug_pipeline *
emug_pipeline_create2(emug_device *dev, const emug_pipeline_desc2 *d)
{
   struct pipe_context *ctx = dev->ctx;
   if (!d->vs || !d->fs)
      return NULL;

   /* Elements by GLSL location; emug_create_velems keeps the ones the VS reads. */
   struct pipe_vertex_element ve[PIPE_MAX_ATTRIBS];
   memset(ve, 0, sizeof(ve));
   uint32_t provided = 0;
   for (uint32_t i = 0; i < d->num_attribs; i++) {
      uint32_t loc = d->attribs[i].location;
      if (loc >= PIPE_MAX_ATTRIBS || loc >= 32)
         return NULL;
      struct pipe_vertex_element *e = &ve[loc];
      e->src_offset = d->attribs[i].offset;
      e->src_format = emug_attr_format(&d->attribs[i]);
      e->src_stride = d->vertex_stride;
      provided |= 1u << loc;
   }

   struct pipe_rasterizer_state rs;
   memset(&rs, 0, sizeof(rs));
   rs.half_pixel_center = 1;
   rs.bottom_edge_rule = 0;
   rs.clip_halfz = 1;
   rs.depth_clip_near = !d->depth_clamp;
   rs.depth_clip_far = !d->depth_clamp;
   rs.depth_clamp = d->depth_clamp;
   rs.front_ccw = 0; /* clockwise front faces (Vulkan backend convention) */
   rs.cull_face = d->cull == EMUG_CULL_FRONT  ? PIPE_FACE_FRONT
                  : d->cull == EMUG_CULL_BACK ? PIPE_FACE_BACK
                                              : PIPE_FACE_NONE;
   rs.fill_front = PIPE_POLYGON_MODE_FILL;
   rs.fill_back = PIPE_POLYGON_MODE_FILL;
   rs.scissor = 1;
   rs.flatshade_first = 1; /* Vulkan provoking vertex */
   rs.line_width = 1.0f;
   rs.point_size = 1.0f;
   rs.point_size_per_vertex = 1;
   rs.point_quad_rasterization = 1;
   rs.sprite_coord_mode = PIPE_SPRITE_COORD_UPPER_LEFT;

   struct pipe_blend_state bs;
   memset(&bs, 0, sizeof(bs));
   bs.logicop_enable = d->logic_op_enable;
   bs.logicop_func = d->logic_op & 0xf;
   unsigned nrt = d->num_color_targets ? d->num_color_targets : 1;
   bs.max_rt = nrt - 1;
   for (unsigned i = 0; i < nrt && i < PIPE_MAX_COLOR_BUFS; i++) {
      bs.rt[i].blend_enable = d->blend_enable;
      bs.rt[i].rgb_func = d->op_rgb == EMUG_BO_REV_SUBTRACT ? PIPE_BLEND_REVERSE_SUBTRACT
                                                            : PIPE_BLEND_ADD;
      bs.rt[i].alpha_func = d->op_alpha == EMUG_BO_REV_SUBTRACT ? PIPE_BLEND_REVERSE_SUBTRACT
                                                                : PIPE_BLEND_ADD;
      bs.rt[i].rgb_src_factor = emug_pipe_bf(d->src_rgb);
      bs.rt[i].rgb_dst_factor = emug_pipe_bf(d->dst_rgb);
      bs.rt[i].alpha_src_factor = emug_pipe_bf(d->src_alpha);
      bs.rt[i].alpha_dst_factor = emug_pipe_bf(d->dst_alpha);
      bs.rt[i].colormask = d->color_mask & 0xf;
   }

   struct pipe_depth_stencil_alpha_state dsa;
   memset(&dsa, 0, sizeof(dsa));
   dsa.depth_enabled = d->depth_test;
   dsa.depth_writemask = d->depth_write;
   dsa.depth_func = emug_pipe_func(d->depth_func);

   struct emug_pipeline *p = calloc(1, sizeof(*p));
   p->vs = d->vs;
   p->gs = d->gs;
   p->fs = d->fs;
   emug_shader_ref(p->vs);
   emug_shader_ref(p->gs);
   emug_shader_ref(p->fs);
   switch (d->primitive) {
   case EMUG_PRIM_POINTS: p->prim = MESA_PRIM_POINTS; break;
   case EMUG_PRIM_LINES: p->prim = MESA_PRIM_LINES; break;
   case EMUG_PRIM_TRIANGLE_STRIP: p->prim = MESA_PRIM_TRIANGLE_STRIP; break;
   default: p->prim = MESA_PRIM_TRIANGLES; break;
   }
   p->velems = emug_create_velems(dev, p->vs, ve, provided);
   p->rast = ctx->create_rasterizer_state(ctx, &rs);
   p->blend = ctx->create_blend_state(ctx, &bs);
   p->dsa = ctx->create_depth_stencil_alpha_state(ctx, &dsa);
   return p;
}

/* ---------------------------------------------------------- streamed data */

EMUG_EXPORT void
emug_cmd_set_vertex_data(emug_device *dev, const void *data, uint32_t size, uint32_t stride)
{
   (void)stride; /* the stride lives in the vertex elements of the pipeline */
   struct pipe_context *ctx = dev->ctx;
   pipe_resource_reference(&dev->stream_vb, NULL);
   dev->stream_vb_offset = 0;
   if (size) {
      unsigned offset = 0;
      u_upload_data_ref(ctx->stream_uploader, 0, size, 16, data, &offset, &dev->stream_vb);
      u_upload_unmap(ctx->stream_uploader);
      dev->stream_vb_offset = offset;
   }
   dev->vb = NULL;
   dev->bound_vb_stream = NULL;
   dev->vb_dirty = true; /* bound lazily at draw time, after the vertex elements */
}

EMUG_EXPORT void
emug_cmd_set_index_data(emug_device *dev, const uint16_t *indices, uint32_t count)
{
   struct pipe_context *ctx = dev->ctx;
   pipe_resource_reference(&dev->ib, NULL);
   dev->ib_offset = 0;
   if (!count)
      return;
   unsigned offset = 0;
   u_upload_data_ref(ctx->stream_uploader, 0, count * 2, 4, indices, &offset, &dev->ib);
   u_upload_unmap(ctx->stream_uploader);
   dev->ib_offset = offset;
}

EMUG_EXPORT void
emug_cmd_set_uniform_data(emug_device *dev, emug_stage stage, uint32_t slot, const void *data,
                          uint32_t size)
{
   struct pipe_context *ctx = dev->ctx;
   mesa_shader_stage ps = stage == EMUG_STAGE_VERTEX     ? MESA_SHADER_VERTEX
                              : stage == EMUG_STAGE_GEOMETRY ? MESA_SHADER_GEOMETRY
                                                             : MESA_SHADER_FRAGMENT;
   struct pipe_constant_buffer cb;
   memset(&cb, 0, sizeof(cb));
   unsigned align = dev->screen->caps.constant_buffer_offset_alignment;
   if (align < 16)
      align = 16;
   u_upload_data_ref(ctx->const_uploader, 0, size, align, data, &cb.buffer_offset, &cb.buffer);
   u_upload_unmap(ctx->const_uploader);
   cb.buffer_size = size;
   ctx->set_constant_buffer(ctx, ps, slot, &cb);
   pipe_resource_reference(&cb.buffer, NULL); /* the context holds its own reference */
   if ((unsigned)stage < EMUG_NUM_STAGES && slot < EMUG_MAX_UBO_SLOTS)
      dev->bound_ubo[stage][slot].res = NULL;
}

/* -------------------------------------------------------- textures/samplers */

EMUG_EXPORT void
emug_cmd_set_texture(emug_device *dev, uint32_t slot, emug_texture *tex)
{
   struct pipe_context *ctx = dev->ctx;
   if (slot >= EMUG_MAX_SAMPLERS || dev->bound_tex[slot] == tex)
      return;
   if (tex && !tex->view) {
      struct pipe_sampler_view templ;
      u_sampler_view_default_template(&templ, tex->res, tex->res->format);
      templ.target = PIPE_TEXTURE_2D_ARRAY;
      if (util_format_is_depth_or_stencil(tex->res->format)) {
         /* Vulkan semantics for sampled depth: (D, 0, 0, 1). The format's own
          * swizzle has NONE in g/b/a, which drivers must not see. */
         templ.swizzle_r = PIPE_SWIZZLE_X;
         templ.swizzle_g = PIPE_SWIZZLE_0;
         templ.swizzle_b = PIPE_SWIZZLE_0;
         templ.swizzle_a = PIPE_SWIZZLE_1;
         if (util_format_has_depth(util_format_description(tex->res->format)) &&
             util_format_has_stencil(util_format_description(tex->res->format)))
            templ.format = util_format_get_depth_only(tex->res->format);
      }
      tex->view = ctx->create_sampler_view(ctx, tex->res, &templ);
   }
   struct pipe_sampler_view *v = tex ? tex->view : NULL;
   ctx->set_sampler_views(ctx, MESA_SHADER_FRAGMENT, slot, 1, 0, &v);
   dev->bound_tex[slot] = tex;
   EMUG_TRACE(dev, "set_texture slot=%u tex=%p %s %ux%u\n", slot, (void *)tex,
              tex ? util_format_short_name(tex->res->format) : "-", tex ? tex->width : 0,
              tex ? tex->height : 0);
}

EMUG_EXPORT void
emug_cmd_set_sampler(emug_device *dev, uint32_t slot, const emug_sampler_desc *d)
{
   if (slot >= EMUG_MAX_SAMPLERS || !d)
      return;
   struct pipe_sampler_state ss;
   memset(&ss, 0, sizeof(ss));
   static const unsigned wrap[] = {PIPE_TEX_WRAP_CLAMP_TO_EDGE, PIPE_TEX_WRAP_REPEAT,
                                   PIPE_TEX_WRAP_MIRROR_REPEAT};
   ss.wrap_s = wrap[d->wrap_u <= EMUG_WRAP_MIRROR ? d->wrap_u : 0];
   ss.wrap_t = wrap[d->wrap_v <= EMUG_WRAP_MIRROR ? d->wrap_v : 0];
   ss.wrap_r = PIPE_TEX_WRAP_CLAMP_TO_EDGE;
   ss.min_img_filter = d->min_filter == EMUG_FILTER_LINEAR ? PIPE_TEX_FILTER_LINEAR
                                                           : PIPE_TEX_FILTER_NEAREST;
   ss.mag_img_filter = d->mag_filter == EMUG_FILTER_LINEAR ? PIPE_TEX_FILTER_LINEAR
                                                           : PIPE_TEX_FILTER_NEAREST;
   ss.min_mip_filter = d->mip_filter == EMUG_FILTER_LINEAR ? PIPE_TEX_MIPFILTER_LINEAR
                                                           : PIPE_TEX_MIPFILTER_NEAREST;
   ss.max_anisotropy = d->anisotropy > 1 ? (d->anisotropy > 16 ? 16 : d->anisotropy) : 0;
   ss.lod_bias = d->lod_bias;
   ss.min_lod = d->min_lod;
   ss.max_lod = d->max_lod;
   ss.seamless_cube_map = 0;

   /* Tiny cache: Dolphin uses few distinct sampler states per frame. */
   void *cso = NULL;
   for (unsigned i = 0; i < dev->num_cached_samplers; i++) {
      if (!memcmp(dev->sampler_cache[i].key, &ss, sizeof(ss))) {
         cso = dev->sampler_cache[i].cso;
         break;
      }
   }
   if (!cso) {
      cso = dev->ctx->create_sampler_state(dev->ctx, &ss);
      unsigned i = dev->num_cached_samplers;
      if (i == EMUG_SAMPLER_CACHE) {
         /* Full: drop everything that is not bound right now. Simple and rare. */
         unsigned keep = 0;
         for (unsigned j = 0; j < EMUG_SAMPLER_CACHE; j++) {
            bool bound = false;
            for (unsigned s = 0; s < EMUG_MAX_SAMPLERS; s++)
               bound |= dev->bound_sampler[s] == dev->sampler_cache[j].cso;
            if (bound)
               dev->sampler_cache[keep++] = dev->sampler_cache[j];
            else
               dev->ctx->delete_sampler_state(dev->ctx, dev->sampler_cache[j].cso);
         }
         dev->num_cached_samplers = keep;
         i = keep;
      }
      memset(dev->sampler_cache[i].key, 0, sizeof(dev->sampler_cache[i].key));
      memcpy(dev->sampler_cache[i].key, &ss, sizeof(ss));
      dev->sampler_cache[i].cso = cso;
      dev->num_cached_samplers++;
   }
   if (dev->bound_sampler[slot] != cso) {
      dev->ctx->bind_sampler_states(dev->ctx, MESA_SHADER_FRAGMENT, slot, 1, &cso);
      dev->bound_sampler[slot] = cso;
   }
}

EMUG_EXPORT void
emug_cmd_draw_indexed(emug_device *dev, uint32_t first_index, uint32_t index_count,
                      int32_t base_vertex)
{
   if (!dev->ib || !index_count)
      return;
   emug_bind_vertex_buffer(dev);
   struct pipe_draw_info info;
   memset(&info, 0, sizeof(info));
   info.mode = dev->cur_pipeline ? dev->cur_pipeline->prim : MESA_PRIM_TRIANGLES;
   info.index_size = 2;
   info.instance_count = 1;
   info.start_instance = dev->draw_index;
   info.max_index = ~0u;
   info.primitive_restart = 1;
   info.restart_index = 0xffff;
   info.index.resource = dev->ib;
   struct pipe_draw_start_count_bias draw;
   draw.start = dev->ib_offset / 2 + first_index;
   draw.count = index_count;
   draw.index_bias = base_vertex;
   EMUG_TRACE(dev, "draw_indexed first=%u count=%u base=%d pipe=%p fb=%ux%u tex0=%p\n",
              first_index, index_count, base_vertex, (void *)dev->cur_pipeline, dev->fb_width,
              dev->fb_height, (void *)dev->bound_tex[0]);
   dev->ctx->draw_vbo(dev->ctx, &info, 0, NULL, &draw, 1);
   dev->draw_calls++;
}

void
emug_state_cleanup(struct emug_device *dev)
{
   struct pipe_context *ctx = dev->ctx;
   for (unsigned i = 0; i < EMUG_MAX_SAMPLERS; i++) {
      if (dev->bound_tex[i]) {
         ctx->set_sampler_views(ctx, MESA_SHADER_FRAGMENT, i, 0, 1, NULL);
         dev->bound_tex[i] = NULL;
      }
   }
   void *none[EMUG_MAX_SAMPLERS] = {0};
   ctx->bind_sampler_states(ctx, MESA_SHADER_FRAGMENT, 0, EMUG_MAX_SAMPLERS, none);
   for (unsigned i = 0; i < dev->num_cached_samplers; i++)
      ctx->delete_sampler_state(ctx, dev->sampler_cache[i].cso);
   dev->num_cached_samplers = 0;
   pipe_resource_reference(&dev->ib, NULL);
   pipe_resource_reference(&dev->stream_vb, NULL);
   ctx->set_vertex_buffers(ctx, 0, NULL);
   if (dev->bound_gs) {
      ctx->bind_gs_state(ctx, NULL);
      dev->bound_gs = NULL;
   }
}
