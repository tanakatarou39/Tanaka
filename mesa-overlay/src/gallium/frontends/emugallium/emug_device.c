/*
 * emugallium frontend — device, resources and command entry points.
 *
 * Talks to Gallium directly (pipe_screen / pipe_context). No st/mesa,
 * no GL, no Vulkan. Built inside a pinned Mesa tree.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "emugallium.h"
#include "emug_priv.h"

#include "compiler/glsl_types.h"
#include "pipe-loader/pipe_loader.h"
#include "pipe/p_context.h"
#include "pipe/p_defines.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "util/format/u_format.h"
#include "util/log.h"
#include "util/os_file.h"
#include "util/os_misc.h"
#include "util/u_inlines.h"

EMUG_EXPORT int
emug_get_api_version(void)
{
   return EMUG_API_VERSION;
}

EMUG_EXPORT void
emug_free(void *p)
{
   free(p);
}

#define EMUG_KGSL_PATH "/dev/kgsl-3d0"

/* Adreno on Android: the KGSL kernel driver, not DRM. Needs Mesa built with
 * -Dfreedreno-kmds=kgsl, the KGSL backend of freedreno/drm and
 * pipe_loader_kgsl_probe_fd() (mesa-patches/0001 and 0003). Errors go to
 * mesa_loge (logcat on Android, stderr with MESA_LOG=file). */
static bool
emug_open_kgsl(struct emug_device *dev, int given_fd, const char *debug)
{
#if defined(HAVE_LIBDRM) && defined(HAVE_FREEDRENO_KGSL)
   int fd = given_fd >= 0 ? os_dupfd_cloexec(given_fd) : open(EMUG_KGSL_PATH, O_RDWR | O_CLOEXEC);
   if (fd < 0) {
      mesa_loge("emugallium: cannot open %s: %s", EMUG_KGSL_PATH, strerror(errno));
      return false;
   }
   if (debug && debug[0])
      setenv("FD_MESA_DEBUG", debug, 1);
   bool ok = pipe_loader_kgsl_probe_fd(&dev->ldev, fd);
   close(fd); /* the pipe-loader keeps its own duplicate */
   if (!ok) {
      mesa_loge("emugallium: kgsl: no kgsl driver in this build");
      return false;
   }
   dev->screen = pipe_loader_create_screen(dev->ldev, false);
   if (!dev->screen) {
      mesa_loge("emugallium: kgsl: freedreno screen creation failed");
      pipe_loader_release(&dev->ldev, 1);
      return false;
   }
   dev->kmd = "kgsl";
   return true;
#else
   (void)dev;
   (void)given_fd;
   (void)debug;
   mesa_loge("emugallium: kgsl: not built (needs -Dfreedreno-kmds=kgsl)");
   return false;
#endif
}

static bool
emug_open_drm(struct emug_device *dev, int given_fd)
{
#ifdef HAVE_LIBDRM
   if (given_fd >= 0) {
      if (!pipe_loader_drm_probe_fd(&dev->ldev, given_fd, false))
         return false;
      dev->screen = pipe_loader_create_screen(dev->ldev, false);
      if (!dev->screen) {
         pipe_loader_release(&dev->ldev, 1);
         return false;
      }
      dev->kmd = "drm";
      return true;
   }
#else
   (void)given_fd;
#endif
   int n = pipe_loader_probe(NULL, 0, false);
   if (n <= 0)
      return false;
   struct pipe_loader_device **devs = calloc(n, sizeof(*devs));
   n = pipe_loader_probe(devs, n, false);
   for (int i = 0; i < n; i++) {
      if (devs[i]->type == PIPE_LOADER_DEVICE_SOFTWARE)
         continue;
      dev->screen = pipe_loader_create_screen(devs[i], false);
      if (dev->screen) {
         dev->ldev = devs[i];
         devs[i] = NULL;
         break;
      }
   }
   /* pipe_loader_release() dereferences every entry, so skip the
    * slot of the device we kept (set to NULL above). */
   for (int i = 0; i < n; i++) {
      if (devs[i])
         pipe_loader_release(&devs[i], 1);
   }
   free(devs);
   if (dev->screen)
      dev->kmd = "drm";
   return dev->screen != NULL;
}

