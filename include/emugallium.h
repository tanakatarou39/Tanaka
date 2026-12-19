/*
 * emugallium.h — the narrow, stable C API between an emulator renderer
 * (Dolphin first) and Mesa's Gallium drivers.
 *
 * Why a separate API:
 *   Gallium (pipe_screen / pipe_context, NIR) is NOT a stable external
 *   interface. It changes between Mesa releases, and its symbols are not
 *   exported from any installed Mesa library. So the code that talks to
 *   Gallium is built *inside* a pinned Mesa tree (like lavapipe or the old
 *   Gallium Nine), and it exposes only this header to the outside.
 *   Dolphin links against this header and libemugallium.so, never against
 *   Mesa headers.
 *
 * Status: prototype (API version 2). Version 1 covered the triangle test;
 * version 2 adds what a Dolphin backend needs (formats, framebuffers,
 * render state, samplers, streamed vertex/index/uniform data).
 * Conventions follow Vulkan (and therefore Dolphin's Vulkan backend):
 *   - framebuffer origin top-left, NDC y down, depth range [0,1]
 *   - shaders are SPIR-V produced from Vulkan-flavoured GLSL
 *   - "layout(set=0, binding=N) uniform" maps to uniform slot N
 */
#ifndef EMUGALLIUM_H
#define EMUGALLIUM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define EMUG_EXPORT __declspec(dllexport)
#else
#define EMUG_EXPORT __attribute__((visibility("default")))
#endif

#define EMUG_API_VERSION 4

typedef struct emug_device emug_device;
typedef struct emug_texture emug_texture;
typedef struct emug_buffer emug_buffer;
typedef struct emug_shader emug_shader;
typedef struct emug_pipeline emug_pipeline;
typedef struct emug_framebuffer emug_framebuffer;

typedef enum emug_stage {
   EMUG_STAGE_VERTEX = 0,
   EMUG_STAGE_FRAGMENT = 1,
   EMUG_STAGE_GEOMETRY = 2,
} emug_stage;

typedef enum emug_vertex_format {
   EMUG_VFMT_FLOAT2 = 0,
   EMUG_VFMT_FLOAT3 = 1,
   EMUG_VFMT_FLOAT4 = 2,
   EMUG_VFMT_UBYTE4_NORM = 3,
} emug_vertex_format;

typedef enum emug_buffer_usage {
   EMUG_BUFFER_VERTEX = 1u << 0,
   EMUG_BUFFER_INDEX = 1u << 1,
   EMUG_BUFFER_UNIFORM = 1u << 2,
   EMUG_BUFFER_STORAGE = 1u << 3, /* read-only storage buffer (SSBO) */
} emug_buffer_usage;

typedef struct emug_device_info {
   const char *driver_name; /* pipe_screen::get_name, e.g. "llvmpipe (LLVM 18.1.3, 256 bits)" */
   const char *vendor;
   int is_software;         /* 1 for llvmpipe/softpipe */
   int io_lowered;          /* 1 if the driver wants lowered NIR IO intrinsics (radeonsi, zink) */
   const char *kmd;         /* how the GPU was opened: "drm", "kgsl" or "sw" (API v4) */
} emug_device_info;

/* API v4: device creation with options (Android: KGSL). */
typedef struct emug_device_options {
   /* NULL or "auto": KGSL first on Android, then DRM render nodes, then software.
    * "hw": DRM only. "kgsl": /dev/kgsl-3d0 only (freedreno). "llvmpipe" / "softpipe". */
   const char *driver;
   /* >= 0: an already opened KGSL or DRM fd (duplicated; the caller keeps its own).
    * For apps that must open the device themselves. -1: open it here. */
   int fd;
   /* freedreno debug flags (same as FD_MESA_DEBUG, e.g. "sysmem"); NULL for none. */
   const char *debug;
} emug_device_options;

typedef struct emug_vertex_attrib {
   uint32_t location;            /* layout(location = N) in the vertex shader */
   uint32_t offset;              /* byte offset inside one vertex */
   emug_vertex_format format;
} emug_vertex_attrib;


