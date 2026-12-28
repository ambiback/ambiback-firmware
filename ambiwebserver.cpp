// Include all needed files
#include "globalincludes.h"
#include "ambiwebserver.h"
#include "ambiwebserver_handlers.h"
#include "relaypace.h"
#include "wifilog.h"
#include "ambiwebserver_html.h"
#include "jpegsize.h"

#include <Update.h>
#include "esp_task_wdt.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"

/* Page for /ui, from ambiback-ui docs/device-loader.html. If the full UI does not start
   within 8 s (no internet), it links to the basic page. */
static const char data_ui_loader_html[] PROGMEM = R"rawliteral(<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover"><meta name="color-scheme" content="light dark"><title>AmbiBack</title><style>#ab-wait{font:16px system-ui,sans-serif;text-align:center;padding:48px 16px;color:#565d6b}#ab-wait a{display:inline-block;margin-top:12px;padding:12px 16px;border-radius:10px;background:#2457c5;color:#fff;text-decoration:none}</style></head><body><div id="root"></div><div id="ab-wait">AmbiBack &hellip;</div><script>(function(){var w=document.getElementById("ab-wait");var f=function(){if(window.__AMBIBACK_STARTED__)return;w.innerHTML='The full interface could not be loaded. It needs internet access.<br><a href="/">Open the basic page</a>'};var s=document.createElement("script");s.src="https://ambiback.github.io/ambiback-ui/device.js";s.onerror=f;document.head.appendChild(s);setTimeout(f,8000);var h=setInterval(function(){if(window.__AMBIBACK_STARTED__){w.remove();clearInterval(h)}},200)})()</script></body></html>)rawliteral";

// Task handle for OTA (used by pages; set in constructor)
TaskHandle_t handleTaskUpdate;

#if defined(ENABLE_CAM)
#   include "camprocessor.h"
#   include "src/esp32cam/esp32cam.h"
#   include <esp_camera.h>
#   include <esp_timer.h>
#   include "sensor.h"
#   include "camdetect.h"
#   include <memory>

TaskHandle_t handleTaskStream;
void TaskStreamCode(void * pvParameters);
# define CAMPOINTSIZE 20

/* Rate limit cam.jpg to avoid stack overflow from rapid resolution switching (OV3660) */
static unsigned long s_lastCamJpgServedMs = 0;
# define CAM_JPG_COOLDOWN_MS 1000
# define CAM_SNAP_MAX_AGE_MS 300      // older frames are not shown outside of CAM mode
# define CAM_SNAP_MAX_OLD_FRAMES 6    // more than the driver has buffers (2-5)

static const int BMP_HEADER_LEN = 54;

typedef struct {
    uint32_t filesize;
    uint32_t reserved;
    uint32_t fileoffset_to_pixelarray;
    uint32_t dibheadersize;
    int32_t width;
    int32_t height;
    uint16_t planes;
    uint16_t bitsperpixel;
    uint32_t compression;
    uint32_t imagesize;
    uint32_t ypixelpermeter;
    uint32_t xpixelpermeter;
    uint32_t numcolorspallette;
    uint32_t mostimpcolor;
} bmp_header_t;

#endif

const char* PARAM_TEST PROGMEM = "test";
const char* HELLO_STR PROGMEM = "Welcome to AmbiBack Controller"; 

// Universal Pointer to UdpServer Obj
AmbiWebServer* AmbiWebServer::m_pWebServer = NULL;

# if defined(ENABLE_CAM)
#define PART_BOUNDARY "123456789000000000000987654321"
static const char* STREAM_CONTENT_TYPE PROGMEM = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char* STREAM_BOUNDARY PROGMEM = "\r\n--" PART_BOUNDARY "\r\n";
static const char* STREAM_PART PROGMEM = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

// Running MJPEG Stream, only used in the webserver task
void* pCurrentStreamResponse;

/* Camera access for web requests.
 *   The webserver task must not wait for the camera: a stalled sensor blocks esp_camera_fb_get
 *   for seconds and the task watchdog would reboot the device. TaskStream captures instead and
 *   copies the JPEG. The driver buffer is returned before the camera mutex is released, so the
 *   pipeline of TaskCam keeps its buffers and TaskCam can reinit the driver safely.
 */
struct camimage {
  uint8_t* data;
  size_t len;
  int width;
  int height;
  camimage(size_t stLen) : data((uint8_t*)_malloc_psram(stLen)), len(stLen), width(0), height(0) {}
  ~camimage() { if (data) free(data); }
};
typedef std::shared_ptr<camimage> camimageptr;

#define SNAP_IDLE 0
#define SNAP_REQUESTED 1
#define SNAP_REQUESTED_RESIZE 2
#define SNAP_BUSY 3

static SemaphoreHandle_t s_snapMutex = xSemaphoreCreateMutex();
static camimageptr s_snapImage;         // protected by s_snapMutex
static volatile int s_snapState = SNAP_IDLE;

static bool snapRequest(bool bResize) {
  if (handleTaskStream == NULL) {
    xTaskCreatePinnedToCore(&TaskStreamCode, "TaskStream", 6144 /* resize path: SetCamResolution + debug/syslog output */, NULL, DEFAULT_TASK_PRIORITY, &handleTaskStream, ARDUINO_RUNNING_CORE);
    if (handleTaskStream == NULL) return false;
  }
  if (s_snapState == SNAP_IDLE) {
    xSemaphoreTake(s_snapMutex, portMAX_DELAY);
    s_snapImage.reset();
    s_snapState = (bResize ? SNAP_REQUESTED_RESIZE : SNAP_REQUESTED);
    xSemaphoreGive(s_snapMutex);
    xTaskNotifyGive(handleTaskStream);
  }
  return true;
}

/* Waits limited time for the requested image. NULL = not ready or failed. */
static camimageptr snapTake(int iWaitMs) {
  while (s_snapState != SNAP_IDLE && iWaitMs > 0) {
    _taskDelay(5);
    iWaitMs -= 5;
  }
  camimageptr image;
  if (s_snapState == SNAP_IDLE) {
    xSemaphoreTake(s_snapMutex, portMAX_DELAY);
    image = s_snapImage;
    s_snapImage.reset();
    xSemaphoreGive(s_snapMutex);
  }
  return image;
}

/* Single image, owns the data until it is sent */
class AsyncImageResponse: public AsyncAbstractResponse {
    private:
        camimageptr _image;
        size_t _index;
    public:
        AsyncImageResponse(camimageptr image, const char * contentType) : _image(image), _index(0) {
            _callback = nullptr;
            _code = 200;
            _contentLength = image->len;
            _contentType = contentType;
        }
        bool _sourceValid() const { return _image != nullptr; }
        virtual size_t _fillBuffer(uint8_t *buf, size_t maxLen) override {
            size_t left = _image->len - _index;
            if (maxLen > left) maxLen = left;
            memcpy(buf, _image->data + _index, maxLen);
            _index += maxLen;
            return maxLen;
        }
};

