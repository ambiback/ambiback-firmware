#ifndef goveeprotocol_h
#define goveeprotocol_h

/* Packets of the Govee LAN API (JSON over UDP) and the settings of one light.
   "LAN Control" must be switched on for the light in the Govee Home app.
   - scan request to the multicast group, port 4001; answers and states come to port 4002
   - commands to the light, port 4003
   - one color for the light: "colorwc", works with every model
   - one color per segment: "razer" (behind Govee's DreamView), not documented by Govee and
     not supported by every model
   No Arduino dependencies, host test: tests/govee_test.cpp */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lampmap.h"

#define GOVEE_GROUP "239.255.255.250"
#define GOVEE_SCAN_PORT 4001
#define GOVEE_ANSWER_PORT 4002
#define GOVEE_CONTROL_PORT 4003

#define GOVEE_MAX_SEGMENTS 128   /* per light, sum of the four sides */
#define GOVEE_ID_MAX 24          /* "1F:80:C5:32:32:36:72:4E" */
#define GOVEE_SKU_MAX 12
#define GOVEE_NAME_MAX 33
#define GOVEE_IP_MAX 16
#define GOVEE_CONFIG_MAX 160
/* Longest packet: razer colors, BB len len B0 00 count RGB.. xor in base64 plus the JSON around it */
#define GOVEE_RAZER_RAW(n) (7 + 3 * (n))
#define GOVEE_PACKET_MAX (((GOVEE_RAZER_RAW(GOVEE_MAX_SEGMENTS) + 2) / 3) * 4 + 64)

#define GOVEE_MODE_SEGMENTS 0
#define GOVEE_MODE_SINGLE 1

static const char GOVEE_SCAN[] = "{\"msg\":{\"cmd\":\"scan\",\"data\":{\"account_topic\":\"reserve\"}}}";
static const char GOVEE_STATUS[] = "{\"msg\":{\"cmd\":\"devStatus\",\"data\":{}}}";

struct GoveeStatus {
  bool on;
  uint8_t brightness;    /* 1..100 percent, 0 = not reported */
  uint8_t rgb[3];
  uint16_t kelvin;       /* 0 when the light shows a color */
};

struct GoveeFound {
  char ip[GOVEE_IP_MAX];
  char id[GOVEE_ID_MAX];
  char sku[GOVEE_SKU_MAX];
};

/* Settings of one light. ip empty = slot not in use. */
struct GoveeConfig {
  char ip[GOVEE_IP_MAX];
  char id[GOVEE_ID_MAX];
  char sku[GOVEE_SKU_MAX];
  char name[GOVEE_NAME_MAX];
  uint8_t enabled;
  uint8_t mode;          /* GOVEE_MODE_* */
  uint8_t brightness;    /* 1..100 percent */
  LampLayout layout;
};

/* --- Requests ----------------------------------------------------------------------- */

/* All of them return the length without the final 0, or 0 when szOut is too small. */
inline int goveeLen(int n, size_t stMax) { return (n > 0 && (size_t)n < stMax) ? n : 0; }

inline int goveeTurn(bool bOn, char* szOut, size_t stMax) {
  return goveeLen(snprintf(szOut, stMax, "{\"msg\":{\"cmd\":\"turn\",\"data\":{\"value\":%d}}}", bOn ? 1 : 0), stMax);
}

inline int goveeBrightness(int iPercent, char* szOut, size_t stMax) {
  if (iPercent < 1) iPercent = 1;
  if (iPercent > 100) iPercent = 100;
  return goveeLen(snprintf(szOut, stMax, "{\"msg\":{\"cmd\":\"brightness\",\"data\":{\"value\":%d}}}", iPercent), stMax);
}

/* Color, or white of iKelvin (2000..9000) when that is not 0 */
inline int goveeColor(uint8_t r, uint8_t g, uint8_t b, int iKelvin, char* szOut, size_t stMax) {
  if (iKelvin != 0) {
    if (iKelvin < 2000) iKelvin = 2000;
    if (iKelvin > 9000) iKelvin = 9000;
  }
  return goveeLen(snprintf(szOut, stMax,
    "{\"msg\":{\"cmd\":\"colorwc\",\"data\":{\"color\":{\"r\":%d,\"g\":%d,\"b\":%d},\"colorTemInKelvin\":%d}}}",
    r, g, b, iKelvin), stMax);
}

