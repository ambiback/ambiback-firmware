/* Automatic detection of the TV corners. Runs inside of TaskCam, so the normal frame
   processing is paused and nothing else uses the LED buffers. */
#include "globalincludes.h"
#if defined(ENABLE_CAM)

#include "global.h"
#include "camprocessor.h"
#include "camdetect.h"
#include "tvdetect.h"
#include "jpegsize.h"
#include "ledhelper.h"
#include "src/esp32cam/esp32cam.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#define CAMDETECT_ROUNDS 4            /* on/off pairs per side */
#define CAMDETECT_ATTEMPTS 3          /* with different exposure */
#define CAMDETECT_SETTLE_MS 500       /* LED controller: receive, fade, smoothing */
#define CAMDETECT_SEND_MS 40
#define CAMDETECT_START_TIMEOUT 20000
#define CAMDETECT_LEVEL 255

static volatile int s_state = CAMDETECT_IDLE;
static volatile bool s_requested = false;
static unsigned long s_requestTime = 0;
static byte s_previousMode = LED_MODE_CAM;
static const char* volatile s_message = "";

struct detectframe {
  int16_t* acc;
  int w, h;
};

const char* camDetectStart(void) {
  if (camDetectState() == CAMDETECT_RUNNING) return "Detection is already running";
  if (!global::m_bCameraOK) return "Camera is not working";
  if (global::GetFirmwareRunning()) return "Firmware update is running";
#if !defined(ENABLE_VIDEO)
# if defined(ENABLE_RELAY)
  if (!global::GetAmbibackRelaymodeEnabled())
# endif
    return "Select the LED controller first";
#endif
  s_message = "Detection started, do not move the camera";
  s_previousMode = global::m_pLedHelper->GetLedMode();
  s_requestTime = millis();
  s_state = CAMDETECT_RUNNING;
  s_requested = true;
  if (s_previousMode != LED_MODE_CAM)
    global::m_pLedHelper->SetChangeLedMode(LED_MODE_CAM);
  return NULL;
}

int camDetectState(void) {
  /* TaskCam never picked it up, e.g. because of missing WiFi */
  if (s_requested && millis() - s_requestTime > CAMDETECT_START_TIMEOUT) {
    s_requested = false;
    s_message = "Camera mode did not start, is the WiFi connected?";
    s_state = CAMDETECT_FAILED;
    if (s_previousMode != LED_MODE_CAM)
      global::m_pLedHelper->SetChangeLedMode(s_previousMode);
  }
  return s_state;
}

const char* camDetectMessage(void) {
  return s_message;
}

bool camDetectRequested(void) {
  return s_requested;
}

static bool detectAborted(void) {
  return global::m_pLedHelper->GetLedMode() != LED_MODE_CAM || global::GetFirmwareRunning();
}

static bool detectBlock(void* arg, int x, int y, int w, int h, const uint8_t* rgb) {
  detectframe* f = (detectframe*)arg;
  for (int v = y; v < y + h; v++)
    for (int u = x; u < x + w; u++, rgb += 3)
      if (u < f->w && v < f->h)
        f->acc[v * f->w + u] = rgb[0] + rgb[1] + rgb[2];
  return true;
}

/* Keep the LEDs lit until the picture is stable */
static void detectShow(int side) {
  unsigned long start = millis();
  do {
    global::m_pLedHelper->ShowSide(side, (side == SIDE_NONE ? 0 : CAMDETECT_LEVEL));
    _taskDelay(CAMDETECT_SEND_MS);
  } while (millis() - start < CAMDETECT_SETTLE_MS && !detectAborted());
}

static std::unique_ptr<esp32cam::Frame> detectCapture(void) {
  if (!global::m_pCamProcessor->camMutexLock()) return nullptr;
  auto frame = esp32cam::capture();
  global::m_pCamProcessor->camMutexRelease();
  return frame;
}

