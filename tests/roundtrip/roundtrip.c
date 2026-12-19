/*
 * Checks the emugallium v2 paths that Dolphin's frame presentation and EFB copies use,
 * one at a time, so a driver that shows a black frame can be narrowed down:
 *   1 clear (whole and scissored) + download of a 2D-array render target
 *   2 upload + download of a sampled texture
 *   3 vertex-less full-screen draw that samples texture 1 into another target
 *   4 the same draw sampling the uploaded texture (2)
 * Usage: roundtrip --driver NAME --shaders DIR
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "emugallium.h"

#define W 64
#define H 64

static uint32_t *load_spv(const char *dir, const char *name, size_t *words)
{
  char path[1024];
  snprintf(path, sizeof(path), "%s/%s", dir, name);
  FILE *f = fopen(path, "rb");
  if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint32_t *buf = malloc(n);
  if (fread(buf, 1, n, f) != (size_t)n) { fprintf(stderr, "short read %s\n", path); exit(2); }
  fclose(f);
  *words = n / 4;
  return buf;
}

static int failures;

static int near(uint8_t a, uint8_t b) { return a > b ? a - b <= 2 : b - a <= 2; }

/* Expected: rgba per pixel from fn. Reports the first mismatch. */
static void check(const char *name, const uint8_t *img, void (*fn)(int, int, uint8_t *))
{
  int bad = 0, fx = -1, fy = -1;
  uint8_t want[4], got[4];
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t e[4];
      fn(x, y, e);
      const uint8_t *p = img + (y * W + x) * 4;
      if (!near(p[0], e[0]) || !near(p[1], e[1]) || !near(p[2], e[2]) || !near(p[3], e[3])) {
        if (!bad) { fx = x; fy = y; memcpy(want, e, 4); memcpy(got, p, 4); }
        bad++;
      }
    }
  if (bad) {
    failures++;
    printf("FAIL %-34s %d/%d pixels wrong; first (%d,%d) want %d,%d,%d,%d got %d,%d,%d,%d\n",
           name, bad, W * H, fx, fy, want[0], want[1], want[2], want[3], got[0], got[1], got[2],
           got[3]);
  } else {
    printf("PASS %s\n", name);
  }
}

/* Test 1 pattern: red everywhere, green in [16,48) x [8,24). */
static void pat_clear(int x, int y, uint8_t *o)
{
  int in = x >= 16 && x < 48 && y >= 8 && y < 24;
  o[0] = in ? 0 : 255; o[1] = in ? 255 : 0; o[2] = 0; o[3] = 255;
}
static void pat_grad(int x, int y, uint8_t *o)
{
  o[0] = (uint8_t)(x * 4); o[1] = (uint8_t)(y * 4); o[2] = 128; o[3] = 255;
}