/* Base64 written piece by piece, so the binary packet needs no buffer of its own */
struct GoveeBase64 {
  char* p;
  uint32_t uBits;
  int iBytes;
  uint8_t bXor;
  explicit GoveeBase64(char* pOut) : p(pOut), uBits(0), iBytes(0), bXor(0) {}
  static char digit(uint32_t u) {
    return "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"[u & 63];
  }
  void add(uint8_t b) {
    bXor ^= b;
    uBits = (uBits << 8) | b;
    if (++iBytes < 3) return;
    for (int i = 18; i >= 0; i -= 6) *p++ = digit(uBits >> i);
    uBits = 0;
    iBytes = 0;
  }
  void end() {
    if (iBytes == 1) {
      *p++ = digit(uBits >> 2); *p++ = digit(uBits << 4); *p++ = '='; *p++ = '=';
    } else if (iBytes == 2) {
      *p++ = digit(uBits >> 10); *p++ = digit(uBits >> 4); *p++ = digit(uBits << 2); *p++ = '=';
    }
    iBytes = 0;
  }
};

/* {"msg":{"cmd":"razer","data":{"pt":"<BB len len type data xor>"}}} */
inline int goveeRazer(uint8_t bType, const uint8_t* pHead, int iHead, const uint8_t* pData, int iData, char* szOut, size_t stMax) {
  static const char szBegin[] = "{\"msg\":{\"cmd\":\"razer\",\"data\":{\"pt\":\"";
  static const char szEnd[] = "\"}}}";
  const int iLen = iHead + iData;
  const size_t stBase64 = (size_t)((4 + iLen + 1 + 2) / 3) * 4;
  if (sizeof(szBegin) - 1 + stBase64 + sizeof(szEnd) > stMax) return 0;
  memcpy(szOut, szBegin, sizeof(szBegin) - 1);
  GoveeBase64 b(szOut + sizeof(szBegin) - 1);
  b.add(0xBB);
  b.add((uint8_t)(iLen >> 8));
  b.add((uint8_t)iLen);
  b.add(bType);
  for (int i = 0; i < iHead; i++) b.add(pHead[i]);
  for (int i = 0; i < iData; i++) b.add(pData[i]);
  b.add(b.bXor);
  b.end();
  memcpy(b.p, szEnd, sizeof(szEnd));
  return (int)(b.p - szOut) + (int)sizeof(szEnd) - 1;
}

/* Segments mode on or off */
inline int goveeRazerSwitch(bool bOn, char* szOut, size_t stMax) {
  const uint8_t bValue = bOn ? 1 : 0;
  return goveeRazer(0xB1, &bValue, 1, NULL, 0, szOut, stMax);
}

/* One color per segment */
inline int goveeRazerColors(const uint8_t* pRgb, int iCount, char* szOut, size_t stMax) {
  if (iCount < 1 || iCount > GOVEE_MAX_SEGMENTS) return 0;
  const uint8_t aHead[2] = { 0, (uint8_t)iCount };   /* 0 = no gradient */
  return goveeRazer(0xB0, aHead, 2, pRgb, iCount * 3, szOut, stMax);
}

/* --- Answers ------------------------------------------------------------------------ */

/* Finds the value of a key at any depth: the keys used here are unique in the answers.
   No JSON library: these packets come from anywhere in the network, a parser that works
   recursively could be driven through the small stack of the task. Keys inside of string
   values are not taken for keys. NULL when there is no such key. */
inline const char* goveeJsonValue(const char* p, const char* pszKey) {
  const size_t stKey = strlen(pszKey);
  while (*p) {
    if (*p++ != '"') continue;
    const char* pszText = p;
    while (*p && *p != '"') {
      if (*p == '\\' && p[1]) p++;
      p++;
    }
    if (!*p) return NULL;
    const size_t stText = (size_t)(p - pszText);
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') continue;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (stText == stKey && memcmp(pszText, pszKey, stKey) == 0) return p;
  }
  return NULL;
}

