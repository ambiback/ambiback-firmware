// Host test of src/tjpgd (JPEG decoder of the CamS3): the fast way for half size gives the same picture
// as the full size averaged here, and damaged data does not read or write outside of the buffers.
//   gcc -c -g -fsanitize=address,undefined -fno-sanitize=signed-integer-overflow src/tjpgd/tjpgd.c -o /tmp/tjpgd.o
//   g++ -g -fsanitize=address,undefined -I. tests/tjpgd_test.cpp /tmp/tjpgd.o -o /tmp/tjpgd_test && /tmp/tjpgd_test file.jpg ...
#include "src/tjpgd/tjpgd.h"
#include <chrono>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

struct Img { const uint8_t* src; size_t len, pos; int w, h; std::vector<uint8_t> px; };

static size_t in(JDEC* jd, uint8_t* buf, size_t n) {
  Img* i = (Img*)jd->device;
  if (n > i->len - i->pos) n = i->len - i->pos;
  if (buf) memcpy(buf, i->src + i->pos, n);
  i->pos += n;
  return n;
}
static int out(JDEC* jd, void* bmp, JRECT* r) {
  Img* i = (Img*)jd->device;
  const int w = r->right - r->left + 1;
  for (int y = r->top; y <= r->bottom; y++) memcpy(&i->px[(y * i->w + r->left) * 3], (uint8_t*)bmp + (y - r->top) * w * 3, w * 3);
  return 1;
}
static JRESULT decode(const std::vector<uint8_t>& j, int scale, Img* i) {
  std::vector<uint8_t> work(JD_WORKSIZE);   // exact size for the sanitizer
  i->src = j.data(); i->len = j.size(); i->pos = 0;
  JDEC jd;
  JRESULT r = jd_prepare(&jd, in, work.data(), work.size(), i);
  if (r != JDR_OK) return r;
  i->w = jd.width >> scale; i->h = jd.height >> scale;
  if (jd.width > 4096 || jd.height > 4096) return JDR_FMT1;
  i->px.assign((size_t)(i->w + 16) * (i->h + 16) * 3, 0);
  return jd_decomp(&jd, out, scale);
}

int main(int argc, char** argv) {
  int fail = (argc < 2);
  for (int a = 1; a < argc; a++) {
    std::vector<uint8_t> j;
    FILE* f = fopen(argv[a], "rb");
    if (!f) { printf("FAIL %s\n", argv[a]); fail++; continue; }
    for (int c; (c = fgetc(f)) != EOF;) j.push_back(c);
    fclose(f);
    Img full, half;
    JRESULT r0 = decode(j, 0, &full), r1 = decode(j, 1, &half);
    double sum = 0; int maxd = 0; long n = 0;
    if (r0 == JDR_OK && r1 == JDR_OK)
      for (int y = 0; y < half.h; y++) for (int x = 0; x < half.w; x++) for (int c = 0; c < 3; c++) {
        int s = 0;
        for (int k = 0; k < 4; k++) s += full.px[((y * 2 + k / 2) * full.w + x * 2 + k % 2) * 3 + c];
        const int d = abs(s / 4 - half.px[(y * half.w + x) * 3 + c]);
        sum += d; n++; if (d > maxd) maxd = d;
      }
    const bool ok = n && sum / n < 1.5;
    printf("%s %s %dx%d result %d %d, average difference %.2f, largest %d\n", ok ? "ok  " : "FAIL", argv[a], half.w, half.h, r0, r1, n ? sum / n : -1, maxd);
    fail += !ok;
    srand(1);
    int good = 0;
    for (int i = 0; i < 300; i++) {   // damaged and cut off pictures
      std::vector<uint8_t> b(j.begin(), j.begin() + (i % 3 ? j.size() : rand() % j.size()));
      for (int k = 0; k < 1 + i % 9 && !b.empty(); k++) b[rand() % b.size()] = rand();
      good += decode(b, 1, &half) == JDR_OK;
    }
    printf("ok   300 damaged pictures, %d still decoded\n", good);
  }
  puts(fail ? "FAILED" : "all ok");
  return fail != 0;
}
