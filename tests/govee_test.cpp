// Host test of the Govee support: packets (goveeprotocol.h), mapping (lampmap.h) and the
// start/stop of a light with a simulated clock and light (goveelight.h):
//   g++ -Wall -Wextra -I. tests/govee_test.cpp -o /tmp/govee_test && /tmp/govee_test
#include "goveelight.h"
#include "goveecloud.h"
#include <string>
#include <vector>

static int g_iFail = 0;
static void check(bool bOk, const char* pszWhat) {
  printf("%s %s\n", (bOk ? "ok  " : "FAIL"), pszWhat);
  if (!bOk) g_iFail++;
}

static std::vector<uint8_t> unbase64(const std::string& s) {
  static const std::string d = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::vector<uint8_t> v;
  uint32_t u = 0; int n = 0;
  for (char c : s) {
    if (c == '=') break;
    u = (u << 6) | (uint32_t)d.find(c); n += 6;
    if (n >= 8) { n -= 8; v.push_back((uint8_t)(u >> n)); }
  }
  return v;
}
static std::vector<uint8_t> razer(const std::string& j) {
  const std::string b = "{\"msg\":{\"cmd\":\"razer\",\"data\":{\"pt\":\"", e = "\"}}}";
  if (j.size() < b.size() + e.size() || j.compare(0, b.size(), b) || j.compare(j.size() - e.size(), e.size(), e)) return {};
  return unbase64(j.substr(b.size(), j.size() - b.size() - e.size()));
}

static void packets() {
  char sz[GOVEE_PACKET_MAX];
  int n = goveeRazerSwitch(true, sz, sizeof(sz));
  check(std::string(sz) == "{\"msg\":{\"cmd\":\"razer\",\"data\":{\"pt\":\"uwABsQEK\"}}}" && n == (int)strlen(sz), "segments mode on");
  goveeRazerSwitch(false, sz, sizeof(sz));
  check(std::string(sz).find("\"uwABsQAL\"") != std::string::npos, "segments mode off");
  const uint8_t two[] = { 255, 0, 0, 0, 0, 255 };
  goveeRazerColors(two, 2, sz, sizeof(sz));
  const std::vector<uint8_t> want = { 0xBB, 0, 8, 0xB0, 0, 2, 255, 0, 0, 0, 0, 255, 0xBB ^ 8 ^ 0xB0 ^ 2 };
  check(razer(sz) == want, "colors of two segments with checksum");
  std::vector<uint8_t> many(GOVEE_MAX_SEGMENTS * 3 + 3);
  for (size_t i = 0; i < many.size(); i++) many[i] = (uint8_t)(i * 7);
  bool bOk = true;
  for (int i = 1; i <= GOVEE_MAX_SEGMENTS; i++) {
    n = goveeRazerColors(many.data(), i, sz, sizeof(sz));
    std::vector<uint8_t> v = razer(std::string(sz, n));
    uint8_t x = 0;
    for (uint8_t b : v) x ^= b;
    bOk = bOk && n == (int)strlen(sz) && v.size() == (size_t)GOVEE_RAZER_RAW(i) && x == 0 && v[5] == i &&
      v[1] * 256 + v[2] == 2 + 3 * i && memcmp(&v[6], many.data(), i * 3) == 0;
  }
  check(bOk, "every number of segments up to the maximum fits and is complete");
  check(!goveeRazerColors(many.data(), 0, sz, sizeof(sz)) && !goveeRazerColors(many.data(), GOVEE_MAX_SEGMENTS + 1, sz, sizeof(sz)), "no or too many segments are refused");
  bOk = true;
  goveeRazerColors(two, 2, sz, sizeof(sz));
  for (size_t i = 0; i <= strlen(sz); i++) {
    std::vector<char> small(i);   /* exact size: the sanitizer sees every write behind it */
    bOk = bOk && goveeRazerColors(two, 2, small.data(), i) == 0;
  }
  check(bOk, "too small buffer is refused");
  goveeColor(1, 20, 255, 0, sz, sizeof(sz));
  check(std::string(sz) == "{\"msg\":{\"cmd\":\"colorwc\",\"data\":{\"color\":{\"r\":1,\"g\":20,\"b\":255},\"colorTemInKelvin\":0}}}", "single color");
  goveeColor(0, 0, 0, 20000, sz, sizeof(sz));
  check(strstr(sz, "\"colorTemInKelvin\":9000}") != NULL, "color temperature is limited");
  goveeBrightness(0, sz, sizeof(sz));
  check(std::string(sz) == "{\"msg\":{\"cmd\":\"brightness\",\"data\":{\"value\":1}}}", "brightness is at least 1");
  goveeTurn(false, sz, sizeof(sz));
  check(std::string(sz) == "{\"msg\":{\"cmd\":\"turn\",\"data\":{\"value\":0}}}", "switch off");
}

