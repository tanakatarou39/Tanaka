// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <vector>

#include "Common/HookableEvent.h"
#include "VideoCommon/AbstractGfx.h"
#include "VideoCommon/RenderState.h"
#include "VideoCommon/VertexManagerBase.h"

typedef struct emug_stream emug_stream;

namespace Gallium
{
class GalliumGfx final : public AbstractGfx
{
public:
  GalliumGfx();
  ~GalliumGfx() override;

  // No window yet: frames are only reachable through frame dumping / screenshots.
  bool IsHeadless() const override { return true; }

  std::unique_ptr<AbstractTexture> CreateTexture(const TextureConfig& config,
                                                 std::string_view name) override;
  std::unique_ptr<AbstractStagingTexture>
  CreateStagingTexture(StagingTextureType type, const TextureConfig& config) override;
  std::unique_ptr<AbstractFramebuffer>
  CreateFramebuffer(AbstractTexture* color_attachment, AbstractTexture* depth_attachment,
                    std::vector<AbstractTexture*> additional_color_attachments) override;

  std::unique_ptr<AbstractShader>
  CreateShaderFromSource(ShaderStage stage, std::string_view source,
                         VideoCommon::ShaderIncluder* shader_includer,
                         std::string_view name) override;
  std::unique_ptr<AbstractShader> CreateShaderFromBinary(ShaderStage stage, const void* data,
                                                         size_t length,
                                                         std::string_view name) override;
  std::unique_ptr<NativeVertexFormat>
  CreateNativeVertexFormat(const PortableVertexDeclaration& vtx_decl) override;
  std::unique_ptr<AbstractPipeline> CreatePipeline(const AbstractPipelineConfig& config,
                                                   const void* cache_data = nullptr,
                                                   size_t cache_data_length = 0) override;

  void SetPipeline(const AbstractPipeline* pipeline) override;
  void SetFramebuffer(AbstractFramebuffer* framebuffer) override;
  void SetAndDiscardFramebuffer(AbstractFramebuffer* framebuffer) override;
  void SetAndClearFramebuffer(AbstractFramebuffer* framebuffer, const ClearColor& color_value = {},
                              float depth_value = 0.0f) override;
  void SetScissorRect(const MathUtil::Rectangle<int>& rc) override;
  void SetTexture(u32 index, const AbstractTexture* texture) override;
  void SetSamplerState(u32 index, const SamplerState& state) override;
  void UnbindTexture(const AbstractTexture* texture) override;
  void SetViewport(float x, float y, float width, float height, float near_depth,
                   float far_depth) override;
  void Draw(u32 base_vertex, u32 num_vertices) override;
  void DrawIndexed(u32 base_index, u32 num_indices, u32 base_vertex) override;
  void ClearRegion(const MathUtil::Rectangle<int>& target_rc, bool color_enable,
                   bool alpha_enable, bool z_enable, u32 color, u32 z) override;
  void PresentBackbuffer() override;
  void Flush() override;
  void WaitForGPUIdle() override;
  SurfaceInfo GetSurfaceInfo() const override { return {1, 0, 1.0f, AbstractTextureFormat::Undefined}; }

private:
  std::array<const AbstractTexture*, 8> m_bound_textures{};
  std::array<SamplerState, 8> m_sampler_states{};
  std::array<bool, 8> m_sampler_valid{};
};

class GalliumVertexManager final : public VertexManagerBase
{
public:
  GalliumVertexManager();
  ~GalliumVertexManager() override;

  bool Initialize() override;
  void UploadUtilityUniforms(const void* uniforms, u32 uniforms_size) override;

protected:
  void ResetBuffer(u32 vertex_stride) override;
  void CommitBuffer(u32 num_vertices, u32 vertex_stride, u32 num_indices, u32* out_base_vertex,
                    u32* out_base_index) override;
  void UploadUniforms() override;

private:
  // Writes one uniform block for (stage, slot), through the stream when there is one.
  void PushUniforms(int stage, u32 slot, const void* data, u32 size);

  // Persistently mapped ring buffers (null: the driver cannot map persistently, and the
  // CPU-side buffers of VertexManagerBase are copied per draw instead).
  emug_stream* m_vertex_stream = nullptr;
  emug_stream* m_index_stream = nullptr;
  emug_stream* m_uniform_stream = nullptr;
  // Uniform index mode: rings of VS / PS constant records, written in lockstep so that
  // record i of both rings belongs to the same draws.
  bool WriteConstantRecord();
  emug_stream* m_vs_records = nullptr;
  emug_stream* m_ps_records = nullptr;
  bool m_have_record = false;
  bool m_compare_uniforms = false;
  // Submits the frame's work once per emulated frame (headless runs never present).
  Common::EventHook m_frame_hook;
  // Last block written per (stage, slot): Dolphin marks constants dirty even when the
  // values come out the same, and each re-bind costs driver state work.
  std::array<std::array<std::vector<u8>, 5>, 3> m_last_uniforms;
  u64 m_uniform_binds = 0, m_uniform_skips = 0;
};
}  // namespace Gallium
