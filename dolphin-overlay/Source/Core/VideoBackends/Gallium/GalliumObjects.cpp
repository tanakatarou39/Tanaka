// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoBackends/Gallium/GalliumObjects.h"

#include <cstring>
#include <string>

#include <fmt/format.h>

#include "Common/Assert.h"
#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"

#include "VideoBackends/Gallium/VideoBackend.h"
#include "VideoCommon/RenderState.h"
#include "VideoCommon/ShaderCompileUtils.h"
#include "VideoCommon/ShaderGenCommon.h"
#include "VideoCommon/VertexShaderGen.h"
#include "VideoCommon/Spirv.h"
#include "VideoCommon/VideoCommon.h"
#include "VideoCommon/VideoConfig.h"

namespace Gallium
{
// Same conventions as the Vulkan backend's header, so the shared shader generators work
// unchanged. libemugallium maps "set=0, binding=b" uniform blocks to constant buffer b+1
// (= the x of UBO_BINDING) and sampler bindings in set 1 to texture/sampler slots.
static constexpr char SHADER_HEADER[] = R"(
  #version 450 core
  #extension GL_ARB_shading_language_include : enable

  #define ATTRIBUTE_LOCATION(x) layout(location = x)
  #define FRAGMENT_OUTPUT_LOCATION(x) layout(location = x)
  #define FRAGMENT_OUTPUT_LOCATION_INDEXED(x, y) layout(location = x, index = y)
  #define UBO_BINDING(packing, x) layout(packing, set = 0, binding = (x - 1))
  #define SAMPLER_BINDING(x) layout(set = 1, binding = x)
  #define TEXEL_BUFFER_BINDING(x) layout(set = 1, binding = (x + 8))
  #define SSBO_BINDING(x) layout(std430, set = 2, binding = x)
  #define INPUT_ATTACHMENT_BINDING(x, y, z) layout(set = x, binding = y, input_attachment_index = z)
  #define VARYING_LOCATION(x) layout(location = x)
  #define FORCE_EARLY_Z layout(early_fragment_tests) in

  #define API_VULKAN 1
  #define float2 vec2
  #define float3 vec3
  #define float4 vec4
  #define uint2 uvec2
  #define uint3 uvec3
  #define uint4 uvec4
  #define int2 ivec2
  #define int3 ivec3
  #define int4 ivec4
  #define frac fract
  #define lerp mix

  #define gl_VertexID gl_VertexIndex
  #define gl_InstanceID gl_InstanceIndex
)";

emug_format ToEmugFormat(AbstractTextureFormat format)
{
  switch (format)
  {
  case AbstractTextureFormat::RGBA8:
    return EMUG_FORMAT_RGBA8;
  case AbstractTextureFormat::BGRA8:
    return EMUG_FORMAT_BGRA8;
  case AbstractTextureFormat::RGB10_A2:
    return EMUG_FORMAT_RGB10_A2;
  case AbstractTextureFormat::RGBA16F:
    return EMUG_FORMAT_RGBA16F;
  case AbstractTextureFormat::DXT1:
    return EMUG_FORMAT_DXT1;
  case AbstractTextureFormat::DXT3:
    return EMUG_FORMAT_DXT3;
  case AbstractTextureFormat::DXT5:
    return EMUG_FORMAT_DXT5;
  case AbstractTextureFormat::BPTC:
    return EMUG_FORMAT_BPTC;
  case AbstractTextureFormat::R16:
    return EMUG_FORMAT_R16;
  case AbstractTextureFormat::D16:
    return EMUG_FORMAT_D16;
  case AbstractTextureFormat::D24_S8:
    return EMUG_FORMAT_D24_S8;
  case AbstractTextureFormat::R32F:
    return EMUG_FORMAT_R32F;
  case AbstractTextureFormat::D32F:
    return EMUG_FORMAT_D32F;
  case AbstractTextureFormat::D32F_S8:
    return EMUG_FORMAT_D32F_S8;
  default:
    return EMUG_FORMAT_UNDEFINED;
  }
}

// ------------------------------------------------------------------------------- textures

GalliumTexture::GalliumTexture(const TextureConfig& config, emug_texture* tex)
    : AbstractTexture(config), m_tex(tex)
{
}

GalliumTexture::~GalliumTexture()
{
  emug_texture_destroy(GetDevice(), m_tex);
}

