/* CamProcessor: camera image -> sector CRGB buffer. JPEG decode, geometry, color extraction, smoothing.
   Include config first so ENABLE_CAM is defined before the guard. */
#include "globalincludes.h"
#if defined(ENABLE_CAM)

#include "camprocessor.h"
#include "global.h"
#include "FastLED.h"
#include "eepromhelper.h"
#include "esp_heap_caps.h"
#include "rom/tjpgd.h"

/* JPEG decoding with the TJpgDec in the ESP32 ROM: scaled, block by block and without
   a frame buffer. Same code for all Arduino core versions. */
struct camjpegctx {
  const uint8_t* src;
  size_t len;
  size_t pos;
  CamProcessor::blockcallback cb;
  void* arg;
};

static UINT camJpegIn(JDEC* jd, BYTE* buf, UINT len) {
  camjpegctx* c = (camjpegctx*)jd->device;
  if (len > c->len - c->pos) len = c->len - c->pos;
  if (buf) memcpy(buf, c->src + c->pos, len);
  c->pos += len;
  return len;
}

static UINT camJpegOut(JDEC* jd, void* bitmap, JRECT* r) {
  camjpegctx* c = (camjpegctx*)jd->device;
  return c->cb(c->arg, r->left, r->top, r->right - r->left + 1, r->bottom - r->top + 1, (const uint8_t*)bitmap) ? 1 : 0;
}