static bool
emug_open_sw(struct emug_device *dev, const char *driver)
{
   /* llvmpipe or softpipe with the null winsys (headless). The sw target
    * helper picks the driver from GALLIUM_DRIVER. */
   if (driver && driver[0])
      setenv("GALLIUM_DRIVER", driver, 1);
   if (!pipe_loader_sw_probe_null(&dev->ldev)) {
      mesa_loge("emugallium: no null software winsys");
      return false;
   }
   dev->screen = pipe_loader_create_screen(dev->ldev, false);
   if (dev->screen)
      dev->kmd = "sw";
   else
      mesa_loge("emugallium: software screen '%s' could not be created",
                driver && driver[0] ? driver : "default");
   return dev->screen != NULL;
}

static bool
emug_open_screen(struct emug_device *dev, const emug_device_options *opt)
{
   const char *driver = opt ? opt->driver : NULL;
   int fd = opt ? opt->fd : -1;
   const char *debug = opt ? opt->debug : NULL;
   bool is_auto = !driver || !driver[0] || !strcmp(driver, "auto");

   if (driver && !strcmp(driver, "kgsl"))
      return emug_open_kgsl(dev, fd, debug);
   if (driver && !strcmp(driver, "hw"))
      return emug_open_drm(dev, fd);
   if (is_auto) {
#ifdef __ANDROID__
      if (emug_open_kgsl(dev, fd, debug))
         return true;
#endif
      if (emug_open_drm(dev, fd))
         return true;
      return emug_open_sw(dev, NULL);
   }
   return emug_open_sw(dev, driver);
}

EMUG_EXPORT emug_device *
emug_device_create(const char *driver)
{
   /* v1 meaning: NULL or "" = hardware if any, else software. */
   emug_device_options opt = {.driver = (driver && driver[0]) ? driver : "auto", .fd = -1};
   return emug_device_create2(&opt);
}

EMUG_EXPORT emug_device *
emug_device_create2(const emug_device_options *opt)
{
   struct emug_device *dev = calloc(1, sizeof(*dev));
   if (!dev)
      return NULL;

   /* spirv_to_nir needs the glsl type cache; llvmpipe happens to hold a
    * reference itself, softpipe does not. Hold our own (as st/mesa does). */
   glsl_type_singleton_init_or_ref();

   if (!emug_open_screen(dev, opt)) {
      if (dev->ldev)
         pipe_loader_release(&dev->ldev, 1);
      free(dev);
      glsl_type_singleton_decref();
      return NULL;
   }

   struct pipe_screen *screen = dev->screen;
   /* EMUG_THREADED=1: ask the driver to wrap the context in
    * u_threaded_context (radeonsi does; llvmpipe/softpipe ignore it).
    * st/mesa asks for this too, so it is part of a fair GL comparison. */
   const char *thr = os_get_option("EMUG_THREADED");
   unsigned ctx_flags = (thr && atoi(thr)) ? PIPE_CONTEXT_PREFER_THREADED : 0;
   dev->ctx = screen->context_create(screen, NULL, ctx_flags);
   if (!dev->ctx) {
      mesa_loge("emugallium: context_create failed on %s", screen->get_name(screen));
      screen->destroy(screen);
      pipe_loader_release(&dev->ldev, 1);
      free(dev);
      glsl_type_singleton_decref();
      return NULL;
   }

   const char *tr = os_get_option("EMUG_TRACE");
   dev->trace_left = tr ? atoi(tr) : 0;
   snprintf(dev->name, sizeof(dev->name), "%s", screen->get_name(screen));
   snprintf(dev->vendor, sizeof(dev->vendor), "%s", screen->get_vendor(screen));

   /* Fixed-function defaults (Vulkan conventions). Real backends will cache
    * these per Dolphin pipeline config. */
   struct pipe_rasterizer_state rs = {0};
   rs.half_pixel_center = 1;
   rs.clip_halfz = 1;          /* depth [0,1] like Vulkan */
   rs.depth_clip_near = 1;
   rs.depth_clip_far = 1;
   rs.cull_face = PIPE_FACE_NONE;
   rs.fill_front = PIPE_POLYGON_MODE_FILL;
   rs.fill_back = PIPE_POLYGON_MODE_FILL;
   rs.line_width = 1.0f;
   rs.point_size = 1.0f;
   dev->rast = dev->ctx->create_rasterizer_state(dev->ctx, &rs);

   struct pipe_blend_state bs = {0};
   bs.rt[0].colormask = PIPE_MASK_RGBA;
   dev->blend = dev->ctx->create_blend_state(dev->ctx, &bs);

   struct pipe_depth_stencil_alpha_state dsa = {0};
   dev->dsa = dev->ctx->create_depth_stencil_alpha_state(dev->ctx, &dsa);

   return dev;
}

