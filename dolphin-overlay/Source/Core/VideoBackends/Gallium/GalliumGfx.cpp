// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoBackends/Gallium/GalliumGfx.h"

#include <emugallium.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "Common/Assert.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"
#include "Core/System.h"

#include "VideoBackends/Gallium/GalliumObjects.h"
#include "VideoBackends/Gallium/VideoBackend.h"
#include "VideoCommon/ConstantManager.h"
#include "VideoCommon/EmugPerfLog.h"
#include "VideoCommon/GeometryShaderManager.h"
#include "VideoCommon/PixelShaderManager.h"
#include "VideoCommon/Statistics.h"
#include "VideoCommon/VertexShaderManager.h"
#include "VideoCommon/VideoConfig.h"
#include "VideoCommon/VideoEvents.h"

namespace Gallium
{
GalliumGfx::GalliumGfx() = default;
GalliumGfx::~GalliumGfx() = default;

std::unique_ptr<AbstractTexture> GalliumGfx::CreateTexture(const TextureConfig& config,
                                                           std::string_view name)
{
  return GalliumTexture::Create(config);
}

std::unique_ptr<AbstractStagingTexture>
GalliumGfx::CreateStagingTexture(StagingTextureType type, const TextureConfig& config)
{
  return std::make_unique<GalliumStagingTexture>(type, config);
}

std::unique_ptr<AbstractFramebuffer>
GalliumGfx::CreateFramebuffer(AbstractTexture* color_attachment, AbstractTexture* depth_attachment,
                              std::vector<AbstractTexture*> additional_color_attachments)
{
  return GalliumFramebuffer::Create(static_cast<GalliumTexture*>(color_attachment),
                                    static_cast<GalliumTexture*>(depth_attachment),
                                    std::move(additional_color_attachments));
}

std::unique_ptr<AbstractShader>
GalliumGfx::CreateShaderFromSource(ShaderStage stage, std::string_view source,
                                   VideoCommon::ShaderIncluder* shader_includer,
                                   std::string_view name)
{
  return GalliumShader::CreateFromSource(stage, source, shader_includer, name);
}

std::unique_ptr<AbstractShader> GalliumGfx::CreateShaderFromBinary(ShaderStage stage,
                                                                   const void* data,
                                                                   size_t length,
                                                                   std::string_view name)
{
  return GalliumShader::CreateFromBinary(stage, data, length, name);
}

std::unique_ptr<NativeVertexFormat>
GalliumGfx::CreateNativeVertexFormat(const PortableVertexDeclaration& vtx_decl)
{
  return std::make_unique<GalliumVertexFormat>(vtx_decl);
}

std::unique_ptr<AbstractPipeline> GalliumGfx::CreatePipeline(const AbstractPipelineConfig& config,
                                                             const void* cache_data,
                                                             size_t cache_data_length)
{
  return GalliumPipeline::Create(config);
}

void GalliumGfx::SetPipeline(const AbstractPipeline* pipeline)
{
  if (pipeline)
    emug_cmd_set_pipeline(GetDevice(), static_cast<const GalliumPipeline*>(pipeline)->GetHandle());
}

void GalliumGfx::SetFramebuffer(AbstractFramebuffer* framebuffer)
{
  if (m_current_framebuffer == framebuffer)
    return;
  // Textures that become render targets must not stay bound for sampling;
  // libemugallium unbinds them, so forget them here too.
  for (auto& t : m_bound_textures)
  {
    if (t && (t == framebuffer->GetColorAttachment() || t == framebuffer->GetDepthAttachment()))
      t = nullptr;
  }
  emug_cmd_set_framebuffer(GetDevice(), static_cast<GalliumFramebuffer*>(framebuffer)->GetHandle());
  m_current_framebuffer = framebuffer;
}

void GalliumGfx::SetAndDiscardFramebuffer(AbstractFramebuffer* framebuffer)
{
  SetFramebuffer(framebuffer);
}

void GalliumGfx::SetAndClearFramebuffer(AbstractFramebuffer* framebuffer,
                                        const ClearColor& color_value, float depth_value)
{
  SetFramebuffer(framebuffer);
  u32 flags = 0;
  if (framebuffer->HasColorBuffer())
    flags |= EMUG_CLEAR_COLOR;
  if (framebuffer->HasDepthBuffer())
    flags |= EMUG_CLEAR_DEPTH;
  emug_cmd_clear(GetDevice(), nullptr, flags, color_value.data(), depth_value);
}

void GalliumGfx::ClearRegion(const MathUtil::Rectangle<int>& target_rc, bool color_enable,
                             bool alpha_enable, bool z_enable, u32 color, u32 z)
{
  // A Gallium clear writes all four channels, so it can only take over when color and alpha
  // are both cleared. Anything else goes through VideoCommon's draw-based clear.
  const int32_t rect[4] = {target_rc.left, target_rc.top, target_rc.GetWidth(),
                           target_rc.GetHeight()};
  u32 flags = 0;
  if (color_enable && alpha_enable)
  {
    flags |= EMUG_CLEAR_COLOR;
    color_enable = alpha_enable = false;
  }
  if (z_enable)
  {
    flags |= EMUG_CLEAR_DEPTH;
    z_enable = false;
  }
  if (flags)
  {
    const float rgba[4] = {static_cast<float>((color >> 16) & 0xFF) / 255.0f,
                           static_cast<float>((color >> 8) & 0xFF) / 255.0f,
                           static_cast<float>((color >> 0) & 0xFF) / 255.0f,
                           static_cast<float>((color >> 24) & 0xFF) / 255.0f};
    double depth = static_cast<double>(z & 0xFFFFFF) / 16777216.0;
    if (!g_backend_info.bSupportsReversedDepthRange)
      depth = 1.0 - depth;
    emug_cmd_clear(GetDevice(), rect, flags, rgba, depth);
  }
  if (color_enable || alpha_enable || z_enable)
    AbstractGfx::ClearRegion(target_rc, color_enable, alpha_enable, z_enable, color, z);
}

void GalliumGfx::SetScissorRect(const MathUtil::Rectangle<int>& rc)
{
  emug_cmd_set_scissor(GetDevice(), rc.left, rc.top, rc.GetWidth(), rc.GetHeight());
}

void GalliumGfx::SetTexture(u32 index, const AbstractTexture* texture)
{
  // No early-out on "same pointer": a destroyed texture's address can be reused by a new one.
  // libemugallium keeps its own binding state and skips real duplicates.
  if (index >= m_bound_textures.size())
    return;
  emug_cmd_set_texture(
      GetDevice(), index,
      texture ? static_cast<const GalliumTexture*>(texture)->GetHandle() : nullptr);
  m_bound_textures[index] = texture;
}

void GalliumGfx::SetSamplerState(u32 index, const SamplerState& state)
{
  if (index >= m_sampler_states.size())
    return;
  if (m_sampler_valid[index] && m_sampler_states[index] == state)
    return;

  emug_sampler_desc d{};
  d.min_filter = state.tm0.min_filter == FilterMode::Linear ? EMUG_FILTER_LINEAR : EMUG_FILTER_NEAREST;
  d.mag_filter = state.tm0.mag_filter == FilterMode::Linear ? EMUG_FILTER_LINEAR : EMUG_FILTER_NEAREST;
  d.mip_filter =
      state.tm0.mipmap_filter == FilterMode::Linear ? EMUG_FILTER_LINEAR : EMUG_FILTER_NEAREST;
  auto wrap = [](WrapMode w) {
    switch (w)
    {
    case WrapMode::Repeat:
      return EMUG_WRAP_REPEAT;
    case WrapMode::Mirror:
      return EMUG_WRAP_MIRROR;
    default:
      return EMUG_WRAP_CLAMP;
    }
  };
  d.wrap_u = wrap(state.tm0.wrap_u);
  d.wrap_v = wrap(state.tm0.wrap_v);
  d.lod_bias = state.tm0.lod_bias / 256.0f;
  d.min_lod = state.tm1.min_lod / 16.0f;
  d.max_lod = state.tm1.max_lod / 16.0f;
  d.anisotropy = state.tm0.anisotropic_filtering ? (1u << state.tm0.anisotropic_filtering) : 0;
  emug_cmd_set_sampler(GetDevice(), index, &d);

  m_sampler_states[index] = state;
  m_sampler_valid[index] = true;
}

void GalliumGfx::UnbindTexture(const AbstractTexture* texture)
{
  for (u32 i = 0; i < m_bound_textures.size(); i++)
  {
    if (m_bound_textures[i] == texture)
    {
      emug_cmd_set_texture(GetDevice(), i, nullptr);
      m_bound_textures[i] = nullptr;
    }
  }
}

void GalliumGfx::SetViewport(float x, float y, float width, float height, float near_depth,
                             float far_depth)
{
  emug_cmd_set_viewport(GetDevice(), x, y, width, height, near_depth, far_depth);
}

void GalliumGfx::Draw(u32 base_vertex, u32 num_vertices)
{
  emug_cmd_draw(GetDevice(), base_vertex, num_vertices);
}

void GalliumGfx::DrawIndexed(u32 base_index, u32 num_indices, u32 base_vertex)
{
  emug_cmd_draw_indexed(GetDevice(), base_index, num_indices, static_cast<int32_t>(base_vertex));
}

void GalliumGfx::PresentBackbuffer()
{
  // One submission per frame, like the Vulkan backend. It also gives the stream buffers
  // the fences they recycle space with.
  emug_flush(GetDevice(), 0);
}

void GalliumGfx::Flush()
{
  emug_flush(GetDevice(), 0);
}

void GalliumGfx::WaitForGPUIdle()
{
  emug_flush(GetDevice(), 1);
}

// --------------------------------------------------------------------------- vertex manager

GalliumVertexManager::GalliumVertexManager() = default;

GalliumVertexManager::~GalliumVertexManager()
{
  m_frame_hook = {};
  INFO_LOG_FMT(VIDEO, "Gallium: uniform blocks bound {}, skipped as unchanged {}", m_uniform_binds,
               m_uniform_skips);
  emug_device* dev = GetDevice();
  emug_stream_destroy(dev, m_ps_records);
  emug_stream_destroy(dev, m_vs_records);
  emug_stream_destroy(dev, m_uniform_stream);
  emug_stream_destroy(dev, m_index_stream);
  emug_stream_destroy(dev, m_vertex_stream);
  g_uniform_index_mode = false;
}

bool GalliumVertexManager::Initialize()
{
  if (!VertexManagerBase::Initialize())
    return false;

  m_frame_hook = GetVideoEvents().after_frame_event.Register(
      [](Core::System&) { emug_flush(GetDevice(), 0); });

  // EMUG_STREAMS=0 keeps the copy-per-draw path, for comparison.
  const char* env = EmugPerfLog::GetOption("EMUG_STREAMS");
  if (env && std::atoi(env) == 0)
    return true;

  emug_device* dev = GetDevice();
  m_vertex_stream = emug_stream_create(dev, EMUG_BUFFER_VERTEX, VERTEX_STREAM_BUFFER_SIZE);
  m_index_stream = emug_stream_create(dev, EMUG_BUFFER_INDEX, INDEX_STREAM_BUFFER_SIZE);
  m_uniform_stream = emug_stream_create(dev, EMUG_BUFFER_UNIFORM, UNIFORM_STREAM_BUFFER_SIZE);
  if (!m_vertex_stream || !m_index_stream || !m_uniform_stream)
  {
    WARN_LOG_FMT(VIDEO, "Gallium: no persistent stream buffers, copying per draw");
    emug_stream_destroy(dev, m_uniform_stream);
    emug_stream_destroy(dev, m_index_stream);
    emug_stream_destroy(dev, m_vertex_stream);
    m_vertex_stream = m_index_stream = m_uniform_stream = nullptr;
  }

  const char* cmp_env = EmugPerfLog::GetOption("EMUG_UNIFORM_COMPARE");
  m_compare_uniforms = cmp_env && std::atoi(cmp_env) != 0;

  // EMUG_UNIFORM_INDEX=0 keeps one uniform buffer binding per changed block.
  const char* idx_env = EmugPerfLog::GetOption("EMUG_UNIFORM_INDEX");
  if (m_uniform_stream && !(idx_env && std::atoi(idx_env) == 0))
  {
    constexpr u32 RECORDS = 8192;
    m_vs_records =
        emug_stream_create(dev, EMUG_BUFFER_STORAGE, RECORDS * sizeof(VertexShaderConstants));
    m_ps_records =
        emug_stream_create(dev, EMUG_BUFFER_STORAGE, RECORDS * sizeof(PixelShaderConstants));
    if (m_vs_records && m_ps_records)
    {
      // UBO_BINDING x = constant buffer x. Blocks of exactly the record size in those
      // slots are read from the record rings instead (utility shaders reuse slot 1 for
      // smaller blocks, which stay ordinary uniform buffers).
      // The higher slot first: if it is accepted, so is the lower one (same checks).
      g_uniform_index_mode =
          emug_set_uniform_record(dev, 1, SSBO_PS_RECORDS, sizeof(PixelShaderConstants)) &&
          emug_set_uniform_record(dev, 2, SSBO_VS_RECORDS, sizeof(VertexShaderConstants));
    }
    if (!g_uniform_index_mode)
    {
      emug_stream_destroy(dev, m_vs_records);
      emug_stream_destroy(dev, m_ps_records);
      m_vs_records = m_ps_records = nullptr;
    }
  }
  INFO_LOG_FMT(VIDEO, "Gallium: streams={} uniform_index={}", m_vertex_stream != nullptr,
               g_uniform_index_mode);
  return true;
}

bool GalliumVertexManager::WriteConstantRecord()
{
  auto& system = Core::System::GetInstance();
  auto& vsm = system.GetVertexShaderManager();
  auto& psm = system.GetPixelShaderManager();
  emug_device* dev = GetDevice();
  constexpr u32 vs_size = sizeof(VertexShaderConstants);
  constexpr u32 ps_size = sizeof(PixelShaderConstants);
  void* vptr = emug_stream_reserve(dev, m_vs_records, vs_size, vs_size);
  void* pptr = emug_stream_reserve(dev, m_ps_records, ps_size, ps_size);
  if (!vptr || !pptr)
    return false;
  std::memcpy(vptr, &vsm.constants, vs_size);
  std::memcpy(pptr, &psm.constants, ps_size);
  const u32 vindex = emug_stream_commit(dev, m_vs_records, vs_size) / vs_size;
  const u32 pindex = emug_stream_commit(dev, m_ps_records, ps_size) / ps_size;
  ASSERT(vindex == pindex);
  // Re-binds only when a ring has moved to a new buffer.
  emug_cmd_set_storage_stream(dev, EMUG_STAGE_VERTEX, SSBO_VS_RECORDS, m_vs_records);
  emug_cmd_set_storage_stream(dev, EMUG_STAGE_FRAGMENT, SSBO_VS_RECORDS, m_vs_records);
  emug_cmd_set_storage_stream(dev, EMUG_STAGE_FRAGMENT, SSBO_PS_RECORDS, m_ps_records);
  emug_cmd_set_draw_index(dev, vindex);
  ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, vs_size + ps_size);
  return true;
}