std::unique_ptr<GalliumTexture> GalliumTexture::Create(const TextureConfig& config)
{
  emug_texture_desc desc{};
  desc.width = config.width;
  desc.height = config.height;
  desc.layers = config.layers;
  desc.levels = config.levels;
  desc.samples = config.samples;
  desc.format = ToEmugFormat(config.format);
  desc.usage = EMUG_TEX_SAMPLED | (config.IsRenderTarget() ? EMUG_TEX_RENDER_TARGET : 0u);
  emug_texture* tex = emug_texture_create2(GetDevice(), &desc);
  if (!tex)
  {
    ERROR_LOG_FMT(VIDEO, "Gallium: failed to create {}x{} texture, format {}", config.width,
                  config.height, static_cast<u32>(config.format));
    return nullptr;
  }
  return std::make_unique<GalliumTexture>(config, tex);
}

void GalliumTexture::CopyRectangleFromTexture(const AbstractTexture* src,
                                              const MathUtil::Rectangle<int>& src_rect,
                                              u32 src_layer, u32 src_level,
                                              const MathUtil::Rectangle<int>& dst_rect,
                                              u32 dst_layer, u32 dst_level)
{
  ASSERT(src_rect.GetWidth() == dst_rect.GetWidth() &&
         src_rect.GetHeight() == dst_rect.GetHeight());
  emug_texture_copy(GetDevice(), m_tex, dst_level, dst_layer, dst_rect.left, dst_rect.top,
                    static_cast<const GalliumTexture*>(src)->m_tex, src_level, src_layer,
                    src_rect.left, src_rect.top, src_rect.GetWidth(), src_rect.GetHeight());
}

void GalliumTexture::ResolveFromTexture(const AbstractTexture* src,
                                        const MathUtil::Rectangle<int>& rect, u32 layer,
                                        u32 level)
{
  emug_texture_resolve(GetDevice(), m_tex, static_cast<const GalliumTexture*>(src)->m_tex, level,
                       layer, rect.left, rect.top, rect.GetWidth(), rect.GetHeight());
}

void GalliumTexture::Load(u32 level, u32 width, u32 height, u32 row_length, const u8* buffer,
                          size_t buffer_size, u32 layer)
{
  const u32 stride = CalculateStrideForFormat(m_config.format, row_length);
  emug_texture_upload(GetDevice(), m_tex, level, layer, 0, 0, width, height, buffer, stride);
}

// ----------------------------------------------------------------------- staging textures

GalliumStagingTexture::GalliumStagingTexture(StagingTextureType type, const TextureConfig& config)
    : AbstractStagingTexture(type, config)
{
  m_map_stride = config.GetStride();
  m_data.resize(m_map_stride * config.height);
  m_map_pointer = reinterpret_cast<char*>(m_data.data());
}

GalliumStagingTexture::~GalliumStagingTexture()
{
  m_map_pointer = nullptr;
}

void GalliumStagingTexture::CopyFromTexture(const AbstractTexture* src,
                                            const MathUtil::Rectangle<int>& src_rect,
                                            u32 src_layer, u32 src_level,
                                            const MathUtil::Rectangle<int>& dst_rect)
{
  ASSERT(src_rect.GetWidth() == dst_rect.GetWidth() &&
         src_rect.GetHeight() == dst_rect.GetHeight());
  const size_t block = AbstractTexture::GetBlockSizeForFormat(m_config.format);
  u8* dst = m_data.data() + (dst_rect.top / block) * m_map_stride +
            (dst_rect.left / block) * m_texel_size;
  emug_texture_download(GetDevice(), static_cast<const GalliumTexture*>(src)->GetHandle(),
                        src_level, src_layer, src_rect.left, src_rect.top, src_rect.GetWidth(),
                        src_rect.GetHeight(), dst, static_cast<uint32_t>(m_map_stride));
}

void GalliumStagingTexture::CopyToTexture(const MathUtil::Rectangle<int>& src_rect,
                                          AbstractTexture* dst,
                                          const MathUtil::Rectangle<int>& dst_rect, u32 dst_layer,
                                          u32 dst_level)
{
  ASSERT(src_rect.GetWidth() == dst_rect.GetWidth() &&
         src_rect.GetHeight() == dst_rect.GetHeight());
  const size_t block = AbstractTexture::GetBlockSizeForFormat(m_config.format);
  const u8* src = m_data.data() + (src_rect.top / block) * m_map_stride +
                  (src_rect.left / block) * m_texel_size;
  emug_texture_upload(GetDevice(), static_cast<GalliumTexture*>(dst)->GetHandle(), dst_level,
                      dst_layer, dst_rect.left, dst_rect.top, dst_rect.GetWidth(),
                      dst_rect.GetHeight(), src, static_cast<uint32_t>(m_map_stride));
}

