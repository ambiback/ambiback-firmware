#include "tvdetect.h"
#include <math.h>
#include <stdlib.h>

#define TVD_MAX_POINTS 200   /* scan lines per side */
#define TVD_MIN_LEVEL  6     /* minimal brightness difference of the glow per frame, sum of R+G+B */
#define TVD_INSET 0.0125f    /* corners are set this part of the image size inside of the detected edge */

/* Pixel access along a scan line. For every side, u runs along the edge and
   v runs from the image border (outside of the TV) towards the center. */
static inline int tvPix(const int16_t* d, int w, int h, int side, int u, int v) {
  switch (side) {
    case TV_TOP:    return d[v * w + u];
    case TV_BOTTOM: return d[(h - 1 - v) * w + u];
    case TV_LEFT:   return d[u * w + v];
    default:        return d[u * w + (w - 1 - v)];
  }
}

tvline tvDetectSide(const int16_t* diff, int w, int h, int side, int frames) {
  tvline res = { false, 0, 0, 0, 0, 0, 0, 0, 0, false };
  static short pos[TVD_MAX_POINTS];
  static short at[TVD_MAX_POINTS];
  static int   step[TVD_MAX_POINTS];
  const bool horizontal = (side == TV_TOP || side == TV_BOTTOM);
  const int lenU = horizontal ? w : h;
  const int lenV = horizontal ? h : w;
  const int k = (lenV / 40 > 2 ? lenV / 40 : 2);   /* pixels averaged on each side of the step */
  if (frames < 1) frames = 1;

  /* Center of the glow */
  int peak = 0;
  for (int i = 0; i < w * h; i++)
    if (diff[i] > peak) peak = diff[i];
  if (peak < TVD_MIN_LEVEL * frames) return res;
  float sum = 0, sx = 0, sy = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      int p = diff[y * w + x];
      if (p * 2 > peak) { sum += p; sx += (float)p * x; sy += (float)p * y; }
    }
  if (sum <= 0) return res;
  res.light = true;
  res.cx = sx / sum;
  res.cy = sy / sum;

  /* Steepest bright-to-dark step of every scan line */
  const int inc = (lenU + TVD_MAX_POINTS - 1) / TVD_MAX_POINTS;
  int n = 0, best = 0;
  for (int u = 0; u < lenU && n < TVD_MAX_POINTS; u += inc) {
    int outer = 0, inner = 0, bestStep = 0, bestV = -1;
    for (int i = 0; i < k; i++) {
      outer += tvPix(diff, w, h, side, u, i);
      inner += tvPix(diff, w, h, side, u, k + i);
    }
    for (int v = k; v + k <= lenV; v++) {
      if (outer - inner > bestStep) { bestStep = outer - inner; bestV = v; }
      if (v + k < lenV) {
        outer += tvPix(diff, w, h, side, u, v) - tvPix(diff, w, h, side, u, v - k);
        inner += tvPix(diff, w, h, side, u, v + k) - tvPix(diff, w, h, side, u, v);
      }
    }
    if (bestV < 0) continue;
    pos[n] = (short)u;
    at[n] = (short)bestV;
    step[n] = bestStep / k;
    if (step[n] > best) best = step[n];
    n++;
  }
  if (best < TVD_MIN_LEVEL * frames) return res;

  /* Keep clear steps only; the threshold sits well below the best step because
     the brightness along a side can differ a lot (wall color, distance). */
  int m = 0;
  const int limit = (best / 5 > TVD_MIN_LEVEL * frames / 2 ? best / 5 : TVD_MIN_LEVEL * frames / 2);
  for (int i = 0; i < n; i++)
    if (step[i] >= limit) { pos[m] = pos[i]; at[m] = at[i]; step[m] = step[i]; m++; }
  if (m < 6) return res;

  /* Line through every pair of points, the one with the most support wins */
  const float tol = (lenV * 0.0125f > 1.5f ? lenV * 0.0125f : 1.5f);
  const int skip = (m > 64 ? m / 64 : 1);
  float bestA = 0, bestB = 0;
  long bestScore = 0;
  for (int i = 0; i < m; i += skip)
    for (int j = i + skip; j < m; j += skip) {
      if (pos[j] - pos[i] < lenU / 10) continue;
      float a = (float)(at[j] - at[i]) / (float)(pos[j] - pos[i]);
      if (fabsf(a) > 0.7f) continue;
      float b = at[i] - a * pos[i];
      long score = 0;
      for (int q = 0; q < m; q += skip)
        if (fabsf(a * pos[q] + b - at[q]) <= tol) score += step[q];
      if (score > bestScore) { bestScore = score; bestA = a; bestB = b; }
    }
  if (bestScore == 0) return res;

  /* Weighted least squares on the supporting points */
  float W = 0, X = 0, Y = 0, XX = 0, XY = 0, scoreSum = 0;
  int first = -1, last = -1;
  for (int i = 0; i < m; i++)
    if (fabsf(bestA * pos[i] + bestB - at[i]) <= tol) {
      float s = (float)step[i];
      W += s; X += s * pos[i]; Y += s * at[i];
      XX += s * pos[i] * pos[i]; XY += s * pos[i] * at[i];
      scoreSum += s;
      res.support++;
    }
  float det = W * XX - X * X;
  if (res.support < 6 || W <= 0) return res;
  if (fabsf(det) > 1e-3f * W * W) {
    bestA = (W * XY - X * Y) / det;
    bestB = (Y - bestA * X) / W;
  }
  /* Covered range: only strong steps count, the glow leaks around the corners */
  const int mean = (int)(scoreSum / res.support);
  for (int i = 0; i < m; i++)
    if (step[i] * 2 >= mean && fabsf(bestA * pos[i] + bestB - at[i]) <= tol) {
      if (first < 0) first = pos[i];
      last = pos[i];
    }
  if (first < 0 || (last - first) * 10 < lenU) return res;
  if (res.support * inc * 2 < (last - first)) return res;   /* too many gaps */

  res.from = first;
  res.to = last;
  res.score = (int)(scoreSum / frames);
  /* Back from border distance to image coordinates (the step lies between two pixels) */
  if (side == TV_TOP || side == TV_LEFT) { res.a = bestA; res.b = bestB; }
  else { res.a = -bestA; res.b = (float)lenV - bestB; }
  res.valid = true;
  return res;
}