static void answers() {
  GoveeFound f;
  memset(&f, 0, sizeof(f));
  check(goveeParseScan("{\"msg\":{\"cmd\":\"scan\",\"data\":{\"ip\":\"192.168.1.23\",\"device\":\"1F:80:C5:32:32:36:72:4E\",\"sku\":\"H619A\",\"bleVersionSoft\":\"1.03.01\"}}}", &f) &&
        !strcmp(f.id, "1F:80:C5:32:32:36:72:4E") && !strcmp(f.sku, "H619A"), "scan answer");
  GoveeStatus s;
  const char* pszStatus = "{ \"msg\" : {\"cmd\":\"devStatus\", \"data\":{\"onOff\": 1,\"brightness\":42,\"color\":{\"r\":255,\"g\":3,\"b\":0},\"colorTemInKelvin\":0}}}";
  check(goveeParseStatus(pszStatus, &s) && s.on && s.brightness == 42 && s.rgb[0] == 255 && s.rgb[1] == 3 && s.rgb[2] == 0 && s.kelvin == 0, "status answer");
  check(!goveeParseStatus("{\"msg\":{\"cmd\":\"scan\",\"data\":{\"onOff\":1}}}", &s) && !goveeParseScan(pszStatus, &f), "other answers are refused");
  check(goveeParseStatus("{\"note\":\"\\\"onOff\\\":0,\",\"cmd\":\"devStatus\",\"onOff\":1,\"brightness\":999}", &s) && s.on && s.brightness == 100, "keys inside of a text are not keys, values are limited");
  check(goveeParseScan("{\"cmd\":\"scan\",\"device\":\"a\\\\\\\"<b>;\x01\",\"sku\":\"H1234567890123456789\"}", &f) && !strpbrk(f.id, "\"\\<>;\x01") && strlen(f.sku) == GOVEE_SKU_MAX - 1, "text from the network is cleaned and cut");
  const std::string strStatus = pszStatus;
  for (size_t i = 0; i < strStatus.size(); i++) {
    std::vector<char> cut(strStatus.begin(), strStatus.begin() + i);
    cut.push_back(0);
    goveeParseStatus(cut.data(), &s);
    goveeParseScan(cut.data(), &f);
    for (char c : { '"', '\\', ':', '{' }) {
      std::vector<char> bad(cut);
      bad.insert(bad.end() - 1, c);
      goveeParseStatus(bad.data(), &s);
    }
  }
  check(!goveeParseStatus("", &s), "cut off answers do no harm");
}

static void settings() {
  char sz[GOVEE_IP_MAX];
  check(goveeParseIp("192.168.1.23", sz) && !strcmp(sz, "192.168.1.23") && goveeParseIp("010.0.0.7", sz) && !strcmp(sz, "10.0.0.7"), "address");
  bool bOk = true;
  for (const char* p : { "", "1.2.3", "1.2.3.4.5", "1.2.3.256", "1.2.3.4 ", " 1.2.3.4", "0.0.0.0", "127.0.0.1", "239.255.255.250", "255.255.255.255", "192.168.1.255", "192.168.1.0", "a.b.c.d", "1..2.3", "1.2.3.0004" })
    bOk = bOk && !goveeParseIp(p, sz);
  check(bOk, "no address of one device");
  GoveeConfig a, b;
  goveeDefaults(&a);
  strcpy(a.ip, "192.168.1.23"); strcpy(a.id, "1F:80:C5:32:32:36:72:4E"); strcpy(a.sku, "H619A"); strcpy(a.name, "Fernseher \xC3\xBC" "ber");
  a.mode = GOVEE_MODE_SINGLE; a.brightness = 70; a.enabled = 0; a.layout.side[LAMP_BOTTOM] = 0; a.layout.direction = 4;
  char szConfig[GOVEE_CONFIG_MAX];
  check(goveeConfigWrite(a, szConfig, sizeof(szConfig)) > 0 && goveeConfigRead(szConfig, &b) && memcmp(&a, &b, sizeof(a)) == 0, "settings are read back as written");
  strcpy(a.ip, "192.168.100.123"); memset(a.id, 'x', sizeof(a.id) - 1); memset(a.sku, 'y', sizeof(a.sku) - 1); memset(a.name, 'z', sizeof(a.name) - 1);
  a.name[sizeof(a.name) - 1] = 0;
  check(goveeConfigWrite(a, szConfig, sizeof(szConfig)) > 0 && goveeConfigRead(szConfig, &b) && memcmp(&a, &b, sizeof(a)) == 0, "longest settings fit");
  strcpy(a.id, ""); strcpy(a.sku, ""); strcpy(a.name, ""); goveeConfigWrite(a, szConfig, sizeof(szConfig));
  check(goveeConfigRead(szConfig, &b) && b.id[0] == 0 && b.name[0] == 0, "light without id and name");
  bOk = true;
  for (const char* p : { "", "0", "2;1;0;100;5;3;5;3;7;192.168.1.5;;;", "1;1;0;100;5;3;5;3;7", "1;1;0;100;0;0;0;0;7;192.168.1.5;;;", "1;1;0;100;99;3;99;3;7;192.168.1.5;;;", "1;1;0;0;5;3;5;3;7;192.168.1.5;;;",
       "1;1;0;100;5;3;5;3;9;192.168.1.5;;;", "1;1;0;100;5;3;5;3;7;;;;", "1;1;0;100;5;3;5;3;7;192.168.1.5;a;b", "1;300;0;100;5;3;5;3;7;192.168.1.5;;;" })
    bOk = bOk && !goveeConfigRead(p, &b);
  check(bOk, "broken settings are refused");
  char szCut[6];
  goveeCleanText("abcd\xC3\xBC", 6, szCut, sizeof(szCut));
  check(!strcmp(szCut, "abcd"), "no half UTF-8 character");
}