typedef struct emug_pipeline_desc {
   emug_shader *vs;
   emug_shader *fs;
   const emug_vertex_attrib *attribs;
   uint32_t num_attribs;
   uint32_t vertex_stride;
} emug_pipeline_desc;

EMUG_EXPORT int emug_get_api_version(void);

/* driver: NULL or "" = first hardware device, else software.
 *         "llvmpipe" / "softpipe" = that software driver.
 *         "hw"  = hardware only (fails if none). */
EMUG_EXPORT emug_device *emug_device_create(const char *driver);
EMUG_EXPORT emug_device *emug_device_create2(const emug_device_options *opt);
EMUG_EXPORT void emug_device_destroy(emug_device *dev);
EMUG_EXPORT void emug_device_get_info(emug_device *dev, emug_device_info *out);

/* RGBA8 render target that can also be sampled and read back. */
EMUG_EXPORT emug_texture *emug_texture_create_rt(emug_device *dev, uint32_t width, uint32_t height);
EMUG_EXPORT void emug_texture_destroy(emug_device *dev, emug_texture *tex);
/* Reads RGBA8 pixels, row 0 = top. Waits for the GPU. Returns 0 on success. */
EMUG_EXPORT int emug_texture_read_rgba8(emug_device *dev, emug_texture *tex, void *dst,
                                        uint32_t dst_stride);

EMUG_EXPORT emug_buffer *emug_buffer_create(emug_device *dev, uint32_t usage, uint32_t size,
                                            const void *initial_data);
EMUG_EXPORT void emug_buffer_write(emug_device *dev, emug_buffer *buf, uint32_t offset,
                                   uint32_t size, const void *data);
EMUG_EXPORT void emug_buffer_destroy(emug_device *dev, emug_buffer *buf);

/* SPIR-V -> NIR (spirv_to_nir) -> Gallium CSO. On failure returns NULL and,
 * if log != NULL, *log gets a malloc'd message (free with emug_free). */
EMUG_EXPORT emug_shader *emug_shader_create_spirv(emug_device *dev, emug_stage stage,
                                                  const uint32_t *words, size_t word_count,
                                                  const char *entry_point, char **log);
EMUG_EXPORT void emug_shader_destroy(emug_device *dev, emug_shader *sh);
EMUG_EXPORT void emug_free(void *p);

EMUG_EXPORT emug_pipeline *emug_pipeline_create(emug_device *dev, const emug_pipeline_desc *desc);
EMUG_EXPORT void emug_pipeline_destroy(emug_device *dev, emug_pipeline *p);

/* Command recording. These call straight into pipe_context. */
EMUG_EXPORT void emug_cmd_begin_pass(emug_device *dev, emug_texture *rt, const float clear_rgba[4]);
EMUG_EXPORT void emug_cmd_set_pipeline(emug_device *dev, emug_pipeline *p);
EMUG_EXPORT void emug_cmd_set_vertex_buffer(emug_device *dev, emug_buffer *buf, uint32_t offset);
/* slot = GLSL "layout(set=0, binding=slot)" of a uniform block. */
EMUG_EXPORT void emug_cmd_set_uniform_buffer(emug_device *dev, emug_stage stage, uint32_t slot,
                                             emug_buffer *buf, uint32_t offset, uint32_t size);
EMUG_EXPORT void emug_cmd_draw(emug_device *dev, uint32_t first_vertex, uint32_t vertex_count);
EMUG_EXPORT void emug_flush(emug_device *dev, int wait);

/* ---------------------------------------------------------------- v2 ---- */