EMUG_EXPORT void
emug_device_destroy(emug_device *dev)
{
   if (!dev)
      return;
   struct pipe_context *ctx = dev->ctx;
   struct pipe_framebuffer_state fb = {0};
   ctx->set_framebuffer_state(ctx, &fb);
   while (dev->num_streams)
      emug_stream_destroy(dev, dev->streams[0]);
   emug_state_cleanup(dev);
   ctx->bind_rasterizer_state(ctx, NULL);
   ctx->bind_blend_state(ctx, NULL);
   ctx->bind_depth_stencil_alpha_state(ctx, NULL);
   ctx->delete_rasterizer_state(ctx, dev->rast);
   ctx->delete_blend_state(ctx, dev->blend);
   ctx->delete_depth_stencil_alpha_state(ctx, dev->dsa);
   ctx->destroy(ctx);
   dev->screen->destroy(dev->screen);
   pipe_loader_release(&dev->ldev, 1);
   free(dev);
   glsl_type_singleton_decref();
}

EMUG_EXPORT void
emug_device_get_info(emug_device *dev, emug_device_info *out)
{
   const struct nir_shader_compiler_options *o =
      dev->screen->get_compiler_options(dev->screen, PIPE_SHADER_VERTEX);
   out->driver_name = dev->name;
   out->vendor = dev->vendor;
   out->is_software = dev->ldev && dev->ldev->type == PIPE_LOADER_DEVICE_SOFTWARE;
   out->io_lowered = emug_driver_wants_io_intrinsics(o);
   out->kmd = dev->kmd ? dev->kmd : "sw";
}

/* ---------------------------------------------------------------- textures */

EMUG_EXPORT emug_texture *
emug_texture_create_rt(emug_device *dev, uint32_t width, uint32_t height)
{
   struct pipe_resource templ = {0};
   templ.target = PIPE_TEXTURE_2D;
   templ.format = PIPE_FORMAT_R8G8B8A8_UNORM;
   templ.width0 = width;
   templ.height0 = height;
   templ.depth0 = 1;
   templ.array_size = 1;
   templ.last_level = 0;
   templ.bind = PIPE_BIND_RENDER_TARGET | PIPE_BIND_SAMPLER_VIEW;
   templ.usage = PIPE_USAGE_DEFAULT;

   struct emug_texture *t = calloc(1, sizeof(*t));
   t->res = dev->screen->resource_create(dev->screen, &templ);
   if (!t->res) {
      free(t);
      return NULL;
   }
   t->width = width;
   t->height = height;
   t->layers = 1;
   t->levels = 1;
   return t;
}

EMUG_EXPORT void
emug_texture_destroy(emug_device *dev, emug_texture *tex)
{
   if (!tex)
      return;
   emug_state_forget_texture(dev, tex);
   pipe_resource_reference(&tex->res, NULL);
   free(tex);
}

EMUG_EXPORT int
emug_texture_read_rgba8(emug_device *dev, emug_texture *tex, void *dst, uint32_t dst_stride)
{
   struct pipe_transfer *xfer = NULL;
   const uint8_t *src = pipe_texture_map(dev->ctx, tex->res, 0, 0, PIPE_MAP_READ, 0, 0,
                                         tex->width, tex->height, &xfer);
   if (!src)
      return -1;
   for (uint32_t y = 0; y < tex->height; y++)
      memcpy((uint8_t *)dst + (size_t)y * dst_stride, src + (size_t)y * xfer->stride,
             (size_t)tex->width * 4);
   pipe_texture_unmap(dev->ctx, xfer);
   return 0;
}

/* ----------------------------------------------------------------- buffers */

