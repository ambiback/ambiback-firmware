// HueStream packets of the Hue Entertainment API, version 1 (light IDs of an entertainment group, RGB).
// No Arduino dependency, tested on a PC by tests/hue_dtls_test.cpp.
#ifndef huestream_h
#define huestream_h

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define HUE_STREAM_MAX_LIGHTS 10        // Limit of the bridge for version 1
#define HUE_STREAM_HEADER_LENGTH 16
#define HUE_STREAM_LIGHT_LENGTH 9
#define HUE_STREAM_MAX_LENGTH (HUE_STREAM_HEADER_LENGTH + HUE_STREAM_MAX_LIGHTS * HUE_STREAM_LIGHT_LENGTH)

// Writes the header, returns the packet length so far
static inline size_t hueStreamBegin(uint8_t* pbBuf) {
  memset(pbBuf, 0, HUE_STREAM_HEADER_LENGTH);
  memcpy(pbBuf, "HueStream", 9);
  pbBuf[9] = 0x01;      // Version 1.0
  // [11] sequence (ignored by the bridge), [14] color space 0 = RGB, others reserved
  return HUE_STREAM_HEADER_LENGTH;
}

// Appends one light, returns the new packet length. A light that does not fit is left out.
static inline size_t hueStreamAddLight(uint8_t* pbBuf, size_t stLen, int iLightID, uint8_t bRed, uint8_t bGreen, uint8_t bBlue) {
  if (stLen + HUE_STREAM_LIGHT_LENGTH > HUE_STREAM_MAX_LENGTH)
    return stLen;
  uint8_t* ptr = pbBuf + stLen;
  ptr[0] = 0x00;        // Type light
  ptr[1] = (uint8_t)((iLightID >> 8) & 0xFF);
  ptr[2] = (uint8_t)(iLightID & 0xFF);
  ptr[3] = bRed;        // 16 bit big endian, 8 bit value in the high byte
  ptr[4] = 0;
  ptr[5] = bGreen;
  ptr[6] = 0;
  ptr[7] = bBlue;
  ptr[8] = 0;
  return stLen + HUE_STREAM_LIGHT_LENGTH;
}

#endif