typedef enum emug_format {
   EMUG_FORMAT_UNDEFINED = 0,
   EMUG_FORMAT_RGBA8,
   EMUG_FORMAT_BGRA8,
   EMUG_FORMAT_RGB10_A2,
   EMUG_FORMAT_RGBA16F,
   EMUG_FORMAT_R16,
   EMUG_FORMAT_R32F,
   EMUG_FORMAT_D16,
   EMUG_FORMAT_D24_S8,
   EMUG_FORMAT_D32F,
   EMUG_FORMAT_D32F_S8,
   EMUG_FORMAT_DXT1,
   EMUG_FORMAT_DXT3,
   EMUG_FORMAT_DXT5,
   EMUG_FORMAT_BPTC,
} emug_format;

enum {
   EMUG_TEX_SAMPLED = 1u << 0,
   EMUG_TEX_RENDER_TARGET = 1u << 1, /* color or depth attachment, chosen by format */
};

typedef struct emug_texture_desc {
   uint32_t width, height;
   uint32_t layers;   /* >= 1; always created as a 2D array */
   uint32_t levels;   /* >= 1 */
   uint32_t samples;  /* >= 1 */
   emug_format format;
   uint32_t usage;    /* EMUG_TEX_* */
} emug_texture_desc;

EMUG_EXPORT int emug_format_supported(emug_device *dev, emug_format format, uint32_t usage);
EMUG_EXPORT emug_texture *emug_texture_create2(emug_device *dev, const emug_texture_desc *desc);
/* row_stride in bytes (for block formats: bytes per row of blocks). */
EMUG_EXPORT void emug_texture_upload(emug_device *dev, emug_texture *tex, uint32_t level,
                                     uint32_t layer, uint32_t x, uint32_t y, uint32_t w,
                                     uint32_t h, const void *data, uint32_t row_stride);
/* Synchronous read back (waits for the GPU). Returns 0 on success. */
EMUG_EXPORT int emug_texture_download(emug_device *dev, emug_texture *tex, uint32_t level,
                                      uint32_t layer, uint32_t x, uint32_t y, uint32_t w,
                                      uint32_t h, void *dst, uint32_t dst_stride);
EMUG_EXPORT void emug_texture_copy(emug_device *dev, emug_texture *dst, uint32_t dst_level,
                                   uint32_t dst_layer, uint32_t dst_x, uint32_t dst_y,
                                   emug_texture *src, uint32_t src_level, uint32_t src_layer,
                                   uint32_t src_x, uint32_t src_y, uint32_t w, uint32_t h);
/* Multisample resolve (or plain blit) of one rectangle. */
EMUG_EXPORT void emug_texture_resolve(emug_device *dev, emug_texture *dst, emug_texture *src,
                                      uint32_t level, uint32_t layer, uint32_t x, uint32_t y,
                                      uint32_t w, uint32_t h);

/* colors may be NULL when num_colors == 0; depth may be NULL. */
EMUG_EXPORT emug_framebuffer *emug_framebuffer_create(emug_device *dev, emug_texture *const *colors,
                                                      uint32_t num_colors, emug_texture *depth);
EMUG_EXPORT void emug_framebuffer_destroy(emug_device *dev, emug_framebuffer *fb);

typedef enum emug_compare {
   EMUG_CMP_NEVER, EMUG_CMP_LESS, EMUG_CMP_EQUAL, EMUG_CMP_LEQUAL,
   EMUG_CMP_GREATER, EMUG_CMP_NOTEQUAL, EMUG_CMP_GEQUAL, EMUG_CMP_ALWAYS,
} emug_compare;

typedef enum emug_blend_factor {
   EMUG_BF_ZERO, EMUG_BF_ONE,
   EMUG_BF_SRC_COLOR, EMUG_BF_INV_SRC_COLOR, EMUG_BF_DST_COLOR, EMUG_BF_INV_DST_COLOR,
   EMUG_BF_SRC_ALPHA, EMUG_BF_INV_SRC_ALPHA, EMUG_BF_DST_ALPHA, EMUG_BF_INV_DST_ALPHA,
   EMUG_BF_SRC1_COLOR, EMUG_BF_INV_SRC1_COLOR, EMUG_BF_SRC1_ALPHA, EMUG_BF_INV_SRC1_ALPHA,
} emug_blend_factor;

