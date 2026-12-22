// Host test of jpegsize.h, optionally prints the size of real files:
//   g++ -Wall -Wextra -I. tests/jpegsize_test.cpp -o /tmp/jpegsize_test && /tmp/jpegsize_test [file.jpg ...]
#include "jpegsize.h"
#include <stdio.h>
#include <string.h>
#include <vector>

static int g_iFail = 0;
static void check(bool bOk, const char* pszWhat) {
  printf("%s %s\n", (bOk ? "ok  " : "FAIL"), pszWhat);
  if (!bOk) g_iFail++;
}

int main(int argc, char** argv) {
  // Like the CamS3: APP1, DQT, DRI, SOF0 640x480 4:2:2
  std::vector<uint8_t> j = { 0xFF, 0xD8, 0xFF, 0xE1, 0, 6, 0xFF, 0xC0, 1, 2, 0xFF, 0xDB, 0, 3, 7, 0xFF, 0xDD, 0, 4, 0, 200,
    0xFF, 0xC0, 0, 17, 8, 0x01, 0xE0, 0x02, 0x80, 3, 1, 0x21, 0, 2, 0x11, 1, 3, 0x11, 1, 0xFF, 0xDA, 0, 2 };
  int w = 320, h = 240;
  check(jpegSize(j.data(), j.size(), &w, &h) && w == 640 && h == 480, "size comes from the picture, not from the driver");
  bool bOk = true;
  for (size_t n = 0; n < 30; n++) {
    std::vector<uint8_t> cut(j.begin(), j.begin() + n);   // exact size: the sanitizer sees every read behind it
    w = 1; h = 2;
    bOk = bOk && !jpegSize(cut.data(), n, &w, &h) && w == 1 && h == 2;
  }
  check(bOk, "cut off header is refused, values stay");
  std::vector<uint8_t> none = { 0xFF, 0xD8, 0xFF, 0xC4, 0, 4, 1, 2, 0xFF, 0xDA, 0, 8, 1, 2, 3, 4 };
  check(!jpegSize(none.data(), none.size(), &w, &h), "Huffman table is no size, stops at the picture data");
  std::vector<uint8_t> bad(j); bad[4] = 0; bad[5] = 0;
  check(!jpegSize(bad.data(), bad.size(), &w, &h), "segment without length does not hang");
  check(!jpegSize(NULL, 0, &w, &h), "no data");
  for (int i = 1; i < argc; i++) {
    FILE* f = fopen(argv[i], "rb");
    if (!f) continue;
    std::vector<uint8_t> d(1 << 20);
    d.resize(fread(d.data(), 1, d.size(), f));
    fclose(f);
    bOk = jpegSize(d.data(), d.size(), &w, &h);
    printf("     file %d: %s %dx%d\n", i, bOk ? "ok" : "no size", w, h);
  }
  printf("%s\n", g_iFail == 0 ? "ALL PASSED" : "FAILED");
  return g_iFail != 0;
}
