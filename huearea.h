// Reads the entertainment areas of a Hue bridge from its API version 2 (CLIP v2).
// The list of all areas can be 40 KB and more, so it is never stored: the parsers take it
// byte by byte and keep only the area they look for.
// No Arduino dependency, tested on a PC by tests/hue_area_test.cpp.
#ifndef huearea_h
#define huearea_h

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define HUE_UUID_LENGTH 36
#define HUE_AREA_MAX_CHANNELS 20        // Limit of the bridge

struct HueAreaChannel {
  uint8_t bChannel;
  int iLight;                           // ID of the light in the old API, -1 if unknown
  char szService[HUE_UUID_LENGTH + 1];  // Entertainment service of the light
};

struct HueArea {
  bool bFound;
  char szID[HUE_UUID_LENGTH + 1];
  int iChannels;
  HueAreaChannel channels[HUE_AREA_MAX_CHANNELS];
};

// Minimal JSON reader: reports single values and the end of objects, with the keys leading there
class HueJsonReader {
public:
  HueJsonReader() : m_iDepth(0), m_bString(false), m_bEscape(false), m_bExpectKey(false), m_bWasString(false), m_stLen(0) {
    memset(m_szKeys, 0, sizeof(m_szKeys));
    memset(m_bObject, 0, sizeof(m_bObject));
  }
  virtual ~HueJsonReader() {}

  void Feed(char c) {
    if (m_bString) {
      if (m_bEscape) { m_bEscape = false; Append(c); }
      else if (c == '\\') m_bEscape = true;
      else if (c == '"') { m_bString = false; m_bWasString = true; }
      else Append(c);
      return;
    }
    switch (c) {
      case '"':
        m_bString = true;
        m_stLen = 0;
        break;
      case ':':
        if (m_bExpectKey) {
          if (m_iDepth < MAX_DEPTH) {
            size_t stLen = (m_stLen < KEY_SIZE - 1 ? m_stLen : KEY_SIZE - 1);
            memcpy(m_szKeys[m_iDepth], m_szText, stLen);
            m_szKeys[m_iDepth][stLen] = '\0';
          }
          m_bExpectKey = false;
          ClearText();
        }
        break;
      case ',':
        EndValue();
        m_bExpectKey = InObject();
        break;
      case '{':
      case '[':
        ClearText();
        m_iDepth++;
        if (m_iDepth < MAX_DEPTH) {
          m_bObject[m_iDepth] = (c == '{');
          m_szKeys[m_iDepth][0] = '\0';
        }
        m_bExpectKey = (c == '{');
        break;
      case '}':
      case ']':
        EndValue();
        if (c == '}' && m_iDepth < MAX_DEPTH)
          OnObjectEnd(m_iDepth);
        if (m_iDepth > 0) m_iDepth--;
        m_bExpectKey = false;
        break;
      case ' ': case '\t': case '\r': case '\n':
        break;
      default:
        Append(c);
    }
  }

protected:
  enum { MAX_DEPTH = 12, KEY_SIZE = 16, TEXT_SIZE = 48 };
  // The value of the last key at iDepth
  virtual void OnValue(int iDepth, const char* pszValue) = 0;
  virtual void OnObjectEnd(int iDepth) = 0;
  bool Key(int iDepth, const char* pszKey) const { return strcmp(m_szKeys[iDepth], pszKey) == 0; }

private:
  bool InObject() const { return m_iDepth < MAX_DEPTH && m_bObject[m_iDepth]; }
  void ClearText() { m_stLen = 0; m_bWasString = false; }
  void Append(char c) { if (m_stLen < TEXT_SIZE - 1) m_szText[m_stLen++] = c; }
  void EndValue() {
    if ((m_stLen > 0 || m_bWasString) && InObject() && !m_bExpectKey) {
      m_szText[m_stLen] = '\0';
      OnValue(m_iDepth, m_szText);
    }
    ClearText();
  }

  int m_iDepth;
  bool m_bString, m_bEscape, m_bExpectKey, m_bWasString;
  size_t m_stLen;
  char m_szText[TEXT_SIZE];
  char m_szKeys[MAX_DEPTH][KEY_SIZE];
  bool m_bObject[MAX_DEPTH];
};

static inline void hueCopyUuid(char* pszDest, const char* pszSource) {
  size_t stLen = strlen(pszSource);
  if (stLen != HUE_UUID_LENGTH) stLen = 0;
  memcpy(pszDest, pszSource, stLen);
  pszDest[stLen] = '\0';
}