typedef enum emug_blend_op { EMUG_BO_ADD, EMUG_BO_REV_SUBTRACT } emug_blend_op;

typedef enum emug_primitive {
   EMUG_PRIM_POINTS, EMUG_PRIM_LINES, EMUG_PRIM_TRIANGLES, EMUG_PRIM_TRIANGLE_STRIP,
} emug_primitive;

typedef enum emug_cull { EMUG_CULL_NONE, EMUG_CULL_FRONT, EMUG_CULL_BACK } emug_cull;

typedef enum emug_attr_type {
   EMUG_ATTR_UBYTE, EMUG_ATTR_BYTE, EMUG_ATTR_USHORT, EMUG_ATTR_SHORT, EMUG_ATTR_FLOAT,
} emug_attr_type;

typedef struct emug_attrib2 {
   uint32_t location;
   uint32_t offset;
   emug_attr_type type;
   uint32_t components; /* 1..4 */
   int integer;         /* 1 = integer input (uint/int), 0 = normalized/float */
} emug_attrib2;

typedef struct emug_pipeline_desc2 {
   emug_shader *vs, *gs, *fs;     /* gs may be NULL */
   const emug_attrib2 *attribs;
   uint32_t num_attribs;
   uint32_t vertex_stride;
   emug_primitive primitive;
   emug_cull cull;                /* front face is clockwise, as in Dolphin's Vulkan backend */
   int depth_test, depth_write, depth_clamp;
   emug_compare depth_func;
   int blend_enable;
   emug_blend_factor src_rgb, dst_rgb, src_alpha, dst_alpha;
   emug_blend_op op_rgb, op_alpha;
   int logic_op_enable;
   uint32_t logic_op;             /* PIPE_LOGICOP numbering (same as GL minus GL_CLEAR) */
   uint32_t color_mask;           /* bit0 R, bit1 G, bit2 B, bit3 A */
   uint32_t num_color_targets;    /* applies blend/mask to all */
} emug_pipeline_desc2;

EMUG_EXPORT emug_pipeline *emug_pipeline_create2(emug_device *dev, const emug_pipeline_desc2 *desc);

typedef enum emug_filter { EMUG_FILTER_NEAREST, EMUG_FILTER_LINEAR } emug_filter;
typedef enum emug_wrap { EMUG_WRAP_CLAMP, EMUG_WRAP_REPEAT, EMUG_WRAP_MIRROR } emug_wrap;

typedef struct emug_sampler_desc {
   emug_filter min_filter, mag_filter, mip_filter;
   emug_wrap wrap_u, wrap_v;
   float lod_bias, min_lod, max_lod;
   uint32_t anisotropy;  /* 0 or 1 = off */
} emug_sampler_desc;

enum { EMUG_CLEAR_COLOR = 1u << 0, EMUG_CLEAR_DEPTH = 1u << 1, EMUG_CLEAR_STENCIL = 1u << 2 };

EMUG_EXPORT void emug_cmd_set_framebuffer(emug_device *dev, emug_framebuffer *fb);
/* rect NULL = whole framebuffer; rect = {x, y, w, h}. */
EMUG_EXPORT void emug_cmd_clear(emug_device *dev, const int32_t *rect, uint32_t flags,
                                const float rgba[4], double depth);
EMUG_EXPORT void emug_cmd_set_viewport(emug_device *dev, float x, float y, float w, float h,
                                       float near_depth, float far_depth);
EMUG_EXPORT void emug_cmd_set_scissor(emug_device *dev, int32_t x, int32_t y, int32_t w,
                                      int32_t h);
/* Copied into a driver upload buffer right away; the pointer can be reused. */
EMUG_EXPORT void emug_cmd_set_vertex_data(emug_device *dev, const void *data, uint32_t size,
                                          uint32_t stride);
EMUG_EXPORT void emug_cmd_set_index_data(emug_device *dev, const uint16_t *indices,
                                         uint32_t count);