/* MJPEG Stream */
class AsyncJpegStreamResponse: public AsyncAbstractResponse {
    private:
        camimageptr _image;
        size_t _index = 0;
        int _minInterval;           // minimum interval between frame captures
        int _maxFrames;             // maximum number of frames, <= 0: no limit
        int _nFrames = 0;
        bool _requested = false;
        unsigned long _startTime;
        unsigned long _lastFrame;
        unsigned long _lastRequest = 0;
    public:
        bool _bAbort = false;       // Abort flags
        AsyncJpegStreamResponse(int minInterval, int maxFrames) : _minInterval(minInterval), _maxFrames(maxFrames) {
            _callback = nullptr;
            _code = 200;
            _contentLength = 0;
            _contentType = STREAM_CONTENT_TYPE;
            _sendContentLength = false;
            _chunked = true;
            _startTime = millis();
            _lastFrame = _startTime;
        }
        ~AsyncJpegStreamResponse() {
          _DBGPRINTF(PSTR("AsyncJpegStreamResponse: STREAM END, %d frames in %lu ms\n"), _nFrames, millis() - _startTime);
          if (pCurrentStreamResponse == this)
            pCurrentStreamResponse = NULL;
        }
        bool _sourceValid() const { return true; }
        virtual size_t _fillBuffer(uint8_t *buf, size_t maxLen) override {
          if (_bAbort || !global::m_bCameraOK) return 0;

          if (_image == nullptr) {
            if (_maxFrames > 0 && _nFrames >= _maxFrames) return 0;
            if (maxLen < 160) return RESPONSE_TRY_AGAIN; // no space for the headers
            if (!_requested) {
              if (_nFrames > 0 && millis() - _lastRequest < (unsigned long)_minInterval) return RESPONSE_TRY_AGAIN;
              _requested = snapRequest(false);
              _lastRequest = millis();
            }
            _image = snapTake(100);
            if (_image == nullptr) {
              if (s_snapState == SNAP_IDLE) _requested = false; // failed, request again
              if (millis() - _lastFrame > 10000) return 0;
              return RESPONSE_TRY_AGAIN;
            }
            _requested = false;
            _index = 0;
            _lastFrame = millis();
            size_t pos = snprintf((char*)buf, maxLen, "%s", STREAM_BOUNDARY);
            pos += snprintf((char*)buf + pos, maxLen - pos, STREAM_PART, (unsigned)_image->len);
            _nFrames++;
            return pos + copy(buf + pos, maxLen - pos);
          }
          return copy(buf, maxLen);
        }
        size_t copy(uint8_t* buf, size_t maxLen) {
          size_t left = _image->len - _index;
          if (maxLen > left) maxLen = left;
          memcpy(buf, _image->data + _index, maxLen);
          _index += maxLen;
          if (_index >= _image->len) _image.reset();
          return maxLen;
        }
};
# endif

// Start Class Functions
AmbiWebServer::AmbiWebServer(int nPort){
  m_bInit = false; 
  m_nPort = nPort; 
  pWebServer = new WEBSERVERCLASS(m_nPort);
  m_mux = portMUX_INITIALIZER_UNLOCKED;
  m_szLastStatusMessage[0] = '\0';
  m_szUpdateError[0] = '\0';
  m_szUpdateVersion[0] = '\0';
  AmbiWebServer::m_pWebServer = this;
  
  // May needed 
//  DefaultHeaders::Instance().addHeader( PSTR("Access-Control-Allow-Origin"), "*");  
//  DefaultHeaders::Instance().addHeader( PSTR("Access-Control-Allow-Headers"), PSTR("Accept, Accept-Language,  Content-Language, Content-Type, X-Requested-With"));  

#if defined(ESP32)
  handleTaskUpdate = NULL; 
# if defined(ENABLE_CAM)
  handleTaskStream = NULL; 
  pCurrentStreamResponse = NULL;
# endif
#endif
}

void AmbiWebServer::SetLastStatusMessage(const char* szNewmessage) {
  this->SetLastStatusMessage(szNewmessage, (szNewmessage != NULL ? strlen(szNewmessage) : 0) ); 
}
void AmbiWebServer::SetLastStatusMessage(const char* szNewmessage, int szLen) {
  this->setLockedString(m_szLastStatusMessage, sizeof(m_szLastStatusMessage), szNewmessage, szLen);
}
bool AmbiWebServer::TakeLastStatusMessage(char* pszOut, size_t stMax) {
  if (pszOut == NULL || stMax == 0) return false;
  bool bFound = false;
  portENTER_CRITICAL(&m_mux);
  if (m_szLastStatusMessage[0] != '\0') {
    strlcpy(pszOut, m_szLastStatusMessage, stMax);
    m_szLastStatusMessage[0] = '\0';  /* erase message */
    bFound = true;
  }
  portEXIT_CRITICAL(&m_mux);
  if (!bFound) pszOut[0] = '\0';
  return bFound;
}

void AmbiWebServer::SetUpdateError(const char* szUpdateError) {
  this->SetUpdateError(szUpdateError, (szUpdateError != NULL ? strlen(szUpdateError) : 0) );
}
void AmbiWebServer::SetUpdateError(const char* szUpdateError, int szLen) {
  this->setLockedString(m_szUpdateError, sizeof(m_szUpdateError), szUpdateError, szLen);
}
void AmbiWebServer::GetUpdateError(char* pszOut, size_t stMax) {
  this->getLockedString(m_szUpdateError, pszOut, stMax);
}

void AmbiWebServer::SetUpdateVersion(const char* szUpdateVersion) {
  this->SetUpdateVersion(szUpdateVersion, (szUpdateVersion != NULL ? strlen(szUpdateVersion) : 0) );
}
void AmbiWebServer::SetUpdateVersion(const char* szUpdateVersion, int szLen) {
  this->setLockedString(m_szUpdateVersion, sizeof(m_szUpdateVersion), szUpdateVersion, szLen);
}
void AmbiWebServer::GetUpdateVersion(char* pszOut, size_t stMax) {
  this->getLockedString(m_szUpdateVersion, pszOut, stMax);
}

/* Copy into a fixed buffer under m_mux. NULL or length 0 clears it, too long is cut */
void AmbiWebServer::setLockedString(char* pszDest, size_t stDestMax, const char* pszSrc, int iLen) {
  if (pszSrc == NULL || iLen < 0) iLen = 0;
  if ((size_t)iLen > stDestMax - 1) iLen = (int)(stDestMax - 1);
  portENTER_CRITICAL(&m_mux);
  if (iLen > 0) memcpy(pszDest, pszSrc, iLen);
  pszDest[iLen] = '\0';
  portEXIT_CRITICAL(&m_mux);
}
void AmbiWebServer::getLockedString(const char* pszSrc, char* pszOut, size_t stMax) {
  if (pszOut == NULL || stMax == 0) return;
  portENTER_CRITICAL(&m_mux);
  strlcpy(pszOut, pszSrc, stMax);
  portEXIT_CRITICAL(&m_mux);
}

