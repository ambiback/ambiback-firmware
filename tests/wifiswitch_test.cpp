// g++ -std=c++11 -Wall -Wextra -I.. wifiswitch_test.cpp -o wifiswitch_test && ./wifiswitch_test
#include "../wifiswitch.h"
#include <stdio.h>

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

int main() {
  { // the new network answers
    WifiSwitch w; w.StartTry(0);
    CHECK(w.HoldRestart(false));
    for (uint32_t t = 1000; t < 9000; t += 1000) CHECK(w.Tick(false, false, t) == WifiSwitch::NONE);
    CHECK(w.Tick(true, false, 9000) == WifiSwitch::ACCEPT);
    CHECK(w.Tick(true, true, 10000) == WifiSwitch::NONE);
    CHECK(!w.IsTry() && !w.IsOnBackup());
  }
  { // it does not: back once, and no further change without a backup
    WifiSwitch w; w.StartTry(0);
    int back = 0, other = 0;
    for (uint32_t t = 1000; t < 3600000; t += 1000) {
      WifiSwitch::Action a = w.Tick(false, false, t);
      if (a == WifiSwitch::BACK) { back++; CHECK(t == WIFISWITCH_TRY_MS); }
      if (a == WifiSwitch::OTHER) other++;
    }
    CHECK(back == 1 && other == 0);
    CHECK(!w.HoldRestart(false));
  }
  { // network gone: the other one after three minutes, in turns; a short loss changes nothing
    WifiSwitch w;
    uint32_t t = 0xFFFFFFFFUL - 100000;   // the clock wraps in between
    w.Cancel(t);
    for (int i = 0; i < 100; i++) CHECK(w.Tick(true, true, t += 1000) == WifiSwitch::NONE);
    for (int i = 0; i < 170; i++) CHECK(w.Tick(false, true, t += 1000) == WifiSwitch::NONE);
    CHECK(w.Tick(true, true, t += 1000) == WifiSwitch::NONE);
    int n = 0;
    for (int i = 0; i < 180; i++) if (w.Tick(false, true, t += 1000) == WifiSwitch::OTHER) n++;
    CHECK(n == 1 && w.IsOnBackup() && !w.HoldRestart(true));
    for (int i = 0; i < 1000; i++) CHECK(w.Tick(true, true, t += 1000) == WifiSwitch::NONE);
    CHECK(w.IsOnBackup());
    for (int i = 0; i < 180; i++) if (w.Tick(false, true, t += 1000) == WifiSwitch::OTHER) n++;
    CHECK(n == 2 && !w.IsOnBackup());
  }
  { // names and keys
    const char* s32 = "12345678901234567890123456789012";
    const char* h64 = "0123456789abcdefABCDEF0123456789abcdefABCDEF01234567890123456789";
    CHECK(strlen(s32) == 32 && strlen(h64) == 64);
    CHECK(!wifiNetworkError("a", "") && !wifiNetworkError(s32, "12345678") && !wifiNetworkError("a", h64));
    CHECK(wifiNetworkError("", "12345678") && wifiNetworkError("123456789012345678901234567890123", ""));
    CHECK(wifiNetworkError("a", "1234567"));
    char x[66]; memset(x, 'x', 65); x[65] = 0;
    CHECK(wifiNetworkError("a", x)); x[64] = 0; CHECK(wifiNetworkError("a", x)); x[63] = 0; CHECK(!wifiNetworkError("a", x));
    wifinetwork n; CHECK(!n.Used() && !n.Is(""));
    CHECK(n.Set(s32, h64) && n.Is(s32) && !strcmp(n.key, h64));
    CHECK(!n.Set("123456789012345678901234567890123", "") && n.Is(s32));
    CHECK(!strcmp(wifiFailText(201), "notfound") && !strcmp(wifiFailText(15), "password") && !strcmp(wifiFailText(0), "timeout"));
  }
  printf(g_fail ? "%d FAILED\n" : "all ok\n", g_fail);
  return g_fail != 0;
}