/* Adds the current picture to the accumulators of the given sides */
static bool detectMeasure(int16_t* acc[TV_SIDES + 1], int sideMask, int sign, int w, int h, int scale) {
  /* Only the newest picture counts. The driver queues its frame buffers (CAMERA_GRAB_WHEN_EMPTY,
     smoother for the normal camera mode), so the first frames were captured before the LEDs
     changed. Their timestamp tells: drop every frame that started before now. The number of
     queued frames is not needed, it may differ from the setting until the next restart. */
  const uint64_t since = (uint64_t)esp_timer_get_time();
  int dropped = 0;
  int damaged = 0;   /* a damaged JPEG now and then is normal */
  while (dropped <= CAM_BUFFER_COUNT_MAX + 1 && damaged < 5) {
    auto frame = detectCapture();
    if (frame == nullptr) { damaged++; continue; }
    /* Microseconds since boot, like esp_timer_get_time() */
    const uint64_t ts = frame->getTimestampUs();
    const bool tsValid = (ts > 0 && ts <= (uint64_t)esp_timer_get_time());
    /* Without a usable timestamp (should not happen): skip as many frames as there may be buffers */
    if (tsValid ? ts < since : dropped <= global::GetCamFrameBuffer()) { dropped++; continue; }
    if (!frame->isJpeg()) { damaged++; continue; }
    int fw = frame->getWidth(), fh = frame->getHeight();
    jpegSize(frame->data(), frame->size(), &fw, &fh);
    if ((fw >> scale) != w || (fh >> scale) != h) { damaged++; continue; }
    int16_t* pixels = acc[TV_SIDES];
    detectframe f = { pixels, w, h };
    if (!CamProcessor::camDecodeJpeg(frame->data(), frame->size(), scale, detectBlock, &f)) { damaged++; continue; }
    for (int side = 0; side < TV_SIDES; side++)
      if (sideMask & (1 << side))
        for (int i = 0; i < w * h; i++)
          acc[side][i] += sign * pixels[i];
    return true;
  }
  return false;
}

static const char* detectResultText(TVRESULT res) {
  switch (res) {
    case TVD_NO_LIGHT:    return "LED light not visible: darken the room and check the LED controller";
    case TVD_NO_EDGE:     return "TV edges not found: darken the room or set the corners manually";
    case TVD_FLIPPED:     return "Sides are swapped: check mirror / flip of the camera and the LED direction";
    case TVD_OUTSIDE:     return "The TV is not completely visible in the camera image";
    default:              return "No plausible TV shape found, set the corners manually";
  }
}

static TVRESULT detectAttempt(int16_t* acc[TV_SIDES + 1], int w, int h, int scale, short pct[8], int* pMissing, const char** pError) {
  for (int i = 0; i < TV_SIDES; i++)
    memset(acc[i], 0, w * h * sizeof(int16_t));
  for (int round = 0; round < CAMDETECT_ROUNDS; round++) {
    for (int step = 0; step <= TV_SIDES; step++) {
      if (detectAborted()) { *pError = "Detection aborted"; return TVD_NO_LIGHT; }
      bool off = (step == 0);
      detectShow(off ? SIDE_NONE : step - 1);
#if defined(ENABLE_RELAY)
      if (global::GetAmbibackRelaymodeEnabled() && !global::GetAmbibackRelaymodeInitialized()) {
        *pError = "LED controller is not reachable";
        return TVD_NO_LIGHT;
      }
#endif
      if (!detectMeasure(acc, (off ? 0x0F : 1 << (step - 1)), (off ? -1 : 1), w, h, scale)) {
        *pError = "Camera capture failed, please try again";
        return TVD_NO_LIGHT;
      }
    }
  }
  tvline lines[TV_SIDES];
  for (int i = 0; i < TV_SIDES; i++) {
    lines[i] = tvDetectSide(acc[i], w, h, i, CAMDETECT_ROUNDS);
    _DBGPRINTF(PSTR("camDetect: side %d light=%d valid=%d a=%.3f b=%.1f support=%d score=%d\n"),
               i, lines[i].light, lines[i].valid, (double)lines[i].a, (double)lines[i].b, lines[i].support, lines[i].score);
  }
  return tvDetectCorners(lines, w, h, pct, pMissing);
}

