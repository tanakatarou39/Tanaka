#!/usr/bin/env bash
# Add the Gallium video backend to a Dolphin source tree (idempotent).
# Usage: scripts/apply_dolphin_overlay.sh DOLPHIN_SRC
# Then configure Dolphin with:
#   -DENABLE_GALLIUM=ON -DEMUGALLIUM_INCLUDE_DIR=<repo>/include
#   -DEMUGALLIUM_LIBRARY=<mesa build>/src/gallium/targets/emugallium/libemugallium.so
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
src="${1:?dolphin source dir}"
[ -f "$src/Source/Core/VideoCommon/VideoBackendBase.cpp" ] || { echo "not a Dolphin tree: $src" >&2; exit 1; }
# Only touch a clone made by scripts/build_dolphin.sh (marker below), never a Dolphin
# checkout that holds other work.
[ -f "$src/.git/dolphin-gallium-managed" ] || {
  echo "error: $src was not cloned by scripts/build_dolphin.sh; use a separate clone" >&2; exit 1; }
cp -r "$here/dolphin-overlay/." "$src/"
python3 - "$src" <<'PY'
import sys, pathlib
src = pathlib.Path(sys.argv[1])
def edit(rel, marker, old, new):
    p = src / rel; t = p.read_text()
    if marker in t: return
    if old not in t: sys.exit(f"anchor not found in {rel}: {old!r}")
    p.write_text(t.replace(old, new, 1)); print("patched", rel)
edit("CMakeLists.txt", "ENABLE_GALLIUM",
     'option(ENABLE_VULKAN "Enables vulkan video backend" ON)\n',
     'option(ENABLE_VULKAN "Enables vulkan video backend" ON)\n'
     'option(ENABLE_GALLIUM "Enables the Gallium3D video backend (needs libemugallium)" OFF)\n')
edit("CMakeLists.txt", "HAS_GALLIUM",
     'if(ENABLE_VULKAN)\n  add_definitions(-DHAS_VULKAN)\n',
     'if(ENABLE_GALLIUM)\n  if(NOT EMUGALLIUM_INCLUDE_DIR OR NOT EMUGALLIUM_LIBRARY)\n'
     '    message(FATAL_ERROR "ENABLE_GALLIUM needs EMUGALLIUM_INCLUDE_DIR and EMUGALLIUM_LIBRARY")\n'
     '  endif()\n  add_definitions(-DHAS_GALLIUM)\nendif()\n\n'
     'if(ENABLE_VULKAN)\n  add_definitions(-DHAS_VULKAN)\n')
edit("CMakeLists.txt", "EMUGALLIUM_DLOPEN",
     '  if(NOT EMUGALLIUM_INCLUDE_DIR OR NOT EMUGALLIUM_LIBRARY)\n',
     '  if(NOT EMUGALLIUM_INCLUDE_DIR OR (NOT EMUGALLIUM_LIBRARY AND NOT EMUGALLIUM_DLOPEN))\n')
edit("Source/Core/VideoBackends/CMakeLists.txt", "Gallium",
     'if(ENABLE_VULKAN)\n  add_subdirectory(Vulkan)\nendif()\n',
     'if(ENABLE_VULKAN)\n  add_subdirectory(Vulkan)\nendif()\n\n'
     'if(ENABLE_GALLIUM)\n  add_subdirectory(Gallium)\nendif()\n')
edit("Source/Core/Core/CMakeLists.txt", "videogallium",
     'if(ENABLE_VULKAN)\n  target_link_libraries(core PUBLIC videovulkan)\nendif()\n',
     'if(ENABLE_VULKAN)\n  target_link_libraries(core PUBLIC videovulkan)\nendif()\n\n'
     'if(ENABLE_GALLIUM)\n  target_link_libraries(core PUBLIC videogallium)\nendif()\n')
edit("Source/Core/VideoCommon/VideoBackendBase.cpp", "Gallium",
     '#ifdef HAS_VULKAN\n#include "VideoBackends/Vulkan/VideoBackend.h"\n',
     '#ifdef HAS_GALLIUM\n#include "VideoBackends/Gallium/VideoBackend.h"\n#endif\n'
     '#ifdef HAS_VULKAN\n#include "VideoBackends/Vulkan/VideoBackend.h"\n')
edit("Source/Core/VideoCommon/VideoBackendBase.cpp", "Gallium::VideoBackend",
     '    backends.push_back(std::make_unique<Null::VideoBackend>());\n',
     '#ifdef HAS_GALLIUM\n    backends.push_back(std::make_unique<Gallium::VideoBackend>());\n#endif\n'
     '    backends.push_back(std::make_unique<Null::VideoBackend>());\n')
edit("Source/Core/VideoCommon/CMakeLists.txt", "EmugPerfLog",
     '  DriverDetails.cpp\n  DriverDetails.h\n',
     '  DriverDetails.cpp\n  DriverDetails.h\n  EmugPerfLog.cpp\n  EmugPerfLog.h\n')
edit("Source/Core/VideoCommon/VideoBackendBase.cpp", "EmugPerfLog.h",
     '#include "VideoCommon/VideoBackendBase.h"\n',
     '#include "VideoCommon/VideoBackendBase.h"\n#include "VideoCommon/EmugPerfLog.h"\n')
edit("Source/Core/VideoCommon/VideoBackendBase.cpp", "EmugPerfLog::Init",
     '  g_shader_cache->InitializeShaderCache();\n',
     '  g_shader_cache->InitializeShaderCache();\n  EmugPerfLog::Init();\n')
edit("Source/Core/VideoCommon/VideoBackendBase.cpp", "EmugPerfLog::Shutdown",
     'void VideoBackendBase::ShutdownShared()\n{\n',
     'void VideoBackendBase::ShutdownShared()\n{\n  EmugPerfLog::Shutdown();\n')
# Android (only when the tree has it): Gallium backend loaded at run time, enabled with
#   ./gradlew assembleDebug -Pemugallium.include=<repo>/include
gradle = src / "Source/Android/app/build.gradle.kts"
if gradle.exists():
    edit("Source/Android/app/build.gradle.kts", "emugallium.include",
         '                    "-DCMAKE_BUILD_TYPE=RelWithDebInfo"\n',
         '                    "-DCMAKE_BUILD_TYPE=RelWithDebInfo",\n'
         '                    // dolphin-gallium: -Pemugallium.include=<repo>/include adds the Gallium backend\n'
         '                    *((project.findProperty("emugallium.include") as String?)?.let {\n'
         '                        arrayOf("-DENABLE_GALLIUM=ON", "-DEMUGALLIUM_DLOPEN=ON", "-DEMUGALLIUM_INCLUDE_DIR=$it")\n'
         '                    } ?: emptyArray())\n')
arrays = src / "Source/Android/app/src/main/res/values/arrays.xml"
if arrays.exists():
    edit("Source/Android/app/src/main/res/values/arrays.xml", "Gallium3D (experimental)",
         '        <item>@string/backend_null</item>\n    </string-array>\n    <string-array name="videoBackendValues">\n',
         '        <item>@string/backend_null</item>\n        <item>Gallium3D (experimental)</item>\n    </string-array>\n'
         '    <string-array name="videoBackendValues">\n')
    edit("Source/Android/app/src/main/res/values/arrays.xml", "<item>Gallium</item>",
         '        <item>Null</item>\n    </string-array>\n',
         '        <item>Null</item>\n        <item>Gallium</item>\n    </string-array>\n')

PY
echo "overlay applied to $src"