// GET /clip/v2/resource/entertainment_configuration: finds the area with the old group ID
//   {"data":[{"id":"..","id_v1":"/groups/204","channels":[{"channel_id":0,"members":[{"service":{"rid":".."}}]}]}]}
class HueAreaReader : public HueJsonReader {
public:
  HueAreaReader(int iGroupID, HueArea* pArea) : m_iGroupID(iGroupID), m_pArea(pArea) {
    memset(pArea, 0, sizeof(*pArea));
    Reset();
  }

protected:
  void OnValue(int iDepth, const char* pszValue) {
    if (m_pArea->bFound || !Key(1, "data")) return;
    if (iDepth == 3 && Key(3, "id"))
      hueCopyUuid(m_pArea->szID, pszValue);
    else if (iDepth == 3 && Key(3, "id_v1"))
      m_bMatch = (strncmp(pszValue, "/groups/", 8) == 0 && atoi(pszValue + 8) == m_iGroupID);
    else if (iDepth == 5 && Key(3, "channels") && Key(5, "channel_id"))
      m_iChannel = atoi(pszValue);
    else if (iDepth == 8 && Key(3, "channels") && Key(5, "members") && Key(7, "service") && Key(8, "rid") && m_szService[0] == '\0')
      hueCopyUuid(m_szService, pszValue);
  }
  void OnObjectEnd(int iDepth) {
    if (m_pArea->bFound || !Key(1, "data")) return;
    if (iDepth == 5 && Key(3, "channels")) {
      if (m_iChannel >= 0 && m_iChannel <= 255 && m_szService[0] != '\0' && m_pArea->iChannels < HUE_AREA_MAX_CHANNELS) {
        HueAreaChannel* pChannel = &m_pArea->channels[m_pArea->iChannels++];
        pChannel->bChannel = (uint8_t) m_iChannel;
        pChannel->iLight = -1;
        memcpy(pChannel->szService, m_szService, sizeof(m_szService));
      }
      m_iChannel = -1;
      m_szService[0] = '\0';
    } else if (iDepth == 3) {
      if (m_bMatch && m_pArea->szID[0] != '\0')
        m_pArea->bFound = true;
      else
        Reset();
    }
  }

private:
  void Reset() {
    m_pArea->szID[0] = '\0';
    m_pArea->iChannels = 0;
    m_bMatch = false;
    m_iChannel = -1;
    m_szService[0] = '\0';
  }
  int m_iGroupID;
  HueArea* m_pArea;
  bool m_bMatch;
  int m_iChannel;
  char m_szService[HUE_UUID_LENGTH + 1];
};

// GET /clip/v2/resource/entertainment: which light belongs to the service of each channel
//   {"data":[{"id":"..","id_v1":"/lights/3"}]}
class HueServiceReader : public HueJsonReader {
public:
  explicit HueServiceReader(HueArea* pArea) : m_pArea(pArea), m_iLight(-1) { m_szID[0] = '\0'; }

protected:
  void OnValue(int iDepth, const char* pszValue) {
    if (iDepth != 3 || !Key(1, "data")) return;
    if (Key(3, "id"))
      hueCopyUuid(m_szID, pszValue);
    else if (Key(3, "id_v1") && strncmp(pszValue, "/lights/", 8) == 0)
      m_iLight = atoi(pszValue + 8);
  }
  void OnObjectEnd(int iDepth) {
    if (iDepth != 3 || !Key(1, "data")) return;
    for (int i = 0; m_iLight >= 0 && m_szID[0] != '\0' && i < m_pArea->iChannels; i++) {
      if (strcmp(m_pArea->channels[i].szService, m_szID) == 0)
        m_pArea->channels[i].iLight = m_iLight;
    }
    m_iLight = -1;
    m_szID[0] = '\0';
  }

private:
  HueArea* m_pArea;
  int m_iLight;
  char m_szID[HUE_UUID_LENGTH + 1];
};

// Channels whose light is known. 0: nothing can be streamed to this area
static inline int hueAreaMapped(const HueArea* pArea) {
  int iCount = 0;
  for (int i = 0; pArea->bFound && i < pArea->iChannels; i++)
    if (pArea->channels[i].iLight >= 0) iCount++;
  return iCount;
}

#endif
