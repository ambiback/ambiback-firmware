// Host test for linkwatch.h:
//   g++ -O1 -fsanitize=address,undefined -o linkwatch_test tests/linkwatch_test.cpp && ./linkwatch_test
#include "../linkwatch.h"
#include <stdio.h>

static int g_iFail = 0;
static void check(bool b, const char* psz) { printf("%s %s\n", b ? "ok  " : "FAIL", psz); if (!b) g_iFail++; }

/* Pings for nMs; ok every iOkOf-th ping (0 = none, 1 = all). A probe gets iGw of 10 answers.
   Returns the number of new connections, tFirst = time of the first one. */
static int run(LinkWatch& w, uint32_t& t, uint32_t nMs, int iOkOf, int iGw, uint32_t* pFirst = nullptr) {
  int n = 0, i = 0;
  const uint32_t t0 = t;
  while (t - t0 < nMs) {
    const bool bOk = iOkOf > 0 && (i++ % iOkOf) == 0;
    t += bOk ? 500 : 1000;
    if (w.OnPing(bOk, t)) {
      t += 10000;
      if (w.OnProbe(10, iGw, t)) { if (n++ == 0 && pFirst) *pFirst = t - t0; }
    }
  }
  return n;
}

int main() {
  const uint32_t MIN = 60000;
  { LinkWatch w; uint32_t t = 0; check(run(w, t, 60 * MIN, 1, 10) == 0, "good link: nothing"); }
  { LinkWatch w; uint32_t t = 0; run(w, t, MIN, 1, 10);
    check(run(w, t, 60 * MIN, 0, 10) == 0, "receiver off, gateway answers: nothing"); }
  { LinkWatch w; uint32_t t = 0, f = 0; run(w, t, MIN, 1, 10);
    int n = run(w, t, 45000, 3, 1, &f); check(n == 1 && f < 45000, "link bad: one new connection within 45 s"); 
    run(w, t, 20 * MIN, 1, 10); f = 0;
    n = run(w, t, 45000, 3, 1, &f); check(n == 1 && f < 45000, "bad again later: at once"); }
  { LinkWatch w; uint32_t t = 0; run(w, t, MIN, 1, 10);
    int n = run(w, t, 60 * MIN, 0, 0); check(n >= 30 && n <= 60, "never gets better: tried again about once per minute or two"); 
    printf("     %d new connections in 60 minutes\n", n); }
  { LinkWatch w; uint32_t t = 0, f = 0; run(w, t, MIN, 1, 10); run(w, t, 40000, 0, 0);
    run(w, t, 20000, 1, 10);
    int n = run(w, t, 60000, 0, 0, &f); check(n == 1 && f < 50000, "bad again 20 s after a new connection: next one within 50 s"); }
  { LinkWatch w; uint32_t t = 0; run(w, t, 5 * MIN, 1, 0);
    check(run(w, t, 60 * MIN, 0, 0) == 0, "gateway never answers pings: nothing"); }
  {
    LinkWatch v; uint32_t t = 0; check(run(v, t, 45000, 0, 2) == 1, "bad from the start, gateway seen in the probe: new connection"); }
  { LinkWatch w; uint32_t t = 0; run(w, t, MIN, 1, 10);
    for (int i = 0; i < 9; i++) w.OnPing(false, t += 1000);
    check(run(w, t, 5 * MIN, 1, 0) == 0, "short gap of 9 pings: nothing"); }
  { LinkWatch w; uint32_t t = 0xFFFFFFFFu - 30000; run(w, t, 20000, 1, 10);
    check(run(w, t, 45000, 0, 0) == 1, "clock wraps around: still works"); }
  { LinkWatch w; uint32_t t = 0; run(w, t, MIN, 1, 10); bool b = false;
    for (int i = 0; i < 40 && !b; i++) b = w.OnPing(false, t += 1000);
    for (int i = 0; i < 15; i++) w.OnPing(true, t += 500);
    check(b && !w.OnProbe(10, 0, t), "receiver back while the probe ran: nothing"); }
  printf(g_iFail ? "FAILED\n" : "all ok\n");
  return g_iFail ? 1 : 0;
}