void GalliumVertexManager::ResetBuffer(u32 vertex_stride)
{
  if (!m_vertex_stream)
  {
    VertexManagerBase::ResetBuffer(vertex_stride);
    return;
  }
  emug_device* dev = GetDevice();
  // The vertex offset has to be a multiple of the stride, so that it is a base_vertex.
  u8* vptr = static_cast<u8*>(
      emug_stream_reserve(dev, m_vertex_stream, MAXVBUFFERSIZE, std::max(vertex_stride, 1u)));
  u16* iptr = static_cast<u16*>(
      emug_stream_reserve(dev, m_index_stream, MAXIBUFFERSIZE * sizeof(u16), sizeof(u16)));
  if (!vptr || !iptr)
  {
    PanicAlertFmt("Gallium: failed to reserve stream buffer space");
    VertexManagerBase::ResetBuffer(vertex_stride);
    return;
  }
  m_base_buffer_pointer = vptr;
  m_cur_buffer_pointer = vptr;
  m_end_buffer_pointer = vptr + MAXVBUFFERSIZE;
  m_index_generator.Start(iptr);
}

void GalliumVertexManager::CommitBuffer(u32 num_vertices, u32 vertex_stride, u32 num_indices,
                                        u32* out_base_vertex, u32* out_base_index)
{
  emug_device* dev = GetDevice();
  ADDSTAT(g_stats.this_frame.bytes_vertex_streamed, num_vertices * vertex_stride);
  ADDSTAT(g_stats.this_frame.bytes_index_streamed, num_indices * sizeof(u16));
  if (!m_vertex_stream || m_base_buffer_pointer == m_cpu_vertex_buffer.data())
  {
    // Copy-per-draw path (also used if a reservation failed).
    emug_cmd_set_vertex_data(dev, m_base_buffer_pointer, num_vertices * vertex_stride,
                             vertex_stride);
    emug_cmd_set_index_data(dev, m_cpu_index_buffer.data(), num_indices);
    *out_base_vertex = 0;
    *out_base_index = 0;
    return;
  }
  // The data is already in GPU-visible memory: publish it and keep the same buffers bound.
  const u32 voffset = emug_stream_commit(dev, m_vertex_stream, num_vertices * vertex_stride);
  const u32 ioffset = emug_stream_commit(dev, m_index_stream, num_indices * sizeof(u16));
  emug_cmd_set_vertex_stream(dev, m_vertex_stream);
  emug_cmd_set_index_stream(dev, m_index_stream);
  *out_base_vertex = vertex_stride ? voffset / vertex_stride : 0;
  *out_base_index = ioffset / sizeof(u16);
}

