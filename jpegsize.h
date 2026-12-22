// Size of a JPEG picture from its own header (SOF marker).
// The camera driver reports the size it asked the sensor for. The M5Stack Unit CamS3-5MP can deliver
// another one: 640x480 while 320x240 was set, so all positions in the picture were wrong.
// No Arduino dependency, tested on a PC by tests/jpegsize_test.cpp.
#ifndef jpegsize_h
#define jpegsize_h

#include <stddef.h>
#include <stdint.h>

// false (values unchanged) if there is no valid size
static inline bool jpegSize(const uint8_t* pbData, size_t stLen, int* piWidth, int* piHeight) {
  if (pbData == NULL || stLen < 4 || pbData[0] != 0xFF || pbData[1] != 0xD8) return false;
  size_t pos = 2;
  while (pos + 4 <= stLen) {
    if (pbData[pos] != 0xFF) return false;
    const uint8_t bMarker = pbData[pos + 1];
    if (bMarker == 0xFF) { pos++; continue; }            // fill byte
    if (bMarker == 0xDA || bMarker == 0xD9) return false; // picture data starts, no size found
    const size_t stSegment = ((size_t)pbData[pos + 2] << 8) | pbData[pos + 3];
    if (stSegment < 2) return false;
    // SOF0 to SOF15 without DHT, JPG and DAC
    if (bMarker >= 0xC0 && bMarker <= 0xCF && bMarker != 0xC4 && bMarker != 0xC8 && bMarker != 0xCC) {
      if (stSegment < 7 || pos + 9 > stLen) return false;
      const int iHeight = (pbData[pos + 5] << 8) | pbData[pos + 6];
      const int iWidth = (pbData[pos + 7] << 8) | pbData[pos + 8];
      if (iWidth == 0 || iHeight == 0) return false;
      *piWidth = iWidth;
      *piHeight = iHeight;
      return true;
    }
    pos += 2 + stSegment;
  }
  return false;
}

#endif
