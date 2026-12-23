// Reads JSON byte by byte without storing it, for answers that are too long for the memory.
// No Arduino dependency, tested on a PC by tests/hue_area_test.cpp and tests/govee_test.cpp.
#ifndef jsonreader_h
#define jsonreader_h

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Minimal JSON reader: reports single values and the end of objects, with the keys leading there
class JsonReader {
public:
  JsonReader() : m_iDepth(0), m_bString(false), m_bEscape(false), m_bExpectKey(false), m_bWasString(false), m_stLen(0),
    m_iHexDigits(0), m_uHex(0), m_uHigh(0) {
    memset(m_szKeys, 0, sizeof(m_szKeys));
    memset(m_bObject, 0, sizeof(m_bObject));
  }
  virtual ~JsonReader() {}

  void Feed(char c) {
    if (m_bString) {
      if (m_iHexDigits > 0) Hex(c);
      else if (m_bEscape) {
        m_bEscape = false;
        if (c == 'u') { m_iHexDigits = 4; m_uHex = 0; }
        else Append(strchr("bfnrt", c) != NULL ? ' ' : c);
      }
      else if (c == '\\') m_bEscape = true;
      else if (c == '"') { m_bString = false; m_bWasString = true; }
      else Append(c);
      return;
    }
    switch (c) {
      case '"':
        m_bString = true;
        m_stLen = 0;
        m_iHexDigits = 0;
        m_uHigh = 0;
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
  // \uXXXX as UTF-8, two of them for characters above FFFF
  void Hex(char c) {
    m_uHex = (m_uHex << 4) | (uint32_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    m_uHex &= 0xFFFF;
    if (--m_iHexDigits > 0) return;
    if (m_uHex >= 0xD800 && m_uHex < 0xDC00) { m_uHigh = m_uHex; return; }
    uint32_t u = m_uHex;
    if (u >= 0xDC00 && u < 0xE000) {
      if (m_uHigh == 0) return;
      u = 0x10000 + ((m_uHigh - 0xD800) << 10) + (u - 0xDC00);
    }
    m_uHigh = 0;
    if (u < 0x80) Append((char)(u < 0x20 ? ' ' : u));
    else {
      const int iMore = (u < 0x800 ? 1 : (u < 0x10000 ? 2 : 3));
      static const uint8_t abLead[4] = { 0, 0xC0, 0xE0, 0xF0 };
      Append((char)(abLead[iMore] | (u >> (6 * iMore))));
      for (int i = iMore - 1; i >= 0; i--) Append((char)(0x80 | ((u >> (6 * i)) & 0x3F)));
    }
  }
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
  int m_iHexDigits;
  uint32_t m_uHex, m_uHigh;
  char m_szText[TEXT_SIZE];
  char m_szKeys[MAX_DEPTH][KEY_SIZE];
  bool m_bObject[MAX_DEPTH];
};

#endif