// --------------------------------------------------------------------------- framebuffers

GalliumFramebuffer::GalliumFramebuffer(GalliumTexture* color, GalliumTexture* depth,
                                       std::vector<AbstractTexture*> additional,
                                       AbstractTextureFormat color_format,
                                       AbstractTextureFormat depth_format, u32 width, u32 height,
                                       u32 layers, u32 samples, emug_framebuffer* fb)
    : AbstractFramebuffer(color, depth, std::move(additional), color_format, depth_format, width,
                          height, layers, samples),
      m_fb(fb)
{
}

GalliumFramebuffer::~GalliumFramebuffer()
{
  emug_framebuffer_destroy(GetDevice(), m_fb);
}

std::unique_ptr<GalliumFramebuffer>
GalliumFramebuffer::Create(GalliumTexture* color, GalliumTexture* depth,
                           std::vector<AbstractTexture*> additional)
{
  if (!ValidateConfig(color, depth, additional))
    return nullptr;

  std::vector<emug_texture*> colors;
  if (color)
    colors.push_back(color->GetHandle());
  for (AbstractTexture* t : additional)
    colors.push_back(static_cast<GalliumTexture*>(t)->GetHandle());

  emug_framebuffer* fb =
      emug_framebuffer_create(GetDevice(), colors.empty() ? nullptr : colors.data(),
                              static_cast<uint32_t>(colors.size()),
                              depth ? depth->GetHandle() : nullptr);
  if (!fb)
    return nullptr;

  const AbstractTexture* any = color ? static_cast<AbstractTexture*>(color) : depth;
  return std::make_unique<GalliumFramebuffer>(
      color, depth, std::move(additional),
      color ? color->GetFormat() : AbstractTextureFormat::Undefined,
      depth ? depth->GetFormat() : AbstractTextureFormat::Undefined, any->GetWidth(),
      any->GetHeight(), any->GetLayers(), any->GetSamples(), fb);
}

// -------------------------------------------------------------------------------- shaders

GalliumShader::GalliumShader(ShaderStage stage, emug_shader* shader, std::vector<u32> spirv)
    : AbstractShader(stage), m_shader(shader), m_spirv(std::move(spirv))
{
}

GalliumShader::~GalliumShader()
{
  emug_shader_destroy(GetDevice(), m_shader);
}

static emug_stage ToEmugStage(ShaderStage stage)
{
  switch (stage)
  {
  case ShaderStage::Vertex:
    return EMUG_STAGE_VERTEX;
  case ShaderStage::Geometry:
    return EMUG_STAGE_GEOMETRY;
  default:
    return EMUG_STAGE_FRAGMENT;
  }
}

static std::unique_ptr<GalliumShader> CreateFromSpirv(ShaderStage stage, std::vector<u32> spirv,
                                                      std::string_view name)
{
  char* log = nullptr;
  emug_shader* sh = emug_shader_create_spirv(GetDevice(), ToEmugStage(stage), spirv.data(),
                                             spirv.size(), "main", &log);
  if (log)
  {
    if (!sh)
      ERROR_LOG_FMT(VIDEO, "Gallium: shader '{}' failed: {}", name, log);
    else
      DEBUG_LOG_FMT(VIDEO, "Gallium: shader '{}': {}", name, log);
    emug_free(log);
  }
  if (!sh)
    return nullptr;
  return std::make_unique<GalliumShader>(stage, sh, std::move(spirv));
}

bool g_uniform_index_mode = false;

std::unique_ptr<GalliumShader>
GalliumShader::CreateFromSource(ShaderStage stage, std::string_view source,
                                VideoCommon::ShaderIncluder* includer, std::string_view name)
{
  std::string code;
  code.reserve(sizeof(SHADER_HEADER) + source.size() + 4096);
  code.append(SHADER_HEADER);
  code.append(source);

  std::optional<SPIRV::CodeVector> spirv;
  switch (stage)
  {
  case ShaderStage::Vertex:
    spirv = SPIRV::CompileVertexShader(code, APIType::Vulkan, glslang::EShTargetSpv_1_0, includer);
    break;
  case ShaderStage::Geometry:
    spirv =
        SPIRV::CompileGeometryShader(code, APIType::Vulkan, glslang::EShTargetSpv_1_0, includer);
    break;
  case ShaderStage::Pixel:
    spirv =
        SPIRV::CompileFragmentShader(code, APIType::Vulkan, glslang::EShTargetSpv_1_0, includer);
    break;
  default:
    return nullptr;  // compute is not offered yet (bSupportsComputeShaders = false)
  }
  if (!spirv)
    return nullptr;
  return CreateFromSpirv(stage, std::move(*spirv), name);
}