/**
 * This is lets-encrypt-x3-cross-signed.pem
 */
const char* rootCACertificate PROGMEM = \
"-----BEGIN CERTIFICATE-----\n" \
"MIIEkjCCA3qgAwIBAgIQCgFBQgAAAVOFc2oLheynCDANBgkqhkiG9w0BAQsFADA/\n" \
"MSQwIgYDVQQKExtEaWdpdGFsIFNpZ25hdHVyZSBUcnVzdCBDby4xFzAVBgNVBAMT\n" \
"DkRTVCBSb290IENBIFgzMB4XDTE2MDMxNzE2NDA0NloXDTIxMDMxNzE2NDA0Nlow\n" \
"SjELMAkGA1UEBhMCVVMxFjAUBgNVBAoTDUxldCdzIEVuY3J5cHQxIzAhBgNVBAMT\n" \
"GkxldCdzIEVuY3J5cHQgQXV0aG9yaXR5IFgzMIIBIjANBgkqhkiG9w0BAQEFAAOC\n" \
"AQ8AMIIBCgKCAQEAnNMM8FrlLke3cl03g7NoYzDq1zUmGSXhvb418XCSL7e4S0EF\n" \
"q6meNQhY7LEqxGiHC6PjdeTm86dicbp5gWAf15Gan/PQeGdxyGkOlZHP/uaZ6WA8\n" \
"SMx+yk13EiSdRxta67nsHjcAHJyse6cF6s5K671B5TaYucv9bTyWaN8jKkKQDIZ0\n" \
"Z8h/pZq4UmEUEz9l6YKHy9v6Dlb2honzhT+Xhq+w3Brvaw2VFn3EK6BlspkENnWA\n" \
"a6xK8xuQSXgvopZPKiAlKQTGdMDQMc2PMTiVFrqoM7hD8bEfwzB/onkxEz0tNvjj\n" \
"/PIzark5McWvxI0NHWQWM6r6hCm21AvA2H3DkwIDAQABo4IBfTCCAXkwEgYDVR0T\n" \
"AQH/BAgwBgEB/wIBADAOBgNVHQ8BAf8EBAMCAYYwfwYIKwYBBQUHAQEEczBxMDIG\n" \
"CCsGAQUFBzABhiZodHRwOi8vaXNyZy50cnVzdGlkLm9jc3AuaWRlbnRydXN0LmNv\n" \
"bTA7BggrBgEFBQcwAoYvaHR0cDovL2FwcHMuaWRlbnRydXN0LmNvbS9yb290cy9k\n" \
"c3Ryb290Y2F4My5wN2MwHwYDVR0jBBgwFoAUxKexpHsscfrb4UuQdf/EFWCFiRAw\n" \
"VAYDVR0gBE0wSzAIBgZngQwBAgEwPwYLKwYBBAGC3xMBAQEwMDAuBggrBgEFBQcC\n" \
"ARYiaHR0cDovL2Nwcy5yb290LXgxLmxldHNlbmNyeXB0Lm9yZzA8BgNVHR8ENTAz\n" \
"MDGgL6AthitodHRwOi8vY3JsLmlkZW50cnVzdC5jb20vRFNUUk9PVENBWDNDUkwu\n" \
"Y3JsMB0GA1UdDgQWBBSoSmpjBH3duubRObemRWXv86jsoTANBgkqhkiG9w0BAQsF\n" \
"AAOCAQEA3TPXEfNjWDjdGBX7CVW+dla5cEilaUcne8IkCJLxWh9KEik3JHRRHGJo\n" \
"uM2VcGfl96S8TihRzZvoroed6ti6WqEBmtzw3Wodatg+VyOeph4EYpr/1wXKtx8/\n" \
"wApIvJSwtmVi4MFU5aMqrSDE6ea73Mj2tcMyo5jMd6jmeWUHK8so/joWUoHOUgwu\n" \
"X4Po1QYz+3dszkDqMp4fklxBwXRsW10KXzPMTZ+sOPAveyxindmjkW8lGy+QsRlG\n" \
"PfZ+G6Z6h7mjem0Y+iWlkYcV4PIWL1iwBi8saCbGS5jN2p8M+X+Q7UNKEkROb3N6\n" \
"KOqkqm57TH2H3eDJAkSnh6/DNFu0Qg==\n" \
"-----END CERTIFICATE-----\n";

void AmbiWebServer::handleClient() {
  RelayPace_Loop();
  WifiLog_Loop();
  HandlePausedRequests();   /* answers /discover, /getscannetworksasjson and /getfirmwareindex */
  _yield(); 
}

void AmbiWebServer::StartServer() {
  if (!m_bInit) 
    this->InitServer(); 
    
  // Starts WebServer
  pWebServer->begin();
  _DBGPRINTF(PSTR("WebServer: Successfully started Web Server on Port: %d\n"), m_nPort);
}