bool CamProcessor::camDecodeJpeg(const uint8_t* src, size_t src_len, int scale, blockcallback cb, void* arg) {
  const size_t workSize = 3100;
  /* Own work memory per call, decoding may run in several tasks at the same time */
  void* work = heap_caps_malloc(workSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (work == NULL) return false;
  JDEC jd;
  camjpegctx ctx = { src, src_len, 0, cb, arg };
  JRESULT res = jd_prepare(&jd, camJpegIn, work, workSize, &ctx);
  if (res == JDR_OK)
    res = jd_decomp(&jd, camJpegOut, (BYTE)scale);
  free(work);
  /* JDR_INTR: the callback does not need the rest of the image */
  return (res == JDR_OK || res == JDR_INTR);
}

static bool camBlockToSectors(void* arg, int x, int y, int w, int h, const uint8_t* rgb) {
  return ((CamProcessor*)arg)->ProcessRgbBlock(x, y, w, h, rgb);
}

bool CamProcessor::camProcessJpeg(const uint8_t* src, size_t src_len, int scale) {
  camCalcColorsInitFrameVariables();
  if (!camDecodeJpeg(src, src_len, scale, camBlockToSectors, this)) return false;
  camCalcColorsFinishFrameVariables();
  return true;
}

/* Hot path: called for every MCU of every frame */
bool CamProcessor::ProcessRgbBlock(int x, int y, int w, int h, const uint8_t* rgb) {
  /* Nothing of interest below the TV, stop decoding */
  if (y > m_iBottomLastLine) return false;

  const int skipLine = w * 3;
  const int xEnd = (x + w > m_iGeoWidth ? m_iGeoWidth : x + w);
  const int yEnd = (y + h > m_iGeoHeight ? m_iGeoHeight : y + h);
  for (int v = y; v < yEnd; v++, rgb += skipLine) {
    const uint8_t* sec = m_pGeoTable + (v * m_iGeoWidth + x) * 2;
    const uint8_t* px = rgb;
    for (int u = x; u < xEnd; u++, px += 3, sec += 2) {
      const int sum = px[0] + px[1] + px[2];
      if (sec[0] == CAM_SECTOR_OUTSIDE) {
        m_iSkipPixels++;
        m_iAvrOutsideCtr += sum;
        continue;
      }
      const int r = m_bLutRed[px[0]], g = m_bLutGreen[px[1]], b = m_bLutBlue[px[2]];
      if (m_bColBlackRemoveTreshold != 0 &&
          r < m_bColBlackRemoveTreshold && g < m_bColBlackRemoveTreshold && b < m_bColBlackRemoveTreshold) {
        m_iBlackPixels++;
        continue;
      }
      m_iTotalPixels++;
      m_iAvrInsideCtr += sum;
      uint8_t n = sec[0];
      if (n == CAM_SECTOR_NONE) continue;
      m_iaRed[n] += r;
      m_iaGreen[n] += g;
      m_iaBlue[n] += b;
      m_iaPixels[n]++;
      if (m_bCountWhite && (r >= m_bWhiteActivationTreshold || g >= m_bWhiteActivationTreshold || b >= m_bWhiteActivationTreshold))
        m_iWhitePixels++;
      n = sec[1];
      if (n == CAM_SECTOR_NONE) continue;
      m_iaRed[n] += r;
      m_iaGreen[n] += g;
      m_iaBlue[n] += b;
      m_iaPixels[n]++;
    }
  }
  return true;
}

CamProcessor::CamProcessor() {
  // All pointers that setters may free() must be NULL before any setter is called
  m_pRectAreas = NULL;
  m_pGeoTable = NULL;
  m_iGeoWidth = 0;
  m_iGeoHeight = 0;
  m_bGeoMode = LED_MODE_CAM_DETAIL;
  m_bGeoLevel = CAM_MIN_CALC_LEDS_SIDE;
  m_pVoidCamleds = NULL;
  m_bCamSmooth = 0;
  m_bCamBlackThresholdSmoothing = 0;
  /* Fixed size and never freed: other tasks may use them at any time */
  m_iBlackDetectedSize = (CAM_MAX_CALC_LEDS_ALL / 8) * (BLACKDETECT_MAX + 1);
  m_pBlackDetected = (int*)calloc(1, m_iBlackDetectedSize);
  /* Allocated when smoothing is switched on, see SetCamSmoothEnable */
  m_pLedSmoothFrames = NULL;
  m_frameWidth = 0;
  m_frameHeight = 0;
  m_realframeWidth = 0;
  m_realframeHeight = 0;
  m_bCameraPointsUpdated = true;
  for (int i = 0; i <= 4; i++) {
    m_aCameraPoint[i].x = (i == POINT_TOP_RIGHT || i == POINT_BOTTOM_RIGHT ? 75 : 25);
    m_aCameraPoint[i].y = (i == POINT_BOTTOM_LEFT || i == POINT_BOTTOM_RIGHT ? 75 : 25);
  }
  m_iColorBoostMaxPercent = 0;
  m_bCamMode = LED_MODE_CAM_DETAIL;
  m_bCamDetailLevel = (psramFound() ? CAM_DEFAULT_CALC_LEDS_SIDE : CAM_MIN_CALC_LEDS_SIDE);
  SetCamDetailLevel(m_bCamDetailLevel, false);
  m_bCamDetailSmooth = 0;
  m_flCamInnerHori = CAM_MAX_CALC_INNER_IMAGE_HORI;
  m_flCamInnerVert = CAM_MAX_CALC_INNER_IMAGE_VERT;
  m_bCamSmoothEnable = 1;
  m_bCamSmoothMaxFrames = CAM_SMOOTH_FRAMES_DEFAULT;
  m_bCamSmoothMaxDiff = CAM_SMOOTH_FRAMES_DIFF_DEFAULT;
  memset(m_bCamSmoothCurrentMaxStep, m_bCamSmoothMaxFrames, MAX_LEDS * sizeof(byte));
  memset(m_bCamSmoothFrameStep, m_bCamSmoothMaxDiff / m_bCamSmoothMaxFrames, MAX_LEDS * sizeof(byte));
  m_bCurrentCamFps = 0;
  m_bCurrentCamFramesCtr = 0;
  m_iBlackFrames = 0;
  m_iBlackSeconds = 0;
  m_lAdptLastUpdate = 0;
  m_lGainLastUpdateUp = 0;
  m_lGainLastUpdateDown = 0;
  m_iTopFirstLine = 0;
  m_iBottomLastLine = 0;
  m_iLeftFirstPixel = 0;
  m_iRightLastPixel = 0;
  m_bInnerRectangle = false;
  m_bLutValid = false;
  m_bCountWhite = false;
  m_iInnerTopLastLine = -1;
  m_iInnerBottomFirstLine = -1;
  m_iInnerLeftLastPixel = -1;
  m_iInnerRightFirstPixel = -1;
  m_iSkipPixels = 0;
  m_iAvrOutsideCtr = 0;
  m_iAvrInsideCtr = 0;
  m_iAvrOutside = 0;
  m_iAvrInside = 0;
  m_bWhiteActivationTreshold = WHITEACTTHRESHOLD_DEFAULT;
  m_bBeforeWhiteActivationTreshold = WHITEACTTHRESHOLD_DEFAULT - CAM_ADPT_BEFORE_ACT;
  m_bWhiteAdaptivePercent = CAM_WHITE_AEC_CHANGEPERC;
  m_iWhiteAdaptiveChangeDelay = CAM_ADPT_CHANGE_DELAY;
  m_bCamAdaptiveGainDown = CAM_ADPT_GAIN_DOWN;
  m_bCamAdaptiveGainUp = CAM_ADPT_GAIN_UP;
  m_bCamAdaptiveGainMax = CAM_ADPT_GAIN_MAX;
  memset(&m_MainRectArea, 0, sizeof(m_MainRectArea));
  m_MainInnerRectArea.topleft.x = -1;
  m_MainInnerRectArea.topleft.y = -1;
  m_MainInnerRectArea.topright.x = -1;
  m_MainInnerRectArea.topright.y = -1;
  m_MainInnerRectArea.bottomleft.x = -1;
  m_MainInnerRectArea.bottomleft.y = -1;
  m_MainInnerRectArea.bottomright.x = -1;
  m_MainInnerRectArea.bottomright.y = -1;
  m_cam_mutex = xSemaphoreCreateMutex();
  m_geo_mutex = xSemaphoreCreateMutex();
}

CamProcessor::~CamProcessor() {
  if (m_pLedSmoothFrames) {
    free(m_pLedSmoothFrames);
    m_pLedSmoothFrames = NULL;
  }
  if (m_pBlackDetected) {
    free(m_pBlackDetected);
    m_pBlackDetected = NULL;
  }
  if (m_pGeoTable) {
    free(m_pGeoTable);
    m_pGeoTable = NULL;
  }
  if (m_pRectAreas) {
    free(m_pRectAreas);
    m_pRectAreas = NULL;
  }
  if (m_cam_mutex) {
    vSemaphoreDelete(m_cam_mutex);
    m_cam_mutex = NULL;
  }
  if (m_geo_mutex) {
    vSemaphoreDelete(m_geo_mutex);
    m_geo_mutex = NULL;
  }
}

short CamProcessor::getCameraPointX(byte index) {
  if (index >= 1 && index <= 4) return m_aCameraPoint[index].x;
  return 0;
}
short CamProcessor::getCameraPointY(byte index) {
  if (index >= 1 && index <= 4) return m_aCameraPoint[index].y;
  return 0;
}

void CamProcessor::SetColorBoostMaxPercent(int iNew, bool bEpprom) {
  (void)bEpprom;
  if (iNew >= 0 && iNew <= 50) {
    m_iColorBoostMaxPercent = iNew;
    _DBGPRINTF(PSTR("CamProcessor: SetColorBoostMaxPercent to %d\n"), iNew);
  }
}

void CamProcessor::SetCamBlackThresholdSmoothing(byte bNew, bool bEpprom) {
  if (bNew >= 0 && bNew <= BLACKDETECT_MAX) {
    m_bCamBlackThresholdSmoothing = bNew;
    if (bEpprom)
      global::m_pEepromHelper->SetSettingByte("CamBlackSmooth", bNew);
  }
}

void CamProcessor::SetCamMode(byte bNew, bool bEpprom) {
  if (bNew > LED_MODE_CAM_DETAIL) return;
  m_bCamMode = bNew;
  m_bCameraPointsUpdated = true;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte(CAM_MODE_START, bNew);
}

void CamProcessor::SetCamDetailLevel(byte bNew, bool bEpprom) {
  byte bMax = (psramFound() ? CAM_MAX_CALC_LEDS_SIDE : CAM_DEFAULT_CALC_LEDS_SIDE);
  if (bNew > bMax) bNew = bMax;
  if (bNew < CAM_MIN_CALC_LEDS_SIDE) bNew = CAM_MIN_CALC_LEDS_SIDE;
  /* Only store the value, TaskCam rebuilds the geometry before the next frame */
  m_bCamDetailLevel = bNew;
  m_bCameraPointsUpdated = true;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte(CAM_DETAILLEV_START, bNew);
}

void CamProcessor::SetCamInnerHori(float flNew, bool bEpprom) {
  if (!isfinite(flNew))
    return;   /* NaN passes both compares below and would be stored */
  if (flNew > 0.50f)
    m_flCamInnerHori = 0.50f;
  else
    m_flCamInnerHori = (flNew < 0.0f ? 0.0f : flNew);
  m_bCameraPointsUpdated = true;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingFloat("CamInnerHori", m_flCamInnerHori);
}

void CamProcessor::SetCamInnerVert(float flNew, bool bEpprom) {
  if (!isfinite(flNew))
    return;   /* NaN passes both compares below and would be stored */
  if (flNew > 0.50f)
    m_flCamInnerVert = 0.50f;
  else
    m_flCamInnerVert = (flNew < 0.0f ? 0.0f : flNew);
  m_bCameraPointsUpdated = true;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingFloat("CamInnerVert", m_flCamInnerVert);
}

void CamProcessor::SetCamDetailSmooth(byte bNew, bool bEpprom) {
  m_bCamDetailSmooth = bNew;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("CamDetailSmooth", bNew);
}

void CamProcessor::SetCamSmooth(byte bNew, bool bEpprom) {
  m_bCamSmooth = bNew;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("CamSmoothMode", bNew);
  if (m_bCamSmooth == 0) {
    SetCamSmoothEnable(0, false);
  } else if (m_bCamSmooth == 1) {
    SetCamSmoothEnable(1, false);
    SetCamSmoothMaxFrames(2, false);
    SetCamSmoothMaxDiff(CAM_SMOOTH_FRAMES_DIFF_DEFAULT, false);
  } else if (m_bCamSmooth == 2) {
    SetCamSmoothEnable(1, false);
    SetCamSmoothMaxFrames(4, false);
    SetCamSmoothMaxDiff(CAM_SMOOTH_FRAMES_DIFF_DEFAULT, false);
  } else if (m_bCamSmooth == 3) {
    SetCamSmoothEnable(1, false);
    SetCamSmoothMaxFrames(8, false);
    SetCamSmoothMaxDiff(CAM_SMOOTH_FRAMES_DIFF_DEFAULT, false);
  } else {
    SetCamSmoothEnable(global::m_pEepromHelper->GetSettingByte("CamSmoothEnable", 1), false);
    SetCamSmoothMaxFrames(global::m_pEepromHelper->GetSettingByte("CamSmoothMaxF", CAM_SMOOTH_FRAMES_DEFAULT), false);
    SetCamSmoothMaxDiff(global::m_pEepromHelper->GetSettingByte("CamSmoothMaxD", CAM_SMOOTH_FRAMES_DIFF_DEFAULT), false);
  }
}

void CamProcessor::SetCamSmoothEnable(byte bNew, bool bEpprom) {
  const size_t stSize = MAX_LEDS * sizeof(struct CRGB) * (CAM_SMOOTH_FRAMES_MAX + 1);
  if (bNew > 0) {
    if (m_pLedSmoothFrames == NULL) {
      /* Allocated once and never freed: the LED task uses it at any time.
         Without PSRAM this is internal memory, so only when smoothing is used. */
      void* pNew = _malloc_psram(stSize);
      if (pNew) memset(pNew, 0, stSize);
      m_pLedSmoothFrames = pNew;
    } else {
      memset(m_pLedSmoothFrames, 0, stSize);
    }
  }
  m_bCamSmoothEnable = bNew;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("CamSmoothEnable", bNew);
}

void CamProcessor::SetCamSmoothMaxFrames(byte bNew, bool bEpprom) {
  if (bNew >= CAM_SMOOTH_FRAMES_MIN && bNew <= CAM_SMOOTH_FRAMES_MAX) {
    m_bCamSmoothMaxFrames = bNew;
    if (bEpprom)
      global::m_pEepromHelper->SetSettingByte("CamSmoothMaxF", bNew);
  }
}

void CamProcessor::SetCamSmoothMaxDiff(byte bNew, bool bEpprom) {
  if (bNew >= CAM_SMOOTH_FRAMES_MIN_DIFF && bNew <= CAM_SMOOTH_FRAMES_MAX_DIFF) {
    m_bCamSmoothMaxDiff = bNew;
    if (bEpprom)
      global::m_pEepromHelper->SetSettingByte("CamSmoothMaxD", bNew);
  }
}

void CamProcessor::setCameraPoint(byte index, short x, short y, bool bEpprom) {
  if (index >= 1 && index <= 4) {
    m_aCameraPoint[index].x = x;
    m_aCameraPoint[index].y = y;
    m_bCameraPointsUpdated = true;
    if (bEpprom) {
      int iCombined = (m_aCameraPoint[index].x << 16) | ((m_aCameraPoint[index].y) & 0xffff);
      int iEppromStart = CAM_POINT_1_START;
      if (index == 2) iEppromStart = CAM_POINT_2_START;
      else if (index == 3) iEppromStart = CAM_POINT_3_START;
      else if (index == 4) iEppromStart = CAM_POINT_4_START;
      global::m_pEepromHelper->SetSettingInt(iEppromStart, iCombined);
    }
  }
}

bool CamProcessor::camMutexLock() {
  return xSemaphoreTake(m_cam_mutex, (TickType_t)1000);
}

void CamProcessor::camMutexRelease() {
  xSemaphoreGive(m_cam_mutex);
}

void CamProcessor::camSetJpegProperties(int iFrameWidth, int* piJpgScale, int* piMulti, int* piFinalWidth, int* piFinalHeight) {
  int iQuality = (global::GetCamHighQuality() == 0 ? 1 : 2);
  if (iFrameWidth > 800) {
    *piJpgScale = (global::GetCamHighQuality() == 0 ? 3 : 2);
    *piMulti = 8 / iQuality;
    *piFinalWidth = *piFinalWidth / (8 / iQuality);
    *piFinalHeight = *piFinalHeight / (8 / iQuality);
  } else if (iFrameWidth >= 640) {
    *piJpgScale = (global::GetCamHighQuality() == 0 ? 2 : 1);
    *piMulti = 4 / iQuality;
    *piFinalWidth = *piFinalWidth / (4 / iQuality);
    *piFinalHeight = *piFinalHeight / (4 / iQuality);
  } else if (iFrameWidth >= 160) {
    *piJpgScale = (global::GetCamHighQuality() == 0 ? 1 : 0);
    *piMulti = 2 / iQuality;
    *piFinalWidth = *piFinalWidth / (2 / iQuality);
    *piFinalHeight = *piFinalHeight / (2 / iQuality);
  } else {
    *piJpgScale = 0;
  }
}

void CamProcessor::PreProcessCameraSmoothing(byte bIndex, int* piRed, int* piGreen, int* piBlue, void* pVoidLedFrames) {
  CRGB* pLedFrames = (CRGB*)pVoidLedFrames;
  if (pLedFrames == NULL) return;
  int iFirstIdx = bIndex;
  int iSmoothingSteps = 0;
  int iRed = *piRed;
  int iGreen = *piGreen;
  int iBlue = *piBlue;
  m_bCamSmoothFrameStep[bIndex] = (m_bCamSmoothCurrentMaxStep[bIndex] > 0 ? m_bCamSmoothMaxDiff / m_bCamSmoothCurrentMaxStep[bIndex] : m_bCamSmoothMaxDiff);
  int iDiff = (iRed > (pLedFrames + iFirstIdx)->r ? iRed - (pLedFrames + iFirstIdx)->r : (pLedFrames + iFirstIdx)->r - iRed);
  iDiff += (iGreen > (pLedFrames + iFirstIdx)->g ? iGreen - (pLedFrames + iFirstIdx)->g : (pLedFrames + iFirstIdx)->g - iGreen);
  iDiff += (iBlue > (pLedFrames + iFirstIdx)->b ? iBlue - (pLedFrames + iFirstIdx)->b : (pLedFrames + iFirstIdx)->b - iBlue);
  if (global::GetCamAdaptiveGaincontrol() == 1 &&
      ((GetGainLastUpdateUp() + m_iWhiteAdaptiveChangeDelay) > millis() ||
       (GetGainLastUpdateDown() + m_iWhiteAdaptiveChangeDelay) > millis())) {
    m_bCamSmoothCurrentMaxStep[bIndex] = m_bCamSmoothMaxFrames;
    iSmoothingSteps = m_bCamSmoothMaxFrames;
  } else {
    iSmoothingSteps = (iDiff > 0 ? (iDiff < m_bCamSmoothMaxDiff ? m_bCamSmoothCurrentMaxStep[bIndex] - (iDiff / (m_bCamSmoothFrameStep[bIndex] > 0 ? m_bCamSmoothFrameStep[bIndex] : 1)) : 0) : m_bCamSmoothCurrentMaxStep[bIndex]);
  }
  /* A small MaxDiff with many frames gives more steps than frames */
  if (iSmoothingSteps < 0) iSmoothingSteps = 0;
  if (iSmoothingSteps > CAM_SMOOTH_FRAMES_MAX) iSmoothingSteps = CAM_SMOOTH_FRAMES_MAX;
  if (iSmoothingSteps > 0) {
    for (byte z = 0; z < iSmoothingSteps; z++) {
      int iAddIdx = z * MAX_LEDS;
      *piRed += (pLedFrames + iAddIdx + bIndex)->r;
      *piGreen += (pLedFrames + iAddIdx + bIndex)->g;
      *piBlue += (pLedFrames + iAddIdx + bIndex)->b;
    }
    *piRed = *piRed / (iSmoothingSteps + 1);
    *piGreen = *piGreen / (iSmoothingSteps + 1);
    *piBlue = *piBlue / (iSmoothingSteps + 1);
  }
  if (iSmoothingSteps == 0)
    m_bCamSmoothCurrentMaxStep[bIndex] = 1;
  else if (m_bCamSmoothCurrentMaxStep[bIndex] < m_bCamSmoothMaxFrames)
    m_bCamSmoothCurrentMaxStep[bIndex]++;
  else if (iSmoothingSteps < m_bCamSmoothCurrentMaxStep[bIndex])
    m_bCamSmoothCurrentMaxStep[bIndex] = iSmoothingSteps;
}

void CamProcessor::PostProcessCameraSmoothing(void* pVoidLedFrames, void* pVoidLedsNext, int numLeds) {
  CRGB* pLedFrames = (CRGB*)pVoidLedFrames;
  CRGB* pLedsNext = (CRGB*)pVoidLedsNext;
  if (pLedFrames == NULL) return;
  int iMaxLedsCrgbSize = MAX_LEDS * sizeof(struct CRGB);
  memmove((byte*)pLedFrames + iMaxLedsCrgbSize, pLedFrames, (CAM_SMOOTH_FRAMES_MAX - 1) * iMaxLedsCrgbSize);
  memset(pLedFrames, 0, iMaxLedsCrgbSize);
  for (int l = 0; l < numLeds; l++) {
    (pLedFrames + l)->r = (pLedsNext + l)->r;
    (pLedFrames + l)->g = (pLedsNext + l)->g;
    (pLedFrames + l)->b = (pLedsNext + l)->b;
  }
}

/* Doubled area of a triangle */
int CamProcessor::camCalcColorsArea(int x1, int y1, int x2, int y2, int x3, int y3) {
  return abs(x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2));
}