EMUG_EXPORT emug_buffer *
emug_buffer_create(emug_device *dev, uint32_t usage, uint32_t size, const void *data)
{
   unsigned bind = 0;
   if (usage & EMUG_BUFFER_VERTEX)
      bind |= PIPE_BIND_VERTEX_BUFFER;
   if (usage & EMUG_BUFFER_INDEX)
      bind |= PIPE_BIND_INDEX_BUFFER;
   if (usage & EMUG_BUFFER_UNIFORM)
      bind |= PIPE_BIND_CONSTANT_BUFFER;

   struct emug_buffer *b = calloc(1, sizeof(*b));
   b->res = pipe_buffer_create(dev->screen, bind, PIPE_USAGE_STREAM, size);
   if (!b->res) {
      free(b);
      return NULL;
   }
   b->size = size;
   if (data)
      pipe_buffer_write(dev->ctx, b->res, 0, size, data);
   return b;
}

EMUG_EXPORT void
emug_buffer_write(emug_device *dev, emug_buffer *buf, uint32_t offset, uint32_t size,
                  const void *data)
{
   pipe_buffer_write(dev->ctx, buf->res, offset, size, data);
}

EMUG_EXPORT void
emug_buffer_destroy(emug_device *dev, emug_buffer *buf)
{
   (void)dev;
   if (!buf)
      return;
   pipe_resource_reference(&buf->res, NULL);
   free(buf);
}

/* --------------------------------------------------------------- pipelines */

static enum pipe_format
emug_vfmt(emug_vertex_format f)
{
   switch (f) {
   case EMUG_VFMT_FLOAT2: return PIPE_FORMAT_R32G32_FLOAT;
   case EMUG_VFMT_FLOAT3: return PIPE_FORMAT_R32G32B32_FLOAT;
   case EMUG_VFMT_FLOAT4: return PIPE_FORMAT_R32G32B32A32_FLOAT;
   case EMUG_VFMT_UBYTE4_NORM: return PIPE_FORMAT_R8G8B8A8_UNORM;
   }
   return PIPE_FORMAT_NONE;
}

EMUG_EXPORT emug_pipeline *
emug_pipeline_create(emug_device *dev, const emug_pipeline_desc *desc)
{
   /* Elements by GLSL location; emug_create_velems keeps the ones the VS reads. */
   struct pipe_vertex_element ve[PIPE_MAX_ATTRIBS];
   memset(ve, 0, sizeof(ve));
   uint32_t provided = 0;
   for (uint32_t i = 0; i < desc->num_attribs; i++) {
      uint32_t loc = desc->attribs[i].location;
      if (loc >= PIPE_MAX_ATTRIBS || loc >= 32)
         return NULL;
      struct pipe_vertex_element *e = &ve[loc];
      e->src_offset = desc->attribs[i].offset;
      e->src_format = emug_vfmt(desc->attribs[i].format);
      e->src_stride = desc->vertex_stride;
      e->vertex_buffer_index = 0;
      provided |= 1u << loc;
   }

   struct emug_pipeline *p = calloc(1, sizeof(*p));
   p->vs = desc->vs;
   p->fs = desc->fs;
   emug_shader_ref(p->vs);
   emug_shader_ref(p->fs);
   p->prim = MESA_PRIM_TRIANGLES;
   p->velems = emug_create_velems(dev, p->vs, ve, provided);
   return p;
}

EMUG_EXPORT void
emug_pipeline_destroy(emug_device *dev, emug_pipeline *p)
{
   if (!p)
      return;
   struct pipe_context *ctx = dev->ctx;
   if (dev->cur_pipeline == p)
      dev->cur_pipeline = NULL;
   if (dev->bound_velems == p->velems) {
      ctx->bind_vertex_elements_state(ctx, NULL);
      dev->bound_velems = NULL;
   }
   if (p->rast) {
      if (dev->bound_rast == p->rast) {
         ctx->bind_rasterizer_state(ctx, dev->rast);
         dev->bound_rast = dev->rast;
      }
      ctx->delete_rasterizer_state(ctx, p->rast);
   }
   if (p->blend) {
      if (dev->bound_blend == p->blend) {
         ctx->bind_blend_state(ctx, dev->blend);
         dev->bound_blend = dev->blend;
      }
      ctx->delete_blend_state(ctx, p->blend);
   }
   if (p->dsa) {
      if (dev->bound_dsa == p->dsa) {
         ctx->bind_depth_stencil_alpha_state(ctx, dev->dsa);
         dev->bound_dsa = dev->dsa;
      }
      ctx->delete_depth_stencil_alpha_state(ctx, p->dsa);
   }
   ctx->delete_vertex_elements_state(ctx, p->velems);
   emug_shader_unref(dev, p->vs);
   emug_shader_unref(dev, p->gs);
   emug_shader_unref(dev, p->fs);
   free(p);
}

