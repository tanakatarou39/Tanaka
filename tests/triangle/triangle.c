/*
 * Milestones 2-4 smoke test: Gallium device init, SPIR-V -> NIR shaders,
 * one coloured triangle, readback, pixel checks, and a draw-submission
 * microbenchmark. Uses only emugallium.h (no Mesa headers, no GL, no Vulkan).
 *
 * Usage: triangle [--driver NAME] [--out file.ppm] [--shaders DIR]
 *                 [--bench-draws N] [--json file]
 *   NAME: "" (auto: hardware first), hw, llvmpipe, softpipe
 * Exit code 0 = all checks passed.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "emugallium.h"

#define W 256
#define H 256

static double now_ms(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static uint32_t *load_spv(const char *path, size_t *words)
{
   FILE *f = fopen(path, "rb");
   if (!f)
      return NULL;
   fseek(f, 0, SEEK_END);
   long n = ftell(f);
   fseek(f, 0, SEEK_SET);
   uint32_t *buf = malloc((size_t)n);
   if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
      fclose(f);
      free(buf);
      return NULL;
   }
   fclose(f);
   *words = (size_t)n / 4;
   return buf;
}

static int write_ppm(const char *path, const uint8_t *rgba)
{
   FILE *f = fopen(path, "wb");
   if (!f)
      return -1;
   fprintf(f, "P6\n%d %d\n255\n", W, H);
   for (int i = 0; i < W * H; i++)
      fwrite(rgba + i * 4, 1, 3, f);
   fclose(f);
   return 0;
}

struct check {
   const char *name;
   int x, y;
   int want; /* 0=r 1=g 2=b dominant, 3 = background */
};

