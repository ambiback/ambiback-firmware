// Host test for tvdetect.cpp with rendered scenes:
//   g++ -O2 -fsanitize=address,undefined -o tvdetect_test tests/tvdetect_test.cpp tvdetect.cpp && ./tvdetect_test
#include "../tvdetect.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <vector>

struct pt { float x, y; };
struct scene {
  const char* name;
  int w, h;
  pt c[4];              // TL, TR, BL, BR in percent
  float light;          // glow brightness
  float noise;          // sensor noise per frame
  float video;          // brightness change of the TV picture between frames
  int frames;
  float reflect;        // reflections of the glow inside the TV area
  int dark;             // side without LEDs, -1 = none
  bool mirror;
  bool stripes;         // wall with strong vertical pattern
  int expect;
  float tol;            // allowed error in percent points
};

static float rnd() { return rand() / (float)RAND_MAX * 2 - 1; }
static bool inside(const pt* q, float x, float y) {
  const pt* o[4] = { &q[0], &q[1], &q[3], &q[2] };
  for (int i = 0; i < 4; i++) {
    const pt *a = o[i], *b = o[(i + 1) % 4];
    if ((b->x - a->x) * (y - a->y) - (b->y - a->y) * (x - a->x) < 0) return false;
  }
  return true;
}
static float dist(pt a, pt b, float x, float y) {
  float dx = b.x - a.x, dy = b.y - a.y, t = ((x - a.x) * dx + (y - a.y) * dy) / (dx * dx + dy * dy);
  t = t < 0 ? 0 : (t > 1 ? 1 : t);
  return hypotf(x - a.x - t * dx, y - a.y - t * dy);
}

// JPEG and lens blur: box filter, twice
static void blur(std::vector<int16_t>& d, int w, int h) {
  for (int n = 0; n < 2; n++) {
    std::vector<int16_t> o(d);
    for (int y = 1; y < h - 1; y++)
      for (int x = 1; x < w - 1; x++) {
        int sum = 0;
        for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) sum += o[(y + j) * w + x + i];
        d[y * w + x] = (int16_t)(sum / 9);
      }
  }
}

static void render(const scene& s, int side, std::vector<int16_t>& d) {
  pt q[4];
  for (int i = 0; i < 4; i++) q[i] = { s.c[i].x * s.w / 100, s.c[i].y * s.h / 100 };
  const int ends[4][2] = { {0, 1}, {1, 3}, {2, 3}, {0, 2} };
  int phys = side;
  if (s.mirror) phys = (side == TV_LEFT ? TV_RIGHT : (side == TV_RIGHT ? TV_LEFT : side));
  for (int f = 0; f < s.frames; f++) {
    float vid = rnd() * s.video;
    for (int y = 0; y < s.h; y++)
      for (int x = 0; x < s.w; x++) {
        float v = 0;
        bool in = inside(q, x + .5f, y + .5f);
        if (phys != s.dark) {
          // vignetting of the lens
          float vx = (x - s.w / 2.f) / s.w, vy = (y - s.h / 2.f) / s.h;
          float g = s.light * (1 - 0.8f * (vx * vx + vy * vy)) * expf(-dist(q[ends[phys][0]], q[ends[phys][1]], x + .5f, y + .5f) / (s.w * 0.08f));
          if (in) g *= s.reflect;
          else if (s.stripes) g *= ((x / 9) % 2 ? 1.0f : 0.45f);
          v = g;
        }
        if (in) v += vid * (0.3f + 0.7f * ((x * 7 + y * 3) % 50) / 50.0f);
        v += rnd() * s.noise;
        d[y * s.w + x] += (int16_t)lroundf(v);
      }
  }
}