bool CamProcessor::camCalcColorsIsPixelInside(int A, int x1, int y1, int x2, int y2, int x3, int y3, int x4, int y4, int x, int y) {
  if (((y >= y4 || y >= y1) && (y <= y3 || y <= y2)) &&
      ((x >= x4 || x >= x3) && (x <= x1 || x <= x2))) {
    int A1 = camCalcColorsArea(x, y, x1, y1, x2, y2);
    int A2 = camCalcColorsArea(x, y, x2, y2, x3, y3);
    int A3 = camCalcColorsArea(x, y, x3, y3, x4, y4);
    int A4 = camCalcColorsArea(x, y, x1, y1, x4, y4);
    return (A == A1 + A2 + A3 + A4);
  }
  return false;
}

void CamProcessor::camCalcColorsInitGlobalVariables() {
  m_iTopFirstLine = (m_MainRectArea.topleft.y > m_MainRectArea.topright.y ? m_MainRectArea.topright.y : m_MainRectArea.topleft.y);
  m_iBottomLastLine = (m_MainRectArea.bottomleft.y > m_MainRectArea.bottomright.y ? m_MainRectArea.bottomleft.y : m_MainRectArea.bottomright.y);
  m_iLeftFirstPixel = (m_MainRectArea.topleft.x > m_MainRectArea.bottomleft.x ? m_MainRectArea.bottomleft.x : m_MainRectArea.topleft.x);
  m_iRightLastPixel = (m_MainRectArea.topright.x < m_MainRectArea.bottomright.x ? m_MainRectArea.bottomright.x : m_MainRectArea.topright.x);
  m_iInnerTopLastLine = (m_MainInnerRectArea.topleft.y != -1 ? (m_MainInnerRectArea.topleft.y > m_MainInnerRectArea.topright.y ? m_MainInnerRectArea.topleft.y : m_MainInnerRectArea.topright.y) : -1);
  m_iInnerBottomFirstLine = (m_MainInnerRectArea.bottomleft.y != -1 ? (m_MainInnerRectArea.bottomleft.y > m_MainInnerRectArea.bottomright.y ? m_MainInnerRectArea.bottomright.y : m_MainInnerRectArea.bottomleft.y) : -1);
  m_iInnerLeftLastPixel = (m_MainInnerRectArea.topleft.x != -1 ? (m_MainInnerRectArea.topleft.x > m_MainInnerRectArea.bottomleft.x ? m_MainInnerRectArea.topleft.x : m_MainInnerRectArea.bottomleft.x) : -1);
  m_iInnerRightFirstPixel = (m_MainInnerRectArea.topright.x != -1 ? (m_MainInnerRectArea.topright.x < m_MainInnerRectArea.bottomright.x ? m_MainInnerRectArea.topright.x : m_MainInnerRectArea.bottomright.x) : -1);
  m_bInnerRectangle = (m_iInnerTopLastLine != -1 && m_iInnerBottomFirstLine != -1 && m_iInnerLeftLastPixel != -1 && m_iInnerRightFirstPixel != -1);
}

void CamProcessor::camCalcColorsInitFrameVariables() {
  m_iWhiteSectors = 0;
  m_iBelowWhiteSectors = 0;
  m_iBlackSectors = 0;
  m_iBlackPixels = 0;
  m_iWhitePixels = 0;
  m_iTotalPixels = 0;
  m_iSkipPixels = 0;
  m_iAvrOutsideCtr = 0;
  m_iAvrInsideCtr = 0;
  m_bSectors = 1;
  m_bSectorSteps = 1;
  if (m_bGeoMode != LED_MODE_CAM_SINGLE) {
    m_bSectorStart = 1;
    m_bSectors = CAM_SECTOR_COUNT(m_bGeoLevel);
    if (m_bGeoMode == LED_MODE_CAM_BAR)
      m_bSectorSteps = m_bGeoLevel;
  } else {
    m_bSectorStart = 0;
  }
  m_bWhiteMinimumPercent = global::GetCamWhiteMinimumAmount();
  m_bColCorRed = global::GetCamColorCorRed();
  m_bColCorGreen = global::GetCamColorCorGreen();
  m_bColCorBlue = global::GetCamColorCorBlue();
  m_bColActivationTreshold = global::GetCamActivationThreshold();
  m_bColBlackRemoveTreshold = global::GetCamBlackRemoveThreshold();
  m_bWhiteActivationTreshold = global::GetCamWhiteActivationTreshold();
  m_bWhiteAdaptivePercent = (byte)global::GetCamAdaptiveChangePercent();
  m_iWhiteAdaptiveChangeDelay = global::GetCamAdaptiveChangeDelay();
  m_bBeforeWhiteActivationTreshold = (m_bWhiteActivationTreshold > global::GetCamBeforeWhiteActivationTreshold() ? m_bWhiteActivationTreshold - global::GetCamBeforeWhiteActivationTreshold() : 0);
  m_bCountWhite = (global::GetCamAdaptiveExposurecontrol() == 1 && m_bWhiteActivationTreshold > 0);
  m_bColTresholdHit = false;
  m_bCamAdaptiveGainDown = global::GetCamAdaptiveGainDown();
  m_bCamAdaptiveGainUp = global::GetCamAdaptiveGainUp();
  m_bCamAdaptiveGainMax = global::GetCamAdaptiveGainMax();
  for (int i = 0; i < CAM_MAX_CALC_LEDS_ALL; i++) {
    m_iaBlue[i] = 0;
    m_iaRed[i] = 0;
    m_iaGreen[i] = 0;
    m_iaPixels[i] = 0;
  }
  /* Color correction tables, only rebuilt if a factor changed */
  if (!m_bLutValid || m_bLutFactor[0] != m_bColCorRed || m_bLutFactor[1] != m_bColCorGreen || m_bLutFactor[2] != m_bColCorBlue) {
    for (int i = 0; i < 256; i++) {
      int r = (i * m_bColCorRed) / 100, g = (i * m_bColCorGreen) / 100, b = (i * m_bColCorBlue) / 100;
      m_bLutRed[i] = (r < 255 ? r : 255);
      m_bLutGreen[i] = (g < 255 ? g : 255);
      m_bLutBlue[i] = (b < 255 ? b : 255);
    }
    m_bLutFactor[0] = m_bColCorRed;
    m_bLutFactor[1] = m_bColCorGreen;
    m_bLutFactor[2] = m_bColCorBlue;
    m_bLutValid = true;
  }
  if (m_bColActivationTreshold > 0 && m_bCamBlackThresholdSmoothing > 0 && m_pBlackDetected != NULL) {
    int iBlackDetectedSingleSize = CAM_MAX_CALC_LEDS_ALL / 8;
    memmove((byte*)m_pBlackDetected + iBlackDetectedSingleSize, m_pBlackDetected, m_iBlackDetectedSize - iBlackDetectedSingleSize);
  }
}

