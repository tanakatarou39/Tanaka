// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Loads libemugallium at run time (Android). With EMUGALLIUM_DLOPEN the emug_* functions
// in EmugLoader.c forward to the library; call emug_loader_open() before any of them.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// 1 when the library was found and has the expected API version.
int emug_loader_open(const char* path);
const char* emug_loader_error(void);

#ifdef __cplusplus
}
#endif
