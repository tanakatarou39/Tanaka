/*
 * emugallium: persistently mapped ring buffers for vertex, index and uniform data.
 *
 * Why: the first backend copied Dolphin's CPU-side vertex/index/uniform data into
 * u_upload_mgr allocations, i.e. one extra memcpy, a new pipe_resource reference and a
 * fresh set_vertex_buffers / set_constant_buffer per draw. Here the emulator writes
 * straight into GPU-visible memory and the same resource stays bound; only offsets
 * change (base_vertex / first_index for geometry, buffer_offset for uniforms).
 *
 * Synchronisation: none needed. When a ring is used up, the stream takes a fresh buffer
 * and drops its reference to the old one ("orphaning", as u_upload_mgr does); the driver
 * keeps the old buffer alive until the GPU is done with it. An earlier version recycled
 * space with fences, but with a threaded context a flush that returns a fence waits
 * for the driver thread, which cost more than it saved.
 */
#include <stdlib.h>
#include <string.h>

#include "emugallium.h"
#include "emug_priv.h"

#include "pipe/p_context.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "util/os_time.h"
#include "util/u_inlines.h"

/* Kept for emug_flush: streams no longer take fences. */
void
emug_stream_record_fence(struct emug_device *dev, struct pipe_fence_handle *fence)
{
   (void)dev;
   (void)fence;
}

bool
emug_streams_want_fence(struct emug_device *dev)
{
   (void)dev;
   return false;
}

static bool
emug_stream_new_buffer(struct emug_device *dev, struct emug_stream *s)
{
   unsigned bind = 0;
   if (s->usage & EMUG_BUFFER_VERTEX)
      bind |= PIPE_BIND_VERTEX_BUFFER;
   if (s->usage & EMUG_BUFFER_INDEX)
      bind |= PIPE_BIND_INDEX_BUFFER;
   if (s->usage & EMUG_BUFFER_UNIFORM)
      bind |= PIPE_BIND_CONSTANT_BUFFER;
   if (s->usage & EMUG_BUFFER_STORAGE)
      bind |= PIPE_BIND_SHADER_BUFFER;

   struct pipe_resource templ;
   memset(&templ, 0, sizeof(templ));
   templ.target = PIPE_BUFFER;
   templ.format = PIPE_FORMAT_R8_UNORM;
   templ.width0 = s->size;
   templ.height0 = 1;
   templ.depth0 = 1;
   templ.array_size = 1;
   templ.bind = bind;
   templ.usage = PIPE_USAGE_STREAM;
   templ.flags = PIPE_RESOURCE_FLAG_MAP_PERSISTENT | PIPE_RESOURCE_FLAG_MAP_COHERENT;
   struct pipe_resource *res = dev->screen->resource_create(dev->screen, &templ);
   if (!res)
      return false;
   struct pipe_transfer *xfer = NULL;
   void *map = pipe_buffer_map_range(dev->ctx, res, 0, s->size,
                                     PIPE_MAP_WRITE | PIPE_MAP_PERSISTENT | PIPE_MAP_COHERENT |
                                        PIPE_MAP_UNSYNCHRONIZED,
                                     &xfer);
   if (!map) {
      pipe_resource_reference(&res, NULL);
      return false;
   }
   if (s->res) {
      /* Orphan: whatever is bound or queued keeps its own reference. */
      pipe_buffer_unmap(dev->ctx, s->xfer);
      pipe_resource_reference(&s->res, NULL);
   }
   s->res = res;
   s->xfer = xfer;
   s->map = map;
   s->pos = 0;
   s->generation++;
   return true;
}

EMUG_EXPORT emug_stream *
emug_stream_create(emug_device *dev, uint32_t usage, uint32_t size)
{
   if (!dev->screen->caps.buffer_map_persistent_coherent || size == 0 ||
       dev->num_streams == EMUG_MAX_STREAMS)
      return NULL;
   struct emug_stream *s = calloc(1, sizeof(*s));
   s->size = size;
   s->usage = usage;
   if (!emug_stream_new_buffer(dev, s)) {
      free(s);
      return NULL;
   }
   if (usage & EMUG_BUFFER_UNIFORM) {
      unsigned a = dev->screen->caps.constant_buffer_offset_alignment;
      s->natural_align = a < 16 ? 16 : a;
   } else {
      s->natural_align = 4;
   }
   dev->streams[dev->num_streams++] = s;
   EMUG_TRACE(dev, "stream create usage=0x%x size=%u align=%u\n", usage, size, s->natural_align);
   return s;
}

EMUG_EXPORT void
emug_stream_destroy(emug_device *dev, emug_stream *s)
{
   if (!s)
      return;
   /* Unbind anything that may still point at it. */
   if (dev->bound_vb_stream == s) {
      dev->ctx->set_vertex_buffers(dev->ctx, 0, NULL);
      dev->bound_vb_stream = NULL;
      dev->vb_dirty = true;
   }
   if (dev->ib == s->res)
      pipe_resource_reference(&dev->ib, NULL);
   for (unsigned st = 0; st < EMUG_NUM_STAGES; st++) {
      for (unsigned slot = 0; slot < EMUG_MAX_UBO_SLOTS; slot++) {
         if (dev->bound_ssbo[st][slot] == s->res) {
            dev->ctx->set_shader_buffers(dev->ctx, emug_pipe_stage(st), slot, 1, NULL, 0);
            dev->bound_ssbo[st][slot] = NULL;
         }
         if (dev->bound_ubo[st][slot].res == s->res) {
            enum pipe_shader_type ps = emug_pipe_stage(st);
            dev->ctx->set_constant_buffer(dev->ctx, ps, slot, false, NULL);
            dev->bound_ubo[st][slot].res = NULL;
         }
      }
   }
   pipe_buffer_unmap(dev->ctx, s->xfer);
   pipe_resource_reference(&s->res, NULL);
   for (unsigned n = 0; n < dev->num_streams; n++) {
      if (dev->streams[n] == s) {
         dev->streams[n] = dev->streams[--dev->num_streams];
         break;
      }
   }
   free(s);
}