void GalliumVertexManager::PushUniforms(int stage, u32 slot, const void* data, u32 size)
{
  emug_device* dev = GetDevice();
  const auto st = static_cast<emug_stage>(stage);
  if (stage < 3 && slot < 5)
  {
    std::vector<u8>& last = m_last_uniforms[stage][slot];
    if (last.size() == size && std::memcmp(last.data(), data, size) == 0)
    {
      m_uniform_skips++;
      return;
    }
    last.assign(static_cast<const u8*>(data), static_cast<const u8*>(data) + size);
  }
  m_uniform_binds++;
  if (m_uniform_stream)
  {
    if (void* ptr = emug_stream_reserve(dev, m_uniform_stream, size, 0))
    {
      std::memcpy(ptr, data, size);
      const u32 offset = emug_stream_commit(dev, m_uniform_stream, size);
      emug_cmd_set_uniform_stream(dev, st, slot, m_uniform_stream, offset, size);
      return;
    }
  }
  emug_cmd_set_uniform_data(dev, st, slot, data, size);
}

// Uniform block slots = the x of UBO_BINDING(std140, x) in the shader generators.
constexpr u32 UBO_PS = 1;
constexpr u32 UBO_VS = 2;
constexpr u32 UBO_PS_CUSTOM = 3;
constexpr u32 UBO_GS = 4;

