// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Minimal per-frame timing log used to compare video backends (dolphin-gallium fork).
// Enabled with the environment variable DOLPHIN_PERF_LOG (=1 logs to the Dolphin log,
// =<path> also writes one CSV line per frame). Works the same for every backend.

#pragma once

namespace EmugPerfLog
{
void Init();
void Shutdown();
}  // namespace EmugPerfLog