int main() {
  const pt R[4] = { {20, 25}, {80, 25}, {20, 75}, {80, 75} };
  #define RECT { R[0], R[1], R[2], R[3] }
  scene list[] = {
    { "straight",            160, 120, RECT, 200, 4, 0, 4, 0.05f, -1, false, false, TVD_OK, 1.5f },
    { "perspective",         160, 120, { {18, 30}, {74, 18}, {24, 72}, {80, 84} }, 200, 4, 0, 4, 0.05f, -1, false, false, TVD_OK, 1.5f },
    { "from below",          160, 120, { {35, 20}, {65, 20}, {12, 80}, {88, 80} }, 200, 4, 0, 4, 0.05f, -1, false, false, TVD_OK, 2 },
    { "rotated",             160, 120, { {22, 18}, {84, 32}, {16, 68}, {78, 82} }, 200, 4, 0, 4, 0.05f, -1, false, false, TVD_OK, 1.5f },
    { "320x240",             320, 240, RECT, 200, 8, 0, 4, 0.05f, -1, false, false, TVD_OK, 1.5f },
    { "80x60 no psram",       80,  60, RECT, 200, 8, 0, 4, 0.05f, -1, false, false, TVD_OK, 2 },
    { "dim",                 160, 120, RECT, 30, 4, 0, 8, 0.05f, -1, false, false, TVD_OK, 2 },
    { "noisy",               160, 120, RECT, 80, 25, 0, 8, 0.05f, -1, false, false, TVD_OK, 2 },
    { "video running",       160, 120, RECT, 150, 6, 60, 8, 0.05f, -1, false, false, TVD_OK, 2 },
    { "glossy screen",       160, 120, RECT, 150, 6, 0, 4, 0.35f, -1, false, false, TVD_OK, 2 },
    { "striped wall",        160, 120, RECT, 150, 6, 0, 4, 0.05f, -1, false, true, TVD_OK, 2 },
    { "no bottom LEDs",      160, 120, RECT, 200, 4, 0, 4, 0.05f, TV_BOTTOM, false, false, TVD_OK, 5 },
    { "no left LEDs",        160, 120, RECT, 200, 4, 0, 4, 0.05f, TV_LEFT, false, false, TVD_OK, 5 },
    { "near border",         160, 120, { {5, 6}, {95, 6}, {5, 94}, {95, 94} }, 200, 4, 0, 4, 0.05f, -1, false, false, TVD_OK, 2 },
    { "mirrored",            160, 120, RECT, 200, 4, 0, 4, 0.05f, -1, true, false, TVD_FLIPPED, 0 },
    { "no light",            160, 120, RECT, 0, 4, 0, 4, 0, -1, false, false, TVD_NO_LIGHT, 0 },
    { "no light, video",     160, 120, RECT, 0, 4, 60, 8, 0, -1, false, false, -1, 0 },
    { "TV outside of image", 160, 120, { {20, 25}, {130, 25}, {20, 75}, {130, 75} }, 200, 4, 0, 4, 0.05f, -1, false, false, -1, 0 },
  };
  int fails = 0;
  for (auto& s : list) {
    int bad = 0;
    float worst = 0, least = 100;
    TVRESULT r = TVD_OK;
    for (int seed = 0; seed < 25; seed++) {
      srand(seed + 1);
      tvline l[4];
      for (int side = 0; side < 4; side++) {
        std::vector<int16_t> d(s.w * s.h, 0);
        render(s, side, d);
        blur(d, s.w, s.h);
        l[side] = tvDetectSide(d.data(), s.w, s.h, side, s.frames);
      }
      short p[8];
      int missing;
      r = tvDetectCorners(l, s.w, s.h, p, &missing);
      bool ok = (s.expect < 0 ? r != TVD_OK : r == s.expect);
      if (ok && r == TVD_OK)
        for (int i = 0; i < 4; i++) {
          // Positive = inside of the real TV. Wanted: never outside, at most tol + inset + rounding inside
          float ix = (p[i * 2] - s.c[i].x) * ((i == 0 || i == 2) ? 1 : -1);
          float iy = (p[i * 2 + 1] - s.c[i].y) * (i < 2 ? 1 : -1);
          float lo = fminf(ix, iy), hi = fmaxf(ix, iy);
          if (lo < least) least = lo;
          if (hi > worst) worst = hi;
          if (lo < (s.dark >= 0 ? -s.tol : 0) || hi > s.tol + 2.5f) ok = false;
        }
      if (!ok) bad++;
    }
    printf("%-22s %s  %d/25 wrong, inside by %.1f%% to %.1f%%, last result %d\n", s.name, bad ? "FAIL" : "ok  ", bad, least > 99 ? 0 : least, worst, r);
    if (bad) fails++;
  }
  printf("%d scene(s) failed\n", fails);
  return fails != 0;
}
