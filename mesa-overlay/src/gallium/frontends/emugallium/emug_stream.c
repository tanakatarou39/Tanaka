/*
 * emugallium: persistently mapped ring buffers for vertex, index and uniform data.
 *
 * Why: the first backend copied Dolphin's CPU-side vertex/index/uniform data into
 * u_upload_mgr allocations, i.e. one extra memcpy, a new pipe_resource reference and a
 * fresh set_vertex_buffers / set_constant_buffer per draw. Here the emulator writes
 * straight into GPU-visible memory and the same resource stays bound; only offsets
 * change (base_vertex / first_index for geometry, buffer_offset for uniforms).
 *
 * Synchronisation: the ring holds [tail, pos) "in use". Each time the context is
 * flushed with a fence we remember (fence, pos); once that fence signals, everything
 * before pos is free and tail moves there. reserve() never lets pos catch up with tail
 * from behind, so tail == pos always means empty.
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

static void
emug_stream_retire(struct emug_device *dev, struct emug_stream *s, bool wait_one)
{
   struct pipe_screen *screen = dev->screen;
   while (s->sync_count) {
      unsigned i = s->sync_head;
      uint64_t timeout = wait_one ? OS_TIMEOUT_INFINITE : 0;
      if (!screen->fence_finish(screen, NULL, s->sync[i].fence, timeout))
         return;
      s->tail = s->sync[i].pos;
      screen->fence_reference(screen, &s->sync[i].fence, NULL);
      s->sync_head = (i + 1) % EMUG_STREAM_MAX_SYNC;
      s->sync_count--;
      wait_one = false; /* after one blocking wait, only collect what is already done */
   }
}

/* Called by emug_flush with the fence of that flush (may be NULL). */
void
emug_stream_record_fence(struct emug_device *dev, struct pipe_fence_handle *fence)
{
   for (unsigned n = 0; n < dev->num_streams; n++) {
      struct emug_stream *s = dev->streams[n];
      if (!fence || s->pos == s->recorded_pos)
         continue;
      if (s->sync_count == EMUG_STREAM_MAX_SYNC)
         emug_stream_retire(dev, s, true);
      unsigned i = (s->sync_head + s->sync_count) % EMUG_STREAM_MAX_SYNC;
      s->sync[i].fence = NULL;
      dev->screen->fence_reference(dev->screen, &s->sync[i].fence, fence);
      s->sync[i].pos = s->pos;
      s->sync_count++;
      s->recorded_pos = s->pos;
      s->written_since_record = 0;
   }
}

/* True when some stream has written enough since its last fence that the next frame
 * flush should carry a fence (with a threaded context a fence costs a sync). */
bool
emug_streams_want_fence(struct emug_device *dev)
{
   for (unsigned n = 0; n < dev->num_streams; n++) {
      struct emug_stream *s = dev->streams[n];
      if (s->written_since_record > s->size / 8)
         return true;
   }
   return false;
}

static bool
emug_stream_fits(const struct emug_stream *s, uint64_t start, uint64_t size)
{
   if (start + size > s->size)
      return false;
   if (s->tail == s->pos) /* empty */
      return true;
   if (s->tail < s->pos) /* in use: [tail, pos) */
      return start >= s->pos || start + size < s->tail;
   /* wrapped, in use: [tail, size) + [0, pos) */
   return start >= s->pos && start + size < s->tail;
}

EMUG_EXPORT emug_stream *
emug_stream_create(emug_device *dev, uint32_t usage, uint32_t size)
{
   if (!dev->screen->caps.buffer_map_persistent_coherent || size == 0 ||
       dev->num_streams == EMUG_MAX_STREAMS)
      return NULL;
   unsigned bind = 0;
   if (usage & EMUG_BUFFER_VERTEX)
      bind |= PIPE_BIND_VERTEX_BUFFER;
   if (usage & EMUG_BUFFER_INDEX)
      bind |= PIPE_BIND_INDEX_BUFFER;
   if (usage & EMUG_BUFFER_UNIFORM)
      bind |= PIPE_BIND_CONSTANT_BUFFER;

   struct pipe_resource templ;
   memset(&templ, 0, sizeof(templ));
   templ.target = PIPE_BUFFER;
   templ.format = PIPE_FORMAT_R8_UNORM;
   templ.width0 = size;
   templ.height0 = 1;
   templ.depth0 = 1;
   templ.array_size = 1;
   templ.bind = bind;
   templ.usage = PIPE_USAGE_STREAM;
   templ.flags = PIPE_RESOURCE_FLAG_MAP_PERSISTENT | PIPE_RESOURCE_FLAG_MAP_COHERENT;
   struct pipe_resource *res = dev->screen->resource_create(dev->screen, &templ);
   if (!res)
      return NULL;

   struct pipe_transfer *xfer = NULL;
   void *map = pipe_buffer_map_range(dev->ctx, res, 0, size,
                                     PIPE_MAP_WRITE | PIPE_MAP_PERSISTENT | PIPE_MAP_COHERENT |
                                        PIPE_MAP_UNSYNCHRONIZED,
                                     &xfer);
   if (!map) {
      pipe_resource_reference(&res, NULL);
      return NULL;
   }

   struct emug_stream *s = calloc(1, sizeof(*s));
   s->res = res;
   s->xfer = xfer;
   s->map = map;
   s->size = size;
   s->usage = usage;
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
         if (dev->bound_ubo[st][slot].res == s->res) {
            enum pipe_shader_type ps = emug_pipe_stage(st);
            dev->ctx->set_constant_buffer(dev->ctx, ps, slot, false, NULL);
            dev->bound_ubo[st][slot].res = NULL;
         }
      }
   }
   while (s->sync_count)
      emug_stream_retire(dev, s, true);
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
   if (!s || size >= s->size)
      return NULL;
   if (align == 0)
      align = s->natural_align;
   for (;;) {
      emug_stream_retire(dev, s, false);
      uint64_t start = ((uint64_t)s->pos + align - 1) / align * align;
      if (!emug_stream_fits(s, start, size))
         start = 0; /* wrap; start 0 is a multiple of any alignment */
      if (emug_stream_fits(s, start, size)) {
         if (start == 0 && s->tail == s->pos) {
            /* empty: restart at the beginning so large reservations stay contiguous */
            s->tail = s->pos = 0;
            s->recorded_pos = 0;
         }
         s->reserved_at = (uint32_t)start;
         return s->map + start;
      }
      /* Full: wait for the oldest flushed range, or flush what is pending first. */
      if (s->sync_count) {
         EMUG_TRACE(dev, "stream 0x%x full (pos=%u tail=%u need=%u): waiting\n", s->usage,
                    s->pos, s->tail, size);
         emug_stream_retire(dev, s, true);
      } else {
         struct pipe_fence_handle *fence = NULL;
         dev->ctx->flush(dev->ctx, &fence, 0);
         emug_stream_record_fence(dev, fence);
         dev->screen->fence_reference(dev->screen, &fence, NULL);
         if (!s->sync_count)
            return NULL; /* no fence from the driver: give up rather than spin */
      }
   }
}

EMUG_EXPORT uint32_t
emug_stream_commit(emug_device *dev, emug_stream *s, uint32_t size)
{
   (void)dev;
   uint32_t offset = s->reserved_at;
   s->pos = offset + size;
   s->written_since_record += size;
   return offset;
}

EMUG_EXPORT void
emug_cmd_set_vertex_stream(emug_device *dev, emug_stream *s)
{
   if (dev->bound_vb_stream == s && !dev->vb_dirty)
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
   b->res = s->res;
   b->offset = offset;
   b->size = size;
}