void CamProcessor::camCalcColorsFinishFrameVariables() {
  CRGB* pCamleds = (CRGB*)m_pVoidCamleds;
  rectanglepoints* rectAreas = m_pRectAreas;
  if (!pCamleds || !rectAreas) return;
  if (m_bGeoMode == LED_MODE_CAM_SINGLE) {
    if (m_iaPixels[0] > 0 && m_iaPixels[0] >= rectAreas[0].shPixelMinCount) {
      pCamleds[0].r = (uint8_t)(m_iaRed[0] / m_iaPixels[0]);
      pCamleds[0].g = (uint8_t)(m_iaGreen[0] / m_iaPixels[0]);
      pCamleds[0].b = (uint8_t)(m_iaBlue[0] / m_iaPixels[0]);
    } else {
      pCamleds[0].r = 0;
      pCamleds[0].g = 0;
      pCamleds[0].b = 0;
    }
  } else {
    for (byte i = m_bSectorStart; i < m_bSectors; i += m_bSectorSteps) {
      if (m_iaPixels[i] > 0 && m_iaPixels[i] >= rectAreas[i].shPixelMinCount) {
        pCamleds[i].r = (uint8_t)(m_iaRed[i] / m_iaPixels[i]);
        pCamleds[i].g = (uint8_t)(m_iaGreen[i] / m_iaPixels[i]);
        pCamleds[i].b = (uint8_t)(m_iaBlue[i] / m_iaPixels[i]);
      } else {
        pCamleds[i].r = 0;
        pCamleds[i].g = 0;
        pCamleds[i].b = 0;
      }
    }
  }
  m_iAvrOutside = (m_iSkipPixels > 0 ? m_iAvrOutsideCtr / (m_iSkipPixels * 3) : 0);
  m_iAvrInside = (m_iTotalPixels > 0 ? m_iAvrInsideCtr / (m_iTotalPixels * 3) : 0);
  if (global::GetCamAdaptiveExposurecontrol() == 1) {
    for (byte i = m_bSectorStart; i < m_bSectors; i += m_bSectorSteps) {
      if (pCamleds[i].r >= m_bWhiteActivationTreshold || pCamleds[i].g >= m_bWhiteActivationTreshold || pCamleds[i].b >= m_bWhiteActivationTreshold)
        m_iWhiteSectors++;
      else if (pCamleds[i].r < m_bBeforeWhiteActivationTreshold && pCamleds[i].g < m_bBeforeWhiteActivationTreshold && pCamleds[i].b < m_bBeforeWhiteActivationTreshold)
        m_iBelowWhiteSectors++;
    }
  }
  if (m_bColActivationTreshold > 0) {
    for (byte i = m_bSectorStart; i < m_bSectors; i += m_bSectorSteps) {
      m_bColTresholdHit = false;
      if (pCamleds[i].r <= m_bColActivationTreshold && pCamleds[i].g <= m_bColActivationTreshold && pCamleds[i].b <= m_bColActivationTreshold) {
        m_bColTresholdHit = true;
        m_iBlackSectors++;
      }
      if (m_pBlackDetected != NULL && m_bCamBlackThresholdSmoothing > 0) {
        if (m_bColTresholdHit) {
          SetBit(m_pBlackDetected, BitIndex(1, i, CAM_MAX_CALC_LEDS_ALL));
          if (!TestBit(m_pBlackDetected, i)) {
            for (int z = 1; z <= m_bCamBlackThresholdSmoothing; z++) {
              if (!TestBit(m_pBlackDetected, BitIndex(z, i, CAM_MAX_CALC_LEDS_ALL))) {
                m_bColTresholdHit = false;
                break;
              }
            }
          }
          if (m_bColTresholdHit) SetBit(m_pBlackDetected, i);
        } else {
          ClearBit(m_pBlackDetected, BitIndex(1, i, CAM_MAX_CALC_LEDS_ALL));
          if (TestBit(m_pBlackDetected, i)) {
            for (int z = 1; z <= m_bCamBlackThresholdSmoothing; z++) {
              if (TestBit(m_pBlackDetected, BitIndex(z, i, CAM_MAX_CALC_LEDS_ALL))) {
                m_bColTresholdHit = true;
                break;
              }
            }
          }
          if (!m_bColTresholdHit) ClearBit(m_pBlackDetected, i);
        }
      }
      if (m_bColTresholdHit && pCamleds[i].r <= m_bColBlackRemoveTreshold && pCamleds[i].g <= m_bColBlackRemoveTreshold && pCamleds[i].b <= m_bColBlackRemoveTreshold) {
        pCamleds[i].r = 0;
        pCamleds[i].g = 0;
        pCamleds[i].b = 0;
      }
    }
  }
  if (m_iAvrInside <= m_bColActivationTreshold)
    IncrementBlackFrames();
}

/* Adaptive exposure and gain: writes to the sensor take some milliseconds,
   TaskCam calls this after the LED data has been handed over. */
void CamProcessor::camApplyExposure() {
  if (global::GetCamAdaptiveExposurecontrol() == 1) {
    int iSectors = 0;
    for (int i = m_bSectorStart; i < m_bSectors; i += m_bSectorSteps)
      iSectors++;
    if (global::GetCamAecValue() > global::m_iCamAecMaxValue)
      global::SetCamAecValue(global::m_iCamAecMaxValue, false);
    else if (global::GetCamAecValue() < global::m_iCamAecMinValue)
      global::SetCamAecValue(global::m_iCamAecMinValue, false);
    else {
      int iWhitePixelsPercent = (m_iTotalPixels > 0 ? (m_iWhitePixels * 100) / m_iTotalPixels : 0);
      int iNewAecDiffValue = (global::m_iCamAecValue * m_bWhiteAdaptivePercent) / 100;
      if (iNewAecDiffValue < 1) iNewAecDiffValue = 1; /* do not get stuck at low values */
      if (m_iTotalPixels > 0 && m_bWhiteMinimumPercent > 0 && iWhitePixelsPercent >= m_bWhiteMinimumPercent) {
        int iNewAecValue = global::m_iCamAecValue - (iNewAecDiffValue * iWhitePixelsPercent / m_bWhiteMinimumPercent);
        iNewAecValue = (iNewAecValue > global::m_iCamAecMinValue ? iNewAecValue : global::m_iCamAecMinValue);
        if (global::GetCamAdaptiveGaincontrol() == 1 && global::m_iCamAecValue <= global::m_iCamAecMinValue &&
            (GetGainLastUpdateUp() + m_iWhiteAdaptiveChangeDelay) < millis() && global::m_iCamAgcGain > CAM_ADPT_GAIN_MIN) {
          global::SetCamAgcGain(--global::m_iCamAgcGain, false);
          global::SetCamAecValue(global::m_iCamAecMaxValue, false);
          SetAdptLastUpdate();
          SetGainLastUpdateDown();
        } else if (iNewAecValue < global::m_iCamAecValue && iNewAecValue >= global::m_iCamAecMinValue) {
          global::SetCamAecValue(iNewAecValue, false);
          SetAdptLastUpdate();
        }
      } else if (m_iBelowWhiteSectors >= iSectors && (GetAdptLastUpdate() + m_iWhiteAdaptiveChangeDelay) < millis()) {
        int iNewAecValue = global::m_iCamAecValue + iNewAecDiffValue;
        iNewAecValue = (iNewAecValue < global::m_iCamAecMaxValue ? iNewAecValue : global::m_iCamAecMaxValue);
        if (global::GetCamAdaptiveGaincontrol() == 1 && global::m_iCamAecValue >= global::m_iCamAecMaxValue &&
            (GetGainLastUpdateDown() + m_iWhiteAdaptiveChangeDelay) < millis() && global::m_iCamAgcGain < m_bCamAdaptiveGainMax) {
          global::SetCamAgcGain(++global::m_iCamAgcGain, false);
          global::SetCamAecValue(global::m_iCamAecMaxValue / 2, false);
          SetGainLastUpdateUp();
        } else if (iNewAecValue > global::m_iCamAecValue && iNewAecValue <= global::m_iCamAecMaxValue) {
          global::SetCamAecValue(iNewAecValue, false);
        }
      }
    }
  }
}

/* Builds the sector geometry. Only called by TaskCam: it works on a snapshot of the settings
   and publishes the result in one step. Other tasks read it between GeoLock and GeoUnlock. */