/* ---------------------------------------------------------------- commands */

EMUG_EXPORT void
emug_cmd_begin_pass(emug_device *dev, emug_texture *rt, const float clear_rgba[4])
{
   struct pipe_context *ctx = dev->ctx;
   struct pipe_framebuffer_state fb = {0};
   fb.width = rt->width;
   fb.height = rt->height;
   fb.layers = 1;
   fb.nr_cbufs = 1;
   fb.cbufs[0].format = rt->res->format;
   fb.cbufs[0].texture = rt->res;
   fb.cbufs[0].level = 0;
   fb.cbufs[0].first_layer = 0;
   fb.cbufs[0].last_layer = 0;
   ctx->set_framebuffer_state(ctx, &fb);

   struct pipe_viewport_state vp = {0};
   vp.scale[0] = rt->width * 0.5f;
   vp.scale[1] = rt->height * 0.5f; /* NDC y=-1 -> top row (Vulkan) */
   vp.scale[2] = 1.0f;
   vp.translate[0] = rt->width * 0.5f;
   vp.translate[1] = rt->height * 0.5f;
   vp.translate[2] = 0.0f;
   vp.swizzle_x = PIPE_VIEWPORT_SWIZZLE_POSITIVE_X;
   vp.swizzle_y = PIPE_VIEWPORT_SWIZZLE_POSITIVE_Y;
   vp.swizzle_z = PIPE_VIEWPORT_SWIZZLE_POSITIVE_Z;
   vp.swizzle_w = PIPE_VIEWPORT_SWIZZLE_POSITIVE_W;
   ctx->set_viewport_states(ctx, 0, 1, &vp);

   ctx->bind_rasterizer_state(ctx, dev->rast);
   ctx->bind_blend_state(ctx, dev->blend);
   ctx->bind_depth_stencil_alpha_state(ctx, dev->dsa);
   dev->bound_rast = dev->rast;
   dev->bound_blend = dev->blend;
   dev->bound_dsa = dev->dsa;
   dev->cur_fb = NULL;
   dev->fb_width = rt->width;
   dev->fb_height = rt->height;
   ctx->set_sample_mask(ctx, ~0u);

   if (clear_rgba) {
      union pipe_color_union c;
      memcpy(c.f, clear_rgba, sizeof(c.f));
      ctx->clear(ctx, PIPE_CLEAR_COLOR0, NULL, &c, 0.0, 0);
   }
}

EMUG_EXPORT void
emug_cmd_set_pipeline(emug_device *dev, emug_pipeline *p)
{
   struct pipe_context *ctx = dev->ctx;
   if (dev->cur_pipeline == p)
      return; /* everything below is already bound */
   if (dev->bound_vs != p->vs->cso) {
      ctx->bind_vs_state(ctx, p->vs->cso);
      dev->bound_vs = p->vs->cso;
   }
   if (dev->bound_fs != p->fs->cso) {
      ctx->bind_fs_state(ctx, p->fs->cso);
      dev->bound_fs = p->fs->cso;
   }
   void *gs = p->gs ? p->gs->cso : NULL;
   if (dev->bound_gs != gs) {
      ctx->bind_gs_state(ctx, gs);
      dev->bound_gs = gs;
   }
   void *rast = p->rast ? p->rast : dev->rast;
   void *blend = p->blend ? p->blend : dev->blend;
   void *dsa = p->dsa ? p->dsa : dev->dsa;
   if (dev->bound_rast != rast) {
      ctx->bind_rasterizer_state(ctx, rast);
      dev->bound_rast = rast;
   }
   if (dev->bound_blend != blend) {
      ctx->bind_blend_state(ctx, blend);
      dev->bound_blend = blend;
   }
   if (dev->bound_dsa != dsa) {
      ctx->bind_depth_stencil_alpha_state(ctx, dsa);
      dev->bound_dsa = dsa;
   }
   if (dev->bound_velems != p->velems) {
      ctx->bind_vertex_elements_state(ctx, p->velems);
      dev->bound_velems = p->velems;
      dev->vb_dirty = true; /* Gallium rule: set_vertex_buffers after binding velems */
   }
   dev->cur_pipeline = p;
}