std::unique_ptr<GalliumShader> GalliumShader::CreateFromBinary(ShaderStage stage,
                                                               const void* data, size_t length,
                                                               std::string_view name)
{
  if (length == 0 || length % sizeof(u32) != 0)
    return nullptr;
  std::vector<u32> spirv(length / sizeof(u32));
  std::memcpy(spirv.data(), data, length);
  return CreateFromSpirv(stage, std::move(spirv), name);
}

AbstractShader::BinaryData GalliumShader::GetBinary() const
{
  BinaryData ret(m_spirv.size() * sizeof(u32));
  std::memcpy(ret.data(), m_spirv.data(), ret.size());
  return ret;
}

// ------------------------------------------------------------------------- vertex formats

static void AddAttrib(std::vector<emug_attrib2>& out, ShaderAttrib location,
                      const AttributeFormat& f)
{
  if (!f.enable)
    return;
  emug_attrib2 a{};
  a.location = static_cast<u32>(location);
  a.offset = f.offset;
  switch (f.type)
  {
  case ComponentFormat::UByte:
    a.type = EMUG_ATTR_UBYTE;
    break;
  case ComponentFormat::Byte:
    a.type = EMUG_ATTR_BYTE;
    break;
  case ComponentFormat::UShort:
    a.type = EMUG_ATTR_USHORT;
    break;
  case ComponentFormat::Short:
    a.type = EMUG_ATTR_SHORT;
    break;
  default:
    a.type = EMUG_ATTR_FLOAT;
    break;
  }
  a.components = f.components;
  a.integer = f.integer;
  out.push_back(a);
}

GalliumVertexFormat::GalliumVertexFormat(const PortableVertexDeclaration& decl)
    : NativeVertexFormat(decl)
{
  AddAttrib(m_attribs, ShaderAttrib::Position, decl.position);
  for (u32 i = 0; i < 3; i++)
    AddAttrib(m_attribs, ShaderAttrib::Normal + i, decl.normals[i]);
  for (u32 i = 0; i < 2; i++)
    AddAttrib(m_attribs, ShaderAttrib::Color0 + i, decl.colors[i]);
  for (u32 i = 0; i < 8; i++)
    AddAttrib(m_attribs, ShaderAttrib::TexCoord0 + i, decl.texcoords[i]);
  AddAttrib(m_attribs, ShaderAttrib::PositionMatrix, decl.posmtx);
}

// ------------------------------------------------------------------------------ pipelines

GalliumPipeline::GalliumPipeline(const AbstractPipelineConfig& config, emug_pipeline* pipeline)
    : AbstractPipeline(config), m_pipeline(pipeline)
{
}

GalliumPipeline::~GalliumPipeline()
{
  emug_pipeline_destroy(GetDevice(), m_pipeline);
}

static emug_blend_factor SrcFactor(SrcBlendFactor f, bool dual_src)
{
  switch (f)
  {
  case SrcBlendFactor::Zero:
    return EMUG_BF_ZERO;
  case SrcBlendFactor::One:
    return EMUG_BF_ONE;
  case SrcBlendFactor::DstClr:
    return EMUG_BF_DST_COLOR;
  case SrcBlendFactor::InvDstClr:
    return EMUG_BF_INV_DST_COLOR;
  case SrcBlendFactor::SrcAlpha:
    return dual_src ? EMUG_BF_SRC1_ALPHA : EMUG_BF_SRC_ALPHA;
  case SrcBlendFactor::InvSrcAlpha:
    return dual_src ? EMUG_BF_INV_SRC1_ALPHA : EMUG_BF_INV_SRC_ALPHA;
  case SrcBlendFactor::DstAlpha:
    return EMUG_BF_DST_ALPHA;
  case SrcBlendFactor::InvDstAlpha:
    return EMUG_BF_INV_DST_ALPHA;
  }
  return EMUG_BF_ONE;
}