bool CamProcessor::camCalcCamPointAreas(int frameWidth, int frameHeight) {
  const byte bMode = m_bCamMode;
  const byte bLevel = m_bCamDetailLevel;
  const float flInnerHori = m_flCamInnerHori;
  const float flInnerVert = m_flCamInnerVert;
  const int iBaseTop = 1, iBaseRight = bLevel + 1, iBaseBottom = bLevel * 2 + 1, iBaseLeft = bLevel * 3 + 1;
  campoint aPoint[5];
  memcpy(aPoint, m_aCameraPoint, sizeof(aPoint));
  int iDetailLevel = CAM_SECTOR_COUNT(bLevel);

  /* Two bytes per pixel: the (up to) two sectors a pixel belongs to */
  size_t stTable = (size_t)frameWidth * frameHeight * 2;
  uint8_t* pTable = (uint8_t*)(stTable <= CAM_TABLE_INTERNAL_MAX ? heap_caps_malloc(stTable, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : NULL);
  if (pTable == NULL) pTable = (uint8_t*)_malloc_psram(stTable);
  rectanglepoints* rectAreas = (rectanglepoints*)_malloc_psram(iDetailLevel * sizeof(rectanglepoints));
  if (pTable == NULL || rectAreas == NULL) {
    if (pTable) free(pTable);
    if (rectAreas) free(rectAreas);
    return false;
  }
  memset(pTable, CAM_SECTOR_OUTSIDE, stTable);
  memset(rectAreas, 0, iDetailLevel * sizeof(rectanglepoints));
  m_MainRectArea.topleft.x = (short)((frameWidth * aPoint[POINT_TOP_LEFT].x) / 100);
  m_MainRectArea.topleft.y = (short)((frameHeight * aPoint[POINT_TOP_LEFT].y) / 100);
  m_MainRectArea.topright.x = (short)((frameWidth * aPoint[POINT_TOP_RIGHT].x) / 100);
  m_MainRectArea.topright.y = (short)((frameHeight * aPoint[POINT_TOP_RIGHT].y) / 100);
  m_MainRectArea.bottomleft.x = (short)((frameWidth * aPoint[POINT_BOTTOM_LEFT].x) / 100);
  m_MainRectArea.bottomleft.y = (short)((frameHeight * aPoint[POINT_BOTTOM_LEFT].y) / 100);
  m_MainRectArea.bottomright.x = (short)((frameWidth * aPoint[POINT_BOTTOM_RIGHT].x) / 100);
  m_MainRectArea.bottomright.y = (short)((frameHeight * aPoint[POINT_BOTTOM_RIGHT].y) / 100);
  int topWidth = m_MainRectArea.topright.x - m_MainRectArea.topleft.x;
  int bottomWidth = m_MainRectArea.bottomright.x - m_MainRectArea.bottomleft.x;
  int leftHeight = m_MainRectArea.bottomleft.y - m_MainRectArea.topleft.y;
  int rightHeight = m_MainRectArea.bottomright.y - m_MainRectArea.topright.y;
  m_MainInnerRectArea.topleft.x = (short)(m_MainRectArea.topleft.x + (float(topWidth * (flInnerHori * 2))));
  m_MainInnerRectArea.topleft.y = (short)(m_MainRectArea.topleft.y + (float(leftHeight * (flInnerVert * 2))));
  m_MainInnerRectArea.topright.x = (short)(m_MainRectArea.topright.x - (float(topWidth * (flInnerHori * 2))));
  m_MainInnerRectArea.topright.y = (short)(m_MainRectArea.topright.y + (float(rightHeight * (flInnerVert * 2))));
  m_MainInnerRectArea.bottomleft.x = (short)(m_MainRectArea.bottomleft.x + (float(bottomWidth * (flInnerHori * 2))));
  m_MainInnerRectArea.bottomleft.y = (short)(m_MainRectArea.bottomleft.y - (float(leftHeight * (flInnerVert * 2))));
  m_MainInnerRectArea.bottomright.x = (short)(m_MainRectArea.bottomright.x - (float(bottomWidth * (flInnerHori * 2))));
  m_MainInnerRectArea.bottomright.y = (short)(m_MainRectArea.bottomright.y - (float(rightHeight * (flInnerVert * 2))));
  rectAreas[LEDSINGLECOLOR].topleft.x = m_MainRectArea.topleft.x;
  rectAreas[LEDSINGLECOLOR].topleft.y = m_MainRectArea.topleft.y;
  rectAreas[LEDSINGLECOLOR].topright.x = m_MainRectArea.topright.x;
  rectAreas[LEDSINGLECOLOR].topright.y = m_MainRectArea.topright.y;
  rectAreas[LEDSINGLECOLOR].bottomleft.x = m_MainRectArea.bottomleft.x;
  rectAreas[LEDSINGLECOLOR].bottomleft.y = m_MainRectArea.bottomleft.y;
  rectAreas[LEDSINGLECOLOR].bottomright.x = m_MainRectArea.bottomright.x;
  rectAreas[LEDSINGLECOLOR].bottomright.y = m_MainRectArea.bottomright.y;
  if (bMode != LED_MODE_CAM_SINGLE) {
    float flCalcHoriTop = 0, flCalcHoriBottom = 0, flCalcVertLeft = 0, flCalcVertRight = 0;
    float topWidthDetail = 0, bottomWidthDetail = 0, leftHeightDetail = 0, rightHeightDetail = 0;
    int detailAddBegin = 0, detailAddEnd = 0;
    int iVertDiffLeft = 0, iVertDiffRight = 0, iVertDiffTop = 0, iVertDiffBottom = 0;
    int calcsteps = (bMode == LED_MODE_CAM_DETAIL ? bLevel : 1);
    for (int iStep = 0; iStep < calcsteps; iStep++) {
      int iCalcMulti = 100 / calcsteps;
      int iCalcStep = (iStep * iCalcMulti);
      int iCalcStepRev = ((calcsteps - iStep) * iCalcMulti);
      int iLedIndex = iBaseLeft + iStep;
      flCalcVertLeft = (leftHeight + (leftHeight / calcsteps) > rightHeight ? flInnerVert : ((float)(1.0f - (float)(rightHeight - leftHeight) / (float)(rightHeight)) * flInnerVert));
      rectAreas[iLedIndex].topleft.x = m_MainRectArea.topleft.x;
      rectAreas[iLedIndex].topleft.y = m_MainRectArea.topleft.y;
      rectAreas[iLedIndex].bottomleft.x = m_MainRectArea.bottomleft.x;
      rectAreas[iLedIndex].bottomleft.y = m_MainRectArea.bottomleft.y;
      rectAreas[iLedIndex].topright.x = m_MainRectArea.topleft.x + ((topWidth * 100 * flCalcVertLeft) / 100);
      rectAreas[iLedIndex].topright.y = (short)(m_MainRectArea.topleft.y - ((m_MainRectArea.topleft.y - m_MainRectArea.topright.y) * flCalcVertLeft));
      rectAreas[iLedIndex].bottomright.x = m_MainRectArea.bottomleft.x + ((bottomWidth * 100 * flCalcVertLeft) / 100);
      rectAreas[iLedIndex].bottomright.y = (short)(m_MainRectArea.bottomleft.y + ((m_MainRectArea.bottomright.y - m_MainRectArea.bottomleft.y) * flCalcVertLeft));
      if (calcsteps > 1) {
        topWidthDetail = rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].topleft.x;
        bottomWidthDetail = rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].bottomleft.x;
        leftHeightDetail = float(rectAreas[iLedIndex].bottomleft.y - rectAreas[iLedIndex].topleft.y) / float(calcsteps);
        rightHeightDetail = float(rectAreas[iLedIndex].bottomright.y - rectAreas[iLedIndex].topright.y) / float(calcsteps);
        if (bottomWidthDetail > topWidthDetail) {
          iVertDiffLeft = rectAreas[iLedIndex].topleft.x - rectAreas[iLedIndex].bottomleft.x;
          iVertDiffRight = rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].bottomright.x;
          rectAreas[iLedIndex].topleft.x -= (iVertDiffLeft * iCalcStep) / 100;
          rectAreas[iLedIndex].topright.x -= (iVertDiffRight * iCalcStep) / 100;
          rectAreas[iLedIndex].bottomleft.x += (iVertDiffLeft * (iCalcStepRev)) / 100;
          rectAreas[iLedIndex].bottomright.x += (iVertDiffRight * (iCalcStepRev)) / 100;
        } else {
          iVertDiffLeft = rectAreas[iLedIndex].bottomleft.x - rectAreas[iLedIndex].topleft.x;
          iVertDiffRight = rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].topright.x;
          rectAreas[iLedIndex].topleft.x += (iVertDiffLeft * iCalcStep) / 100;
          rectAreas[iLedIndex].topright.x += (iVertDiffRight * iCalcStep) / 100;
          rectAreas[iLedIndex].bottomleft.x -= (iVertDiffLeft * (iCalcStepRev)) / 100;
          rectAreas[iLedIndex].bottomright.x -= (iVertDiffRight * (iCalcStepRev)) / 100;
        }
        rectAreas[iLedIndex].topleft.y += (short)(iStep * leftHeightDetail);
        rectAreas[iLedIndex].topright.y += (short)(iStep * rightHeightDetail);
        rectAreas[iLedIndex].bottomleft.y = rectAreas[iLedIndex].topleft.y + (short)leftHeightDetail;
        rectAreas[iLedIndex].bottomright.y = rectAreas[iLedIndex].topright.y + (short)rightHeightDetail;
      }
      iLedIndex = iBaseRight + iStep;
      flCalcVertRight = (rightHeight + (rightHeight / calcsteps) > leftHeight ? flInnerVert : ((float)(1.0f - (float)(leftHeight - rightHeight) / (float)(leftHeight)) * flInnerVert));
      rectAreas[iLedIndex].topright.x = m_MainRectArea.topright.x;
      rectAreas[iLedIndex].topright.y = m_MainRectArea.topright.y;
      rectAreas[iLedIndex].bottomright.x = m_MainRectArea.bottomright.x;
      rectAreas[iLedIndex].bottomright.y = m_MainRectArea.bottomright.y;
      rectAreas[iLedIndex].topleft.x = m_MainRectArea.topright.x - ((topWidth * 100 * flCalcVertRight) / 100);
      rectAreas[iLedIndex].topleft.y = (short)(m_MainRectArea.topright.y - ((m_MainRectArea.topright.y - m_MainRectArea.topleft.y) * flCalcVertRight));
      rectAreas[iLedIndex].bottomleft.x = m_MainRectArea.bottomright.x - ((bottomWidth * 100 * flCalcVertRight) / 100);
      rectAreas[iLedIndex].bottomleft.y = (short)(m_MainRectArea.bottomright.y - ((m_MainRectArea.bottomright.y - m_MainRectArea.bottomleft.y) * flCalcVertRight));
      if (calcsteps > 1) {
        topWidthDetail = rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].topleft.x;
        bottomWidthDetail = rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].bottomleft.x;
        leftHeightDetail = float(rectAreas[iLedIndex].bottomleft.y - rectAreas[iLedIndex].topleft.y) / float(calcsteps);
        rightHeightDetail = float(rectAreas[iLedIndex].bottomright.y - rectAreas[iLedIndex].topright.y) / float(calcsteps);
        if (bottomWidthDetail > topWidthDetail) {
          iVertDiffLeft = rectAreas[iLedIndex].bottomleft.x - rectAreas[iLedIndex].topleft.x;
          iVertDiffRight = rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].topright.x;
          rectAreas[iLedIndex].topleft.x += (iVertDiffLeft * iCalcStep) / 100;
          rectAreas[iLedIndex].topright.x += (iVertDiffRight * iCalcStep) / 100;
          rectAreas[iLedIndex].bottomleft.x -= (iVertDiffLeft * (iCalcStepRev)) / 100;
          rectAreas[iLedIndex].bottomright.x -= (iVertDiffRight * (iCalcStepRev)) / 100;
        } else {
          iVertDiffLeft = rectAreas[iLedIndex].topleft.x - rectAreas[iLedIndex].bottomleft.x;
          iVertDiffRight = rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].bottomright.x;
          rectAreas[iLedIndex].topleft.x -= (iVertDiffLeft * iCalcStep) / 100;
          rectAreas[iLedIndex].topright.x -= (iVertDiffRight * iCalcStep) / 100;
          rectAreas[iLedIndex].bottomleft.x += (iVertDiffLeft * (iCalcStepRev)) / 100;
          rectAreas[iLedIndex].bottomright.x += (iVertDiffRight * (iCalcStepRev)) / 100;
        }
        rectAreas[iLedIndex].topleft.y += (short)(iStep * leftHeightDetail);
        rectAreas[iLedIndex].topright.y += (short)(iStep * rightHeightDetail);
        rectAreas[iLedIndex].bottomleft.y = rectAreas[iLedIndex].topleft.y + (short)leftHeightDetail;
        rectAreas[iLedIndex].bottomright.y = rectAreas[iLedIndex].topright.y + (short)rightHeightDetail;
      }
      iLedIndex = iBaseTop + iStep;
      flCalcHoriTop = (topWidth + (topWidth / calcsteps) > bottomWidth ? flInnerHori : ((float)(1.0f - (float)(bottomWidth - topWidth) / (float)(bottomWidth)) * flInnerHori));
      rectAreas[iLedIndex].topleft.x = m_MainRectArea.topleft.x;
      rectAreas[iLedIndex].topleft.y = m_MainRectArea.topleft.y;
      rectAreas[iLedIndex].topright.x = m_MainRectArea.topright.x;
      rectAreas[iLedIndex].topright.y = m_MainRectArea.topright.y;
      rectAreas[iLedIndex].bottomleft.y = m_MainRectArea.topleft.y + ((leftHeight * 100 * flCalcHoriTop) / 100);
      rectAreas[iLedIndex].bottomleft.x = (short)(m_MainRectArea.topleft.x + ((m_MainRectArea.bottomleft.x - m_MainRectArea.topleft.x) * flCalcHoriTop));
      rectAreas[iLedIndex].bottomright.y = m_MainRectArea.topright.y + ((rightHeight * 100 * flCalcHoriTop) / 100);
      rectAreas[iLedIndex].bottomright.x = (short)(m_MainRectArea.topright.x + ((m_MainRectArea.bottomright.x - m_MainRectArea.topright.x) * flCalcHoriTop));
      if (calcsteps > 1) {
        topWidthDetail = float(rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].topleft.x) / float(calcsteps);
        detailAddBegin = (iStep == 0 ? ((rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].topleft.x) % calcsteps) / 2 : 0);
        detailAddEnd = (iStep == calcsteps / 2 ? detailAddBegin : 0);
        rectAreas[iLedIndex].topleft.x += (short)((iStep * topWidthDetail) + detailAddBegin);
        rectAreas[iLedIndex].topright.x = rectAreas[iLedIndex].topleft.x + (short)topWidthDetail + detailAddEnd;
        bottomWidthDetail = float(rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].bottomleft.x) / float(calcsteps);
        detailAddBegin = (iStep == 0 ? ((rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].bottomleft.x) % calcsteps) / 2 : 0);
        detailAddEnd = (iStep == calcsteps / 2 ? detailAddBegin : 0);
        rectAreas[iLedIndex].bottomleft.x += (short)((iStep * bottomWidthDetail) + detailAddBegin);
        rectAreas[iLedIndex].bottomright.x = rectAreas[iLedIndex].bottomleft.x + (short)bottomWidthDetail + detailAddEnd;
        iVertDiffTop = rectAreas[iLedIndex].topright.y - rectAreas[iLedIndex].topleft.y;
        iVertDiffBottom = rectAreas[iLedIndex].bottomright.y - rectAreas[iLedIndex].bottomleft.y;
        rectAreas[iLedIndex].topleft.y += (iVertDiffTop * iCalcStep) / 100;
        rectAreas[iLedIndex].topright.y -= (iVertDiffTop * iCalcStepRev) / 100;
        rectAreas[iLedIndex].bottomleft.y += (iVertDiffBottom * iCalcStep) / 100;
        rectAreas[iLedIndex].bottomright.y -= (iVertDiffBottom * iCalcStepRev) / 100;
      }
      iLedIndex = iBaseBottom + iStep;
      flCalcHoriBottom = (bottomWidth + (bottomWidth / calcsteps) > topWidth ? flInnerHori : ((float)(1.0f - (float)(topWidth - bottomWidth) / (float)(topWidth)) * flInnerHori));
      rectAreas[iLedIndex].bottomleft.x = m_MainRectArea.bottomleft.x;
      rectAreas[iLedIndex].bottomleft.y = m_MainRectArea.bottomleft.y;
      rectAreas[iLedIndex].bottomright.x = m_MainRectArea.bottomright.x;
      rectAreas[iLedIndex].bottomright.y = m_MainRectArea.bottomright.y;
      rectAreas[iLedIndex].topleft.y = m_MainRectArea.bottomleft.y - ((leftHeight * 100 * flCalcHoriBottom) / 100);
      rectAreas[iLedIndex].topleft.x = (short)(m_MainRectArea.bottomleft.x + ((m_MainRectArea.topleft.x - m_MainRectArea.bottomleft.x) * flCalcHoriBottom));
      rectAreas[iLedIndex].topright.y = m_MainRectArea.bottomright.y - ((rightHeight * 100 * flCalcHoriBottom) / 100);
      rectAreas[iLedIndex].topright.x = (short)(m_MainRectArea.bottomright.x + ((m_MainRectArea.topright.x - m_MainRectArea.bottomright.x) * flCalcHoriBottom));
      if (calcsteps > 1) {
        topWidthDetail = float(rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].topleft.x) / float(calcsteps);
        detailAddBegin = (iStep == 0 ? ((rectAreas[iLedIndex].topright.x - rectAreas[iLedIndex].topleft.x) % calcsteps) / 2 : 0);
        detailAddEnd = (iStep == calcsteps / 2 ? detailAddBegin : 0);
        rectAreas[iLedIndex].topleft.x += (short)((iStep * topWidthDetail) + detailAddBegin);
        rectAreas[iLedIndex].topright.x = rectAreas[iLedIndex].topleft.x + (short)topWidthDetail + detailAddEnd;
        bottomWidthDetail = float(rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].bottomleft.x) / float(calcsteps);
        detailAddBegin = (iStep == 0 ? ((rectAreas[iLedIndex].bottomright.x - rectAreas[iLedIndex].bottomleft.x) % calcsteps) / 2 : 0);
        detailAddEnd = (iStep == calcsteps / 2 ? detailAddBegin : 0);
        rectAreas[iLedIndex].bottomleft.x += (short)((iStep * bottomWidthDetail) + detailAddBegin);
        rectAreas[iLedIndex].bottomright.x = rectAreas[iLedIndex].bottomleft.x + (short)bottomWidthDetail + detailAddEnd;
        iVertDiffTop = rectAreas[iLedIndex].topright.y - rectAreas[iLedIndex].topleft.y;
        iVertDiffBottom = rectAreas[iLedIndex].bottomright.y - rectAreas[iLedIndex].bottomleft.y;
        rectAreas[iLedIndex].topleft.y += (iVertDiffTop * iCalcStep) / 100;
        rectAreas[iLedIndex].topright.y -= (iVertDiffTop * iCalcStepRev) / 100;
        rectAreas[iLedIndex].bottomleft.y += (iVertDiffBottom * iCalcStep) / 100;
        rectAreas[iLedIndex].bottomright.y -= (iVertDiffBottom * iCalcStepRev) / 100;
      }
    }
  }
  int iLoop = 1, iStep = 1;
  if (bMode == LED_MODE_CAM_BAR) {
    iLoop = iDetailLevel;
    iStep = bLevel;
  } else if (bMode == LED_MODE_CAM_DETAIL) {
    iLoop = iDetailLevel;
  }
  for (int i = 0; i < iLoop; i += (bMode != LED_MODE_CAM_SINGLE && i == LEDSINGLECOLOR ? 1 : iStep)) {
    int iPixelsTrue = camMarkArea(pTable, frameWidth, frameHeight, &rectAreas[i], i, (i == LEDSINGLECOLOR ? CAM_MARK_MAIN : CAM_MARK_SECTOR), bMode);
    if (i == LEDSINGLECOLOR && m_MainInnerRectArea.topleft.x != -1)
      iPixelsTrue -= camMarkArea(pTable, frameWidth, frameHeight, &m_MainInnerRectArea, i, CAM_MARK_INNER, bMode);
    rectAreas[i].shPixelCount = iPixelsTrue;
    rectAreas[i].shPixelMinCount = (iPixelsTrue * global::GetCamMinPixelAmount()) / 100;
  }

  camGeoLock();
  uint8_t* pOldTable = m_pGeoTable;
  rectanglepoints* pOldRect = m_pRectAreas;
  m_pGeoTable = pTable;
  m_pRectAreas = rectAreas;
  m_iGeoWidth = frameWidth;
  m_iGeoHeight = frameHeight;
  m_bGeoMode = bMode;
  m_bGeoLevel = bLevel;
  camCalcColorsInitGlobalVariables();
  camGeoUnlock();
  if (pOldTable) free(pOldTable);
  if (pOldRect) free(pOldRect);
  return true;
}