/* Strip whose LEDs carry their place on the TV: r = side, g = position clockwise */
static LampFrame strip(uint8_t bDirection, int h, int v) {
  LampFrame f;
  memset(&f, 0, sizeof(f));
  f.direction = bDirection; f.horizontal = (uint8_t)h; f.vertical = (uint8_t)v;
  uint8_t aOrder[4];
  const bool bCw = lampSideOrder(bDirection, aOrder);
  int n = 0;
  for (int i = 0; i < 4; i++) {
    const int iLen = (aOrder[i] % 2 == 0) ? h : v;
    for (int j = 0; j < iLen; j++, n++) {
      f.rgb[n * 3] = (uint8_t)(aOrder[i] * 10);
      f.rgb[n * 3 + 1] = (uint8_t)(bCw ? j : iLen - 1 - j);
    }
  }
  f.count = (uint16_t)n;
  return f;
}

static void mapping() {
  uint8_t aOrder[4], out[GOVEE_MAX_SEGMENTS * 3];
  check(!lampSideOrder(1, aOrder) && aOrder[0] == LAMP_RIGHT && aOrder[1] == LAMP_TOP && aOrder[2] == LAMP_LEFT && aOrder[3] == LAMP_BOTTOM, "direction 1: right, top, left, bottom");
  check(lampSideOrder(7, aOrder) && aOrder[0] == LAMP_LEFT && aOrder[1] == LAMP_TOP && aOrder[2] == LAMP_RIGHT && aOrder[3] == LAMP_BOTTOM, "direction 7: left, top, right, bottom");
  bool bPlace = true, bAverage = true, bMore = true;
  for (uint8_t dStrip = 1; dStrip <= 8; dStrip++)
    for (uint8_t dLamp = 1; dLamp <= 8; dLamp++) {
      const LampFrame f = strip(dStrip, 20, 12);
      LampLayout l = { { 20, 12, 20, 12 }, dLamp };
      LampFrame same = strip(dLamp, 20, 12);
      bPlace = bPlace && lampMapSegments(f, l, out, GOVEE_MAX_SEGMENTS) == 64 && memcmp(out, same.rgb, 64 * 3) == 0;
      /* 5 LEDs per segment at the top: clockwise positions 2, 7, 12, 17 */
      l = { { 4, 0, 0, 0 }, dLamp };
      bAverage = bAverage && lampMapSegments(f, l, out, GOVEE_MAX_SEGMENTS) == 4;
      for (int i = 0; i < 4; i++) bAverage = bAverage && out[(dLamp > 4 ? i : 3 - i) * 3 + 1] == 2 + 5 * i && out[i * 3] == 0;
      l = { { 0, 24, 0, 0 }, dLamp };
      bMore = bMore && lampMapSegments(f, l, out, GOVEE_MAX_SEGMENTS) == 24;
      for (int i = 0; i < 24; i++) bMore = bMore && out[(dLamp > 4 ? i : 23 - i) * 3 + 1] == i / 2 && out[i * 3] == 10;
    }
  check(bPlace, "every direction of strip and lamp shows the same place");
  check(bAverage, "segment gets the average of its LEDs");
  check(bMore, "more segments than LEDs take the nearest LED");
  LampFrame f = strip(6, 10, 0);
  LampLayout l = { { 0, 3, 0, 3 }, 6 };
  bool bOk = lampMapSegments(f, l, out, GOVEE_MAX_SEGMENTS) == 6;
  for (int i = 0; i < 6; i++) bOk = bOk && out[i * 3] == 10;   /* top 0, bottom 20 */
  check(bOk, "side without LEDs gets the average of the strip");
  LampFrame big;
  memset(&big, 0, sizeof(big));
  big.count = 256; big.horizontal = 255; big.vertical = 255; big.direction = 6;
  l = { { 32, 32, 32, 32 }, 1 };
  check(lampMapSegments(big, l, out, GOVEE_MAX_SEGMENTS) == 128, "sides longer than the buffer");
  l = { { 255, 255, 255, 255 }, 1 };
  check(lampMapSegments(big, l, out, GOVEE_MAX_SEGMENTS) == 128, "never more than the maximum");
  big.count = 0;
  l = { { 1, 1, 1, 1 }, 1 };
  check(lampMapSegments(big, l, out, 4) == 4 && out[0] == 0, "strip without LEDs");
  f = strip(3, 20, 12);
  l = { { 5, 0, 5, 0 }, 7 };
  lampMapSingle(f, l, out);
  check(out[0] == 10, "single color: average of the sides in use");
  l = { { 0, 0, 1, 0 }, 7 };
  lampMapSingle(f, l, out);
  check(out[0] == 20, "single color of one side");
  uint8_t s[3] = { 255, 100, 1 };
  lampScale(s, 1, 50);
  check(s[0] == 128 && s[1] == 50 && s[2] == 1, "brightness");
}

