// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoBackends/Gallium/GalliumGfx.h"

#include <emugallium.h>

#include "Core/System.h"

#include "VideoBackends/Gallium/GalliumObjects.h"
#include "VideoBackends/Gallium/VideoBackend.h"
#include "VideoCommon/GeometryShaderManager.h"
#include "VideoCommon/PixelShaderManager.h"
#include "VideoCommon/Statistics.h"
#include "VideoCommon/VertexShaderManager.h"
#include "VideoCommon/VideoConfig.h"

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
GalliumVertexManager::~GalliumVertexManager() = default;

void GalliumVertexManager::CommitBuffer(u32 num_vertices, u32 vertex_stride, u32 num_indices,
                                        u32* out_base_vertex, u32* out_base_index)
{
  // The CPU-side buffers of VertexManagerBase are copied into the driver's upload buffer.
  // A persistently mapped stream buffer would save one copy; measured later.
  emug_cmd_set_vertex_data(GetDevice(), m_base_buffer_pointer, num_vertices * vertex_stride,
                           vertex_stride);
  emug_cmd_set_index_data(GetDevice(), m_cpu_index_buffer.data(), num_indices);
  ADDSTAT(g_stats.this_frame.bytes_vertex_streamed, num_vertices * vertex_stride);
  ADDSTAT(g_stats.this_frame.bytes_index_streamed, num_indices * sizeof(u16));
  *out_base_vertex = 0;
  *out_base_index = 0;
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

  if (vsm.dirty)
  {
    emug_cmd_set_uniform_data(dev, EMUG_STAGE_VERTEX, UBO_VS, &vsm.constants,
                              sizeof(vsm.constants));
    ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, sizeof(vsm.constants));
    vsm.dirty = false;
  }
  if (gsm.dirty)
  {
    if (g_backend_info.bSupportsGeometryShaders)
    {
      emug_cmd_set_uniform_data(dev, EMUG_STAGE_GEOMETRY, UBO_GS, &gsm.constants,
                                sizeof(gsm.constants));
      ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, sizeof(gsm.constants));
    }
    gsm.dirty = false;
  }
  if (psm.dirty)
  {
    emug_cmd_set_uniform_data(dev, EMUG_STAGE_FRAGMENT, UBO_PS, &psm.constants,
                              sizeof(psm.constants));
    ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, sizeof(psm.constants));
    psm.dirty = false;
  }
  if (psm.custom_constants_dirty)
  {
    if (!psm.custom_constants.empty())
    {
      emug_cmd_set_uniform_data(dev, EMUG_STAGE_FRAGMENT, UBO_PS_CUSTOM,
                                psm.custom_constants.data(),
                                static_cast<u32>(psm.custom_constants.size()));
    }
    psm.custom_constants_dirty = false;
  }
}

void GalliumVertexManager::UploadUtilityUniforms(const void* uniforms, u32 uniforms_size)
{
  InvalidateConstants();
  emug_device* dev = GetDevice();
  // Utility shaders declare one UBO_BINDING(std140, 1) block, visible to every stage.
  emug_cmd_set_uniform_data(dev, EMUG_STAGE_VERTEX, UBO_PS, uniforms, uniforms_size);
  emug_cmd_set_uniform_data(dev, EMUG_STAGE_FRAGMENT, UBO_PS, uniforms, uniforms_size);
  if (g_backend_info.bSupportsGeometryShaders)
    emug_cmd_set_uniform_data(dev, EMUG_STAGE_GEOMETRY, UBO_PS, uniforms, uniforms_size);
  ADDSTAT(g_stats.this_frame.bytes_uniform_streamed, uniforms_size);
}
}  // namespace Gallium