/* Text without the characters that would need escaping in JSON or in the settings */
inline void goveeCleanText(const char* pszIn, size_t stIn, char* szOut, size_t stMax) {
  size_t n = 0;
  for (size_t i = 0; i < stIn && pszIn[i] && n + 1 < stMax; i++) {
    const unsigned char c = (unsigned char)pszIn[i];
    if (c < 0x20 || c == 0x7F || c == '"' || c == '\\' || c == ';' || c == '<' || c == '>') continue;
    szOut[n++] = (char)c;
  }
  /* No half UTF-8 character at the end */
  size_t c = n;
  while (c > 0 && ((unsigned char)szOut[c - 1] & 0xC0) == 0x80) c--;
  if (c > 0 && (unsigned char)szOut[c - 1] >= 0xC0) {
    const unsigned char u = (unsigned char)szOut[c - 1];
    const size_t stNeed = (u >= 0xF0 ? 4 : (u >= 0xE0 ? 3 : 2));
    if (n - (c - 1) != stNeed) n = c - 1;
  } else if (c == 0) {
    n = 0;
  }
  szOut[n] = 0;
}

inline bool goveeJsonText(const char* pszJson, const char* pszKey, char* szOut, size_t stMax) {
  szOut[0] = 0;
  const char* p = goveeJsonValue(pszJson, pszKey);
  if (p == NULL || *p != '"') return false;
  const char* pszEnd = strchr(++p, '"');
  if (pszEnd == NULL) return false;
  goveeCleanText(p, (size_t)(pszEnd - p), szOut, stMax);
  return szOut[0] != 0;
}

inline bool goveeJsonNumber(const char* pszJson, const char* pszKey, int iMin, int iMax, int* piOut) {
  const char* p = goveeJsonValue(pszJson, pszKey);
  if (p == NULL || !(*p == '-' || (*p >= '0' && *p <= '9'))) return false;
  const long l = strtol(p, NULL, 10);
  *piOut = (l < iMin ? iMin : (l > iMax ? iMax : (int)l));
  return true;
}

inline bool goveeIsCommand(const char* pszJson, const char* pszCmd) {
  char szCmd[16];
  return goveeJsonText(pszJson, "cmd", szCmd, sizeof(szCmd)) && strcmp(szCmd, pszCmd) == 0;
}

/* Answer to the scan. The address comes from the packet, not from the text. */
inline bool goveeParseScan(const char* pszJson, GoveeFound* pOut) {
  if (!goveeIsCommand(pszJson, "scan")) return false;
  goveeJsonText(pszJson, "device", pOut->id, sizeof(pOut->id));
  goveeJsonText(pszJson, "sku", pOut->sku, sizeof(pOut->sku));
  return pOut->id[0] != 0 || pOut->sku[0] != 0;
}

inline bool goveeParseStatus(const char* pszJson, GoveeStatus* pOut) {
  int iOn, i;
  if (!goveeIsCommand(pszJson, "devStatus") || !goveeJsonNumber(pszJson, "onOff", 0, 1, &iOn)) return false;
  pOut->on = (iOn == 1);
  pOut->brightness = goveeJsonNumber(pszJson, "brightness", 0, 100, &i) ? (uint8_t)i : 0;
  static const char* const aKey[3] = { "r", "g", "b" };
  for (int c = 0; c < 3; c++) pOut->rgb[c] = goveeJsonNumber(pszJson, aKey[c], 0, 255, &i) ? (uint8_t)i : 0;
  pOut->kelvin = goveeJsonNumber(pszJson, "colorTemInKelvin", 0, 20000, &i) ? (uint16_t)i : 0;
  return true;
}

/* --- Settings ----------------------------------------------------------------------- */

/* Address of one device as a.b.c.d, written without leading zeros. Refuses 0.x, 127.x,
   multicast and broadcast. */