/* --- Simulated light --- */
struct Sim {
  uint32_t t;
  bool bAnswer, bNet, bPower;   /* bPower false: packets are sent, but the light has no power */
  GoveeStatus state;
  bool bRazer;
  std::vector<std::pair<uint32_t, std::string>> sent;
  GoveeLight light;
  GoveeConfig cfg;
  GoveeBuffers buf;
  LampFrame frame;
  uint32_t uSeq;
  bool bWant, bFrames;
  int iColors;
  bool bTest, bNoFrame;
  std::vector<uint8_t> last;    /* last colors in segments mode */
};
static bool simSend(void* p, const char* pszIp, const char* pData, int n) {
  Sim& s = *(Sim*)p;
  if (!s.bNet) return false;
  const std::string j(pData, n);
  s.sent.push_back({ s.t, std::string(pszIp) + " " + j });
  if (!s.bPower) return true;
  int i;
  if (j.find("\"turn\"") != std::string::npos) { goveeJsonNumber(j.c_str(), "value", 0, 1, &i); s.state.on = i; }
  else if (j.find("\"brightness\"") != std::string::npos) { goveeJsonNumber(j.c_str(), "value", 0, 100, &i); s.state.brightness = (uint8_t)i; }
  else if (j.find("\"colorwc\"") != std::string::npos) {
    static const char* k[3] = { "r", "g", "b" };
    for (int c = 0; c < 3; c++) { goveeJsonNumber(j.c_str(), k[c], 0, 255, &i); s.state.rgb[c] = (uint8_t)i; }
    goveeJsonNumber(j.c_str(), "colorTemInKelvin", 0, 9000, &i); s.state.kelvin = (uint16_t)i;
    s.iColors++;
  } else if (j.find("uwABsQEK") != std::string::npos) s.bRazer = true;
  else if (j.find("uwABsQAL") != std::string::npos) s.bRazer = false;
  else if (j.find("razer") != std::string::npos) { s.iColors++; s.last = razer(j); }
  else if (j.find("devStatus") != std::string::npos && s.bAnswer) s.light.OnStatus(s.state);
  return true;
}
static void run(Sim& s, uint32_t uMs, uint32_t uStep = 7) {
  for (uint32_t t = 0; t < uMs; t += uStep, s.t += uStep) {
    if (s.bFrames) { s.uSeq++; for (int i = 0; i < s.frame.count; i++) s.frame.rgb[i * 3 + 2] = (uint8_t)(s.uSeq * 3); }
    s.light.Tick(s.t, s.cfg, s.bWant, s.bTest, (s.bNoFrame ? NULL : &s.frame), s.uSeq, 40, s.buf, simSend, &s);
  }
}
static Sim sim(uint8_t bMode) {
  Sim s = {};
  s.t = 0xFFFFFF00u;   /* the clock runs over during the test */
  s.bAnswer = s.bNet = s.bPower = s.bWant = s.bFrames = true;
  s.state = { false, 30, { 9, 8, 7 }, 0 };
  goveeDefaults(&s.cfg);
  s.cfg.mode = bMode;
  strcpy(s.cfg.ip, "192.168.1.23");
  s.frame = strip(6, 20, 12);
  return s;
}
static int count(const Sim& s, const char* psz) {
  int n = 0;
  for (auto& p : s.sent) n += (p.second.find(psz) != std::string::npos);
  return n;
}