EMUG_EXPORT void *
emug_stream_reserve(emug_device *dev, emug_stream *s, uint32_t size, uint32_t align)
{
   if (!s || size > s->size)
      return NULL;
   if (align == 0)
      align = s->natural_align;
   uint64_t start = ((uint64_t)s->pos + align - 1) / align * align;
   if (start + size > s->size) {
      if (!emug_stream_new_buffer(dev, s))
         return NULL;
      EMUG_TRACE(dev, "stream 0x%x: new buffer (generation %u)\n", s->usage, s->generation);
      start = 0;
   }
   s->reserved_at = (uint32_t)start;
   return s->map + start;
}

EMUG_EXPORT uint32_t
emug_stream_commit(emug_device *dev, emug_stream *s, uint32_t size)
{
   (void)dev;
   uint32_t offset = s->reserved_at;
   s->pos = offset + size;
   return offset;
}

EMUG_EXPORT void
emug_cmd_set_vertex_stream(emug_device *dev, emug_stream *s)
{
   if (dev->bound_vb_stream == s && dev->stream_vb == s->res && !dev->vb_dirty)
      return;
   dev->vb = NULL;
   pipe_resource_reference(&dev->stream_vb, s ? s->res : NULL);
   dev->stream_vb_offset = 0;
   dev->bound_vb_stream = s;
   dev->vb_dirty = true;
}

EMUG_EXPORT void
emug_cmd_set_index_stream(emug_device *dev, emug_stream *s)
{
   if (dev->ib != (s ? s->res : NULL))
      pipe_resource_reference(&dev->ib, s ? s->res : NULL);
   dev->ib_offset = 0;
}

EMUG_EXPORT void
emug_cmd_set_uniform_stream(emug_device *dev, emug_stage stage, uint32_t slot, emug_stream *s,
                            uint32_t offset, uint32_t size)
{
   if (stage >= EMUG_NUM_STAGES || slot >= EMUG_MAX_UBO_SLOTS || !s)
      return;
   struct emug_bound_ubo *b = &dev->bound_ubo[stage][slot];
   if (b->res == s->res && b->offset == offset && b->size == size)
      return;
   struct pipe_constant_buffer cb;
   memset(&cb, 0, sizeof(cb));
   cb.buffer = s->res;
   cb.buffer_offset = offset;
   cb.buffer_size = size;
   dev->ctx->set_constant_buffer(dev->ctx, emug_pipe_stage(stage), slot, false, &cb);
   EMUG_TRACE(dev, "uniform stage=%d slot=%u offset=%u size=%u\n", (int)stage, slot, offset, size);
   b->res = s->res;
   b->offset = offset;
   b->size = size;
}

EMUG_EXPORT void
emug_cmd_set_storage_stream(emug_device *dev, emug_stage stage, uint32_t slot, emug_stream *s)
{
   if (stage >= EMUG_NUM_STAGES || slot >= EMUG_MAX_UBO_SLOTS || !s)
      return;
   if (dev->bound_ssbo[stage][slot] == s->res)
      return;
   struct pipe_shader_buffer sb;
   memset(&sb, 0, sizeof(sb));
   sb.buffer = s->res;
   sb.buffer_offset = 0;
   sb.buffer_size = s->size;
   dev->ctx->set_shader_buffers(dev->ctx, emug_pipe_stage(stage), slot, 1, &sb, 0);
   dev->bound_ssbo[stage][slot] = s->res;
   EMUG_TRACE(dev, "storage stage=%d slot=%u generation=%u\n", (int)stage, slot, s->generation);
}

EMUG_EXPORT void
emug_cmd_set_draw_index(emug_device *dev, uint32_t index)
{
   dev->draw_index = index;
}

EMUG_EXPORT int
emug_set_uniform_record(emug_device *dev, uint32_t ubo_slot, uint32_t ssbo_slot,
                        uint32_t record_size)
{
   const struct pipe_screen *screen = dev->screen;
   if (dev->num_uniform_records == 4 || record_size == 0 || !screen->caps.draw_parameters ||
       screen->shader_caps[PIPE_SHADER_VERTEX].max_shader_buffers <= ssbo_slot ||
       screen->shader_caps[PIPE_SHADER_FRAGMENT].max_shader_buffers <= ssbo_slot)
      return 0;
   unsigned i = dev->num_uniform_records++;
   dev->uniform_records[i].ubo_slot = ubo_slot;
   dev->uniform_records[i].ssbo_slot = ssbo_slot;
   dev->uniform_records[i].size = record_size;
   return 1;
}