void AmbiWebServer::InitServer() {
  // Init HTTP URL handlers 
  DefaultHeaders::Instance().addHeader(PSTR("Access-Control-Allow-Origin"), PSTR("*"));
  DefaultHeaders::Instance().addHeader(PSTR("Access-Control-Allow-Headers"), PSTR("Content-Type, Accept, X-Requested-With"));
  DefaultHeaders::Instance().addHeader(PSTR("Access-Control-Allow-Methods"), PSTR("GET, POST, OPTIONS"));

  // Ambient Commands
  pWebServer->on(PSTR("/setcolormode"), HTTP_GET, &handleSetColorMode);   // Sets ColorMode manually 
  pWebServer->on(PSTR("/setcolor"), HTTP_GET, &handleSetColor); // Sets single Color
  pWebServer->on(PSTR("/setaction"), HTTP_GET, &handleSetAction); // Do whatever action you want to do!

  // Set Funktions
  pWebServer->on(PSTR("/setparam"), HTTP_GET, &handleSetParameter); // Handle Set Parameters
  pWebServer->on(PSTR("/setpreset"), HTTP_GET, &handleSetParameterPresets); // Handle Presets


#if defined(ENABLE_CAM)
  // Cam related 
  pWebServer->on(PSTR("/cam-grid.bmp"), HTTP_GET, &handleCamBmpGrid);
  pWebServer->on(PSTR("/cam.bmp"), HTTP_GET, &handleCamBmp);
  pWebServer->on(PSTR("/cam.jpg"), HTTP_GET, &handleCamJpg);
  pWebServer->on(PSTR("/cam.mjpeg"), HTTP_GET, &handleCamMjpeg);
  pWebServer->on(PSTR("/camdetect"), HTTP_GET, &handleCamDetect); // Detect TV corners
  pWebServer->on(PSTR("/setcamerapoint"), HTTP_GET, &handleSetCameraPoint); // Handle Set Point!

  // DEBUG / TESTING
  pWebServer->on(PSTR("/setcamclck"), HTTP_GET, &handleCamClck); // Handle Cam Clock Settings


#endif


  // Static JSON URLs
  pWebServer->on(PSTR("/getparamatersasjson"), HTTP_GET, &handleGetParametersAsJson);               // Get all the Parameters as JSON String
  pWebServer->on(PSTR("/getdiagasjson"), HTTP_GET, &handleGetDiagAsJson);                           // Memory, WiFi power save and run time of each task
  pWebServer->on(PSTR("/getwifilog"), HTTP_GET, &handleGetWifiLog);                                  // WiFi record per second as CSV (wifilog.h)
  pWebServer->on(PSTR("/getstatusasjson"), HTTP_GET, &handleGetStatusAsJson);                       // Get all the Status vars as JSON String
# if defined(ENABLE_GOVEE)
  pWebServer->on(PSTR("/getgoveelights"), HTTP_GET, &handleGetGoveeLights);                         // Govee lights and search result
  pWebServer->on(PSTR("/goveesearch"), HTTP_GET, &handleGoveeSearch);
  pWebServer->on(PSTR("/addgoveelight"), HTTP_GET, &handleAddGoveeLight);
  pWebServer->on(PSTR("/setgoveelight"), HTTP_GET, &handleSetGoveeLight);
  pWebServer->on(PSTR("/deletegoveelight"), HTTP_GET, &handleDeleteGoveeLight);
  pWebServer->on(PSTR("/testgoveelight"), HTTP_GET, &handleTestGoveeLight);                           // shows which of two bars is where
  pWebServer->on(PSTR("/setgoveekey"), HTTP_GET, &handleSetGoveeKey);                                  // API key of the Govee account
  pWebServer->on(PSTR("/goveecloud"), HTTP_GET, &handleGoveeCloud);                                    // names and segments from the account
# endif
# if defined(ENABLE_WIFI_AP)
  pWebServer->on(PSTR("/getprovisioningasjson"), HTTP_GET, &handleGetProvisioningAsJson);           // Get provisioning state as JSON String
# endif
  pWebServer->on(PSTR("/discover"), HTTP_GET, &handleDiscover);                                     // UDP discovery for other AmbiBack devices
  pWebServer->on(PSTR("/getscannetworksasjson"), HTTP_GET, &handleGetScanNetworksAsJson);           // Return all the WIFI Networks as JSON String
  pWebServer->on(PSTR("/getwifi"), HTTP_GET, &handleGetWifi);                                         // Main and backup network, result of the last change
  pWebServer->on(PSTR("/setwifi"), HTTP_POST, &handleSetWifi);                                        // Try another network, back to the old one if it fails
  pWebServer->on(PSTR("/deletewifibackup"), HTTP_POST, &handleDeleteWifiBackup);
  pWebServer->on(PSTR("/getlaststatusmessageasjson"), HTTP_GET, &handleGetLastStatusMessageAsJson); // Get last status message as JSON String
  pWebServer->on(PSTR("/ambiback.webmanifest.json"), HTTP_GET, &handleAmbiBackWebManifest );        // Return WebManifest as JSON String 
# if defined(ENABLE_WIFI_AP)
  pWebServer->on(PSTR("/provisioning/start"), HTTP_GET, &handleProvisioningStart);
  pWebServer->on(PSTR("/provisioning/submit"), HTTP_POST, &handleProvisioningSubmit);
  pWebServer->on(PSTR("/provisioning/finish"), HTTP_POST, &handleProvisioningFinish);
  pWebServer->on(PSTR("/provisioning/claim"), HTTP_POST, &handleProvisioningClaim);
# endif

  // Static ACTIONs
  pWebServer->on(PSTR("/"), &handleIndex);
  pWebServer->on(data_index_html_path, &handleIndex);
  pWebServer->on(PSTR("/ui"), HTTP_GET, [] (AsyncWebServerRequest *request){
    /* Loads the full UI from GitHub Pages; it then talks to the device on this origin */
    request->send_P(200, TEXT_HTML, data_ui_loader_html);
  });
  pWebServer->on(PSTR("/reboot"), HTTP_GET, &handleReboot);
  pWebServer->on(PSTR("/startwps"), HTTP_GET, &handleWifiWps);

#if !defined(EMBED_MINIMAL_UI)
#if ESP32_DEVICE_TYPE != ESP32_BRIDGE
  pWebServer->on(data_include_ambient_html_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_ambient_html_path);
    request->send_P(200, TEXT_HTML, (const uint8_t *)data_include_ambient_html, DATA_INCLUDE_AMBIENT_HTML_LEN);
  });
#endif

  // HANDLE OWN CSS/JAVASCRIPT/IMG
  pWebServer->on(PSTR("/controllersettings.js"), &handleControllersettings);
  pWebServer->on(data_include_ambiback_script_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_ambiback_script_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_include_ambiback_script_js, DATA_INCLUDE_AMBIBACK_SCRIPT_JS_LEN);
  });
  pWebServer->on(data_include_ambiback_styles_css_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_ambiback_styles_css_path);
    request->send_P(200, TEXT_CSS, (const uint8_t *)data_include_ambiback_styles_css, DATA_INCLUDE_AMBIBACK_STYLES_CSS_LEN);
  });
  pWebServer->on(data_include_ambiback_worker_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_ambiback_worker_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_include_ambiback_worker_js, DATA_INCLUDE_AMBIBACK_WORKER_JS_LEN);
  });
  pWebServer->on(data_images_app_logo_png_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_images_app_logo_png_path);
    request->send_P(200, IMAGE_PNG, (const uint8_t *)data_images_app_logo_png, DATA_IMAGES_APP_LOGO_PNG_LEN);
  });

#if defined(ENABLE_CAM)
  pWebServer->on(data_include_ambiback_script_camera_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_ambiback_script_camera_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_include_ambiback_script_camera_js, DATA_INCLUDE_AMBIBACK_SCRIPT_CAMERA_JS_LEN);
  });
  pWebServer->on(data_include_camera_html_path, &handleIncludeCamera);
#endif