static void light() {
  Sim s = sim(GOVEE_MODE_SEGMENTS);
  run(s, 1000);
  check(s.light.State() == GOVEE_STREAM && s.state.on && s.state.brightness == 100 && s.bRazer && s.iColors > 5, "segments: light is on, bright and in segments mode");
  int n = s.iColors;
  run(s, 10000);
  check(s.iColors - n >= 245 && s.iColors - n <= 251, "25 frames per second");
  run(s, 50000);
  check(count(s, "uwABsQEK") >= 3, "segments mode is switched on again regularly");
  s.sent.clear();
  s.bWant = false;
  run(s, 1500);
  check(s.light.State() == GOVEE_IDLE && !s.bRazer && !s.state.on && s.state.brightness == 30, "stop: light is as it was");
  bool bGap = true;
  for (size_t i = 1; i < s.sent.size(); i++) bGap = bGap && s.sent[i].first - s.sent[i - 1].first >= GOVEE_GAP_MS;
  check(s.sent.size() == 3 && bGap, "stop: pause between the commands");
  s.state.on = true;   /* wrong answer: the light has not switched off yet */
  s.sent.clear(); s.bWant = true;
  run(s, 1000);
  s.bWant = false;
  run(s, 1500);
  check(count(s, "devStatus") == 0 && !s.state.on && s.state.brightness == 30, "started again at once: the first state still counts");

  s = sim(GOVEE_MODE_SINGLE);
  s.state = { true, 100, { 1, 2, 3 }, 0 };
  run(s, 5000);
  n = 0;
  uint32_t uLast = 0; bGap = true;
  for (auto& p : s.sent) if (p.second.find("colorwc") != std::string::npos) { if (n++) bGap = bGap && p.first - uLast >= 100; uLast = p.first; }
  check(n > 20 && bGap && count(s, "razer") == 0 && count(s, "turn") == 0 && count(s, "\"brightness\"") == 0, "single color: at most 10 per second, nothing else needed");
  s.bFrames = false;
  run(s, 1500);
  s.sent.clear();
  run(s, 5000);
  check(s.sent.size() >= 4 && s.sent.size() <= 6, "picture stands still: once per second");
  s.bWant = false;
  run(s, 1500);
  check(s.state.on && s.state.rgb[0] == 1 && s.state.rgb[2] == 3 && s.light.State() == GOVEE_IDLE, "single color: old color is back");
  s = sim(GOVEE_MODE_SINGLE);
  s.state.kelvin = 4000;
  run(s, 2000); s.bWant = false; run(s, 1500);
  check(s.state.kelvin == 4000 && !s.state.on, "single color: old color temperature is back");

  s = sim(GOVEE_MODE_SEGMENTS);
  s.bAnswer = false;
  run(s, 5000);
  check(s.light.State() == GOVEE_STREAM && !s.light.Answered() && s.state.on && s.state.brightness == 30, "no answer: runs, brightness is left alone");
  Sim silent = s;
  silent.light = s.light;
  silent.bWant = false;
  silent.sent.clear();
  run(silent, 1500);
  check(silent.sent.size() == 1 && !silent.bRazer, "no answer: only segments mode is ended");
  s.bAnswer = true;
  run(s, 10000);
  check(s.light.Answered() && s.state.brightness == 100, "late answer: full brightness");
  s.bWant = false;
  run(s, 1500);
  check(s.state.on && s.state.brightness == 30, "late answer: brightness is put back, stays on");

  s = sim(GOVEE_MODE_SEGMENTS);
  s.bNet = false;
  run(s, 12000);
  s.bNet = true;
  run(s, 2000);
  bool bStart = s.light.Answered() && s.state.on && s.state.brightness == 100 && s.bRazer;
  s.bWant = false;
  run(s, 1500);
  check(bStart && !s.state.on && s.state.brightness == 30, "network comes later than the colors");
  s = sim(GOVEE_MODE_SEGMENTS);
  s.bPower = false;
  run(s, 15000);
  s.bPower = true;
  run(s, 12000);
  bStart = s.light.Answered() && s.state.on && s.state.brightness == 100 && s.bRazer;
  s.bWant = false;
  run(s, 1500);
  check(bStart && !s.state.on && s.state.brightness == 30, "light gets power later than the controller");

  /* An answer at every moment of a start without answer */
  bool bLateOk = true;
  for (uint32_t uAt = 0; uAt < 3000; uAt += 7) {
    s = sim(GOVEE_MODE_SEGMENTS);
    s.bAnswer = false;
    run(s, uAt);
    if (s.light.State() != GOVEE_IDLE) s.light.OnStatus(s.state);
    s.bAnswer = true;
    run(s, 3000);
    bLateOk = bLateOk && s.state.brightness == 100 && s.bRazer;
    s.bWant = false;
    run(s, 1500);
    bLateOk = bLateOk && s.state.brightness == 30 && !s.bRazer && s.light.State() == GOVEE_IDLE;
  }
  check(bLateOk, "answer at any moment: brightness is set and put back");

  s = sim(GOVEE_MODE_SEGMENTS);
  run(s, 1000);
  strcpy(s.cfg.ip, "192.168.1.99");
  s.sent.clear();
  run(s, 3000);
  size_t i = 0;
  while (i < s.sent.size() && s.sent[i].second.compare(0, 13, "192.168.1.23 ") == 0) i++;
  bool bOk = i == 3;
  for (; i < s.sent.size(); i++) bOk = bOk && s.sent[i].second.compare(0, 13, "192.168.1.99 ") == 0;
  check(bOk && !strcmp(s.light.Ip(), "192.168.1.99"), "changed address: old light is put back first");
  s.cfg.mode = GOVEE_MODE_SINGLE;
  s.sent.clear();
  run(s, 3000);
  check(count(s, "uwABsQAL") == 1 && count(s, "colorwc") > 5 && !s.bRazer, "changed mode while running");
  s.cfg.enabled = 0;
  run(s, 1500);
  check(s.light.State() == GOVEE_IDLE && !s.bRazer, "switched off while running");

  s = sim(GOVEE_MODE_SEGMENTS);
  run(s, 1000);
  s.bNet = false; s.bWant = false;
  run(s, 1000);
  s.bNet = true;
  run(s, 2000);
  check(!s.bRazer && !s.state.on && s.state.brightness == 30, "stop is tried again when a packet could not be sent");
  s = sim(GOVEE_MODE_SEGMENTS);
  run(s, 1000);
  s.bNet = false; s.bWant = false;
  run(s, 15000);
  check(s.light.State() == GOVEE_IDLE, "stop gives up without network");
  s = sim(GOVEE_MODE_SEGMENTS);
  s.bAnswer = false;
  run(s, 500);
  s.bWant = false;
  run(s, 500);
  check(s.light.State() == GOVEE_IDLE && count(s, "devStatus") == (int)s.sent.size(), "stopped before the start: nothing changed at the light");
}