/* Marks the pixels of one area in the sector table and returns their count */
int CamProcessor::camMarkArea(uint8_t* pTable, int frameWidth, int frameHeight, const rectanglepoints* a, int iSector, byte bMark, byte bMode) {
  int iPixels = 0;
  int A = camCalcColorsArea(a->topright.x, a->topright.y, a->bottomright.x, a->bottomright.y, a->bottomleft.x, a->bottomleft.y) +
          camCalcColorsArea(a->topright.x, a->topright.y, a->topleft.x, a->topleft.y, a->bottomleft.x, a->bottomleft.y);
  /* Only the bounding box can contain pixels of the area */
  int x1 = min(min(a->topleft.x, a->topright.x), min(a->bottomleft.x, a->bottomright.x));
  int x2 = max(max(a->topleft.x, a->topright.x), max(a->bottomleft.x, a->bottomright.x));
  int y1 = min(min(a->topleft.y, a->topright.y), min(a->bottomleft.y, a->bottomright.y));
  int y2 = max(max(a->topleft.y, a->topright.y), max(a->bottomleft.y, a->bottomright.y));
  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if (x2 > frameWidth - 1) x2 = frameWidth - 1;
  if (y2 > frameHeight - 1) y2 = frameHeight - 1;
  for (int v = y1; v <= y2; v++) {
    for (int h = x1; h <= x2; h++) {
      if (!camCalcColorsIsPixelInside(A, a->topright.x, a->topright.y, a->bottomright.x, a->bottomright.y, a->bottomleft.x, a->bottomleft.y, a->topleft.x, a->topleft.y, h, v))
        continue;
      iPixels++;
      uint8_t* sec = pTable + (v * frameWidth + h) * 2;
      if (bMark == CAM_MARK_MAIN) {
        sec[0] = (bMode == LED_MODE_CAM_SINGLE ? LEDSINGLECOLOR : CAM_SECTOR_NONE);
        sec[1] = CAM_SECTOR_NONE;
      } else if (bMark == CAM_MARK_INNER) {
        sec[0] = CAM_SECTOR_OUTSIDE;
      } else if (sec[0] == CAM_SECTOR_NONE) {
        sec[0] = iSector;
      } else if (sec[0] != CAM_SECTOR_OUTSIDE && sec[1] == CAM_SECTOR_NONE) {
        sec[1] = iSector;
      }
    }
  }
  return iPixels;
}