EMUG_EXPORT void
emug_cmd_set_vertex_buffer(emug_device *dev, emug_buffer *buf, uint32_t offset)
{
   dev->vb = buf;
   dev->bound_vb_stream = NULL;
   dev->vb_offset = offset;
   dev->vb_dirty = true;
}

EMUG_EXPORT void
emug_cmd_set_uniform_buffer(emug_device *dev, emug_stage stage, uint32_t slot, emug_buffer *buf,
                            uint32_t offset, uint32_t size)
{
   struct pipe_constant_buffer cb = {0};
   cb.buffer = buf->res;
   cb.buffer_offset = offset;
   cb.buffer_size = size;
   /* GLSL binding N -> Gallium constant buffer N+1 (slot 0 is the default
    * uniform block in Gallium's model, same mapping st/mesa uses). */
   dev->ctx->set_constant_buffer(dev->ctx,
                                 stage == EMUG_STAGE_VERTEX ? PIPE_SHADER_VERTEX
                                                            : PIPE_SHADER_FRAGMENT,
                                 slot + 1, false, &cb);
   if (stage < EMUG_NUM_STAGES && slot + 1 < EMUG_MAX_UBO_SLOTS)
      dev->bound_ubo[stage][slot + 1].res = NULL;
}

void
emug_bind_vertex_buffer(struct emug_device *dev)
{
   if (!dev->vb_dirty)
      return;
   struct pipe_resource *res = dev->vb ? dev->vb->res : dev->stream_vb;
   unsigned offset = dev->vb ? dev->vb_offset : dev->stream_vb_offset;
   struct pipe_vertex_buffer vb = {0};
   vb.buffer_offset = offset;
   /* set_vertex_buffers takes ownership of one reference: give it one. */
   pipe_resource_reference(&vb.buffer.resource, res);
   dev->ctx->set_vertex_buffers(dev->ctx, res ? 1 : 0, res ? &vb : NULL);
   dev->vb_dirty = false;
}

EMUG_EXPORT void
emug_cmd_draw(emug_device *dev, uint32_t first_vertex, uint32_t vertex_count)
{
   struct pipe_context *ctx = dev->ctx;
   emug_bind_vertex_buffer(dev);

   struct pipe_draw_info info = {0};
   info.mode = dev->cur_pipeline ? dev->cur_pipeline->prim : MESA_PRIM_TRIANGLES;
   info.instance_count = 1;
   info.start_instance = dev->draw_index;
   info.max_index = ~0u;
   EMUG_TRACE(dev, "draw first=%u count=%u pipe=%p fb=%ux%u tex0=%p\n", first_vertex, vertex_count,
              (void *)dev->cur_pipeline, dev->fb_width, dev->fb_height, (void *)dev->bound_tex[0]);
   struct pipe_draw_start_count_bias draw = {0};
   draw.start = first_vertex;
   draw.count = vertex_count;
   ctx->draw_vbo(ctx, &info, 0, NULL, &draw, 1);
   dev->draw_calls++;
}

EMUG_EXPORT void
emug_flush(emug_device *dev, int wait)
{
   struct pipe_fence_handle *fence = NULL;
   /* Stream buffers need a fence now and then to know what the GPU has finished with.
    * Ask only when they have written a good part of a ring since the last one: with a
    * threaded context, a flush that returns a fence waits for the driver thread. */
   bool want_fence = wait || emug_streams_want_fence(dev);
   EMUG_TRACE(dev, "flush wait=%d fence=%d\n", wait, want_fence);
   dev->ctx->flush(dev->ctx, want_fence ? &fence : NULL, 0);
   emug_stream_record_fence(dev, fence);
   if (fence && wait)
      dev->screen->fence_finish(dev->screen, NULL, fence, OS_TIMEOUT_INFINITE);
   if (fence)
      dev->screen->fence_reference(dev->screen, &fence, NULL);
}