static void bars() {
  /* r = side * 10, g = clockwise position: right side from the top down, left side from the bottom up */
  uint8_t out[GOVEE_MAX_SEGMENTS * 3];
  bool bOk = true, bMore = true;
  for (uint8_t d = 1; d <= 8; d++)
    for (int m = 0; m < 8; m++) {
      const LampFrame f = strip(d, 20, 12);
      LampBars b = { 4, (uint8_t)(m & 1), (uint8_t)((m >> 1) & 1), (uint8_t)(m >> 2) };
      bOk = bOk && lampMapBars(f, b, out, GOVEE_MAX_SEGMENTS) == 8;
      for (int i = 0; i < 8; i++) {
        const bool bLeft = (i < 4) != (b.swapped == 1);
        const int iTop = (bLeft ? b.leftflip : b.rightflip) ? 3 - i % 4 : i % 4;
        bOk = bOk && out[i * 3] == (bLeft ? 30 : 10) && out[i * 3 + 1] == (bLeft ? 10 - 3 * iTop : 1 + 3 * iTop);
      }
      b.segments = 24;
      bMore = bMore && lampMapBars(f, b, out, GOVEE_MAX_SEGMENTS) == 48 && out[1] <= 11 && out[47 * 3 + 1] <= 11;
    }
  check(bOk, "bars: each segment shows its place, for every strip direction, swapped and upside down");
  check(bMore, "bars: more segments than LEDs");
  LampBars b = { 2, 0, 0, 0 };
  LampFrame f = strip(6, 10, 0);
  check(lampMapBars(f, b, out, GOVEE_MAX_SEGMENTS) == 4 && out[0] == 10 && out[9] == 10, "bars: strip without sides gives its average");
  check(lampMapBars(f, b, out, 3) == 0 && lampTestBars(b, out, 3) == 0, "bars: too small buffer is refused");
  b.rightflip = 1;
  lampTestBars(b, out, GOVEE_MAX_SEGMENTS);
  check(out[0] == 255 && out[2] == 255 && out[3] == 0 && out[5] == 255 && out[6] == 255 && out[8] == 0 && out[9] == 255 && out[11] == 255, "bars: test light");
  b = { 1, 1, 0, 0 };
  check(lampTestBars(b, out, GOVEE_MAX_SEGMENTS) == 2 && out[0] == 255 && out[2] == 0 && out[5] == 255, "bars: test light with one segment has no white");

  GoveeConfig c, r;
  char sz[GOVEE_CONFIG_MAX];
  goveeDefaults(&c);
  strcpy(c.ip, "192.168.1.23"); strcpy(c.sku, "H6056");
  goveeUseModel(&c, 15);
  check(c.mode == GOVEE_MODE_BARS && c.bars.segments == 6 && lampSegments(c.layout) == 12, "model: H6056 is two bars, the number of the account does not count");
  c.bars = { 7, 1, 0, 1 };
  check(goveeConfigWrite(c, sz, sizeof(sz)) > 0 && sz[0] == '2' && goveeConfigRead(sz, &r) && !memcmp(&c, &r, sizeof(c)), "bars: settings are read back as written");
  c.mode = GOVEE_MODE_SEGMENTS; c.bars = { 6, 0, 0, 0 }; goveeSuggestLayout(16, &c.layout);
  check(goveeConfigWrite(c, sz, sizeof(sz)) > 0 && goveeConfigRead(sz, &r) && r.mode == GOVEE_MODE_SEGMENTS, "bars: segments mode chosen by the user stays");
  check(goveeConfigRead("1;1;0;80;5;3;5;3;7;192.168.1.5;a;H6056;TV", &r) && r.mode == GOVEE_MODE_BARS && r.bars.segments == 6 && r.brightness == 80, "bars: settings of an older version change to two bars");
  check(goveeConfigRead("1;1;0;80;6;0;6;0;7;192.168.1.5;a;H6056;TV", &r) && r.mode == GOVEE_MODE_SEGMENTS && r.layout.side[0] == 6, "bars: a layout set by the user stays");
  check(goveeConfigRead("1;1;0;80;5;3;5;3;7;192.168.1.5;a;H619A;TV", &r) && lampSegments(r.layout) == 16, "model: saved strip is not changed");
  goveeConfigWrite(r, sz, sizeof(sz));
  check(sz[0] == '1', "settings without bars stay readable for older firmware");
  bOk = true;
  for (const char* p : { "2;1;2;100;5;3;5;3;7;6;0;0;192.168.1.5;;;", "2;1;2;100;5;3;5;3;7;0;0;0;0;192.168.1.5;;;", "2;1;2;100;5;3;5;3;7;31;0;0;0;192.168.1.5;;;", "2;1;2;100;5;3;5;3;7;6;2;0;0;192.168.1.5;;;", "1;1;3;100;5;3;5;3;7;192.168.1.5;;;", "3;1;0;100;5;3;5;3;7;192.168.1.5;;;" })
    bOk = bOk && !goveeConfigRead(p, &r);
  check(bOk, "bars: broken settings are refused");
  goveeDefaults(&c); strcpy(c.sku, "H619A"); goveeUseModel(&c, 15);
  check(c.mode == GOVEE_MODE_SEGMENTS && lampSegments(c.layout) == 20 && c.bars.segments == 10, "model: known strip");
  goveeDefaults(&c); strcpy(c.sku, "H9999"); goveeUseModel(&c, 0);
  check(goveeUntouched(c), "model: unknown model without account changes nothing");
  goveeUseModel(&c, 128);
  check(lampSegments(c.layout) == 128 && c.bars.segments == GOVEE_MAX_BAR_SEGMENTS && goveeConfigValid(c), "model: segments of the account");
  goveeDefaults(&c); memset(c.ip, '1', 3); strcpy(c.ip, "192.168.100.123"); memset(c.id, 'x', sizeof(c.id) - 1); memset(c.sku, 'y', sizeof(c.sku) - 1); memset(c.name, 'z', sizeof(c.name) - 1);
  c.mode = GOVEE_MODE_BARS; c.bars = { 30, 1, 1, 1 }; c.layout.side[0] = 100; c.layout.side[1] = 10; c.layout.side[2] = 10; c.layout.side[3] = 8;
  check(goveeConfigWrite(c, sz, sizeof(sz)) > 0 && goveeConfigRead(sz, &r) && !memcmp(&c, &r, sizeof(c)), "bars: longest settings fit");

  Sim s = sim(GOVEE_MODE_BARS);
  s.cfg.bars.segments = 5;
  run(s, 1000);
  check(s.bRazer && s.last.size() == (size_t)GOVEE_RAZER_RAW(10) && s.last[5] == 10 && s.last[6] == 30 && s.last[6 + 15] == 10, "bars: colors of both sides are sent");
  s.bWant = false;
  run(s, 1500);
  check(!s.bRazer && !s.state.on && s.state.brightness == 30, "bars: stop, light is as it was");

  s = sim(GOVEE_MODE_BARS);
  s.bWant = false; s.bNoFrame = true; s.cfg.enabled = 0;
  run(s, 500);
  const bool bQuiet = s.sent.empty();
  s.bTest = true;
  run(s, 1500);
  check(bQuiet && s.bRazer && s.state.brightness == 100 && s.last.size() == (size_t)GOVEE_RAZER_RAW(12) && s.last[6] == 255 && s.last[9] == 0 && s.last[11] == 255, "test light runs while everything is off");
  s.cfg.bars.swapped = 1;
  run(s, 200);
  check(s.last[9] == 255 && s.last[11] == 0, "test light: a change shows at once");
  s.bTest = false;
  run(s, 1500);
  check(s.light.State() == GOVEE_IDLE && !s.bRazer && !s.state.on && s.state.brightness == 30, "test light: afterwards the light is as it was");
  s = sim(GOVEE_MODE_BARS);
  run(s, 1000); s.bTest = true; run(s, 500);
  const bool bShown = s.last[6] == 255;
  s.bTest = false; s.sent.clear(); run(s, 500);
  check(bShown && s.last[6] == 30 && count(s, "turn") == 0 && s.light.State() == GOVEE_STREAM, "test light while the light runs");
  s = sim(GOVEE_MODE_SEGMENTS);
  s.bWant = false; s.bTest = true;
  run(s, 1000);
  check(s.sent.empty(), "test light only for two bars");
}

