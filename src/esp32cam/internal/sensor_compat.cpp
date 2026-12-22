#include "../esp32cam.h"

#include <esp_camera.h>
#include <sensor.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <algorithm>

namespace esp32cam {

// Sensor registers are written by several tasks (web, camera, loop). Most functions need more than
// one register access and the OV2640 driver remembers the selected register bank, so only one task
// may talk to the sensor at a time. Recursive: functions here call each other.
static SemaphoreHandle_t sensorMutex() {
  static SemaphoreHandle_t mutex = xSemaphoreCreateRecursiveMutex();
  return mutex;
}
SensorLock::SensorLock() { xSemaphoreTakeRecursive(sensorMutex(), portMAX_DELAY); }
SensorLock::~SensorLock() { xSemaphoreGiveRecursive(sensorMutex()); }

#define CAM_SENSOR_CALL(f, ...) do { \
  SensorLock lock; \
  sensor_t* s = esp_camera_sensor_get(); \
  if (!s || !s->f) return false; \
  return s->f(s, __VA_ARGS__) == 0; \
} while(0)

// M5Stack Unit CamS3-5MP ("PY260"): a camera module with its own image processor, driver MEGA_CCM.
// It has no sensor registers. Exposure value, gain ceiling, AWB gain, AE level, BPC/WPC, denoise,
// lens correction, DCW and gamma do not exist (the driver logs "Unsupported" and fails), its exposure
// setter is broken upstream (writes the high byte to both registers), and brightness, contrast,
// saturation, white balance and quality use their own codes. Missing functions report success without touching the module.
static bool isMegaCcm(const sensor_t* s) { return s && s->id.PID == MEGA_CCM_PID; }

#define CAM_SENSOR_CALL_NO_MEGACCM(f, ...) do { \
  SensorLock lock; \
  sensor_t* s = esp_camera_sensor_get(); \
  if (isMegaCcm(s)) return true; \
  if (!s || !s->f) return false; \
  return s->f(s, __VA_ARGS__) == 0; \
} while(0)

// Signed level (-max..max) to the module code: 0 = default, +n = 2n-1, -n = 2n
static int megaCcmLevel(int level, int max) {
  level = std::max(-max, std::min(max, level));
  return level > 0 ? 2 * level - 1 : -2 * level;
}

#define CAM_SENSOR_CALL_LEVEL(f, level, max) do { \
  SensorLock lock; \
  sensor_t* s = esp_camera_sensor_get(); \
  if (!s || !s->f) return false; \
  return s->f(s, isMegaCcm(s) ? megaCcmLevel(level, max) : level) == 0; \
} while(0)

// Same argument mapping as the AmbiBack esp32cam fork: pre is passed as root.
bool CameraClass::changePll(int mul, int pre, int pclk) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (!s || !s->set_pll || isMegaCcm(s)) return false;
  return s->set_pll(s, false, mul, 1, pre, false, 0, true, pclk) == 0;
}

// Enables or disables COM7_ZOOM_EN (register 0x12, bit 0x04).
bool CameraClass::changeZoom(int enable) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (!s || !s->set_reg || isMegaCcm(s)) return false;
  return s->set_reg(s, 0x12, 0xFF, enable ? 0x04 : 0) == 0;
}

bool CameraClass::changeFrequence(int mhz) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (!s || !s->set_xclk) return false;
  return s->set_xclk(s, LEDC_TIMER_0, mhz * 1000000) == 0;
}

// Light frequency (anti-flicker) on OV3660, from the AmbiBack esp32cam fork.
// Returns 0 for 60 Hz and 1 for 50 Hz.
int CameraClass::getBandMode() {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (!s || !s->get_reg || isMegaCcm(s)) return 0;
  return s->get_reg(s, 0x3C0C, 0x01);
}