inline bool goveeParseIp(const char* psz, char szOut[GOVEE_IP_MAX]) {
  uint8_t a[4];
  for (int i = 0; i < 4; i++) {
    int n = 0, iValue = 0;
    while (*psz >= '0' && *psz <= '9' && n < 3) { iValue = iValue * 10 + (*psz++ - '0'); n++; }
    if (n == 0 || iValue > 255) return false;
    a[i] = (uint8_t)iValue;
    if (*psz++ != (i < 3 ? '.' : 0)) return false;
  }
  if (a[0] == 0 || a[0] == 127 || a[0] >= 224 || a[3] == 255 || a[3] == 0) return false;
  snprintf(szOut, GOVEE_IP_MAX, "%d.%d.%d.%d", a[0], a[1], a[2], a[3]);
  return true;
}

inline void goveeDefaults(GoveeConfig* p) {
  memset(p, 0, sizeof(*p));
  p->enabled = 1;
  p->mode = GOVEE_MODE_SEGMENTS;
  p->brightness = 100;
  p->layout.side[LAMP_TOP] = p->layout.side[LAMP_BOTTOM] = 5;
  p->layout.side[LAMP_LEFT] = p->layout.side[LAMP_RIGHT] = 3;
  p->layout.direction = 7;   /* from the bottom left upwards, clockwise */
}

inline bool goveeConfigValid(const GoveeConfig& c) {
  const int n = lampSegments(c.layout);
  return c.enabled <= 1 && c.mode <= GOVEE_MODE_SINGLE && c.brightness >= 1 && c.brightness <= 100 &&
    c.layout.direction >= 1 && c.layout.direction <= LAMP_DIRECTIONS && n >= 1 && n <= GOVEE_MAX_SEGMENTS;
}

/* "1;enabled;mode;brightness;top;right;bottom;left;direction;ip;id;sku;name" */
inline int goveeConfigWrite(const GoveeConfig& c, char* szOut, size_t stMax) {
  return goveeLen(snprintf(szOut, stMax, "1;%d;%d;%d;%d;%d;%d;%d;%d;%s;%s;%s;%s", c.enabled, c.mode, c.brightness,
    c.layout.side[LAMP_TOP], c.layout.side[LAMP_RIGHT], c.layout.side[LAMP_BOTTOM], c.layout.side[LAMP_LEFT],
    c.layout.direction, c.ip, c.id, c.sku, c.name), stMax);
}

inline bool goveeConfigRead(const char* psz, GoveeConfig* pOut) {
  GoveeConfig c;
  goveeDefaults(&c);
  int a[9];
  for (int i = 0; i < 9; i++) {
    char* pszEnd;
    if (*psz < '0' || *psz > '9') return false;
    const long l = strtol(psz, &pszEnd, 10);
    if (l > 255 || *pszEnd != ';') return false;
    a[i] = (int)l;
    psz = pszEnd + 1;
  }
  if (a[0] != 1) return false;
  char szIp[GOVEE_IP_MAX + 1];
  struct { char* p; size_t st; } aText[4] = { { szIp, sizeof(szIp) }, { c.id, sizeof(c.id) }, { c.sku, sizeof(c.sku) }, { c.name, sizeof(c.name) } };
  for (int i = 0; i < 4; i++) {
    const char* pszEnd = strchr(psz, ';');
    if ((pszEnd == NULL) != (i == 3)) return false;
    goveeCleanText(psz, pszEnd ? (size_t)(pszEnd - psz) : strlen(psz), aText[i].p, aText[i].st);
    if (pszEnd != NULL) psz = pszEnd + 1;
  }
  c.enabled = (uint8_t)a[1];
  c.mode = (uint8_t)a[2];
  c.brightness = (uint8_t)a[3];
  c.layout.side[LAMP_TOP] = (uint8_t)a[4];
  c.layout.side[LAMP_RIGHT] = (uint8_t)a[5];
  c.layout.side[LAMP_BOTTOM] = (uint8_t)a[6];
  c.layout.side[LAMP_LEFT] = (uint8_t)a[7];
  c.layout.direction = (uint8_t)a[8];
  if (!goveeParseIp(szIp, c.ip) || !goveeConfigValid(c)) return false;
  *pOut = c;
  return true;
}

#endif