int main(int argc, char **argv)
{
   const char *driver = "";
   const char *out = "triangle.ppm";
   const char *dir = ".";
   const char *json = NULL;
   int bench = 20000;
   for (int i = 1; i < argc; i++) {
      if (!strcmp(argv[i], "--driver") && i + 1 < argc) driver = argv[++i];
      else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
      else if (!strcmp(argv[i], "--shaders") && i + 1 < argc) dir = argv[++i];
      else if (!strcmp(argv[i], "--bench-draws") && i + 1 < argc) bench = atoi(argv[++i]);
      else if (!strcmp(argv[i], "--json") && i + 1 < argc) json = argv[++i];
   }

   int fails = 0;
   double t0 = now_ms();
   emug_device *dev = emug_device_create(driver);
   double t_init = now_ms() - t0;
   if (!dev) {
      fprintf(stderr, "FAIL: emug_device_create(\"%s\")\n", driver);
      return 2;
   }
   emug_device_info info;
   emug_device_get_info(dev, &info);
   printf("device: %s | vendor: %s | software: %d | io_intrinsics: %d | init %.1f ms\n",
          info.driver_name, info.vendor, info.is_software, info.io_lowered, t_init);

   char p[1024];
   size_t vw = 0, fw = 0;
   snprintf(p, sizeof(p), "%s/triangle.vert.spv", dir);
   uint32_t *vspv = load_spv(p, &vw);
   snprintf(p, sizeof(p), "%s/triangle.frag.spv", dir);
   uint32_t *fspv = load_spv(p, &fw);
   if (!vspv || !fspv) {
      fprintf(stderr, "FAIL: cannot read SPIR-V from %s\n", dir);
      return 2;
   }

   char *log = NULL;
   t0 = now_ms();
   emug_shader *vs = emug_shader_create_spirv(dev, EMUG_STAGE_VERTEX, vspv, vw, "main", &log);
   if (log) { fprintf(stderr, "vs log: %s\n", log); emug_free(log); log = NULL; }
   emug_shader *fs = emug_shader_create_spirv(dev, EMUG_STAGE_FRAGMENT, fspv, fw, "main", &log);
   if (log) { fprintf(stderr, "fs log: %s\n", log); emug_free(log); log = NULL; }
   double t_shader = now_ms() - t0;
   if (!vs || !fs) {
      fprintf(stderr, "FAIL: shader creation\n");
      return 2;
   }
   printf("shaders (SPIR-V -> NIR -> CSO, 2 stages): %.2f ms\n", t_shader);

   /* pos.xy, color.rgba */
   const float verts[] = {
       0.0f, -0.8f, 1, 0, 0, 1, /* top: red (Vulkan NDC: y=-1 is the top) */
      -0.8f,  0.8f, 0, 1, 0, 1, /* bottom-left: green */
       0.8f,  0.8f, 0, 0, 1, 1, /* bottom-right: blue */
   };
   emug_buffer *vb = emug_buffer_create(dev, EMUG_BUFFER_VERTEX, sizeof(verts), verts);
   const float vs_ubo[4] = {0, 0, 1, 1};
   const float ps_ubo[4] = {1, 1, 1, 1};
   emug_buffer *vub = emug_buffer_create(dev, EMUG_BUFFER_UNIFORM, 16, vs_ubo);
   emug_buffer *pub = emug_buffer_create(dev, EMUG_BUFFER_UNIFORM, 16, ps_ubo);

   const emug_vertex_attrib attrs[] = {
      {0, 0, EMUG_VFMT_FLOAT2},
      {1, 8, EMUG_VFMT_FLOAT4},
   };
   emug_pipeline_desc pd = {vs, fs, attrs, 2, 6 * sizeof(float)};
   emug_pipeline *pipe = emug_pipeline_create(dev, &pd);
   emug_texture *rt = emug_texture_create_rt(dev, W, H);
   if (!vb || !vub || !pub || !pipe || !rt) {
      fprintf(stderr, "FAIL: resource creation\n");
      return 2;
   }

   const float clear[4] = {0.1f, 0.1f, 0.1f, 1.0f};
   t0 = now_ms();
   emug_cmd_begin_pass(dev, rt, clear);
   emug_cmd_set_pipeline(dev, pipe);
   emug_cmd_set_vertex_buffer(dev, vb, 0);
   emug_cmd_set_uniform_buffer(dev, EMUG_STAGE_VERTEX, 1, vub, 0, 16);
   emug_cmd_set_uniform_buffer(dev, EMUG_STAGE_FRAGMENT, 0, pub, 0, 16);
   emug_cmd_draw(dev, 0, 3);
   emug_flush(dev, 1);
   double t_first = now_ms() - t0;

   uint8_t *px = malloc(W * H * 4);
   if (emug_texture_read_rgba8(dev, rt, px, W * 4)) {
      fprintf(stderr, "FAIL: readback\n");
      return 2;
   }
   write_ppm(out, px);
   printf("first frame (incl. first-draw JIT on llvmpipe): %.2f ms -> %s\n", t_first, out);

   const struct check checks[] = {
      {"top is red", 128, 40, 0},
      {"bottom-left is green", 50, 220, 1},
      {"bottom-right is blue", 205, 220, 2},
      {"corner is background", 5, 5, 3},
      {"center is inside", 128, 150, -1},
   };
   for (unsigned i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
      const uint8_t *c = px + (checks[i].y * W + checks[i].x) * 4;
      int ok;
      if (checks[i].want == 3)
         ok = abs(c[0] - 26) <= 1 && abs(c[1] - 26) <= 1 && abs(c[2] - 26) <= 1;
      else if (checks[i].want == -1)
         ok = !(abs(c[0] - 26) <= 1 && abs(c[1] - 26) <= 1 && abs(c[2] - 26) <= 1);
      else {
         int w = checks[i].want;
         ok = c[w] > 100 && c[w] > c[(w + 1) % 3] + 40 && c[w] > c[(w + 2) % 3] + 40;
      }
      printf("  %-24s (%3d,%3d) rgba=(%3d,%3d,%3d,%3d) %s\n", checks[i].name, checks[i].x,
             checks[i].y, c[0], c[1], c[2], c[3], ok ? "ok" : "FAIL");
      fails += !ok;
   }

   /* Microbenchmark: many tiny draws, each with a uniform update, like an
    * emulator issuing many small batches. Measures CPU submission cost
    * (all frontend + driver work on the calling thread) and total time. */
   double sub_ms = 0, total_ms = 0;
   if (bench > 0) {
      emug_buffer *ub = emug_buffer_create(dev, EMUG_BUFFER_UNIFORM, 16 * 256, NULL);
      emug_cmd_begin_pass(dev, rt, clear);
      emug_cmd_set_pipeline(dev, pipe);
      emug_cmd_set_vertex_buffer(dev, vb, 0);
      emug_cmd_set_uniform_buffer(dev, EMUG_STAGE_FRAGMENT, 0, pub, 0, 16);
      float u[256][4];
      for (int i = 0; i < 256; i++) {
         u[i][0] = ((i % 16) / 8.0f) - 0.94f;
         u[i][1] = ((i / 16) / 8.0f) - 0.94f;
         u[i][2] = 0.05f;
         u[i][3] = 0.05f;
      }
      emug_buffer_write(dev, ub, 0, sizeof(u), u);
      emug_flush(dev, 1);
      t0 = now_ms();
      for (int i = 0; i < bench; i++) {
         emug_cmd_set_uniform_buffer(dev, EMUG_STAGE_VERTEX, 1, ub, (i % 256) * 16, 16);
         emug_cmd_draw(dev, 0, 3);
      }
      sub_ms = now_ms() - t0;
      emug_flush(dev, 1);
      total_ms = now_ms() - t0;
      printf("bench: %d draws | submit %.1f ms (%.2f us/draw) | submit+finish %.1f ms\n", bench,
             sub_ms, sub_ms * 1000.0 / bench, total_ms);
      emug_buffer_destroy(dev, ub);
   }

   if (json) {
      FILE *f = fopen(json, "w");
      if (f) {
         fprintf(f,
                 "{\"driver\":\"%s\",\"software\":%d,\"init_ms\":%.3f,\"shader_ms\":%.3f,"
                 "\"first_frame_ms\":%.3f,\"bench_draws\":%d,\"submit_ms\":%.3f,"
                 "\"total_ms\":%.3f,\"checks_failed\":%d}\n",
                 info.driver_name, info.is_software, t_init, t_shader, t_first, bench, sub_ms,
                 total_ms, fails);
         fclose(f);
      }
   }

   emug_texture_destroy(dev, rt);
   emug_pipeline_destroy(dev, pipe);
   emug_shader_destroy(dev, vs);
   emug_shader_destroy(dev, fs);
   emug_buffer_destroy(dev, vb);
   emug_buffer_destroy(dev, vub);
   emug_buffer_destroy(dev, pub);
   emug_device_destroy(dev);
   free(px);
   free(vspv);
   free(fspv);
   printf("%s (%d check(s) failed)\n", fails ? "FAIL" : "PASS", fails);
   return fails ? 1 : 0;
}