bool CamProcessor::camGeoLock() {
  return xSemaphoreTake(m_geo_mutex, portMAX_DELAY);
}

void CamProcessor::camGeoUnlock() {
  xSemaphoreGive(m_geo_mutex);
}

#if defined(ESP32)
/* Cam task: capture loop and task lifecycle (CamTask_Start/Delete).
   Implemented here so builds that do not compile camtask.cpp (e.g. USBFlasher sketch copy) still link. */
#include "camtask.h"
#include "camdetect.h"
#include "ledhelper.h"
#include "src/esp32cam/esp32cam.h"
#include "sensor.h"
#include "freertos/task.h"
#include <WiFi.h>

static TaskHandle_t handleTaskCam = NULL;
static void TaskCamCode(void* pvParameters);

static unsigned long s_nTimeStart = 0;
static unsigned long s_nTimeCapture = 0;
static unsigned long s_nTimeJpg2Rgb = 0;
static unsigned long s_nTimeAfterColorCalc = 0;
static unsigned long s_nTimeFinish = 0;
static unsigned long s_nTimeFPSCheck = 0;

/* Static buffers for TaskCamCode to avoid ~1.8KB stack usage (stack canary overflow) */
static CRGB s_camleds[MAX_LEDS];

void CamTask_Start(void) {
  if (handleTaskCam == NULL) {
    xTaskCreatePinnedToCore(&TaskCamCode,
                            "TaskCam",
                            16384,  /* 16KB stack: JPEG decode + color calc need more than 8KB (stack canary overflow) */
                            NULL,
                            DEFAULT_TASK_PRIORITY,
                            &handleTaskCam,
                            ARDUINO_RUNNING_CORE);
    _DBGPRINTF(PSTR(PSTR_LED "TaskCam created HANDLE %d\n"), handleTaskCam);
  } else {
    /* A notification is never lost, also not while TaskCam is still cleaning up */
    xTaskNotifyGive(handleTaskCam);
  }
}

void CamTask_Delete(void) {
  if (handleTaskCam != NULL) {
    vTaskDelete(handleTaskCam);
    handleTaskCam = NULL;
  }
}