#if defined(ENABLE_HUE)
  pWebServer->on(data_include_hue_html_path, &handleIncludeHue);
  pWebServer->on(data_include_ambiback_script_hue_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_ambiback_script_hue_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_include_ambiback_script_hue_js, DATA_INCLUDE_AMBIBACK_SCRIPT_HUE_JS_LEN);
  });
  pWebServer->on(data_include_jshue_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_jshue_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_include_jshue_js, DATA_INCLUDE_JSHUE_JS_LEN);
  });
#endif

#if defined(ENABLE_DREAMSCREEN)
  pWebServer->on(data_include_dreamscreen_html_path, &handleIncludeDreamScreen);
  pWebServer->on(data_include_ambiback_script_dreamscreen_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_include_ambiback_script_dreamscreen_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_include_ambiback_script_dreamscreen_js, DATA_INCLUDE_AMBIBACK_SCRIPT_DREAMSCREEN_JS_LEN);
  });
#endif

#if defined(HTTP_GOOGLE_JQUERYFILES)
  pWebServer->on(data_jquery_min_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
  //    request->redirect(PSTR("https://ajax.googleapis.com/ajax/libs/jquery/1.10.2/jquery.min.js")); // 3.2.1 not working with jquery.mobile
    request->redirect(PSTR("https://cdnjs.cloudflare.com/ajax/libs/jquery/1.10.2/jquery.min.js")); // 3.2.1 not working with jquery.mobile
  });
  pWebServer->on(data_jquery_mobile_min_css_path, HTTP_GET, [] (AsyncWebServerRequest *request) {
  //    request->redirect(PSTR("https://ajax.googleapis.com/ajax/libs/jquerymobile/1.4.5/jquery.mobile.min.css"));
    request->redirect(PSTR("https://cdnjs.cloudflare.com/ajax/libs/jquery-mobile/1.4.5/jquery.mobile.min.css"));
  });
  pWebServer->on(PSTR("/jquery.mobile.min.map"), HTTP_GET, [] (AsyncWebServerRequest *request) {
    request->redirect(PSTR("https://cdnjs.cloudflare.com/ajax/libs/jquery-mobile/1.4.5/jquery.mobile.min.map"));
  });
  pWebServer->on(data_jquery_mobile_min_js_path, HTTP_GET, [] (AsyncWebServerRequest *request) {
  //    request->redirect(PSTR("https://ajax.googleapis.com/ajax/libs/jquerymobile/1.4.5/jquery.mobile.min.js"));
    request->redirect(PSTR("https://cdnjs.cloudflare.com/ajax/libs/jquery-mobile/1.4.5/jquery.mobile.min.js"));
  });
  pWebServer->on(PSTR("/images/ajax-loader.gif"), HTTP_GET, [] (AsyncWebServerRequest *request) {
    request->redirect(PSTR("https://cdnjs.cloudflare.com/ajax/libs/jquery-mobile/1.4.5/images/ajax-loader.gif"));
  });
#else
  // HANDLE CSS/JAVASCRIPT
  pWebServer->on(data_jquery_min_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_jquery_min_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_jquery_min_js, DATA_JQUERY_MIN_JS_LEN);
  });
  // HANDLE CSS for JQUERY UI MOBILE
  pWebServer->on(data_jquery_mobile_min_css_path, HTTP_GET, [] (AsyncWebServerRequest *request) {
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_jquery_ui_css_path);
    request->send_P(200, TEXT_CSS, (const uint8_t *)data_jquery_mobile_min_css, DATA_JQUERY_MOBILE_MIN_CSS_LEN);
  });
  pWebServer->on(data_jquery_mobile_min_js_path, HTTP_GET, [] (AsyncWebServerRequest *request) {
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_jquery_mobile_min_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_jquery_mobile_min_js, DATA_JQUERY_MOBILE_MIN_JS_LEN);
  });
  // HANDLE IMAGE FILES
  pWebServer->on(data_images_ui_icons_222222_256x240_png_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_images_ui_icons_222222_256x240_png_path);
    request->send_P(200, IMAGE_PNG, (const uint8_t *)data_images_ui_icons_222222_256x240_png, DATA_IMAGES_UI_ICONS_222222_256X240_PNG_LEN);
  });
  pWebServer->on(data_images_ui_icons_4b8e0b_256x240_png_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_images_ui_icons_4b8e0b_256x240_png_path);
    request->send_P(200, IMAGE_PNG, (const uint8_t *)data_images_ui_icons_4b8e0b_256x240_png, DATA_IMAGES_UI_ICONS_4B8E0B_256X240_PNG_LEN);
  });
  pWebServer->on(data_images_ui_icons_a83300_256x240_png_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_images_ui_icons_a83300_256x240_png_path);
    request->send_P(200, IMAGE_PNG, (const uint8_t *)data_images_ui_icons_a83300_256x240_png, DATA_IMAGES_UI_ICONS_A83300_256X240_PNG_LEN);
  });
  pWebServer->on(data_images_ui_icons_cccccc_256x240_png_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_images_ui_icons_cccccc_256x240_png_path);
    request->send_P(200, IMAGE_PNG, (const uint8_t *)data_images_ui_icons_cccccc_256x240_png, DATA_IMAGES_UI_ICONS_CCCCCC_256X240_PNG_LEN);
  });
  pWebServer->on(data_images_ui_icons_ffffff_256x240_png_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_images_ui_icons_ffffff_256x240_png_path);
    request->send_P(200, IMAGE_PNG, (const uint8_t *)data_images_ui_icons_ffffff_256x240_png, DATA_IMAGES_UI_ICONS_FFFFFF_256X240_PNG_LEN);
  });
  // Include Loader GFX!
  pWebServer->on(PSTR("/images/ajax-loader.gif"), HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), "/images/ajax_loader.gif" /*data_images_ajax_loader_gif_path*/);
    request->send_P(200, IMAGE_GIF, (const uint8_t *)data_images_ajax_loader_gif, DATA_IMAGES_AJAX_LOADER_GIF_LEN);
  });
#endif

#if defined(ENABLE_CAM)
# if defined(HTTP_GOOGLE_JQUERYFILES)
/*
  pWebServer->on(data_jquery_ui_draggable_js_path, HTTP_GET, [] (AsyncWebServerRequest *request) {
    request->redirect(PSTR("https://cdnjs.cloudflare.com/ajax/libs/jqueryui/1.10.3/jquery.ui.draggable.min.js"));
  });
  pWebServer->on(data_jquery_ui_touch_punch_min_js_path, HTTP_GET, [] (AsyncWebServerRequest *request) {
    request->redirect(PSTR("https://cdnjs.cloudflare.com/ajax/libs/jqueryui-touch-punch/0.2.2/jquery.ui.touch-punch.min.js"));
  });
*/
  // FORCE LOCAL ATM DOESNT WORK FROM CDN!
  pWebServer->on(data_jquery_ui_draggable_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_jquery_ui_draggable_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_jquery_ui_draggable_js, DATA_JQUERY_UI_DRAGGABLE_JS_LEN);
  });
  pWebServer->on(data_jquery_ui_touch_punch_min_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_jquery_ui_touch_punch_min_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_jquery_ui_touch_punch_min_js, DATA_JQUERY_UI_TOUCH_PUNCH_MIN_JS_LEN);
  });