void camDetectRun(void) {
  camDetectState();   /* request too old? */
  s_requested = false;
  if (s_state != CAMDETECT_RUNNING) return;   /* timed out meanwhile */

  LEDHelper* pLed = global::m_pLedHelper;
  const char* pError = NULL;
  bool ok = false;
  short pct[8];
  int missing = -1;
  int16_t* acc[TV_SIDES + 1] = { NULL, NULL, NULL, NULL, NULL };   /* sides, current picture */

  /* The LED task must be idle, it uses the same buffer */
  for (int i = 0; i < 2000 && pLed->getProcessingLedNextStep(); i++)
    _taskDelay(1);

  int w = 0, h = 0, scale = 0;
  for (int i = 0; i <= global::GetCamFrameBuffer(); i++) {   /* skip frames with an old size */
    auto frame = detectCapture();
    if (frame != nullptr && frame->isJpeg()) {
      w = frame->getWidth();
      h = frame->getHeight();
      jpegSize(frame->data(), frame->size(), &w, &h);
    }
  }
  const int maxWidth = (psramFound() ? 200 : 100);
  while (scale < 3 && (w >> scale) > maxWidth) scale++;
  w >>= scale;
  h >>= scale;

  if (w <= 0 || h <= 0) {
    pError = "Camera capture failed, please try again";
  } else {
    for (int i = 0; i <= TV_SIDES; i++) {
      acc[i] = (int16_t*)_malloc_psram(w * h * sizeof(int16_t));
      if (acc[i] == NULL) pError = "Not enough memory";
    }
  }

  if (pError == NULL) {
    /* Automatic controls would change the picture between two measurements */
    using esp32cam::Camera;
    Camera.changAutoExposurecontrol(0);
    Camera.changeGaincontrol(0);
    Camera.changeWhitebalance(0);

    const int exposure[CAMDETECT_ATTEMPTS] = { global::GetCamAecValue(), CAM_ADPT_AEC_MAX, CAM_ADPT_AEC_MAX / 4 };
    TVRESULT res = TVD_NO_LIGHT;
    for (int i = 0; i < CAMDETECT_ATTEMPTS && pError == NULL; i++) {
      s_message = (i == 0 ? "Measuring (1/3), takes about 20 seconds" : (i == 1 ? "Measuring (2/3) with longer exposure" : "Measuring (3/3) with shorter exposure"));
      /* Also the first attempt: with sensor auto exposure the manual register holds an old value */
      Camera.changeAecValue(exposure[i]);
      _taskDelay(300);
      res = detectAttempt(acc, w, h, scale, pct, &missing, &pError);
      if (pError == NULL && res == TVD_OK) { ok = true; break; }
    }
    if (!ok && pError == NULL) pError = detectResultText(res);

    Camera.changAutoExposurecontrol(global::GetCamAutoExposurecontrol());
    Camera.changeGaincontrol(global::GetCamGaincontrol());
    Camera.changeWhitebalance(global::GetCamWhitebalance());
    Camera.changeAecValue(global::GetCamAecValue());
    Camera.changAgcGain(global::GetCamAgcGain());
  }

  for (int i = 0; i <= TV_SIDES; i++)
    if (acc[i]) free(acc[i]);
  pLed->ShowSide(SIDE_NONE, 0);

  if (ok) {
    /* The order of pct is the order of the camera points */
    for (byte i = 0; i < 4; i++)
      global::m_pCamProcessor->setCameraPoint(i + 1, pct[i * 2], pct[i * 2 + 1]);
    s_message = (missing < 0 ? "TV corners detected" : "TV corners detected, one side was estimated - please check the result");
    s_state = CAMDETECT_OK;
  } else {
    s_message = pError;
    s_state = CAMDETECT_FAILED;
  }
  _DBGPRINTF(PSTR("camDetect: %s\n"), s_message);

  if (s_previousMode != LED_MODE_CAM && pLed->GetLedMode() == LED_MODE_CAM)
    pLed->SetChangeLedMode(s_previousMode);
}

#endif
