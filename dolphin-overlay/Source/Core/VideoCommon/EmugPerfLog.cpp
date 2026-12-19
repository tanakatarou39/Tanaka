// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "VideoCommon/EmugPerfLog.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

#include "Common/HookableEvent.h"
#include "Common/Logging/Log.h"
#include "VideoCommon/VideoBackendBase.h"
#include "VideoCommon/VideoEvents.h"

namespace EmugPerfLog
{
namespace
{
// Frames before this are shader compilation and cache warm-up; they are logged but not
// counted in the summary.
constexpr double WARMUP_SECONDS = 2.0;

Common::EventHook s_hook;
FILE* s_csv = nullptr;
bool s_active = false;
double s_start_wall = 0, s_last_wall = 0, s_last_cpu = 0;
double s_sum_start_wall = -1, s_sum_start_cpu = 0, s_sum_start_proc = 0, s_last_proc = 0;
unsigned long s_frames = 0, s_sum_frames = 0;
double s_sec_wall = 0, s_sec_cpu = 0;
unsigned long s_sec_frames = 0;
double s_max_frame_ms = 0;

double WallSeconds()
{
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// CPU time of the thread that runs the GPU emulation (the after_frame_event fires there).
double ThreadCpuSeconds()
{
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// CPU time of the whole process: includes driver worker threads (Vulkan submission thread,
// u_threaded_context, llvmpipe rasterizer threads), which thread time alone would miss.
double ProcessCpuSeconds()
{
  timespec ts{};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
}

void OnFrame()
{
  const double wall = WallSeconds();
  const double cpu = ThreadCpuSeconds();
  const double proc = ProcessCpuSeconds();
  if (s_frames == 0)
  {
    s_start_wall = s_last_wall = s_sec_wall = wall;
    s_last_cpu = s_sec_cpu = cpu;
  }
  const double frame_ms = (wall - s_last_wall) * 1000.0;
  const double cpu_ms = (cpu - s_last_cpu) * 1000.0;
  s_frames++;
  if (s_csv)
    std::fprintf(s_csv, "%lu,%.4f,%.4f,%.4f\n", s_frames, wall - s_start_wall, frame_ms, cpu_ms);

  if (wall - s_start_wall >= WARMUP_SECONDS)
  {
    if (s_sum_start_wall < 0)
    {
      s_sum_start_wall = wall;
      s_sum_start_cpu = cpu;
      s_sum_start_proc = proc;
    }
    else
    {
      s_sum_frames++;
      if (frame_ms > s_max_frame_ms)
        s_max_frame_ms = frame_ms;
    }
  }

  s_sec_frames++;
  if (wall - s_sec_wall >= 1.0)
  {
    NOTICE_LOG_FMT(VIDEO, "perf: {} {:.0f} frames/s, thread CPU {:.3f} ms/frame",
                   g_video_backend ? g_video_backend->GetConfigName() : "?",
                   s_sec_frames / (wall - s_sec_wall),
                   (cpu - s_sec_cpu) * 1000.0 / s_sec_frames);
    s_sec_wall = wall;
    s_sec_cpu = cpu;
    s_sec_frames = 0;
  }
  s_last_wall = wall;
  s_last_cpu = cpu;
  s_last_proc = proc;
}
}  // namespace

const char* GetOption(const char* name)
{
  if (const char* env = std::getenv(name))
    return env;
#ifdef __ANDROID__
  // EMUG_X -> debug.mesa.emug.x (Mesa's os_get_option convention), others -> debug.x.
  std::string key = std::strncmp(name, "EMUG_", 5) == 0 ? "debug.mesa." : "debug.";
  for (const char* c = name; *c; ++c)
    key += *c == '_' ? '.' : static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
  static thread_local char value[PROP_VALUE_MAX];
  if (__system_property_get(key.c_str(), value) > 0)
    return value;
#endif
  return nullptr;
}

void Init()
{
  const char* env = GetOption("DOLPHIN_PERF_LOG");
  if (!env || !env[0] || !std::strcmp(env, "0"))
    return;
  s_active = true;
  s_frames = s_sum_frames = s_sec_frames = 0;
  s_sum_start_wall = -1;
  s_max_frame_ms = 0;
  if (std::strcmp(env, "1") != 0)
  {
    s_csv = std::fopen(env, "w");
    if (s_csv)
      std::fprintf(s_csv, "frame,t_s,frame_ms,thread_cpu_ms\n");
  }
  s_hook = GetVideoEvents().after_frame_event.Register([](Core::System&) { OnFrame(); });
}

void Shutdown()
{
  if (!s_active)
    return;
  s_hook.reset();
  if (s_sum_frames > 0)
  {
    const double wall = s_last_wall - s_sum_start_wall;
    const double cpu = s_last_cpu - s_sum_start_cpu;
    const double proc = s_last_proc - s_sum_start_proc;
    NOTICE_LOG_FMT(VIDEO,
                   "perf-summary: backend={} frames={} wall_s={:.3f} fps={:.1f} "
                   "thread_cpu_ms_per_frame={:.4f} process_cpu_ms_per_frame={:.4f} "
                   "wall_ms_per_frame={:.4f} max_frame_ms={:.3f}",
                   g_video_backend ? g_video_backend->GetConfigName() : "?", s_sum_frames, wall,
                   s_sum_frames / wall, cpu * 1000.0 / s_sum_frames, proc * 1000.0 / s_sum_frames,
                   wall * 1000.0 / s_sum_frames, s_max_frame_ms);
    std::fprintf(stderr,
                 "perf-summary: backend=%s frames=%lu wall_s=%.3f fps=%.1f "
                 "thread_cpu_ms_per_frame=%.4f process_cpu_ms_per_frame=%.4f wall_ms_per_frame=%.4f "
                 "max_frame_ms=%.3f\n",
                 g_video_backend ? g_video_backend->GetConfigName().c_str() : "?", s_sum_frames,
                 wall, s_sum_frames / wall, cpu * 1000.0 / s_sum_frames,
                 proc * 1000.0 / s_sum_frames, wall * 1000.0 / s_sum_frames, s_max_frame_ms);
  }
  if (s_csv)
  {
    std::fclose(s_csv);
    s_csv = nullptr;
  }
  s_active = false;
}
}  // namespace EmugPerfLog