# else
  pWebServer->on(data_jquery_ui_draggable_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_jquery_ui_draggable_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_jquery_ui_draggable_js, DATA_JQUERY_UI_DRAGGABLE_JS_LEN);
  });
  pWebServer->on(data_jquery_ui_touch_punch_min_js_path, HTTP_GET, [] (AsyncWebServerRequest *request){
    _DBGPRINTF(PSTR("WebServer: requested %s\n"), data_jquery_ui_touch_punch_min_js_path);
    request->send_P(200, TEXT_JAVASCRIPT, (const uint8_t *)data_jquery_ui_touch_punch_min_js, DATA_JQUERY_UI_TOUCH_PUNCH_MIN_JS_LEN);
  });
# endif
#endif
#endif
#if defined(ENABLE_HUE)
  pWebServer->on(PSTR("/controllersettings_hue.js"), &handleControllerSettingsHue);
  pWebServer->on(PSTR("/refresh_hue_devices"), &handleRefreshHueDevices);
#endif
#if defined(ENABLE_CAM)
  pWebServer->on(PSTR("/controllersettings_camera.js"), &handleControllersettingsCamera);
#endif
#if defined(ENABLE_DREAMSCREEN)
  pWebServer->on(PSTR("/controllersettings_dreamscreen.js"), &handleControllerSettingsDreamScreen);
  pWebServer->on(PSTR("/refresh_dreamscreen_devices"), &handleRefreshDreamScreenDevices);
  pWebServer->on(PSTR("/dreamscreenaddtonetwork"), &handleAddDreamScreenToNetwork);
#endif
  /* --- --- */
  
  // Send a GET request to <IP>/get?message=<message>
  pWebServer->on(PSTR("/get"), HTTP_GET, [] (AsyncWebServerRequest *request) {
      String message;
      if (request->hasParam(PARAM_TEST)) {
          message = request->getParam(PARAM_TEST)->value();
      } else {
          message = "No message sent";
      }
      request->send(200, TEXT_PLAIN, PSTR("Hello, GET: ") + message);
  });

  // Send a POST request to <IP>/post with a form field message set to <message>
  pWebServer->on(PSTR("/post"), HTTP_POST, [](AsyncWebServerRequest *request){
      String message;
      if (request->hasParam(PARAM_TEST, true)) {
          message = request->getParam(PARAM_TEST, true)->value();
      } else {
          message = "No message sent";
      }
      request->send(200, TEXT_PLAIN, PSTR("Hello, POST: ") + message);
  });

  /* SAMPLE CODE FROM: https://github.com/me-no-dev/ESPAsyncWebServer#setting-up-the-server */
  /* Handling uploading firmware file */
  pWebServer->on(PSTR("/update"), HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(200, TEXT_HTML, PSTR( "<html><head><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"></head><body style=\"padding:5px;\"><h2>Firmware Update</h2>"
                                        "<form method=\"POST\" action=\"/update\" enctype=\"multipart/form-data\" onsubmit=\"var k=document.getElementById('k').value;if(k)this.action='/update?claimkey='+encodeURIComponent(k)\"><input id=\"k\" type=\"password\" placeholder=\"Device key (if claimed)\" autocomplete=\"off\"><br><input type=\"file\" name=\"update\"><input type=\"submit\" value=\"Update\"></form>"
                                        "<br><center><a href=\"/\"><b>return to index</b></a></center></body></html>"));
  });
  
  pWebServer->on(PSTR("/update"), HTTP_POST, &handleUpdate, &handleUpdateUpload );
  pWebServer->on(PSTR("/autoupdate"), HTTP_GET, &handleAutoUpdate );
  pWebServer->on(PSTR("/getfirmwareindex"), HTTP_GET, &handleGetFirmwareIndex );
  pWebServer->on(PSTR("/updatestatus"), HTTP_GET, &handleUpdateStatus );

  // Set 404 message
  pWebServer->onNotFound(&notFound);          

  m_bInit = true; 
}

// --- Page/OTA/Hue/DreamScreen handlers moved to ambiwebserver_pages.cpp ---
// --- API/parameter handlers moved to ambiwebserver_api.cpp ---

#if defined(ENABLE_CAM)
// --- Static Callbacks
void handleCamClck(AsyncWebServerRequest *request) {
  String strResult; 
  String strMul; 
  String strPre;
  String strPclk; 
  _DBGPRINTF(PSTR("WebServer: handleCamClck: ENTER \n"));

  if (request->hasParam("mul") && 
      request->hasParam("pre") && 
      request->hasParam("pclk")) {
    strMul = request->getParam("mul")->value();
    strPre = request->getParam("pre")->value();
    strPclk = request->getParam("pclk")->value();

    /* Convert to INT */ 
    int iMul = strMul.toInt(); 
    int iPre = strPre.toInt(); 
    int iPclk = strPclk.toInt(); 
    _DBGPRINTF(PSTR("WebServer: handleCamClck: values=%d/%d/%d\n"), iMul, iPre, iPclk);

    global::InitCamClck(iMul,iPre,iPclk);
    strResult = PSTR("Set mul ") + strMul + PSTR(", pre ") + strPre + PSTR(", pclk") + strPclk + PSTR(" ");
  } else {
    // String to short
    strResult = PSTR("ERROR, invalid values, empty or to short");
  }
  
  _DBGPRINTF(PSTR("WebServer: handleCamClck: %s\n"), strResult.c_str());
  request->send(200, TEXT_PLAIN, request->url() + ": " + strResult);  
}