/* slot = the "x" of Dolphin's UBO_BINDING(packing, x) (GLSL binding x - 1). */
EMUG_EXPORT void emug_cmd_set_uniform_data(emug_device *dev, emug_stage stage, uint32_t slot,
                                           const void *data, uint32_t size);
/* ---- API v3: persistently mapped stream buffers (ring buffers) ----
 * The caller writes vertex, index or uniform data straight into GPU-visible memory and
 * binds it by offset, so there is no extra copy and the same buffer stays bound across
 * draws. reserve() returns a host pointer to at least `size` free bytes whose offset is a
 * multiple of `align` (any value; 0 = the device's natural alignment for the usage);
 * it may wait for the GPU when the ring is full. commit() publishes the first `size`
 * bytes of the reservation and returns their offset. Returns NULL / fails when the
 * driver cannot map buffers persistently or size exceeds the ring. */
typedef struct emug_stream emug_stream;
EMUG_EXPORT emug_stream *emug_stream_create(emug_device *dev, uint32_t usage, uint32_t size);
EMUG_EXPORT void emug_stream_destroy(emug_device *dev, emug_stream *s);
EMUG_EXPORT void *emug_stream_reserve(emug_device *dev, emug_stream *s, uint32_t size,
                                      uint32_t align);
EMUG_EXPORT uint32_t emug_stream_commit(emug_device *dev, emug_stream *s, uint32_t size);
/* Bind a stream as the vertex buffer (draws then pass base_vertex) / the index buffer
 * (draw_indexed's first_index counts from the start of the stream). */
EMUG_EXPORT void emug_cmd_set_vertex_stream(emug_device *dev, emug_stream *s);
EMUG_EXPORT void emug_cmd_set_index_stream(emug_device *dev, emug_stream *s);
/* slot as in emug_cmd_set_uniform_data. */
EMUG_EXPORT void emug_cmd_set_uniform_stream(emug_device *dev, emug_stage stage, uint32_t slot,
                                             emug_stream *s, uint32_t offset, uint32_t size);
/* Bind a whole storage stream (its current buffer) as read-only storage buffer `slot` of
 * a stage: GLSL layout(set = 2, binding = slot). Re-binds only when the stream has moved
 * to a new buffer, so call it before every draw. */
EMUG_EXPORT void emug_cmd_set_storage_stream(emug_device *dev, emug_stage stage, uint32_t slot,
                                             emug_stream *s);
/* Uniform records: shaders compiled after this call read uniform block `ubo_slot`
 * (UBO_BINDING x = slot x) from storage buffer `ssbo_slot` at record `index`, where
 * index is the draw index (emug_cmd_set_draw_index), when the block is exactly
 * `record_size` bytes. Lets the caller bind one buffer of records once instead of a
 * uniform buffer per draw. At most 4 entries. */
EMUG_EXPORT int emug_set_uniform_record(emug_device *dev, uint32_t ubo_slot, uint32_t ssbo_slot,
                                        uint32_t record_size);
/* (returns 0 when the driver lacks draw parameters or vertex-stage storage buffers) */
/* Per-draw record index, delivered to the vertex shader as gl_BaseInstance (draws use
 * one instance starting at this index). Shaders select their constants with it. */
EMUG_EXPORT void emug_cmd_set_draw_index(emug_device *dev, uint32_t index);

/* Fragment-stage texture and sampler, slot = SAMPLER_BINDING(slot). tex NULL unbinds. */
EMUG_EXPORT void emug_cmd_set_texture(emug_device *dev, uint32_t slot, emug_texture *tex);
EMUG_EXPORT void emug_cmd_set_sampler(emug_device *dev, uint32_t slot,
                                      const emug_sampler_desc *desc);
EMUG_EXPORT void emug_cmd_draw_indexed(emug_device *dev, uint32_t first_index,
                                       uint32_t index_count, int32_t base_vertex);

#ifdef __cplusplus
}
#endif

#endif
