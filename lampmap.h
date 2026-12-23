#ifndef lampmap_h
#define lampmap_h

/* Colors of the LED strip around the TV -> colors of a lamp with several segments.
   Used by Govee (goveehelper.cpp) and meant for further network lamps. No Arduino
   dependencies, host test: tests/govee_test.cpp */

#include <stdint.h>
#include <string.h>

/* Same values as the setup directions in ledhelper.h:
   1..4 right, top, left, bottom counterclockwise, 5..8 the same clockwise (seen from the front) */
#define LAMP_DIRECTIONS 8
#define LAMP_FRAME_LEDS 256

/* Sides in clockwise order, like SIDE_* in ledhelper.h */
enum { LAMP_TOP = 0, LAMP_RIGHT = 1, LAMP_BOTTOM = 2, LAMP_LEFT = 3 };

/* The LED strip: colors in strip order and how it runs around the TV */
struct LampFrame {
  uint8_t rgb[LAMP_FRAME_LEDS * 3];
  uint16_t count;        /* LEDs in rgb */
  uint8_t horizontal;    /* LEDs at the top and at the bottom */
  uint8_t vertical;      /* LEDs at the left and at the right */
  uint8_t direction;
};

/* The lamp: segments at each side (LAMP_TOP..LAMP_LEFT) and how it runs around the TV */
struct LampLayout {
  uint8_t side[4];
  uint8_t direction;
};

inline int lampSegments(const LampLayout& l) {
  return l.side[0] + l.side[1] + l.side[2] + l.side[3];
}

/* Sides in the order of the strip. Unknown directions count as 1, like in LEDHelper::GetSideOrder. */
inline bool lampSideOrder(uint8_t bDirection, uint8_t aOrder[4]) {
  static const uint8_t aFirst[4] = { LAMP_RIGHT, LAMP_TOP, LAMP_LEFT, LAMP_BOTTOM };
  if (bDirection < 1 || bDirection > LAMP_DIRECTIONS) bDirection = 1;
  const bool bClockwise = (bDirection > 4);
  const uint8_t bFirst = aFirst[(bDirection - 1) % 4];
  for (uint8_t i = 0; i < 4; i++)
    aOrder[i] = (uint8_t)((bFirst + (bClockwise ? i : 4 - i)) % 4);
  return bClockwise;
}

/* Average of iCount LEDs from iFrom. False when there are none. */
inline bool lampAverage(const LampFrame& f, int iFrom, int iCount, uint8_t aOut[3]) {
  if (iFrom < 0 || iFrom >= f.count || iCount <= 0) return false;
  if (iCount > f.count - iFrom) iCount = f.count - iFrom;
  uint32_t aSum[3] = { 0, 0, 0 };
  for (int i = 0; i < iCount; i++)
    for (int c = 0; c < 3; c++) aSum[c] += f.rgb[(iFrom + i) * 3 + c];
  for (int c = 0; c < 3; c++) aOut[c] = (uint8_t)((aSum[c] + iCount / 2) / iCount);
  return true;
}

/* First LED of each side of the strip. */
inline bool lampSideStarts(const LampFrame& f, int aStart[4], int aLen[4]) {
  uint8_t aOrder[4];
  const bool bClockwise = lampSideOrder(f.direction, aOrder);
  int iPos = 0;
  for (int i = 0; i < 4; i++) {
    const uint8_t s = aOrder[i];
    aStart[s] = iPos;
    aLen[s] = (s == LAMP_TOP || s == LAMP_BOTTOM) ? f.horizontal : f.vertical;
    iPos += aLen[s];
  }
  return bClockwise;
}

/* One color per segment, in the order of the lamp. A segment gets the average of the LEDs
   behind its part of the side, or the nearest LED when the lamp has more segments than the
   strip has LEDs there. A side without LEDs gets the average of the whole strip.
   Returns the number of segments written (at most iMax). */
inline int lampMapSegments(const LampFrame& f, const LampLayout& l, uint8_t* pOut, int iMax) {
  uint8_t aAll[3] = { 0, 0, 0 };
  lampAverage(f, 0, f.count, aAll);

  int aStart[4], aLen[4];
  const bool bFrameCw = lampSideStarts(f, aStart, aLen);
  uint8_t aOrder[4];
  const bool bLampCw = lampSideOrder(l.direction, aOrder);

  int iOut = 0;
  for (int i = 0; i < 4; i++) {
    const uint8_t s = aOrder[i];
    const int n = l.side[s];
    for (int j = 0; j < n && iOut < iMax; j++, iOut++) {
      uint8_t* p = pOut + iOut * 3;
      memcpy(p, aAll, 3);
      if (aLen[s] <= 0) continue;
      /* Position along the side in the direction of the LED strip */
      const int k = (bLampCw == bFrameCw) ? j : n - 1 - j;
      int iFrom = k * aLen[s] / n;
      int iTo = (k + 1) * aLen[s] / n;
      if (iTo <= iFrom) {
        iFrom = (2 * k + 1) * aLen[s] / (2 * n);
        iTo = iFrom + 1;
      }
      lampAverage(f, aStart[s] + iFrom, iTo - iFrom, p);
    }
  }
  return iOut;
}

/* One color for the whole lamp: average of the sides that have segments in the layout. */
inline void lampMapSingle(const LampFrame& f, const LampLayout& l, uint8_t aOut[3]) {
  int aStart[4], aLen[4];
  lampSideStarts(f, aStart, aLen);
  int aSum[3] = { 0, 0, 0 }, iSides = 0;
  for (int s = 0; s < 4; s++) {
    uint8_t aSide[3];
    if (l.side[s] == 0 || !lampAverage(f, aStart[s], aLen[s], aSide)) continue;
    for (int c = 0; c < 3; c++) aSum[c] += aSide[c];
    iSides++;
  }
  aOut[0] = aOut[1] = aOut[2] = 0;
  if (iSides == 0) {
    lampAverage(f, 0, f.count, aOut);
    return;
  }
  for (int c = 0; c < 3; c++) aOut[c] = (uint8_t)((aSum[c] + iSides / 2) / iSides);
}

/* Brightness in percent */
inline void lampScale(uint8_t* pRgb, int iColors, int iPercent) {
  if (iPercent >= 100) return;
  if (iPercent < 0) iPercent = 0;
  for (int i = 0; i < iColors * 3; i++) pRgb[i] = (uint8_t)((pRgb[i] * iPercent + 50) / 100);
}

#endif
