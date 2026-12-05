#ifndef tvdetect_h
#define tvdetect_h

#include <stdint.h>

/* Finds the TV corners in the camera image from the glow of the LED strip.
   Pure math without Arduino dependencies, see tests/tvdetect_test.cpp.

   Input per side: the difference image "LEDs of this side on" minus "LEDs off".
   The strip sits behind the TV, so the wall next to a side is lit and the TV
   itself stays dark: the edge of the TV is the steepest bright-to-dark step
   towards the center. One line is fitted per side, the corners are the
   intersections of the lines, so perspective is handled. The corners are set a
   little inside of the detected edge, so the camera sectors do not see the glow. */

enum TVSIDE { TV_TOP = 0, TV_RIGHT = 1, TV_BOTTOM = 2, TV_LEFT = 3, TV_SIDES = 4 };

enum TVRESULT {
  TVD_OK = 0,
  TVD_NO_LIGHT = 1,     /* too little difference between LEDs on and off */
  TVD_NO_EDGE = 2,      /* light seen, but too few usable edges */
  TVD_FLIPPED = 3,      /* sides are swapped: image mirrored, upside down or wrong LED direction */
  TVD_OUTSIDE = 4,      /* TV is not completely inside the image */
  TVD_IMPLAUSIBLE = 5   /* result is not a usable quadrilateral */
};

struct tvline {
  bool valid;
  float a, b;           /* top/bottom: y = a*x + b, left/right: x = a*y + b */
  float from, to;       /* range along the side covered by edge points */
  int support;          /* number of edge points on the line */
  int score;            /* sum of their step heights */
  float cx, cy;         /* center of the glow */
  bool light;
};

/* Analyze one side. diff has w*h values, frames = number of summed up on/off pairs. */
tvline tvDetectSide(const int16_t* diff, int w, int h, int side, int frames);

/* Combine the four sides. pct = x,y of TL, TR, BL, BR in percent of the image size.
   One missing side is replaced by the ends of its neighbours; *pMissing is its index or -1. */
TVRESULT tvDetectCorners(const tvline lines[TV_SIDES], int w, int h, short pct[8], int* pMissing);

#endif
