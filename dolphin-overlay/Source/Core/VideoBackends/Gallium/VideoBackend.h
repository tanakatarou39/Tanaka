// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Gallium3D backend: renders through Mesa's Gallium drivers directly (libemugallium),
// without going through OpenGL or Vulkan.

#pragma once

#include <string>

#include "VideoCommon/VideoBackendBase.h"

struct emug_device;

namespace Gallium
{
// The device is created in Initialize() and destroyed in Shutdown().
emug_device* GetDevice();

class VideoBackend final : public VideoBackendBase
{
public:
  bool Initialize(const WindowSystemInfo& wsi) override;
  void Shutdown() override;

  std::string GetConfigName() const override { return CONFIG_NAME; }
  std::string GetDisplayName() const override;
  void InitBackendInfo(const WindowSystemInfo& wsi) override;

  static constexpr const char* CONFIG_NAME = "Gallium";
};
}  // namespace Gallium