/* Intersection of y = h.a*x + h.b with x = v.a*y + v.b */
static bool tvCross(const tvline& hor, const tvline& ver, float* px, float* py) {
  float den = 1.0f - hor.a * ver.a;
  if (fabsf(den) < 0.2f) return false;
  *px = (ver.a * hor.b + ver.b) / den;
  *py = hor.a * *px + hor.b;
  return true;
}

TVRESULT tvDetectCorners(const tvline in[TV_SIDES], int w, int h, short pct[8], int* pMissing) {
  tvline l[TV_SIDES];
  int missing = -1, found = 0, lights = 0;
  for (int i = 0; i < TV_SIDES; i++) {
    l[i] = in[i];
    if (l[i].light) lights++;
    if (l[i].valid) found++;
    else missing = i;
  }
  if (pMissing) *pMissing = (found == 3 ? missing : -1);

  if (lights < 2) return TVD_NO_LIGHT;
  /* Opposite sides in the wrong order: mirrored / rotated image or wrong LED direction */
  if ((l[TV_TOP].light && l[TV_BOTTOM].light && l[TV_TOP].cy > l[TV_BOTTOM].cy + h * 0.1f) ||
      (l[TV_LEFT].light && l[TV_RIGHT].light && l[TV_LEFT].cx > l[TV_RIGHT].cx + w * 0.1f))
    return TVD_FLIPPED;
  if (found < 3) return TVD_NO_EDGE;

  if (found == 3) {
    /* Line through the ends of the two neighbours, e.g. no LEDs below a TV on a stand */
    int n1 = (missing + 1) % 4, n2 = (missing + 3) % 4;
    bool useEnd = (missing == TV_BOTTOM || missing == TV_RIGHT);
    float u1 = (useEnd ? l[n1].to : l[n1].from), u2 = (useEnd ? l[n2].to : l[n2].from);
    float v1 = l[n1].a * u1 + l[n1].b, v2 = l[n2].a * u2 + l[n2].b;
    /* Ends at the image border: the TV continues outside of the image */
    float lim = ((missing == TV_TOP || missing == TV_BOTTOM) ? h : w);
    if (useEnd ? (u1 > lim * 0.97f || u2 > lim * 0.97f) : (u1 < lim * 0.03f || u2 < lim * 0.03f)) return TVD_OUTSIDE;
    if (fabsf(v2 - v1) < 1.0f) return TVD_IMPLAUSIBLE;
    l[missing].a = (u2 - u1) / (v2 - v1);
    l[missing].b = u1 - l[missing].a * v1;
    l[missing].valid = true;
  }

  /* The fitted line is the middle of the step from glow to TV: the pixels right behind it are
     still lit (lens and JPEG blur). Camera sectors that include them see the light of their own
     LEDs and keep them on when the TV is dark. So move the measured sides towards the center. */
  for (int i = 0; i < TV_SIDES; i++) {
    if (!in[i].valid) continue;   /* estimated side: no LEDs, no glow */
    float m = ((i == TV_TOP || i == TV_BOTTOM) ? h : w) * TVD_INSET;
    if (m < 1.5f) m = 1.5f;
    l[i].b += ((i == TV_TOP || i == TV_LEFT) ? m : -m);
  }

  float x[4], y[4];   /* TL, TR, BL, BR */
  if (!tvCross(l[TV_TOP], l[TV_LEFT], &x[0], &y[0]) || !tvCross(l[TV_TOP], l[TV_RIGHT], &x[1], &y[1]) ||
      !tvCross(l[TV_BOTTOM], l[TV_LEFT], &x[2], &y[2]) || !tvCross(l[TV_BOTTOM], l[TV_RIGHT], &x[3], &y[3]))
    return TVD_IMPLAUSIBLE;

  float tw = x[1] - x[0], bw = x[3] - x[2], lh = y[2] - y[0], rh = y[3] - y[1];
  if (tw < w * 0.15f || bw < w * 0.15f || lh < h * 0.15f || rh < h * 0.15f) return TVD_IMPLAUSIBLE;
  if (tw > bw * 4 || bw > tw * 4 || lh > rh * 4 || rh > lh * 4) return TVD_IMPLAUSIBLE;

  for (int i = 0; i < 4; i++) {
    float px = x[i] * 100.0f / w, py = y[i] * 100.0f / h;
    if (px < -3 || px > 103 || py < -3 || py > 103) return TVD_OUTSIDE;
    px = (px < 0 ? 0 : (px > 100 ? 100 : px));
    py = (py < 0 ? 0 : (py > 100 ? 100 : py));
    /* Whole percent, rounded towards the center of the TV (never back into the glow) */
    pct[i * 2] = (short)((i == 0 || i == 2) ? ceilf(px - 0.01f) : floorf(px + 0.01f));
    pct[i * 2 + 1] = (short)(i < 2 ? ceilf(py - 0.01f) : floorf(py + 0.01f));
  }
  return TVD_OK;
}
