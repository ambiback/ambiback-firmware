// HueStream packets of the Hue Entertainment API: version 1 (light IDs of an entertainment group) for
// old bridge software, version 2 (channels of an entertainment area) for all others. Colors are RGB.
// No Arduino dependency, tested on a PC by tests/hue_dtls_test.cpp.
#ifndef huestream_h
#define huestream_h

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "huearea.h"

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

// Version 2: ID of the area behind the header, then channels instead of lights
#define HUE_STREAM2_HEADER_LENGTH (HUE_STREAM_HEADER_LENGTH + HUE_UUID_LENGTH)
#define HUE_STREAM2_CHANNEL_LENGTH 7
#define HUE_STREAM2_MAX_LENGTH (HUE_STREAM2_HEADER_LENGTH + HUE_AREA_MAX_CHANNELS * HUE_STREAM2_CHANNEL_LENGTH)

static inline size_t hueStream2Begin(uint8_t* pbBuf, uint8_t bSequence, const HueArea* pArea) {
  hueStreamBegin(pbBuf);
  pbBuf[9] = 0x02;      // Version 2.0
  pbBuf[11] = bSequence;
  memcpy(pbBuf + HUE_STREAM_HEADER_LENGTH, pArea->szID, HUE_UUID_LENGTH);
  return HUE_STREAM2_HEADER_LENGTH;
}

// Appends all channels of one light (a light strip can have several), returns the new packet length
static inline size_t hueStream2AddLight(uint8_t* pbBuf, size_t stLen, const HueArea* pArea, int iLightID, uint8_t bRed, uint8_t bGreen, uint8_t bBlue) {
  for (int i = 0; i < pArea->iChannels; i++) {
    if (pArea->channels[i].iLight != iLightID || stLen + HUE_STREAM2_CHANNEL_LENGTH > HUE_STREAM2_MAX_LENGTH)
      continue;
    uint8_t* ptr = pbBuf + stLen;
    ptr[0] = pArea->channels[i].bChannel;
    ptr[1] = ptr[2] = bRed;     // 16 bit, 255 becomes 65535
    ptr[3] = ptr[4] = bGreen;
    ptr[5] = ptr[6] = bBlue;
    stLen += HUE_STREAM2_CHANNEL_LENGTH;
  }
  return stLen;
}

#endif
