#ifndef EMUG_PRIV_H
#define EMUG_PRIV_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct pipe_screen;
struct pipe_context;
struct pipe_resource;
struct pipe_loader_device;
struct nir_shader_compiler_options;

struct pipe_sampler_view;

struct emug_texture {
   struct pipe_resource *res;
   uint32_t width, height;
   uint32_t layers, levels;
   struct pipe_sampler_view *view; /* created on first bind */
};

struct emug_buffer {
   struct pipe_resource *res;
   uint32_t size;
};

struct emug_shader {
   void *cso;
   int stage;    /* emug_stage */
   int refcount; /* the creator + every pipeline using it (Dolphin, like Vulkan,
                    may destroy a shader while pipelines built from it live on) */
   uint32_t vs_input_mask; /* VS only: GLSL input locations the shader reads */
};

struct emug_pipeline {
   struct emug_shader *vs, *gs, *fs;
   void *velems;
   void *rast, *blend, *dsa; /* NULL = device defaults (API v1 pipelines) */
   unsigned prim;            /* enum mesa_prim */
};

#define EMUG_MAX_SAMPLERS 8
#define EMUG_SAMPLER_CACHE 32

struct emug_framebuffer;

struct emug_device {
   struct pipe_loader_device *ldev;
   struct pipe_screen *screen;
   struct pipe_context *ctx;
   char name[128];
   char vendor[64];

   void *rast, *blend, *dsa;

   struct emug_pipeline *cur_pipeline;
   void *bound_vs, *bound_gs, *bound_fs; /* drivers assert on deleting a bound CSO */
   void *bound_rast, *bound_blend, *bound_dsa;
   struct emug_framebuffer *cur_fb;
   uint32_t fb_width, fb_height;

   /* streamed data (API v2) */
   struct pipe_resource *stream_vb; /* last uploaded vertex data */
   uint32_t stream_vb_offset;
   struct pipe_resource *ib;      /* last uploaded index data */
   uint32_t ib_offset;

   struct emug_texture *bound_tex[EMUG_MAX_SAMPLERS];
   void *bound_sampler[EMUG_MAX_SAMPLERS];
   struct { uint8_t key[96]; void *cso; } sampler_cache[EMUG_SAMPLER_CACHE];
   unsigned num_cached_samplers;
   struct emug_buffer *vb;
   uint32_t vb_offset;
   bool vb_dirty;
   uint64_t draw_calls;
   int trace_left; /* EMUG_TRACE=N: log the first N commands to stderr */
};

bool emug_driver_wants_io_intrinsics(const struct nir_shader_compiler_options *o);
void emug_state_cleanup(struct emug_device *dev);
void emug_bind_vertex_buffer(struct emug_device *dev);
#define EMUG_TRACE(dev, ...)                                   \
   do {                                                        \
      if ((dev)->trace_left > 0) {                             \
         (dev)->trace_left--;                                  \
         fprintf(stderr, "emug: " __VA_ARGS__);                \
      }                                                        \
   } while (0)
void emug_shader_ref(struct emug_shader *sh);
void emug_shader_unref(struct emug_device *dev, struct emug_shader *sh);
void emug_state_forget_texture(struct emug_device *dev, struct emug_texture *tex);
struct pipe_vertex_element;
void *emug_create_velems(struct emug_device *dev, const struct emug_shader *vs,
                         const struct pipe_vertex_element *by_location, uint32_t provided_mask);

#endif
