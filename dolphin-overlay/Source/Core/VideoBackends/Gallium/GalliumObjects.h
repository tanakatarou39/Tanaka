// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Textures, framebuffers, shaders, vertex formats and pipelines for the Gallium backend.
// Each wraps one emugallium object; the translation from Dolphin's state to Gallium's
// happens inside libemugallium (see include/emugallium.h).

#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include <emugallium.h>

#include "VideoCommon/AbstractFramebuffer.h"
#include "VideoCommon/AbstractPipeline.h"
#include "VideoCommon/AbstractShader.h"
#include "VideoCommon/AbstractStagingTexture.h"
#include "VideoCommon/AbstractTexture.h"
#include "VideoCommon/NativeVertexFormat.h"

namespace VideoCommon
{
class ShaderIncluder;
}

namespace Gallium
{
// "Uniform index" mode: the VS and PS constant blocks live in storage-buffer rings of
// records, bound once; each draw picks its record by index. libemugallium rewrites the
// shaders' uniform loads (see emug_set_uniform_record). Decided by
// GalliumVertexManager::Initialize, before any shader is compiled.
extern bool g_uniform_index_mode;
constexpr u32 SSBO_VS_RECORDS = 6;  // Gallium shader buffer slots
constexpr u32 SSBO_PS_RECORDS = 7;

emug_format ToEmugFormat(AbstractTextureFormat format);

class GalliumTexture final : public AbstractTexture
{
public:
  GalliumTexture(const TextureConfig& config, emug_texture* tex);
  ~GalliumTexture() override;

  static std::unique_ptr<GalliumTexture> Create(const TextureConfig& config);

  void CopyRectangleFromTexture(const AbstractTexture* src,
                                const MathUtil::Rectangle<int>& src_rect, u32 src_layer,
                                u32 src_level, const MathUtil::Rectangle<int>& dst_rect,
                                u32 dst_layer, u32 dst_level) override;
  void ResolveFromTexture(const AbstractTexture* src, const MathUtil::Rectangle<int>& rect,
                          u32 layer, u32 level) override;
  void Load(u32 level, u32 width, u32 height, u32 row_length, const u8* buffer,
            size_t buffer_size, u32 layer) override;

  emug_texture* GetHandle() const { return m_tex; }

private:
  emug_texture* m_tex;
};

// CPU-side staging memory. Copies to/from GPU textures are synchronous for now
// (emug_texture_download waits for the GPU). Asynchronous readback is a later step.
class GalliumStagingTexture final : public AbstractStagingTexture
{
public:
  GalliumStagingTexture(StagingTextureType type, const TextureConfig& config);
  ~GalliumStagingTexture() override;

  void CopyFromTexture(const AbstractTexture* src, const MathUtil::Rectangle<int>& src_rect,
                       u32 src_layer, u32 src_level,
                       const MathUtil::Rectangle<int>& dst_rect) override;
  void CopyToTexture(const MathUtil::Rectangle<int>& src_rect, AbstractTexture* dst,
                     const MathUtil::Rectangle<int>& dst_rect, u32 dst_layer,
                     u32 dst_level) override;

  bool Map() override { return true; }
  void Unmap() override {}
  void Flush() override {}

private:
  std::vector<u8> m_data;
};

class GalliumFramebuffer final : public AbstractFramebuffer
{
public:
  GalliumFramebuffer(GalliumTexture* color, GalliumTexture* depth,
                     std::vector<AbstractTexture*> additional, AbstractTextureFormat color_format,
                     AbstractTextureFormat depth_format, u32 width, u32 height, u32 layers,
                     u32 samples, emug_framebuffer* fb);
  ~GalliumFramebuffer() override;

  static std::unique_ptr<GalliumFramebuffer>
  Create(GalliumTexture* color, GalliumTexture* depth, std::vector<AbstractTexture*> additional);

  emug_framebuffer* GetHandle() const { return m_fb; }

private:
  emug_framebuffer* m_fb;
};

class GalliumShader final : public AbstractShader
{
public:
  GalliumShader(ShaderStage stage, emug_shader* shader, std::vector<u32> spirv);
  ~GalliumShader() override;

  static std::unique_ptr<GalliumShader> CreateFromSource(ShaderStage stage,
                                                         std::string_view source,
                                                         VideoCommon::ShaderIncluder* includer,
                                                         std::string_view name);
  static std::unique_ptr<GalliumShader> CreateFromBinary(ShaderStage stage, const void* data,
                                                         size_t length, std::string_view name);

  BinaryData GetBinary() const override;
  emug_shader* GetHandle() const { return m_shader; }

private:
  emug_shader* m_shader;
  std::vector<u32> m_spirv;
};

class GalliumVertexFormat final : public NativeVertexFormat
{
public:
  explicit GalliumVertexFormat(const PortableVertexDeclaration& decl);
  const std::vector<emug_attrib2>& GetAttribs() const { return m_attribs; }

private:
  std::vector<emug_attrib2> m_attribs;
};

class GalliumPipeline final : public AbstractPipeline
{
public:
  GalliumPipeline(const AbstractPipelineConfig& config, emug_pipeline* pipeline);
  ~GalliumPipeline() override;

  static std::unique_ptr<GalliumPipeline> Create(const AbstractPipelineConfig& config);
  emug_pipeline* GetHandle() const { return m_pipeline; }

private:
  emug_pipeline* m_pipeline;
};
}  // namespace Gallium
