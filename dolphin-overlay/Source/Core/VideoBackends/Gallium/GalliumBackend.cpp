// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoBackends/Gallium/VideoBackend.h"

#include <cstdlib>
#include <string>

#include <emugallium.h>

#ifdef EMUGALLIUM_DLOPEN
#include "VideoBackends/Gallium/EmugLoader.h"
#endif

#include "Common/Logging/Log.h"
#include "Common/MsgHandler.h"

#include "VideoBackends/Gallium/GalliumGfx.h"
// Not implemented yet: occlusion queries and bounding box (both report "unsupported").
#include "VideoBackends/Null/NullBoundingBox.h"
#include "VideoBackends/Null/PerfQuery.h"

#include "VideoCommon/EmugPerfLog.h"
#include "VideoCommon/VideoCommon.h"
#include "VideoCommon/VideoConfig.h"

namespace Gallium
{
static emug_device* s_device = nullptr;

emug_device* GetDevice()
{
  return s_device;
}

void VideoBackend::InitBackendInfo(const WindowSystemInfo& wsi)
{
  // Shaders are the Vulkan flavour of Dolphin's GLSL, compiled to SPIR-V, so the shader
  // generators run with APIType::Vulkan. Features start off and are turned on one by one
  // as their Gallium path is implemented and checked against the Vulkan backend.
  g_backend_info.api_type = APIType::Vulkan;
  g_backend_info.MaxTextureSize = 16384;
  g_backend_info.bUsesLowerLeftOrigin = false;
  g_backend_info.bSupportsExclusiveFullscreen = false;
  g_backend_info.bSupportsDualSourceBlend = false;
  g_backend_info.bSupportsPrimitiveRestart = true;
  g_backend_info.bSupportsGeometryShaders = false;
  g_backend_info.bSupportsComputeShaders = false;
  g_backend_info.bSupports3DVision = false;
  g_backend_info.bSupportsEarlyZ = true;
  g_backend_info.bSupportsBindingLayout = false;
  g_backend_info.bSupportsBBox = false;
  g_backend_info.bSupportsFragmentStoresAndAtomics = false;
  g_backend_info.bSupportsGSInstancing = false;
  g_backend_info.bSupportsPostProcessing = false;
  g_backend_info.bSupportsPaletteConversion = false;
  g_backend_info.bSupportsClipControl = true;
  g_backend_info.bSupportsSSAA = false;
  g_backend_info.bSupportsDepthClamp = false;
  g_backend_info.bSupportsReversedDepthRange = true;
  g_backend_info.bSupportsMultithreading = false;
  g_backend_info.bSupportsGPUTextureDecoding = false;
  g_backend_info.bSupportsST3CTextures = false;
  g_backend_info.bSupportsBPTCTextures = false;
  g_backend_info.bSupportsFramebufferFetch = false;
  g_backend_info.bSupportsBackgroundCompiling = false;
  g_backend_info.bSupportsLogicOp = false;
  g_backend_info.bSupportsLargePoints = false;
  g_backend_info.bSupportsDepthReadback = false;
  g_backend_info.bSupportsPartialDepthCopies = true;
  g_backend_info.bSupportsShaderBinaries = false;
  g_backend_info.bSupportsPipelineCacheData = false;
  g_backend_info.bSupportsBitfield = true;
  g_backend_info.bSupportsDynamicSamplerIndexing = false;
  g_backend_info.bSupportsCopyToVram = true;
  g_backend_info.bSupportsCoarseDerivatives = true;
  g_backend_info.bSupportsTextureQueryLevels = true;
  g_backend_info.bSupportsLodBiasInSampler = true;
  g_backend_info.bSupportsSettingObjectNames = false;
  g_backend_info.bSupportsPartialMultisampleResolve = true;
  g_backend_info.bSupportsDynamicVertexLoader = false;
  g_backend_info.bSupportsVSLinePointExpand = false;
  g_backend_info.bSupportsHDROutput = false;
  g_backend_info.bSupportsUnrestrictedDepthRange = false;
  g_backend_info.Adapters.clear();
  g_backend_info.AAModes = {1};
}

bool VideoBackend::Initialize(const WindowSystemInfo& wsi)
{
#ifdef EMUGALLIUM_DLOPEN
  // Android: the library is optional and loaded at run time (see EmugLoader.h).
  const char* lib_path = EmugPerfLog::GetOption("EMUGALLIUM_PATH");
  if (!lib_path)
    lib_path = EMUGALLIUM_DLOPEN_NAME;
  if (!emug_loader_open(lib_path))
  {
    const char* err = emug_loader_error();
    PanicAlertFmt("Gallium: could not load {} ({})", lib_path, err ? err : "API version mismatch");
    return false;
  }
#endif
  if (emug_get_api_version() != EMUG_API_VERSION)
  {
    PanicAlertFmt("libemugallium API version {} does not match the expected {}",
                  emug_get_api_version(), EMUG_API_VERSION);
    return false;
  }

  // EMUG_DRIVER: unset = GPU first (KGSL first on Android) then software, "hw", "kgsl",
  // "llvmpipe" or "softpipe". EMUG_FD_DEBUG: freedreno debug flags, e.g. "sysmem".
  // GetOption may return a shared buffer on Android, so keep copies.
  const char* driver_opt = EmugPerfLog::GetOption("EMUG_DRIVER");
  const std::string driver_s = driver_opt ? driver_opt : "";
  const char* debug_opt = EmugPerfLog::GetOption("EMUG_FD_DEBUG");
  const std::string debug_s = debug_opt ? debug_opt : "";
  const char* driver = driver_opt ? driver_s.c_str() : nullptr;
  emug_device_options options{};
  options.driver = driver;
  options.fd = -1;
  options.debug = debug_opt ? debug_s.c_str() : nullptr;
  s_device = emug_device_create2(&options);
  if (!s_device)
  {
    PanicAlertFmt("Gallium: could not open a Gallium device (driver '{}')",
                  driver ? driver : "auto");
    return false;
  }

  emug_device_info info{};
  emug_device_get_info(s_device, &info);
  NOTICE_LOG_FMT(VIDEO, "Gallium: device '{}' vendor '{}' software={} io_intrinsics={} kmd={}",
                 info.driver_name ? info.driver_name : "?", info.vendor ? info.vendor : "?",
                 info.is_software, info.io_lowered, info.kmd ? info.kmd : "?");

  if (!InitializeShared(std::make_unique<GalliumGfx>(), std::make_unique<GalliumVertexManager>(),
                        std::make_unique<Null::PerfQuery>(),
                        std::make_unique<Null::NullBoundingBox>()))
  {
    emug_device_destroy(s_device);
    s_device = nullptr;
    return false;
  }
  return true;
}

void VideoBackend::Shutdown()
{
  ShutdownShared();
  if (s_device)
  {
    emug_device_destroy(s_device);
    s_device = nullptr;
  }
  NOTICE_LOG_FMT(VIDEO, "Gallium: shut down");
}

std::string VideoBackend::GetDisplayName() const
{
  return "Gallium3D";
}
}  // namespace Gallium