// Mode 0 = automatic, 1 = manual 50 Hz, 2 = manual 60 Hz.
bool CameraClass::changeBandMode(int mode) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (!s || !s->set_reg || isMegaCcm(s)) return false;  // OV3660 registers
  if (mode == 0) {
    // Automatic detection: banding filter on, 0x3004[2] = 1.
    return s->set_reg(s, 0x3a00, 0x32, 0x32) == 0 &&
           s->set_reg(s, 0x3004, 0x04, 0x04) == 0 &&
           s->set_reg(s, 0x3c00, 0x04, 0x00) == 0;
  }
  // Manual mode: switch automatic detection off first.
  if (s->set_reg(s, 0x3a00, 0x32, 0x00) != 0 || s->set_reg(s, 0x3004, 0x04, 0x00) != 0) {
    return false;
  }
  if (mode == 1) {
    // 50 Hz
    if (s->set_reg(s, 0x3c00, 0x04, 0x04) != 0) return false;
    s->set_reg(s, 0x3a08, 0x00, 0x00); // band width
    s->set_reg(s, 0x3a09, 0xeb, 0xeb); // band width
    s->set_reg(s, 0x3a0e, 0x06, 0x06); // max band
    s->set_reg(s, 0x3C0C, 0x01, 0x01);
    return true;
  }
  // 60 Hz
  if (s->set_reg(s, 0x3c00, 0x04, 0x00) != 0) return false;
  s->set_reg(s, 0x3a0a, 0x00, 0x00); // band width
  s->set_reg(s, 0x3a0b, 0xc4, 0xc4); // band width
  s->set_reg(s, 0x3a0d, 0x08, 0x08); // max band
  s->set_reg(s, 0x3C0C, 0x01, 0x00);
  return true;
}
bool CameraClass::changeContrast(int level) { CAM_SENSOR_CALL_LEVEL(set_contrast, level, 3); }
bool CameraClass::changeBrightness(int level) { CAM_SENSOR_CALL_LEVEL(set_brightness, level, 4); }
bool CameraClass::changeSaturation(int level) { CAM_SENSOR_CALL_LEVEL(set_saturation, level, 3); }
bool CameraClass::changeSpecialEffect(int effect) { CAM_SENSOR_CALL(set_special_effect, effect); }

// esp32-camera: 0 auto, 1 sunny, 2 cloudy, 3 office, 4 home. MEGA_CCM swaps cloudy and office.
bool CameraClass::changeWbMode(int mode) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (!s || !s->set_wb_mode) return false;
  if (isMegaCcm(s) && (mode == 2 || mode == 3)) mode = 5 - mode;
  return s->set_wb_mode(s, mode) == 0;
}

bool CameraClass::changeAeLevels(int level) { CAM_SENSOR_CALL_NO_MEGACCM(set_ae_level, level); }
bool CameraClass::changeAwbGainControl(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_awb_gain, enable); }

// MEGA_CCM: the module always runs its automatic mode (see changeGaincontrol), the gain is not used
bool CameraClass::changAgcGain(int gain) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (isMegaCcm(s)) return true;
  if (!s || !s->set_agc_gain) return false;
  return s->set_agc_gain(s, gain) == 0;
}

bool CameraClass::changGainceilingSensor(int gainceiling) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (isMegaCcm(s)) return true;
  if (!s || !s->set_gainceiling) return false;
  return s->set_gainceiling(s, static_cast<gainceiling_t>(gainceiling)) == 0;
}

// MEGA_CCM has no set_gain_ctrl: set_aec2 switches the module (0 = auto, 1 = manual). Manual turns the
// auto exposure off too and the picture gets black at every gain (tested on hardware), so it always
// stays automatic, whatever the exposure preset asks for.
bool CameraClass::changeGaincontrol(int enable) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (isMegaCcm(s)) return s->set_aec2 && s->set_aec2(s, 0) == 0;
  if (!s || !s->set_gain_ctrl) return false;
  return s->set_gain_ctrl(s, enable) == 0;
}

bool CameraClass::changeWhitebalance(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_whitebal, enable); }
bool CameraClass::changeColorbar(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_colorbar, enable); }

// MEGA_CCM: 0 = high, 1 = default, 2 = low quality (esp32-camera: 0..63, lower is better)
bool CameraClass::changeQuality(int quality) {
  SensorLock lock;
  sensor_t* s = esp_camera_sensor_get();
  if (!s || !s->set_quality) return false;
  if (isMegaCcm(s)) quality = (quality <= 10 ? 0 : (quality <= 30 ? 1 : 2));
  return s->set_quality(s, quality) == 0;
}

// On MEGA_CCM set_aec2 is the gain mode, see changeGaincontrol
bool CameraClass::changAec2(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_aec2, enable); }
bool CameraClass::changeAecValue(int value) { CAM_SENSOR_CALL_NO_MEGACCM(set_aec_value, value); }
bool CameraClass::changHMirror(int enable) { CAM_SENSOR_CALL(set_hmirror, enable); }
bool CameraClass::changVFlip(int enable) { CAM_SENSOR_CALL(set_vflip, enable); }
bool CameraClass::changBPC(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_bpc, enable); }
bool CameraClass::changWPC(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_wpc, enable); }
bool CameraClass::changDenoise(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_denoise, enable); }
bool CameraClass::changLenc(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_lenc, enable); }
bool CameraClass::changRawGMA(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_raw_gma, enable); }
bool CameraClass::changAutoExposurecontrol(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_exposure_ctrl, enable); }
bool CameraClass::changDcw(int enable) { CAM_SENSOR_CALL_NO_MEGACCM(set_dcw, enable); }

} // namespace esp32cam
