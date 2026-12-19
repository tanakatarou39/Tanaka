// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Minimal per-frame timing log used to compare video backends (dolphin-gallium fork).
// Enabled with the environment variable DOLPHIN_PERF_LOG (=1 logs to the Dolphin log,
// =<path> also writes one CSV line per frame). Works the same for every backend.
//
// Android apps get no environment variables, so GetOption() also reads system properties
// set with adb: DOLPHIN_PERF_LOG -> debug.dolphin.perf.log, EMUG_STREAMS ->
// debug.mesa.emug.streams (the same names Mesa uses for libemugallium's own options).

#pragma once

namespace EmugPerfLog
{
void Init();
void Shutdown();
// getenv(), with the Android system property fallback described above.
const char* GetOption(const char* name);
}  // namespace EmugPerfLog