void GalliumVertexManager::UploadUniforms()
{
  auto& system = Core::System::GetInstance();
  auto& vsm = system.GetVertexShaderManager();
  auto& gsm = system.GetGeometryShaderManager();
  auto& psm = system.GetPixelShaderManager();
  emug_device* dev = GetDevice();
  (void)dev;

  if (g_uniform_index_mode && (vsm.dirty || psm.dirty || !m_have_record))
  {
    // A new record only when a block changed: draws that share a record keep the same
    // draw index, so the driver sees no state change between them. Dolphin sets the
    // dirty flags only when it wrote new values, so the flags are trusted here: an extra
    // comparison against a cached copy cost more memory traffic than it ever saved
    // (validation #2g). EMUG_UNIFORM_COMPARE=1 brings the comparison back.
    bool write = !m_have_record;
    if (!write && m_compare_uniforms)
    {
      auto& last_vs = m_last_uniforms[EMUG_STAGE_VERTEX][UBO_VS];
      auto& last_ps = m_last_uniforms[EMUG_STAGE_FRAGMENT][UBO_PS];
      const auto* vbytes = reinterpret_cast<const u8*>(&vsm.constants);
      const auto* pbytes = reinterpret_cast<const u8*>(&psm.constants);
      write = last_vs.size() != sizeof(vsm.constants) ||
              std::memcmp(last_vs.data(), vbytes, last_vs.size()) != 0 ||
              last_ps.size() != sizeof(psm.constants) ||
              std::memcmp(last_ps.data(), pbytes, last_ps.size()) != 0;
      if (write)
      {
        last_vs.assign(vbytes, vbytes + sizeof(vsm.constants));
        last_ps.assign(pbytes, pbytes + sizeof(psm.constants));
      }
    }
    else
    {
      write = true;
    }
    if (write && WriteConstantRecord())
    {
      m_have_record = true;
      m_uniform_binds++;
    }
    else if (!write)
    {
      m_uniform_skips++;
    }
    vsm.dirty = false;
    psm.dirty = false;
  }

  if (vsm.dirty)
  {
    PushUniforms(EMUG_STAGE_VERTEX, UBO_VS, &vsm.constants, sizeof(vsm.constants));
    ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, sizeof(vsm.constants));
    vsm.dirty = false;
  }
  if (gsm.dirty)
  {
    if (g_backend_info.bSupportsGeometryShaders)
    {
      PushUniforms(EMUG_STAGE_GEOMETRY, UBO_GS, &gsm.constants, sizeof(gsm.constants));
      ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, sizeof(gsm.constants));
    }
    gsm.dirty = false;
  }
  if (psm.dirty)
  {
    PushUniforms(EMUG_STAGE_FRAGMENT, UBO_PS, &psm.constants, sizeof(psm.constants));
    ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, sizeof(psm.constants));
    psm.dirty = false;
  }
  if (psm.custom_constants_dirty)
  {
    if (!psm.custom_constants.empty())
    {
      PushUniforms(EMUG_STAGE_FRAGMENT, UBO_PS_CUSTOM, psm.custom_constants.data(),
                   static_cast<u32>(psm.custom_constants.size()));
    }
    psm.custom_constants_dirty = false;
  }
}