void handleSetCameraPoint(AsyncWebServerRequest *request) {
  String strResult; 
  String strPoint; 
  String strLeft;
  String strTop; 
  _DBGPRINTF(PSTR("WebServer: handleSetCameraPoint: ENTER \n"));

  if (request->hasParam("point") && 
      request->hasParam("left") && 
      request->hasParam("top")) {
    strPoint = request->getParam("point")->value();
    strLeft = request->getParam("left")->value();
    strTop = request->getParam("top")->value();
    _DBGPRINTF(PSTR("WebServer: handleSetCameraPoint: values=%s/%s/%s\n"), strPoint.c_str(),strLeft.c_str(), strTop.c_str());
    
    // Set Camera Point value!
    if (global::m_pLedHelper != NULL) {
      /* Convert to INT */ 
      int iPoint = strPoint.toInt(); 
      int iLeft = strLeft.toInt(); 
      int iTop = strTop.toInt(); 

      /* check range */
      if (  iPoint >= 1 && 
            iPoint <= 4 && 
            iLeft >= 0 && 
            iLeft <= 100 && 
            iTop >= 0 && 
            iTop <= 100 ) {
        global::m_pCamProcessor->setCameraPoint((byte)iPoint, (short)iLeft & 0xffff, (short)iTop & 0xffff); 
        strResult = PSTR("Successfully set point ") + strPoint + PSTR(" to x ") + strLeft + PSTR(" y ") + strTop+ PSTR(" ");
      } else {
        strResult = PSTR("ERROR, invalid values");
      }      
    } else {
      strResult = PSTR("INTERNAL ERROR, LED Handler not set.");
    }
  } else {
    // String to short
    strResult = PSTR("ERROR, invalid values, empty or to short");
  }
  
  _DBGPRINTF(PSTR("WebServer: handleSetCameraPoint: %s\n"), strResult.c_str());
  request->send(200, TEXT_PLAIN, request->url() + ": " + strResult);  
}

/* Detection of the TV corners: /camdetect?start=1 starts, /camdetect returns the state */
void handleCamDetect(AsyncWebServerRequest *request) {
  const char* pszError = NULL;
  if (request->hasParam("start"))
    pszError = camDetectStart();
  AsyncResponseStream *response = request->beginResponseStream(APP_JSON);
  response->addHeader("Access-Control-Allow-Origin", "*");
  response->printf_P(PSTR("{\"state\":%d,\"message\":\"%s\"}"),
    (pszError != NULL ? CAMDETECT_FAILED : camDetectState()), (pszError != NULL ? pszError : camDetectMessage()));
  request->send(response);
}

/* Captures an image for a web request, sends the error if it failed */
static camimageptr captureForRequest(AsyncWebServerRequest *request, bool bResize) {
  camimageptr image;
  if (!global::m_bCameraOK) {
    request->send(503, TEXT_PLAIN, PSTR("ERROR: CAMERA MODULE NOT WORKING"));
    return image;
  }
  if (snapRequest(bResize))
    image = snapTake(3000); // less than the 5s watchdog of the webserver task
  if (image == nullptr) {
    global::errprintf_P(PSTR("captureForRequest: Error, Camera capture failed.\n"));
    request->send(503, TEXT_PLAIN, PSTR("ERROR: TEMPORARY NOT AVAILABLE"));
  }
  return image;
}

static void sendImage(AsyncWebServerRequest *request, camimageptr image, const char* pszType) {
  AsyncImageResponse* response = new AsyncImageResponse(image, pszType);
  response->addHeader("Access-Control-Allow-Origin", "*");
  request->send(response);
}

/* BMP with header, pixels are black. NULL if there is not enough memory. */
static camimageptr createBmp(int iWidth, int iHeight) {
  const int iLine = iWidth * 3;
  const int iStride = (iLine + 3) & ~3;
  camimageptr image = std::make_shared<camimage>((size_t)iStride * iHeight + BMP_HEADER_LEN);
  if (image->data == NULL) return nullptr;
  memset(image->data, 0, image->len);
  image->width = iWidth;
  image->height = iHeight;
  image->data[0] = 'B';
  image->data[1] = 'M';
  bmp_header_t header;
  memset(&header, 0, sizeof(header));
  header.filesize = image->len;
  header.fileoffset_to_pixelarray = BMP_HEADER_LEN;
  header.dibheadersize = 40;
  header.width = iWidth;
  header.height = -iHeight; // set negative for top to bottom
  header.planes = 1;
  header.bitsperpixel = 24;
  header.imagesize = iStride * iHeight;
  header.ypixelpermeter = 0x0B13; // 2835, 72 DPI
  header.xpixelpermeter = 0x0B13;
  memcpy(image->data + 2, &header, BMP_HEADER_LEN - 2);
  return image;
}

static uint8_t* bmpPixel(const camimageptr& image, int x, int y) {
  if (x < 0 || y < 0 || x >= image->width || y >= image->height) return NULL;
  return image->data + BMP_HEADER_LEN + (size_t)y * ((image->width * 3 + 3) & ~3) + x * 3;
}

static bool bmpBlock(void* arg, int x, int y, int w, int h, const uint8_t* rgb) {
  camimageptr* pImage = (camimageptr*)arg;
  for (int v = 0; v < h; v++) {
    for (int u = 0; u < w; u++, rgb += 3) {
      uint8_t* p = bmpPixel(*pImage, x + u, y + v);
      if (p) { p[0] = rgb[2]; p[1] = rgb[1]; p[2] = rgb[0]; }
    }
  }
  return true;
}

/* Draws the sectors of the camera geometry, iMulti = image pixels per processed pixel. Needs GeoLock. */
static void bmpMarkSectors(const camimageptr& image, int iMulti, bool bFill) {
  CamProcessor* pCam = global::m_pCamProcessor;
  const int iCount = (pCam->GetGeoMode() == LED_MODE_CAM_SINGLE ? 1 : CAM_SECTOR_COUNT(pCam->GetGeoLevel()));
  for (int v = 0; v < pCam->GetGeoHeight(); v++) {
    for (int h = 0; h < pCam->GetGeoWidth(); h++) {
      int n = pCam->GetGeoSector(h, v);
      if (n >= iCount) continue;
      for (int k = 0; k < iMulti * (bFill ? iMulti : 1); k++) {
        uint8_t* p = bmpPixel(image, h * iMulti + k % iMulti, v * iMulti + k / iMulti);
        if (!p) continue;
        p[0] = (n % 2 == 0 && n > 0 ? n * (256 / iCount) : 255);
        p[1] = (n % 2 == 0 ? n * (256 / iCount) : 0);
        p[2] = (n % 2 == 1 ? n * (256 / iCount) : 0);
      }
    }
  }
  /* Corners of the areas */
  if (bFill) return;
  rectanglepoints* pAreas = pCam->GetRectAreas();
  const int iStep = (pCam->GetGeoMode() == LED_MODE_CAM_BAR ? pCam->GetGeoLevel() : 1);
  for (int n = 0; n < iCount; n += (n == LEDSINGLECOLOR ? 1 : iStep)) {
    const campoint corners[4] = { pAreas[n].topleft, pAreas[n].topright, pAreas[n].bottomleft, pAreas[n].bottomright };
    for (int c = 0; c < 4; c++) {
      for (int k = 0; k < iMulti; k++) {
        uint8_t* p = bmpPixel(image, corners[c].x * iMulti + k, corners[c].y * iMulti);
        if (!p) continue;
        p[0] = (c == 2 ? 0 : 255);
        p[1] = (c == 0 ? 0 : 255);
        p[2] = (c == 1 ? 0 : 255);
      }
    }
  }
}