static std::string field(const std::string& name, const std::string& rest) { return "{\"fieldName\":\"" + name + "\"," + rest + "}"; }
static std::string options(int n) {
  std::string s = "\"options\":[";
  for (int i = 0; i < n; i++) s += (i ? "," : "") + std::string("{\"value\":") + std::to_string(i) + "}";
  return s + "]";
}
static std::string cap(const char* type, const std::string& fields) {
  return std::string("{\"type\":\"devices.capabilities.") + type + "\",\"instance\":\"x\",\"parameters\":{\"dataType\":\"STRUCT\",\"fields\":[" + fields + "]}}";
}
static std::string device(const std::string& id, const std::string& name, const std::string& caps) {
  return "{\"sku\":\"H619A\",\"device\":\"" + id + "\",\"deviceName\":\"" + name + "\",\"type\":\"devices.types.light\",\"capabilities\":[" + caps + "]}";
}
static bool cloudRead(const std::string& s, GoveeCloudList* p) {
  GoveeCloudReader r(p);
  for (char c : s) r.Feed(c);
  return r.Ok();
}

static void cloud() {
  GoveeCloudList l;
  const std::string onOff = "{\"type\":\"devices.capabilities.on_off\",\"instance\":\"powerSwitch\",\"parameters\":{\"dataType\":\"ENUM\",\"options\":[{\"name\":\"on\",\"value\":1}]}}";
  const std::string color = "{\"type\":\"devices.capabilities.color_setting\",\"instance\":\"colorRgb\",\"parameters\":{\"dataType\":\"INTEGER\",\"range\":{\"min\":0,\"max\":16777215}}}";
  const std::string rgb = field("rgb", "\"range\":{\"min\":0,\"max\":9999}");
  const std::string all = "{\"code\":200,\"message\":\"success\",\"data\":[" +
    device("1F:80:C5:32:32:36:72:4E", "B\\u00fcro \\ud83d\\ude00 \\\"TV\\\"", onOff + "," + color + "," +
      cap("segment_color_setting", field("segment", "\"size\":{\"min\":1,\"max\":15},\"elementRange\":{\"min\":0,\"max\":14}," + options(15)) + "," + rgb)) + "," +
    device("AA:01", "Steckdose", onOff) + "," +
    device("AA:02", "Bereich", cap("segment_color_setting", rgb + "," + field("segment", "\"elementRange\":{\"min\":0,\"max\":9}"))) + "," +
    device("AA:03", "Lampe", color) + "," +
    device("AA:04", "Gr\xc3\xb6\xc3\x9f" "e", cap("segment_color_setting", "{\"size\":{\"min\":1,\"max\":7},\"fieldName\":\"segment\"}")) + "]}";
  check(cloudRead(all, &l) && l.count == 4, "cloud: lights only, not the plug");
  check(l.device[0].segments == 15 && l.device[1].segments == 10 && l.device[2].segments == 0 && l.device[3].segments == 7,
    "cloud: segments from options, range and size, none for a lamp with one color");
  check(std::string(l.device[0].name) == "B\xc3\xbcro \xf0\x9f\x98\x80 TV" && std::string(l.device[3].name) == "Gr\xc3\xb6\xc3\x9f" "e", "cloud: names with umlauts and emoji, no quotes");
  check(goveeCloudFind(&l, "1f80c5323236724e") == &l.device[0] && goveeCloudFind(&l, "AA:02") == &l.device[1], "cloud: found by the id of the LAN scan");
  check(goveeCloudFind(&l, "AA:0") == NULL && goveeCloudFind(&l, "") == NULL && goveeCloudFind(NULL, "AA:02") == NULL, "cloud: unknown id");
  bool bShort = true;
  for (size_t i = 0; i < all.size(); i++) bShort = bShort && !cloudRead(all.substr(0, i), &l);
  check(bShort, "cloud: an answer that ends early is an error at every length");
  check(!cloudRead("{\"code\":401,\"message\":\"no\"}", &l) && !cloudRead("<html></html>", &l), "cloud: error answers");
  check(cloudRead("{\"code\":200,\"data\":[]}", &l) && l.count == 0, "cloud: account without devices");
  std::string many;
  for (int i = 0; i < 40; i++) many += (i ? "," : "") + device("BB:" + std::to_string(i), "x", color);
  check(cloudRead("{\"code\":200,\"data\":[" + many + "]}", &l) && l.count == GOVEE_CLOUD_DEVICES, "cloud: more devices than places");
  cloudRead(std::string(500, '[') + std::string(500, '{') + "\"\\uzzzz\\ud800\":\"\\udc00\"" + std::string(2000, '}'), &l);
  check(true, "cloud: nonsense does no harm");

  check(goveeKeyValid("12345678-abcd-ABCD-9999-123456789012") && !goveeKeyValid("-") && !goveeKeyValid("") &&
    !goveeKeyValid("12345678-abcd-ABCD\r\nHost: x") && !goveeKeyValid(std::string(65, 'a').c_str()) && goveeKeyValid(std::string(64, 'a').c_str()), "cloud: keys");
  bool bSum = true;
  for (int n = 1; n <= GOVEE_MAX_SEGMENTS; n++) {
    LampLayout y = {};
    goveeSuggestLayout(n, &y);
    bSum = bSum && lampSegments(y) == n && y.side[LAMP_LEFT] == y.side[LAMP_RIGHT];
  }
  LampLayout y = {};
  goveeSuggestLayout(16, &y);
  check(bSum && y.side[LAMP_TOP] == 5 && y.side[LAMP_LEFT] == 3, "cloud: suggested layout has all segments");
}

int main() {
  packets();
  answers();
  settings();
  mapping();
  light();
  bars();
  cloud();
  printf(g_iFail ? "%d FAILED\n" : "all ok\n", g_iFail);
  return g_iFail ? 1 : 0;
}