int main(int argc, char **argv)
{
  const char *driver = NULL, *dir = ".";
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--driver") && i + 1 < argc) driver = argv[++i];
    else if (!strcmp(argv[i], "--shaders") && i + 1 < argc) dir = argv[++i];
  }
  emug_device *dev = emug_device_create(driver);
  if (!dev) { printf("FAIL device\n"); return 2; }
  emug_device_info info;
  emug_device_get_info(dev, &info);
  printf("device: %s | software: %d\n", info.driver_name, info.is_software);

  uint8_t *img = malloc(W * H * 4);
  emug_texture_desc d = {W, H, 1, 1, 1, EMUG_FORMAT_RGBA8, EMUG_TEX_SAMPLED | EMUG_TEX_RENDER_TARGET};
  emug_texture *a = emug_texture_create2(dev, &d);
  emug_texture *b = emug_texture_create2(dev, &d);
  emug_texture_desc du = {W, H, 1, 1, 1, EMUG_FORMAT_RGBA8, EMUG_TEX_SAMPLED};
  emug_texture *u = emug_texture_create2(dev, &du);
  emug_framebuffer *fa = emug_framebuffer_create(dev, &a, 1, NULL);
  emug_framebuffer *fb = emug_framebuffer_create(dev, &b, 1, NULL);
  if (!a || !b || !u || !fa || !fb) { printf("FAIL create\n"); return 2; }

  /* 1: clears */
  const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1};
  const int32_t rect[4] = {16, 8, 32, 16};
  emug_cmd_set_framebuffer(dev, fa);
  emug_cmd_clear(dev, NULL, EMUG_CLEAR_COLOR, red, 0.0);
  emug_cmd_clear(dev, rect, EMUG_CLEAR_COLOR, green, 0.0);
  emug_flush(dev, 1);
  memset(img, 0x55, W * H * 4);
  emug_texture_download(dev, a, 0, 0, 0, 0, W, H, img, W * 4);
  check("1 clear + scissored clear", img, pat_clear);

  /* 2: upload / download */
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      pat_grad(x, y, img + (y * W + x) * 4);
  emug_texture_upload(dev, u, 0, 0, 0, 0, W, H, img, W * 4);
  memset(img, 0x55, W * H * 4);
  emug_texture_download(dev, u, 0, 0, 0, 0, W, H, img, W * 4);
  check("2 upload + download", img, pat_grad);

  /* 3/4: sampling draws */
  size_t vn, fn;
  uint32_t *vs_code = load_spv(dir, "fullscreen.vert.spv", &vn);
  uint32_t *fs_code = load_spv(dir, "sample.frag.spv", &fn);
  char *log = NULL;
  emug_shader *vs = emug_shader_create_spirv(dev, EMUG_STAGE_VERTEX, vs_code, vn, "main", &log);
  if (log) { printf("vs log: %s\n", log); emug_free(log); log = NULL; }
  emug_shader *fs = emug_shader_create_spirv(dev, EMUG_STAGE_FRAGMENT, fs_code, fn, "main", &log);
  if (log) { printf("fs log: %s\n", log); emug_free(log); log = NULL; }
  if (!vs || !fs) { printf("FAIL shader\n"); return 2; }

  emug_pipeline_desc2 pd;
  memset(&pd, 0, sizeof(pd));
  pd.vs = vs; pd.fs = fs;
  pd.primitive = EMUG_PRIM_TRIANGLES;
  pd.cull = EMUG_CULL_NONE;
  pd.depth_func = EMUG_CMP_ALWAYS;
  pd.color_mask = 0xf;
  pd.num_color_targets = 1;
  emug_pipeline *pipe = emug_pipeline_create2(dev, &pd);
  emug_sampler_desc sd;
  memset(&sd, 0, sizeof(sd));
  sd.min_filter = sd.mag_filter = sd.mip_filter = EMUG_FILTER_NEAREST;
  sd.max_lod = 0.0f;
  const float tint[4] = {1, 1, 1, 1};

  for (int pass = 0; pass < 2; pass++) {
    emug_cmd_set_framebuffer(dev, fb);
    emug_cmd_clear(dev, NULL, EMUG_CLEAR_COLOR, (const float[4]){0, 0, 1, 1}, 0.0);
    emug_cmd_set_viewport(dev, 0, 0, W, H, 0.0f, 1.0f);
    emug_cmd_set_scissor(dev, 0, 0, W, H);
    emug_cmd_set_pipeline(dev, pipe);
    emug_cmd_set_uniform_data(dev, EMUG_STAGE_FRAGMENT, 1, tint, sizeof(tint));
    emug_cmd_set_texture(dev, 0, pass == 0 ? a : u);
    emug_cmd_set_sampler(dev, 0, &sd);
    emug_cmd_set_vertex_data(dev, NULL, 0, 0);
    emug_cmd_draw(dev, 0, 3);
    emug_flush(dev, 1);
    memset(img, 0x55, W * H * 4);
    emug_texture_download(dev, b, 0, 0, 0, 0, W, H, img, W * 4);
    check(pass == 0 ? "3 draw sampling a render target" : "4 draw sampling an uploaded texture",
          img, pass == 0 ? pat_clear : pat_grad);
    emug_cmd_set_texture(dev, 0, NULL);
  }

  emug_pipeline_destroy(dev, pipe);
  emug_shader_destroy(dev, vs);
  emug_shader_destroy(dev, fs);
  emug_framebuffer_destroy(dev, fa);
  emug_framebuffer_destroy(dev, fb);
  emug_texture_destroy(dev, a);
  emug_texture_destroy(dev, b);
  emug_texture_destroy(dev, u);
  emug_device_destroy(dev);
  printf("%s (%d failed)\n", failures ? "FAIL" : "PASS", failures);
  return failures ? 1 : 0;
}