static emug_blend_factor DstFactor(DstBlendFactor f, bool dual_src)
{
  switch (f)
  {
  case DstBlendFactor::Zero:
    return EMUG_BF_ZERO;
  case DstBlendFactor::One:
    return EMUG_BF_ONE;
  case DstBlendFactor::SrcClr:
    return EMUG_BF_SRC_COLOR;
  case DstBlendFactor::InvSrcClr:
    return EMUG_BF_INV_SRC_COLOR;
  case DstBlendFactor::SrcAlpha:
    return dual_src ? EMUG_BF_SRC1_ALPHA : EMUG_BF_SRC_ALPHA;
  case DstBlendFactor::InvSrcAlpha:
    return dual_src ? EMUG_BF_INV_SRC1_ALPHA : EMUG_BF_INV_SRC_ALPHA;
  case DstBlendFactor::DstAlpha:
    return EMUG_BF_DST_ALPHA;
  case DstBlendFactor::InvDstAlpha:
    return EMUG_BF_INV_DST_ALPHA;
  }
  return EMUG_BF_ZERO;
}

std::unique_ptr<GalliumPipeline> GalliumPipeline::Create(const AbstractPipelineConfig& config)
{
  const auto* vs = static_cast<const GalliumShader*>(config.vertex_shader);
  const auto* gs = static_cast<const GalliumShader*>(config.geometry_shader);
  const auto* ps = static_cast<const GalliumShader*>(config.pixel_shader);
  if (!vs || !ps)
    return nullptr;

  emug_pipeline_desc2 d{};
  d.vs = vs->GetHandle();
  d.gs = gs ? gs->GetHandle() : nullptr;
  d.fs = ps->GetHandle();

  const auto* vf = static_cast<const GalliumVertexFormat*>(config.vertex_format);
  if (vf)
  {
    d.attribs = vf->GetAttribs().data();
    d.num_attribs = static_cast<u32>(vf->GetAttribs().size());
    d.vertex_stride = vf->GetVertexStride();
  }

  switch (config.rasterization_state.primitive)
  {
  case PrimitiveType::Points:
    d.primitive = EMUG_PRIM_POINTS;
    break;
  case PrimitiveType::Lines:
    d.primitive = EMUG_PRIM_LINES;
    break;
  case PrimitiveType::TriangleStrip:
    d.primitive = EMUG_PRIM_TRIANGLE_STRIP;
    break;
  default:
    d.primitive = EMUG_PRIM_TRIANGLES;
    break;
  }
  switch (config.rasterization_state.cull_mode)
  {
  case CullMode::Back:
    d.cull = EMUG_CULL_BACK;
    break;
  case CullMode::Front:
    d.cull = EMUG_CULL_FRONT;
    break;
  default:
    d.cull = EMUG_CULL_NONE;  // CullMode::All never reaches the backend as a draw
    break;
  }

  d.depth_test = config.depth_state.test_enable;
  d.depth_write = config.depth_state.update_enable;
  d.depth_func = static_cast<emug_compare>(config.depth_state.func.Value());  // same order
  d.depth_clamp = g_backend_info.bSupportsDepthClamp;

  const BlendingState& b = config.blending_state;
  const bool dual = b.use_dual_src && g_backend_info.bSupportsDualSourceBlend;
  d.blend_enable = b.blend_enable;
  d.src_rgb = SrcFactor(b.src_factor, dual);
  d.dst_rgb = DstFactor(b.dst_factor, dual);
  d.src_alpha = SrcFactor(b.src_factor_alpha, dual);
  d.dst_alpha = DstFactor(b.dst_factor_alpha, dual);
  d.op_rgb = b.subtract ? EMUG_BO_REV_SUBTRACT : EMUG_BO_ADD;
  d.op_alpha = b.subtract_alpha ? EMUG_BO_REV_SUBTRACT : EMUG_BO_ADD;
  d.logic_op_enable = 0;  // bSupportsLogicOp = false: Dolphin emulates logic ops
  d.color_mask = (b.color_update ? 0x7u : 0u) | (b.alpha_update ? 0x8u : 0u);
  d.num_color_targets = 1 + config.framebuffer_state.additional_color_attachment_count;

  emug_pipeline* p = emug_pipeline_create2(GetDevice(), &d);
  if (!p)
    return nullptr;
  return std::make_unique<GalliumPipeline>(config, p);
}
}  // namespace Gallium