static void TaskCamCode(void* pvParameters) {
  _DBGPRINTF(PSTR("TaskCamCode: ENTER\n"));

  int iFinalWidth = 0;
  int iFinalHeight = 0;
  byte bFailedFrames = 0;
  byte bFailedFramesCtr = 0;
  bool bFrameFailed = false;
  bool bCompareFrame = false;
  byte bReinitCount = 0;      /* camera restarts in a row without a good frame */

  LEDHelper* pLedHelper = global::m_pLedHelper;

  do {
    memset(s_camleds, 0, MAX_LEDS * sizeof(struct CRGB));

    global::m_pCamProcessor->SetSectorOutputBuffer((void*)s_camleds);

    while (pLedHelper != NULL && pLedHelper->GetLedMode() == LED_MODE_CAM) {
      while (WiFi.status() != WL_CONNECTED) {
        _DBGPRINTF_ULTRA(PSTR("TaskCamCode: Error, WiFi DISCONNECTED - wait 1000ms!\n"));
        _taskDelay(1000);
        if (pLedHelper->GetLedMode() != LED_MODE_CAM) break;
      }

      while (global::GetFirmwareRunning()) {
        _DBGPRINTF_ULTRA(PSTR("TaskCamCode: Error, Firmware Running - wait 1000ms!\n"));
        _taskDelay(1000);
      }
      if (pLedHelper->GetLedMode() != LED_MODE_CAM) break;

      if (camDetectRequested()) {
        camDetectRun();
        continue;
      }

      s_nTimeStart = millis();

      int iCurrenFrameLength = (global::GetFirmwareRunning()
#if defined(ENABLE_RELAY)
                                || global::GetAmbibackRelayFailed() > 0
#endif
                                ? NET_SLOW_FPS_FRAME : global::GetCamPerformanceFrameTime() );

      if (!global::m_pCamProcessor->camMutexLock()) {
        global::errprintf_P(PSTR("TaskCamCode: Error, Camera capture failed - MUTEX STILL LOCKED!\n"));
        continue;
      }

      _taskYIELD();
      auto frame = esp32cam::capture();

      bCompareFrame = bCompareFrame ? false : true;

      global::m_pCamProcessor->camMutexRelease();

      s_nTimeCapture = (millis() - s_nTimeStart);

      if (frame == nullptr) {
        if (bFrameFailed) {
          global::errprintf_P(PSTR("TaskCamCode: Error, Camera capture failed - try to restart CAMERA Module!\n"));
          /* Web requests copy their frame while they hold the mutex, so nobody
             uses the driver or one of its buffers now. */
          if (global::m_pCamProcessor->camMutexLock()) {
            global::DeInitCam();
            global::InitCam();
            global::m_pCamProcessor->camMutexRelease();
          }
          /* Back off while the camera stays dead: 100 ms, 200 ms, ... up to 30 s.
             Wait in steps so a change of the LED mode still ends the task soon. */
          unsigned long lBackoffMs = 100UL << (bReinitCount < 9 ? bReinitCount : 9);
          if (lBackoffMs > 30000UL) lBackoffMs = 30000UL;
          if (bReinitCount < 255) bReinitCount++;
          if (bReinitCount > 1)
            global::errprintf_P(PSTR("TaskCamCode: Camera restart %d failed, next try in %lu ms\n"), bReinitCount, lBackoffMs);
          for (unsigned long lWaited = 0; lWaited < lBackoffMs && pLedHelper->GetLedMode() == LED_MODE_CAM; lWaited += 100)
            _taskDelay(100);
          continue;
        } else {
          global::errprintf_P(PSTR("TaskCamCode: Error, Camera capture failed - retry!\n"));
          bFrameFailed = true;
          _taskYIELD();
          continue;
        }
      } else if ( FRAMESIZE_WIDTH[global::m_iCamIndex] != frame->getWidth() ||
                  FRAMESIZE_HEIGHT[global::m_iCamIndex] != frame->getHeight() ) {
        _DBGPRINTF(PSTR("TaskCamCode: CAPTURE OK %dx%d %db FORMAT=%d, but INVALID Format - SKIPPING Frame\n"),
                   frame->getWidth(),
                   frame->getHeight(),
                   static_cast<int>(frame->size()),
                   frame->getPixFormat());
        frame.reset();
        _taskDelay(100);
        bFrameFailed = false;
        continue;
      } else {
        _DBGPRINTF_ULTRA(PSTR("TaskCamCode: CAPTURE OK %dx%d %db FORMAT=%d\n"),
                         frame->getWidth(),
                         frame->getHeight(),
                         static_cast<int>(frame->size()),
                         frame->getPixFormat());
        _taskYIELD();
        bFrameFailed = false;
        bReinitCount = 0;
      }

      uint8_t* uiData = frame->data();
      size_t tzDataLen = frame->size();

      int iOldFinalWidth = iFinalWidth;
      int iOldFinalHeight = iFinalHeight;
      iFinalWidth = frame->getWidth();
      iFinalHeight = frame->getHeight();

      global::m_pCamProcessor->SetRealFrameWidth(iFinalWidth);
      global::m_pCamProcessor->SetRealFrameHeight(iFinalHeight);

      int iJpgScale = 0;
      int iPixMulti = 1;
      if (frame->getPixFormat() != PIXFORMAT_JPEG) {
        _DBGPRINTF(PSTR("TaskCamCode: Error, UNEXPECTED Format %d - wait 1000ms!\n"), frame->getPixFormat());
        frame.reset();
        _taskDelay(1000);
        continue;
      }
      global::m_pCamProcessor->camSetJpegProperties(frame->getWidth(), &iJpgScale, &iPixMulti, &iFinalWidth, &iFinalHeight);

      global::m_pCamProcessor->SetFrameWidth(iFinalWidth);
      global::m_pCamProcessor->SetFrameHeight(iFinalHeight);

      if (!global::m_pCamProcessor->HasGeometry() ||
          global::m_pCamProcessor->getCameraPointsUpdated() ||
          iOldFinalWidth != iFinalWidth ||
          iOldFinalHeight != iFinalHeight
         ) {

        /* Clear first: a setting changed meanwhile triggers the next calculation */
        global::m_pCamProcessor->setCameraPointsUpdated(false);

        if (!global::m_pCamProcessor->camCalcCamPointAreas(iFinalWidth, iFinalHeight)) {
          _DBGPRINTF(PSTR("TaskCamCode: Error, failed alloc memory for CamPoints - wait 1000ms!\n"));
          global::m_pCamProcessor->setCameraPointsUpdated(true);
          frame.reset();
          _taskDelay(1000);
          continue;
        }
      }

      if (!global::m_pCamProcessor->camProcessJpeg(uiData, tzDataLen, iJpgScale)) {
        _DBGPRINTF_ULTRA(PSTR("TaskCamCode: FAIL camProcessJpeg! DataLen: %d\n"), tzDataLen);
        bFailedFramesCtr++;
        frame.reset();
        _taskDelay(1);
        continue;
      }

      /* Return the frame buffer now, the driver can fill it while the LEDs are processed */
      frame.reset();

      s_nTimeAfterColorCalc =  (millis() - s_nTimeStart);
      s_nTimeJpg2Rgb = s_nTimeAfterColorCalc;

      if (!pLedHelper->SetLedBufferFromCamSectors(s_camleds)) {
        _DBGPRINTF(PSTR("TaskCamCode: Error, UNEXPECTED CAM MODE %d\n"), global::m_pCamProcessor->GetCamMode());
        _taskDelay(1000);
        continue;
      }

      pLedHelper->ZeroConfiguredLeds();

      _DBGPRINTF_ULTRA(PSTR("TaskCamCode: before getProcessingLedNextStep %d ms\n"), (millis() - s_nTimeStart));

      while ( pLedHelper->getProcessingLedNextStep() ) {
        _taskDelay(1);
      }

      _DBGPRINTF_ULTRA(PSTR("TaskCamCode: after getProcessingLedNextStep %d ms\n"), (millis() - s_nTimeStart));

      s_nTimeFinish =  (millis() - s_nTimeStart);

      global::CalcDynamicDelayLength( s_nTimeStart );

      if (global::GetCamAutoOnOff() == 1 && global::m_pCamProcessor->GetBlackSeconds() > global::GetCamAutoOnOffDelay()) {
        int iBlackScreenSleeptime = 1000 / global::GetCamFrameBuffer();

        _DBGPRINTF_ULTRA(PSTR("TaskCamCode: CamAutoOnOff enabled, BLACK SCREEN since %d/%d seconds - sleep %dms\n"), global::m_pCamProcessor->GetBlackSeconds(), global::GetCamAutoOnOffDelay(), iBlackScreenSleeptime);
        _taskDelay(iBlackScreenSleeptime);
      } else {
#if defined(ENABLE_RELAY)
        if (global::GetAmbibackRelaymodeEnabled() && global::GetAmbibackRelayModeDirect() == 1) {
          pLedHelper->RelayPrepareDirectLedData();
          pLedHelper->RelayLedData();
        } else
#endif
        {
          pLedHelper->setProcessingLedNextStep(true);

          pLedHelper->EnableTaskProcessNextStep();
        }
      }

      global::m_pCamProcessor->camApplyExposure();

      if (s_nTimeFPSCheck == 0 ||
          millis() > s_nTimeFPSCheck) {
        global::m_pCamProcessor->SetCurrentCamFps(global::m_pCamProcessor->GetCurrentCamFramesCtr());
        global::m_pCamProcessor->SetCurrentCamFramesCtr(0);

        bFailedFrames = bFailedFramesCtr;
        bFailedFramesCtr = 0;

        if (global::m_pCamProcessor->GetBlackFrames() >= global::m_pCamProcessor->GetCurrentCamFps()) {
          global::m_pCamProcessor->IncrementBlackSeconds();

#if defined(ESP32_CPU_AUTOLOW)
          if (getCpuFrequencyMhz() > 80 && global::m_pCamProcessor->GetBlackSeconds() > BLACK_AUTOCPULOWSECONDS ) {
            _DBGPRINTF(PSTR("TaskCamCode: CAM VIDEO BLACK SCREEN DETECTED since %d seconds, set CPU freq to 80 Mhz = %s!\n"),
                       global::m_pCamProcessor->GetCurrentCamFps(),
                       (setCpuFrequencyMhz(80) ? "SUCCESS" : "FAIL") );
          }
#endif
          global::m_pCamProcessor->ResetBlackFrames();
        } else {
          global::m_pCamProcessor->ResetBlackFrames();
          if (global::m_pCamProcessor->GetBlackSeconds() > 0) {
#if defined(ESP32_CPU_AUTOLOW)
            _DBGPRINTF(PSTR("TaskCamCode: CAM VIDEO DETECTED after %d seconds, set CPU freq to 240 Mhz = %s\n"),
                       global::m_pCamProcessor->GetBlackSeconds(),
                       (setCpuFrequencyMhz(240) ? "SUCCESS" : "FAIL") );
#endif
            global::m_pCamProcessor->ResetBlackSeconds();
          }
        }

        _DBGPRINTF(PSTR("TaskCamCode: CAPTURE PROCESSED in %d/%d/%d/%d ms, DelayLen=%d CamFPS=%d/%d BlackSec=%d Total/Skip/Black/White Pixels=%d/%d/%d/%d Total/Black/White/BelowWhite Sectors=%d/%d/%d/%d ColActTresh=%d AvrOutside=%d AvrInside=%d AecValue=%d AgcGain=%d \n"),
                   s_nTimeCapture,
                   s_nTimeJpg2Rgb,
                   s_nTimeAfterColorCalc,
                   s_nTimeFinish,
                   pLedHelper->GetDelayLength(),
                   global::m_pCamProcessor->GetCurrentCamFps(),
                   bFailedFrames,
                   global::m_pCamProcessor->GetBlackSeconds(),
                   global::m_pCamProcessor->GetTotalPixels(),
                   global::m_pCamProcessor->GetSkipPixels(),
                   global::m_pCamProcessor->GetBlackPixels(),
                   global::m_pCamProcessor->GetWhitePixels(),
                   global::m_pCamProcessor->GetTotalSectors(),
                   global::m_pCamProcessor->GetBlackSectors(),
                   global::m_pCamProcessor->GetWhiteSectors(),
                   global::m_pCamProcessor->GetBelowWhiteSectors(),
                   global::m_pCamProcessor->GetColActivationTreshold(),
                   global::m_pCamProcessor->GetAvrOutside(),
                   global::m_pCamProcessor->GetAvrInside(),
                   global::GetCamAecValue(),
                   global::GetCamAgcGain()
                  );

        s_nTimeFPSCheck = millis() + 1000;
      }

      global::m_pCamProcessor->IncrementCurrentCamFramesCtr();

      if (iCurrenFrameLength > s_nTimeFinish) {
        _taskDelay(iCurrenFrameLength - s_nTimeFinish);
      }
    }

    global::m_pCamProcessor->ResetBlackFrames();
    global::m_pCamProcessor->ResetBlackSeconds();
    global::m_pCamProcessor->SetCurrentCamFps(0);
    global::m_pCamProcessor->SetCurrentCamFramesCtr(0);

    global::m_pCamProcessor->SetSectorOutputBuffer(NULL);

    _DBGPRINTF(PSTR("TaskCamCode: CamLOOP END!\n"));

    if (pLedHelper != NULL)
      pLedHelper->EnableTaskFadeOut();

    _taskYIELD();

    _DBGPRINTF(PSTR("TaskCamCode: waiting, handle %d \n"), handleTaskCam);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  } while (true);

  _DBGPRINTF(PSTR("TaskCamCode: EXIT\n"));
}

#endif /* ESP32 */
#endif /* ENABLE_CAM */