void handleCamBmpGrid(AsyncWebServerRequest *request) {
  CamProcessor* pCam = global::m_pCamProcessor;
  camimageptr image;
  pCam->camGeoLock();
  if (pCam->HasGeometry()) {
    image = createBmp(pCam->GetGeoWidth(), pCam->GetGeoHeight());
    if (image) bmpMarkSectors(image, 1, true);
  }
  pCam->camGeoUnlock();
  if (image)
    sendImage(request, image, "image/bmp");
  else
    request->send(204); // No Content available
}

void handleCamBmp(AsyncWebServerRequest *request) {
  camimageptr jpeg = captureForRequest(request, false);
  if (jpeg == nullptr) return;
  /* Runs in the webserver task: limit the size so it stays far below its watchdog */
  int iDecode = 0;
  while (iDecode < 3 && (jpeg->width >> iDecode) > 800) iDecode++;
  camimageptr image = createBmp(jpeg->width >> iDecode, jpeg->height >> iDecode);
  if (image == nullptr) {
    request->send(503, TEXT_PLAIN, PSTR("ERROR: NOT ENOUGH MEMORY"));
    return;
  }
  if (!CamProcessor::camDecodeJpeg(jpeg->data, jpeg->len, iDecode, bmpBlock, &image)) {
    request->send(503, TEXT_PLAIN, PSTR("ERROR: DECODING FAILED"));
    return;
  }
  CamProcessor* pCam = global::m_pCamProcessor;
  int iScale = 0, iMulti = 1, iWidth = jpeg->width, iHeight = jpeg->height;
  pCam->camSetJpegProperties(jpeg->width, &iScale, &iMulti, &iWidth, &iHeight);
  pCam->camGeoLock();
  /* The geometry can belong to another resolution */
  if (pCam->HasGeometry() && pCam->GetGeoWidth() == iWidth && pCam->GetGeoHeight() == iHeight)
    bmpMarkSectors(image, (iMulti >> iDecode > 0 ? iMulti >> iDecode : 1), false);
  pCam->camGeoUnlock();
  sendImage(request, image, "image/bmp");
}

void handleCamJpg(AsyncWebServerRequest *request) {
  /* Rate limit: avoids load by rapid resolution switching (OV3660) */
  unsigned long now = millis();
  if (s_lastCamJpgServedMs != 0 && (now - s_lastCamJpgServedMs) < CAM_JPG_COOLDOWN_MS) {
    request->send(503, TEXT_PLAIN, F("ERROR: TOO FREQUENT - wait a few seconds"));
    return;
  }
  s_lastCamJpgServedMs = now;
# if defined(RESIZE_IMAGE_PREVIEW)
  camimageptr image = captureForRequest(request, true);
# else
  camimageptr image = captureForRequest(request, false);
# endif
  if (image)
    sendImage(request, image, "image/jpeg");
}

void handleCamMjpeg(AsyncWebServerRequest *request) {
  if (!global::m_bCameraOK) {
    request->send(503, TEXT_PLAIN, PSTR("ERROR: CAMERA MODULE NOT WORKING"));
    return;
  }
  // Optional limit frames for benchmarking
  int iMax = (request->hasParam("max") ? request->getParam("max")->value().toInt() : -1);

  // Only one stream at a time
  if (pCurrentStreamResponse != NULL)
    ((AsyncJpegStreamResponse*)pCurrentStreamResponse)->_bAbort = true;

  AsyncJpegStreamResponse *response = new AsyncJpegStreamResponse((global::m_pLedHelper->GetLedMode() == LED_MODE_CAM ? 200 : 0), iMax);
  response->addHeader("Access-Control-Allow-Origin", "*");
  pCurrentStreamResponse = response;
  request->send(response);
}

/* Age of a frame, the driver stamps it with esp_timer_get_time */
static int64_t frameAgeMs(const camera_fb_t* fb) {
  return (esp_timer_get_time() - ((int64_t)fb->timestamp.tv_sec * 1000000 + fb->timestamp.tv_usec)) / 1000;
}

/* Captures images for web requests, see snapRequest */
void TaskStreamCode(void * pvParameters) {
  _DBGPRINTF(PSTR("TaskStreamCode: ENTER\n"));
  do {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (s_snapState != SNAP_REQUESTED && s_snapState != SNAP_REQUESTED_RESIZE) continue;

    /* Higher resolution (320x240) only when NOT in CAM mode, it would disturb TaskCam */
    const bool bResize = (s_snapState == SNAP_REQUESTED_RESIZE && psramFound() &&
                          global::m_pLedHelper->GetLedMode() != LED_MODE_CAM && global::GetCamResolution() != 4);
    s_snapState = SNAP_BUSY;
    camimageptr image;

    if (global::m_pCamProcessor->camMutexLock()) {
      if (global::m_bCameraOK) {
        if (bResize) {
          global::SetCamResolution(4, false, false);
          _taskDelay(200);
        }
        camera_fb_t* fb = esp_camera_fb_get();
        if (bResize) {
          /* The first frames can still have the old size */
          for (int i = 0; fb != NULL && fb->width != FRAMESIZE_WIDTH[4] && i < 4; i++) {
            esp_camera_fb_return(fb);
            fb = esp_camera_fb_get();
          }
        } else if (global::m_pLedHelper->GetLedMode() != LED_MODE_CAM) {
          /* Nobody else takes frames: the driver buffers hold pictures from the last request,
             which can be minutes old. In CAM mode TaskCam keeps them fresh. */
          for (int i = 0; fb != NULL && i < CAM_SNAP_MAX_OLD_FRAMES && frameAgeMs(fb) > CAM_SNAP_MAX_AGE_MS; i++) {
            esp_camera_fb_return(fb);
            fb = esp_camera_fb_get();
          }
        }
        if (fb != NULL) {
          if (fb->format == PIXFORMAT_JPEG && fb->len > 0) {
            image = std::make_shared<camimage>(fb->len);
            if (image->data != NULL) {
              memcpy(image->data, fb->buf, fb->len);
              image->width = fb->width;
              image->height = fb->height;
              jpegSize(image->data, image->len, &image->width, &image->height);
            } else {
              image.reset();
            }
          }
          esp_camera_fb_return(fb);
        }
        /* Always restore if it was changed, also if the LED mode changed meanwhile */
        if (bResize)
          global::SetCamResolution(global::GetCamResolution(), false, false);
      }
      global::m_pCamProcessor->camMutexRelease();
    } else {
      global::errprintf_P(PSTR("TaskStreamCode: Error, Camera capture failed - MUTEX STILL LOCKED!\n"));
    }

    xSemaphoreTake(s_snapMutex, portMAX_DELAY);
    s_snapImage = image;
    s_snapState = SNAP_IDLE;
    xSemaphoreGive(s_snapMutex);
  } while (true);
}
#endif