void GalliumVertexManager::UploadUtilityUniforms(const void* uniforms, u32 uniforms_size)
{
  InvalidateConstants();
  for (auto& stage_cache : m_last_uniforms)
    for (auto& block : stage_cache)
      block.clear();
  m_have_record = false;
  emug_device* dev = GetDevice();
  // Utility shaders declare one UBO_BINDING(std140, 1) block, visible to every stage.
  if (m_uniform_stream)
  {
    // One copy, bound to every stage.
    if (void* ptr = emug_stream_reserve(dev, m_uniform_stream, uniforms_size, 0))
    {
      std::memcpy(ptr, uniforms, uniforms_size);
      const u32 offset = emug_stream_commit(dev, m_uniform_stream, uniforms_size);
      emug_cmd_set_uniform_stream(dev, EMUG_STAGE_VERTEX, UBO_PS, m_uniform_stream, offset,
                                  uniforms_size);
      emug_cmd_set_uniform_stream(dev, EMUG_STAGE_FRAGMENT, UBO_PS, m_uniform_stream, offset,
                                  uniforms_size);
      if (g_backend_info.bSupportsGeometryShaders)
      {
        emug_cmd_set_uniform_stream(dev, EMUG_STAGE_GEOMETRY, UBO_PS, m_uniform_stream, offset,
                                    uniforms_size);
      }
      ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, uniforms_size);
      return;
    }
  }
  emug_cmd_set_uniform_data(dev, EMUG_STAGE_VERTEX, UBO_PS, uniforms, uniforms_size);
  emug_cmd_set_uniform_data(dev, EMUG_STAGE_FRAGMENT, UBO_PS, uniforms, uniforms_size);
  if (g_backend_info.bSupportsGeometryShaders)
    emug_cmd_set_uniform_data(dev, EMUG_STAGE_GEOMETRY, UBO_PS, uniforms, uniforms_size);
  ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, uniforms_size);
}
}  // namespace Gallium
