// Include all needed files
#include "globalincludes.h"

#ifdef ENABLE_HUE
# include "huehelper.h"
# include "FastLED.h"    // For CRGB

HueHelper* pHueHelper = NULL; 
# include <cJSON.h>

/* 
// --- HttpRequestMethod
typedef enum {
  HTTP_GET     = 0b00000001,
  HTTP_POST    = 0b00000010,
  HTTP_DELETE  = 0b00000100,
  HTTP_PUT     = 0b00001000,
} HttpRequestMethod;
// ---
*/
# if defined(ESP32)
# include <HTTPClient.h>
# include <WiFiClient.h>
# include <WiFiClientSecure.h>
# include "huedtls.h"
# include "huestream.h"

// HOTFIX USE STATIC HTTP CLIENT
HTTPClient mHueHttp;

// Task Handles 
TaskHandle_t handleTaskHueLoop;
// Task Functions
void TaskHueLoop(void * pvParameters);
# endif

// --- RGB to HSV converter helpers
static RgbColor HsvToRgb(HsvColor hsv);
static HsvColor RgbToHsv(RgbColor rgb);
// ---

// --- Static helper objects
static CRGB m_leds_hue[MAX_HUE_LEDS];
static char m_hue_devices[MAX_HUE_DEVICES][MAX_HUE_MAXID];
static int m_iHueEntertainmentGroupID; 
// static char m_szHueEntertainmentGroupID[MAX_HUE_MAXNAME];
static int m_hue_device_ids[MAX_HUE_DEVICES];
static byte m_hue_device_state[MAX_HUE_DEVICES];
// ---Variable cache helpers
static byte m_hue_device_var_enabled[MAX_HUE_DEVICES];
static byte m_hue_device_var_max_brightness[MAX_HUE_DEVICES];
static int m_hue_device_var_color_red[MAX_HUE_DEVICES];
static int m_hue_device_var_color_green[MAX_HUE_DEVICES];
static int m_hue_device_var_color_blue[MAX_HUE_DEVICES];
static byte m_hue_device_var_light_zones[MAX_HUE_DEVICES][MAX_HUE_LEDS];
// ---
static int m_hue_devices_count = 0;
static HTTPClient* m_pHttp[MAX_HUE_HTTPHELPERS]; 
static HueDtls* m_pSecureClient;

// Hardcoded for now!
static int m_nHueCT = 153; // 153 (6500K) to 500 (2000K)
static int m_nFrameLength = 150;
static int m_nHueConnectFails = 0;       // Failed handshakes in a row
static int m_nHuePrepareFails = 0;       // Refused or failed stream activations in a row
static unsigned long m_tHuePrepareNext = 0;  // millis() of the next activation attempt
static bool m_bHueFirstPacketPending = false;
static unsigned long m_tHueStreamCheck = 0;  // millis() of the next check whether the bridge still streams
static bool m_bHueBridgeLogged = false;
static HueArea m_hueArea;                // Our area in API version 2
static bool m_bHueStream2 = false;       // Stream packets of version 2, else version 1
static uint8_t m_bHueStreamSequence = 0;
static int m_nHueStart2Fails = 0;        // Failed starts through API version 2 in a row
static unsigned long m_nHueBridgeSoftware = 0;  // Software version of the bridge, 0 if unknown
// --- 

// Hue Processing Timer helpers
unsigned long m_nHueTimeStart = 0;
unsigned long m_nHueTimeFPSCheck = 0;
unsigned long m_nHueTimeDebug1 = 0;
unsigned long m_nHueTimeDebug2 = 0;
unsigned long m_nHueTimeFinish = 0; 

// Start class functions 
HueHelper::HueHelper(){
  m_bHueConnected = false;
  this->SetTaskMode(HUE_TASK_MODE_INIT); 
  this->SetTaskRunning(false);
  pHueHelper = this;
  // Hardcoded for testing now!
  this->SetHueUseDtls( true); 

  // Set status variables  
  this->SetHueDtlsPrepared(false); 
  this->SetHueDtlsConnected(false); 
  m_bCurrentFramesCtr = 0; 
  m_bCurrentFps = 0; 
  m_timeCurrentFps = 0;
  m_bCurrentFpsSkip = 0;       
  m_bCurrentFramesSkipCtr = 0; 
  m_bNewLedData = false;
  m_bUpdateHueConfig = false;

  // Bridge/config state (moved from global)
  m_bHueSupport = 0;
  m_nFrameLengthDtls = 40;
  m_nHandshakeTimeout = 10;
  m_huebridgeip[0] = '\0';
  m_huebridgeuser[0] = '\0';
  m_huebridgeclientkey[0] = '\0';
  m_iHuePreset = 3;
 
  memset(m_leds_hue, 0, MAX_HUE_LEDS * sizeof(struct CRGB));
  memset(m_hue_device_ids, 0, MAX_HUE_DEVICES * sizeof(int));
  memset(m_hue_device_state, 0, MAX_HUE_DEVICES * sizeof(byte));
  memset(m_hue_device_var_enabled, 0, MAX_HUE_DEVICES * sizeof(byte));
  memset(m_hue_device_var_max_brightness, 0, MAX_HUE_DEVICES * sizeof(byte));
  memset(m_hue_device_var_color_red, 0, MAX_HUE_DEVICES * sizeof(int));
  memset(m_hue_device_var_color_green, 0, MAX_HUE_DEVICES * sizeof(int));
  memset(m_hue_device_var_color_blue, 0, MAX_HUE_DEVICES * sizeof(int));
  memset(m_hue_device_var_light_zones, 0, MAX_HUE_DEVICES * MAX_HUE_LEDS * sizeof(byte));

  m_iHueEntertainmentGroupID = HUE_NOT_INITIALIZED; 
  m_pszHueLastError = NULL;
  m_tHueGroupRetryAfter = 0;
  // memset(m_szHueEntertainmentGroupID, 0, MAX_HUE_MAXNAME);

  // Init Pointers for HTTP Clients
  for(int i=0; i < MAX_HUE_HTTPHELPERS; i++)
    m_pHttp[i] = NULL; 
  // Init DTLS Helper
  m_pSecureClient = NULL; 

  handleTaskHueLoop = NULL; 
}

void HueHelper::SetSupport(byte bNew, bool bEpprom, bool bInitHue) {
  m_bHueSupport = bNew;
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingByte("HueSupport", m_bHueSupport);
  if (m_bHueSupport == 1) {
    _DBGPRINTF(PSTR("HueHelper:SetSupport:Enabled\n"));
    if (bInitHue) {
      _DBGPRINTF(PSTR("HueHelper:SetSupport:InitHueLights\n"));
      InitHueLights();
    }
  } else {
    _DBGPRINTF(PSTR("HueHelper:SetSupport:Disabled\n"));
  }
}

void HueHelper::SetFrameLengthDtls(byte bNew, bool bEpprom) {
  m_nFrameLengthDtls = bNew;
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingByte("HueFrmLen", bNew);
}

void HueHelper::SetHandshakeTimeout(byte bNew, bool bEpprom) {
  m_nHandshakeTimeout = bNew;
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingByte("HueHndTout", bNew);
}

void HueHelper::SetBridgeIP(char* pszNew, bool bEpprom) {
  size_t strLen = strlen(pszNew);
  if (strLen > (HUE_STR_IP_MAX - 1)) strLen = HUE_STR_IP_MAX - 1;
  memcpy(m_huebridgeip, pszNew, strLen);
  m_huebridgeip[strLen] = '\0';
  _DBGPRINTF(PSTR("HueHelper:SetBridgeIP=%s\n"), m_huebridgeip);
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingString("HueBridgeIP", m_huebridgeip, HUE_STR_IP_MAX);
}

void HueHelper::SetBridgeUser(char* pszNew, bool bEpprom) {
  size_t strLen = strlen(pszNew);
  if (strLen > (HUE_BRIDGE_USER_MAX - 1)) strLen = HUE_BRIDGE_USER_MAX - 1;
  memcpy(m_huebridgeuser, pszNew, strLen);
  m_huebridgeuser[strLen] = '\0';
  _DBGPRINTF(PSTR("HueHelper:SetBridgeUser set\n"));
  m_nHuePrepareFails = 0;  // new pairing: try again at once
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingString("HueBridgeUser", m_huebridgeuser, HUE_BRIDGE_USER_MAX);
}

void HueHelper::SetBridgeClientkey(char* pszNew, bool bEpprom) {
  size_t strLen = strlen(pszNew);
  if (strLen > (HUE_BRIDGE_USER_MAX - 1)) strLen = HUE_BRIDGE_USER_MAX - 1;
  memcpy(m_huebridgeclientkey, pszNew, strLen);
  m_huebridgeclientkey[strLen] = '\0';
  _DBGPRINTF(PSTR("HueHelper:SetBridgeClientkey set\n"));
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingString("HueBridgeKey", m_huebridgeclientkey, HUE_BRIDGE_USER_MAX);
}

void HueHelper::SetPreset(int iIndex, bool bEpprom) {
  m_iHuePreset = iIndex;
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingInt("HuePreset", iIndex);
  if (iIndex == 1) {
    SetFrameLengthDtls(20, false);
    SetHandshakeTimeout(10, false);
  } else if (iIndex == 2) {
    SetFrameLengthDtls(28, false);
    SetHandshakeTimeout(10, false);
  } else if (iIndex == 3) {
    SetFrameLengthDtls(40, false);
    SetHandshakeTimeout(10, false);
  } else {
    if (global::m_pEepromHelper) {
      SetFrameLengthDtls(global::m_pEepromHelper->GetSettingByte("HueFrmLen", 28), false);
      SetHandshakeTimeout(global::m_pEepromHelper->GetSettingByte("HueHndTout", 10), false);
    }
  }
  _DBGPRINTF(PSTR("HueHelper:SetPreset to %d\n"), m_iHuePreset);
}

int HueHelper::GetLightState(char* pszHueID, bool bCalcHudID) const {
  char szSettingID[ESP32_PREF_KEYMAX];
  char* pszSettingID = pszHueID;
  if (bCalcHudID) {
    HueHelper::CreateHueIDWithStr(const_cast<char*>(pszHueID), szSettingID, ESP32_PREF_KEYMAX, "_st");
    pszSettingID = &szSettingID[0];
  }
  if (global::m_pEepromHelper == NULL) return 0;
  return global::m_pEepromHelper->GetSettingInt(pszSettingID, 0, false);
}

void HueHelper::SetLightState(char* pszHueID, int iNew, bool bEpprom) {
  char szSettingID[ESP32_PREF_KEYMAX];
  CreateHueIDWithStr(pszHueID, szSettingID, ESP32_PREF_KEYMAX, "_st");
  _DBGPRINTF(PSTR("HueHelper:SetLightState SettingID=%s Value=%d\n"), szSettingID, iNew);
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingInt(szSettingID, iNew);
}

int HueHelper::GetLightZoneState(char* pszHueID, int iZone, bool bCalcHudID) const {
  char szSettingID[ESP32_PREF_KEYMAX];
  char* pszSettingID = pszHueID;
  if (bCalcHudID) {
    CreateHueIDWithNum(const_cast<char*>(pszHueID), szSettingID, ESP32_PREF_KEYMAX, iZone);
    pszSettingID = &szSettingID[0];
  }
  if (global::m_pEepromHelper == NULL) return 1;
  return global::m_pEepromHelper->GetSettingInt(pszSettingID, 1, false);
}

void HueHelper::SetLightZoneState(char* pszHueID, int iZone, int iNew, bool bEpprom) {
  char szSettingID[ESP32_PREF_KEYMAX];
  CreateHueIDWithNum(pszHueID, szSettingID, ESP32_PREF_KEYMAX, iZone);
  _DBGPRINTF(PSTR("HueHelper:SetLightZoneState SettingID=%s Value=%d\n"), szSettingID, iNew);
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingInt(szSettingID, iNew);
  setUpdateHueConfig(true);
}

int HueHelper::GetLightColCorRed(char* pszHueID, bool bCalcHudID) const {
  char szSettingID[ESP32_PREF_KEYMAX];
  char* pszSettingID = pszHueID;
  if (bCalcHudID) {
    CreateHueIDWithStr(const_cast<char*>(pszHueID), szSettingID, ESP32_PREF_KEYMAX, "_ccr");
    pszSettingID = &szSettingID[0];
  }
  if (global::m_pEepromHelper == NULL) return 100;
  return global::m_pEepromHelper->GetSettingInt(pszSettingID, 100, false);
}

void HueHelper::SetLightColCorRed(char* pszHueID, int iNew, bool bEpprom) {
  char szSettingID[ESP32_PREF_KEYMAX];
  CreateHueIDWithStr(pszHueID, szSettingID, ESP32_PREF_KEYMAX, "_ccr");
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingInt(szSettingID, iNew);
  setUpdateHueConfig(true);
}

int HueHelper::GetLightColCorGreen(char* pszHueID, bool bCalcHudID) const {
  char szSettingID[ESP32_PREF_KEYMAX];
  char* pszSettingID = pszHueID;
  if (bCalcHudID) {
    CreateHueIDWithStr(const_cast<char*>(pszHueID), szSettingID, ESP32_PREF_KEYMAX, "_ccg");
    pszSettingID = &szSettingID[0];
  }
  if (global::m_pEepromHelper == NULL) return 100;
  return global::m_pEepromHelper->GetSettingInt(pszSettingID, 100, false);
}

void HueHelper::SetLightColCorGreen(char* pszHueID, int iNew, bool bEpprom) {
  char szSettingID[ESP32_PREF_KEYMAX];
  CreateHueIDWithStr(pszHueID, szSettingID, ESP32_PREF_KEYMAX, "_ccg");
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingInt(szSettingID, iNew);
  setUpdateHueConfig(true);
}

int HueHelper::GetLightColCorBlue(char* pszHueID, bool bCalcHudID) const {
  char szSettingID[ESP32_PREF_KEYMAX];
  char* pszSettingID = pszHueID;
  if (bCalcHudID) {
    CreateHueIDWithStr(const_cast<char*>(pszHueID), szSettingID, ESP32_PREF_KEYMAX, "_ccb");
    pszSettingID = &szSettingID[0];
  }
  if (global::m_pEepromHelper == NULL) return 100;
  return global::m_pEepromHelper->GetSettingInt(pszSettingID, 100, false);
}

void HueHelper::SetLightColCorBlue(char* pszHueID, int iNew, bool bEpprom) {
  char szSettingID[ESP32_PREF_KEYMAX];
  CreateHueIDWithStr(pszHueID, szSettingID, ESP32_PREF_KEYMAX, "_ccb");
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingInt(szSettingID, iNew);
  setUpdateHueConfig(true);
}

int HueHelper::GetLightColBrightness(char* pszHueID, bool bCalcHudID) const {
  char szSettingID[ESP32_PREF_KEYMAX];
  char* pszSettingID = pszHueID;
  if (bCalcHudID) {
    CreateHueIDWithStr(const_cast<char*>(pszHueID), szSettingID, ESP32_PREF_KEYMAX, "_cbr");
    pszSettingID = &szSettingID[0];
  }
  if (global::m_pEepromHelper == NULL) return 255;
  return global::m_pEepromHelper->GetSettingInt(pszSettingID, 255, false);
}

void HueHelper::SetLightColBrightness(char* pszHueID, int iNew, bool bEpprom) {
  char szSettingID[ESP32_PREF_KEYMAX];
  CreateHueIDWithStr(pszHueID, szSettingID, ESP32_PREF_KEYMAX, "_cbr");
  if (bEpprom && global::m_pEepromHelper)
    global::m_pEepromHelper->SetSettingInt(szSettingID, iNew);
  setUpdateHueConfig(true);
}

void HueHelper::CreateHueIDWithNum(char* pszHueID, char* pszBuf, size_t stBufLen, int iNum) {
  size_t stCpyLen = strlen(pszHueID);
  if (stCpyLen <= 10) {
    memcpy(pszBuf, pszHueID, stCpyLen);
  } else {
    memcpy(pszBuf, pszHueID + (stCpyLen - 10), 10);
    stCpyLen = 10;
  }
  if (iNum >= 10) {
    *(pszBuf + stCpyLen) = '_';
    *(pszBuf + stCpyLen + 1) = (char)(iNum / 10) + 48;
    *(pszBuf + stCpyLen + 2) = (char)(iNum % 10) + 48;
    *(pszBuf + stCpyLen + 3) = '\0';
  } else {
    *(pszBuf + stCpyLen) = '_';
    *(pszBuf + stCpyLen + 1) = (char)iNum + 48;
    *(pszBuf + stCpyLen + 2) = '\0';
  }
}

void HueHelper::CreateHueIDWithStr(char* pszHueID, char* pszBuf, size_t stBufLen, const char* pszExtra) {
  size_t stCpyLen = strlen(pszHueID);
  size_t stXtrLen = strlen(pszExtra);
  if (stCpyLen <= 10) {
    memcpy(pszBuf, pszHueID, stCpyLen);
  } else {
    memcpy(pszBuf, pszHueID + (stCpyLen - 10), 10);
    stCpyLen = 10;
  }
  memcpy(pszBuf + stCpyLen, pszExtra, stXtrLen);
  *(pszBuf + stCpyLen + stXtrLen) = '\0';
}

void HueHelper::InitHttpHelper(int iDeviceID) {
  if (m_pHttp[iDeviceID] == NULL) {
    if (iDeviceID == 0) {
      m_pHttp[iDeviceID] = &mHueHttp;
    } else {
      // HTTP Helper variables
      m_pHttp[iDeviceID] = new HTTPClient(); 
    }
    m_pHttp[iDeviceID]->setConnectTimeout(1000); // Set Timeout low to 1000ms
//  m_pHttp[iDeviceID]->setTimeout(1000); // Set Timeout low to 1000ms
    m_pHttp[iDeviceID]->setReuse(true);
  }
}
void HueHelper::DeInitHttpHelper(int iDeviceID) {
  if (m_pHttp[iDeviceID] != NULL) {
    if (iDeviceID > 0) {
      delete m_pHttp[iDeviceID]; 
      m_pHttp[iDeviceID] = NULL; 
    }
  }
}
void HueHelper::InitSecureClient() {
  this->DeInitSecureClient();
  m_pSecureClient = new HueDtls();
}
void HueHelper::DeInitSecureClient() {
  if (m_pSecureClient != NULL) {
    delete m_pSecureClient;
    m_pSecureClient = NULL;
  }
}
bool HueHelper::ConnectSecureClient() {
  if (m_pSecureClient == NULL) {
    InitSecureClient();
  }

  bool bConnected = m_pSecureClient->Connected();
  if (!bConnected) {
    IPAddress ipBridge;
    if (!WiFi.hostByName(GetBridgeIP(), ipBridge)) {
      m_pszHueLastError = "Hue bridge address could not be resolved.";
      global::errprintf_P(PSTR("HueHelper: DTLS: cannot resolve bridge address '%s'\n"), GetBridgeIP());
      pHueHelper->SetHueDtlsConnected(false);
      return false;
    }

    // mbedTLS needs two record buffers of about 16 KB each in internal memory
    unsigned int nHeap = (unsigned int) heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    unsigned int nBlock = (unsigned int) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    global::errprintf_P(PSTR("HueHelper: DTLS: handshake with %s:%d, timeout %d s, client key %u characters, internal heap %u, largest block %u, stack left %u\n"),
      ipBridge.toString().c_str(), HUE_DTLS_PORT, GetHandshakeTimeout(), (unsigned int) strlen(GetBridgeClientkey()),
      nHeap, nBlock, (unsigned int) uxTaskGetStackHighWaterMark(NULL));

    int iRet = m_pSecureClient->Connect(ipBridge.toString().c_str(), HUE_DTLS_PORT, GetBridgeUser(), GetBridgeClientkey(), GetHandshakeTimeout() * 1000UL);
    if (iRet != 0) {
      char szError[128];
      m_pSecureClient->GetErrorText(szError, sizeof(szError));
      int iAlert = m_pSecureClient->GetAlert();
      global::errprintf_P(PSTR("HueHelper: DTLS: handshake FAILED after %lu ms, %d attempt(s), error %s0x%04X %s, alert %d/%s, state %d, datagrams sent %u received %u, errno %d\n"),
        m_pSecureClient->GetHandshakeMs(), m_pSecureClient->GetAttempts(), (iRet < 0 ? "-" : ""), (unsigned int) (iRet < 0 ? -iRet : iRet), szError,
        iAlert, HueDtls::AlertName(iAlert), m_pSecureClient->GetHandshakeState(),
        m_pSecureClient->GetSentDatagrams(), m_pSecureClient->GetReceivedDatagrams(), m_pSecureClient->GetLastErrno());
      if (iRet == HUE_DTLS_ERR_KEY)
        m_pszHueLastError = "Hue client key is missing or not valid. Pair the bridge again.";
      else if (iRet == HUE_DTLS_ERR_NO_ANSWER)
        m_pszHueLastError = "Hue bridge does not answer on UDP port 2100 (DTLS).";
      else if (iRet == MBEDTLS_ERR_SSL_ALLOC_FAILED)
        m_pszHueLastError = "Not enough free memory for the encrypted Hue connection.";
      else if (iRet == HUE_DTLS_ERR_REJECTED || iAlert == 115 || iAlert == 51 || iAlert == 20)
        m_pszHueLastError = "Hue bridge rejected user or client key. Pair the bridge again.";
      else if (iAlert > 0)
        m_pszHueLastError = "Hue bridge rejected the encrypted connection (DTLS alert, see log).";
      else
        m_pszHueLastError = "Encrypted connection to the Hue bridge failed (DTLS handshake, see log).";
    } else {
      global::errprintf_P(PSTR("HueHelper: DTLS: CONNECTED after %lu ms, %d attempt(s), %s\n"),
        m_pSecureClient->GetHandshakeMs(), m_pSecureClient->GetAttempts(), m_pSecureClient->GetCipher());
      m_pszHueLastError = NULL;
      m_bHueFirstPacketPending = true;
      m_tHueStreamCheck = millis() + HUE_STREAM_CHECK_FIRST_MS;
      bConnected = true;
    }
  }

  // Set DTLS Connect State
  pHueHelper->SetHueDtlsConnected(bConnected);

  // return result
  return bConnected;
}
void HueHelper::DisconnectSecureClient() {
  if (m_pSecureClient != NULL) {
    m_pSecureClient->Close();
  }
  // Set DTLS Connect State
  pHueHelper->SetHueDtlsConnected(false);
}
size_t HueHelper::SendToSecureClient(const uint8_t* pbBuf, size_t stBufLen) {
  int iRet = (m_pSecureClient != NULL ? m_pSecureClient->Send(pbBuf, stBufLen) : -1);
  if (iRet > 0) {
    if (m_bHueFirstPacketPending) {
      m_bHueFirstPacketPending = false;
      global::errprintf_P(PSTR("HueHelper: DTLS: first packet sent, %u bytes, HueStream version %d\n"),
        (unsigned int) stBufLen, (m_bHueStream2 ? 2 : 1));
    }
    return (size_t) iRet;
  }
  if (iRet == 0) {
    _DBGPRINTF_ULTRA(PSTR("HueHelper: DTLS: packet dropped, network busy (errno %d)\n"), m_pSecureClient->GetLastErrno());
    return 0;
  }

  if (m_pSecureClient != NULL) {
    char szError[128];
    m_pSecureClient->GetErrorText(szError, sizeof(szError));
    global::errprintf_P(PSTR("HueHelper: DTLS: session LOST, %s, alert %d/%s, errno %d\n"),
      szError, m_pSecureClient->GetAlert(), HueDtls::AlertName(m_pSecureClient->GetAlert()), m_pSecureClient->GetLastErrno());
  }
  this->DisconnectSecureClient();
  // The bridge ended the stream, it has to be activated again before the next handshake
  this->SetHueDtlsPrepared(false);
  return 0;
}

void HueHelper::InitHueLights() {
// TODO: WAIT FOR OLD TASK TO FINISH 
  // Set to INIT Mode
  this->SetTaskMode(HUE_TASK_MODE_INIT); 

  // Start/RESUME task
  this->InitHueTask();

  if (!pHueHelper->GetHueConnected()) {
    // Hue not connected first time, so we wait a little
    int iLoop = 0; 
    while( !pHueHelper->GetHueConnected() && iLoop < 1000 ) {
      _taskDelay(1);
      iLoop++; 
    }
  }
}
void HueHelper::InitHueTask() {
  // --- Create Hue Background TASK 
  if (handleTaskHueLoop == NULL) {
    // Create new Task      
    xTaskCreatePinnedToCore(&TaskHueLoop, 
                            "TaskHueLoop", 
                            8196 /*5120*/, 
                            pHueHelper, 
                            DEFAULT_TASK_PRIORITY + 1, /* +1 priority */
                            &handleTaskHueLoop,
                            SYSTEM_RUNNING_CORE /*ARDUINO_RUNNING_CORE*/); /* pin task to core 0 | avoid flickering */
    _DBGPRINTF(PSTR("HueHelper: InitHueTask: Created TASK for TaskHueLoop with HANDLE %d\n"), handleTaskHueLoop);
  } else {
    int iStatus = eTaskGetState(handleTaskHueLoop);
    if (iStatus == eSuspended) {
      _DBGPRINTF(PSTR("HueHelper: InitHueTask: TASK for TaskHueCode with HANDLE %d is suspended, resuming ... \n"), handleTaskHueLoop);
      vTaskResume(handleTaskHueLoop); 
    } else {
      _DBGPRINTF_VERBOSE(PSTR("HueHelper: InitHueTask: TASK for TaskHueCode already running ... \n"));
    }
  }
  // ---   
}
void* HueHelper::getLedsHuePtr() {
  return (void*) &m_leds_hue; 
}
byte HueHelper::getLedsMax() {
  return MAX_HUE_LEDS; 
}
void HueHelper::HueLoadLightConfig(int iDeviceID) {
  m_hue_device_var_max_brightness[iDeviceID] = GetLightColBrightness(m_hue_devices[iDeviceID]);
  m_hue_device_var_color_red[iDeviceID] = GetLightColCorRed(m_hue_devices[iDeviceID]);
  m_hue_device_var_color_green[iDeviceID] = GetLightColCorGreen(m_hue_devices[iDeviceID]);
  m_hue_device_var_color_blue[iDeviceID] = GetLightColCorBlue(m_hue_devices[iDeviceID]);

  // Get Zone Configs
  for (int i = 0; i < MAX_HUE_LEDS; i++) {
    m_hue_device_var_light_zones[iDeviceID][i] = GetLightZoneState( m_hue_devices[iDeviceID], i );
  }
}
RgbColor HueHelper::HueLightCalcColor(int iDeviceID) {
  int iSectors = 0; 
  int iRed = 0; 
  int iGreen = 0; 
  int iBlue = 0; 
  RgbColor finalRgbColor;

  // Loop through sectors
  for (int i = 0; i < MAX_HUE_LEDS; i++) {
    // Check if ZONE is enabled!
    if ( m_hue_device_var_light_zones[iDeviceID][i] == 1) {
      iRed += m_leds_hue[i].r;
      iGreen += m_leds_hue[i].g;
      iBlue += m_leds_hue[i].b;
      iSectors++;
    }
  }

  /* 1. Calc Common Color */
  if (iSectors > 0) {
    iRed = iRed / iSectors; 
    iGreen = iGreen / iSectors; 
    iBlue = iBlue / iSectors; 
  }

  /* 2. Calc color correction */
  if ( m_hue_device_var_color_red[iDeviceID] != 100) { iRed = (iRed * m_hue_device_var_color_red[iDeviceID]) / 100; }
  if ( m_hue_device_var_color_green[iDeviceID] != 100) { iGreen = (iGreen * m_hue_device_var_color_green[iDeviceID]) / 100; }
  if ( m_hue_device_var_color_blue[iDeviceID] != 100) { iBlue = (iBlue * m_hue_device_var_color_blue[iDeviceID]) / 100; }

  /* 3. Calc for max brightness */
  iRed = (iRed * m_hue_device_var_max_brightness[iDeviceID]) / 255;
  iGreen = (iGreen * m_hue_device_var_max_brightness[iDeviceID]) / 255;
  iBlue = (iBlue * m_hue_device_var_max_brightness[iDeviceID]) / 255;
  
  // Set final Color for Light
  finalRgbColor.r = (byte)(iRed < 255 ? (iRed > 0 ? iRed : 0) : 255);
  finalRgbColor.g = (byte)(iGreen < 255 ? (iGreen > 0 ? iGreen : 0) : 255);
  finalRgbColor.b = (byte)(iBlue < 255 ? (iBlue > 0 ? iBlue : 0) : 255);

  return finalRgbColor; 
}

// Part of the URL behind the user name, which must not get into a log
static const char* hueUrlForLog(const char* pszUrl) {
  const char* pszUser = pHueHelper->GetBridgeUser();
  const char* pszFound = (*pszUser != '\0' ? strstr(pszUrl, pszUser) : NULL);
  return (pszFound != NULL ? pszFound + strlen(pszUser) : pszUrl);
}
String HueHelper::HueWebCommand(char* pszHueUpdateUrl, char* pszHuePutData, size_t stPutLen, int httpMethod) {
  int iHttpCode = 0; 
  int iRetryCnt = 0;
  bool bSuccess = false; 

  do 
  {
    // Init HTTP Helper if needed
    this->InitHttpHelper(0); 
    
    // Perform HTTP 
    m_pHttp[0]->begin(pszHueUpdateUrl); //HTTP
    if (httpMethod == HTTP_GET) {
      iHttpCode = m_pHttp[0]->GET();
    } else if (httpMethod == HTTP_PUT) { 
      iHttpCode = m_pHttp[0]->PUT( (uint8_t*) pszHuePutData, stPutLen);
    } else if (httpMethod == HTTP_POST) { 
      iHttpCode = m_pHttp[0]->POST( (uint8_t*) pszHuePutData, stPutLen);
    } else if (httpMethod == HTTP_DELETE) { 
      iHttpCode = m_pHttp[0]->sendRequest("DELETE");
    } else {
      global::errprintf_P(PSTR("HueHelper: HueWebCommand: INVALID HTTP Request Type %d\n"), httpMethod);
      return String();
    }
    
    // Output Putdata to debug
    if (global::m_bUltraDebugEnabled && pszHuePutData != NULL) { _DBGPRINTF(PSTR("HueHelper: HueWebCommand: Http request payload: %s\n"), pszHuePutData); }

    // Check http result
    if(iHttpCode == HTTP_CODE_OK) {
      // HTTP header has been send and Server response header has been handled
      _DBGPRINTF_ULTRA(PSTR("HueHelper: HueWebCommand: Http request to %s, HTTP code: %d\n"), hueUrlForLog(pszHueUpdateUrl), iHttpCode);
  
      // Get String from http request for debug
      String payload = m_pHttp[0]->getString();
      // Answers to GET contain user names (stream owner), so never log them
      if (httpMethod != HTTP_GET) {
        _DBGPRINTF_ULTRA(PSTR("HueHelper: HueWebCommand: Http response payload: %.*s\n"), (int) (payload.length() < 924 ? payload.length() : 924), payload.c_str());
      }

      // Return payload
      return payload; 
    } else {
      _DBGPRINTF(PSTR("HueHelper: HueWebCommand: Http request try %d to %s failed with code %d, Error Msg: %s\n"), iRetryCnt, hueUrlForLog(pszHueUpdateUrl), iHttpCode, m_pHttp[0]->errorToString(iHttpCode).c_str());
      if (iHttpCode >= 300 && iHttpCode < 400) {
        // Bridge Pro: the local API is HTTPS only
        m_pszHueLastError = "Hue bridge accepts HTTPS only (Bridge Pro), this is not supported yet.";
        global::errprintf_P(PSTR("HueHelper: HueWebCommand: Bridge redirects to HTTPS (code %d), this is not supported\n"), iHttpCode);
      }
      // FAILED, retry!
      iRetryCnt++;

      // DeInit HTTP Helper
      pHueHelper->DeInitHttpHelper(0); 
      
      // Wait for a while before retry
      if (iRetryCnt < MAX_HUE_HTTP_RETRY) 
        _taskDelay(MAX_HUE_HTTP_RETRY_WAIT);
    }
  } while(!bSuccess && iRetryCnt < MAX_HUE_HTTP_RETRY ); 
  
  // FAILED!
  return String(); 
}
void HueHelper::HueLightOn(int iDeviceID) {
  char szHueUpdateUrl[MAX_HUE_URLSIZE]; 
  char szHuePutData[MAX_HUE_PUTSIZE]; 
  
  // Create State URL
  snprintf_P(szHueUpdateUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/lights/%d/state"),
                              GetBridgeIP(), 
                              GetBridgeUser(),
                              m_hue_device_ids[iDeviceID] );
  // Create PUT Data
  size_t stPutLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
  PSTR(  "{\n"
            " \"on\": true,\n"
            " \"transitiontime\": %d,\n"
            " \"ct\": %d\n"
            "}\n"), 
            m_nFrameLength, 
            m_nHueCT
          ); 

  String payload = this->HueWebCommand(&szHueUpdateUrl[0], &szHuePutData[0], stPutLen, HTTP_PUT ); 
  if (payload.length() > 0) {
    // Set state to ON!
    m_hue_device_state[iDeviceID] = 1; 
  } else {
    global::errprintf_P(PSTR("HueHelper: HueLightOn: Failed to turn Hue Light ID %d ON\n"), iDeviceID);
  }
}
void HueHelper::HueLightOff(int iDeviceID) {
  char szHueUpdateUrl[MAX_HUE_URLSIZE]; 
  char szHuePutData[MAX_HUE_PUTSIZE]; 

  // Create State URL
  snprintf_P(szHueUpdateUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/lights/%d/state"),
                              GetBridgeIP(), 
                              GetBridgeUser(),
                              m_hue_device_ids[iDeviceID] );
  // Create PUT Data
  size_t stPutLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
  PSTR(  "{\n"
            " \"on\": false\n"
            "}\n")
          ); 

  String payload = this->HueWebCommand(&szHueUpdateUrl[0], &szHuePutData[0], stPutLen, HTTP_PUT ); 
  if (payload.length() > 0) {
    _DBGPRINTF_ULTRA(PSTR("HueHelper: HueLightOff: Http response payload: %s\n"), payload.c_str());

    // Set state to off!
    m_hue_device_state[iDeviceID] = 0; 
  } else {
    global::errprintf_P(PSTR("HueHelper: HueLightOff: Failed to turn Hue Light ID %d OFF\n"), iDeviceID);
  }
}
void HueHelper::HueLightSetColor(int iDeviceID) {
  char szHueUpdateUrl[MAX_HUE_URLSIZE]; 
  char szHuePutData[MAX_HUE_PUTSIZE]; 

  // Calc Final RGB Color
  RgbColor finalRgbColor = this->HueLightCalcColor(iDeviceID); 
  // Convert to HSV for Hue!
  HsvColor finalHsvColor = RgbToHsv(finalRgbColor); 

  _DBGPRINTF_ULTRA(PSTR("HueHelper: HueLightSetColor: Set Hue Color for %s %d/%d/%d | %d/%d/%d\n"), 
      m_hue_devices[iDeviceID],
      finalRgbColor.r, finalRgbColor.g, finalRgbColor.b,
      finalHsvColor.h, finalHsvColor.s, finalHsvColor.v
      );

  // Create State URL
  snprintf_P(szHueUpdateUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/lights/%d/state"),
                              GetBridgeIP(), 
                              GetBridgeUser(),
                              m_hue_device_ids[iDeviceID] );
  
  // Calc reduced color amount
  finalHsvColor.v = (finalHsvColor.v * GetLightColBrightness(m_hue_devices[iDeviceID]) / 255); 

  // Create PUT Data
  size_t stPutLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
  PSTR( "{\n"
        "  \"hue\": %d,\n"
        "  \"sat\": %d,\n"
        "  \"bri\": %d\n"
        "}\n"), 
        finalHsvColor.h * 256,
        finalHsvColor.s,
        finalHsvColor.v); 
  _DBGPRINTF_ULTRA(PSTR("HueHelper: HueLightSetColor: Http request data %s\n"), szHuePutData);

  String payload = this->HueWebCommand(&szHueUpdateUrl[0], &szHuePutData[0], stPutLen, HTTP_PUT ); 
  if (payload.length() == 0) {
    global::errprintf_P(PSTR("HueHelper: HueLightSetColor: Failed to set Color for Hue Light ID %d\n"), iDeviceID);
  }
}
// --- Entertainment group helpers
// Hue truncates group names to HUE_GROUP_NAME_MAX characters, so compare only that many.
// Older firmware named the group "AmbiBack Group <DeviceID>", current firmware "AmbiBack <DeviceID>".
// Much older firmware built the ID from a RAM address plus the chip ID, e.g. "AmbiBack 0X3FFC31184560A124"
// for chip ID 4560A124, so the name changed with every start. Those leftovers of THIS chip count as old names.
static bool hueIsStaleOwnGroupName(const char* pszGroupName) {
  const char* pszDeviceID = global::GetDeviceID();         // "0XFF00" + 8 hex digits of the chip ID
  if (strlen(pszDeviceID) != 14 || strncmp(pszDeviceID, "0XFF00", 6) != 0)
    return false;
  const char* pszChip = pszDeviceID + 6;
  const char* pszRest = NULL;
  if (strncmp(pszGroupName, "AmbiBack Group ", 15) == 0)
    pszRest = pszGroupName + 15;
  else if (strncmp(pszGroupName, "AmbiBack ", 9) == 0)
    pszRest = pszGroupName + 9;
  else
    return false;
  // "0X" + 8 hex digits (RAM address, never "FF00......") + chip ID; the bridge may have cut the last characters
  if (strncmp(pszRest, "0X", 2) != 0 || strncmp(pszRest, "0XFF00", 6) == 0)
    return false;
  for (int i = 2; i < 10; i++) {
    if (!isxdigit((unsigned char) pszRest[i]))
      return false;
  }
  size_t stChip = strlen(pszRest + 10);
  if (stChip < 6 || stChip > 8)                             // at most 2 characters cut, at least 6 of 8 left
    return false;
  return strncmp(pszRest + 10, pszChip, stChip) == 0;
}
static bool hueIsOwnGroupName(const char* pszGroupName, const char* pszName, const char* pszLegacyName, bool* pbLegacy) {
  if (pszGroupName == NULL) 
    return false;
  if (hueIsStaleOwnGroupName(pszGroupName)) {
    if (pbLegacy != NULL) *pbLegacy = true;
    return true;
  }
  if (strncmp(pszGroupName, pszName, HUE_GROUP_NAME_MAX) == 0) {
    if (pbLegacy != NULL) *pbLegacy = false;
    return true;
  }
  if (strncmp(pszGroupName, pszLegacyName, HUE_GROUP_NAME_MAX) == 0) {
    if (pbLegacy != NULL) *pbLegacy = true;
    return true;
  }
  return false;
}
static bool hueIsOwnEntertainmentGroup(const cJSON* json_group, const char* pszName, const char* pszLegacyName, bool* pbLegacy) {
  if (!cJSON_IsObject(json_group)) 
    return false;
  const cJSON* json_type = cJSON_GetObjectItemCaseSensitive(json_group, "type");
  if (!cJSON_IsString(json_type) || json_type->valuestring == NULL || strcmp(json_type->valuestring, "Entertainment") != 0)
    return false;
  const cJSON* json_name = cJSON_GetObjectItemCaseSensitive(json_group, "name");
  if (!cJSON_IsString(json_name)) 
    return false;
  return hueIsOwnGroupName(json_name->valuestring, pszName, pszLegacyName, pbLegacy);
}
// Hue errors come as [{"error":{"type":301,"address":"/groups","description":"..."}}]
static int hueGetErrorType(const cJSON* json, const char** ppszDescription) {
  if (ppszDescription != NULL) *ppszDescription = "";
  if (!cJSON_IsArray(json)) 
    return 0;
  const cJSON* json_error = cJSON_GetObjectItemCaseSensitive(json->child, "error");
  if (json_error == NULL) 
    return 0;
  const cJSON* json_desc = cJSON_GetObjectItemCaseSensitive(json_error, "description");
  if (ppszDescription != NULL && cJSON_IsString(json_desc) && json_desc->valuestring != NULL) 
    *ppszDescription = json_desc->valuestring;
  const cJSON* json_errtype = cJSON_GetObjectItemCaseSensitive(json_error, "type");
  return (cJSON_IsNumber(json_errtype) ? json_errtype->valueint : -1);
}
void HueHelper::HueSaveGroupID(int iGroupID) {
  if (global::m_pEepromHelper->GetSettingInt(HUE_GROUP_EEPROM_KEY, HUE_NOT_INITIALIZED, false) != iGroupID) {
    global::m_pEepromHelper->SetSettingInt(HUE_GROUP_EEPROM_KEY, iGroupID);
  }
}
// Returns 1 if group <iGroupID> exists and is our own entertainment group, 0 if not, -1 on request failure
int HueHelper::HueCheckGroup(int iGroupID, const char* pszName, const char* pszLegacyName, bool* pbLegacy) {
  char szHueQueryUrl[MAX_HUE_URLSIZE]; 
  snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d"), GetBridgeIP(), GetBridgeUser(), iGroupID);
  String payload = this->HueWebCommand(&szHueQueryUrl[0], NULL, 0, HTTP_GET); 
  if (payload.length() == 0) 
    return -1;
  cJSON *json = cJSON_Parse(payload.c_str());
  if (json == NULL) {
    global::errprintf_P(PSTR("HueHelper: HueCheckGroup: Could not parse group %d (%u bytes)\n"), iGroupID, (unsigned) payload.length());
    return -1;
  }
  int iResult = (hueIsOwnEntertainmentGroup(json, pszName, pszLegacyName, pbLegacy) ? 1 : 0);
  cJSON_Delete(json);
  return iResult;
}
// Searches all groups for our own entertainment group(s). Deletes further duplicates of this controller.
// Returns the group ID, HUE_NOT_INITIALIZED if none exists, HUE_GROUP_LOOKUP_FAILED if the list could not be read.
int HueHelper::HueFindOwnGroup(const char* pszName, const char* pszLegacyName, bool* pbLegacy) {
  char szHueQueryUrl[MAX_HUE_URLSIZE]; 
  int iOwnGroups[MAX_HUE_OWN_GROUPS];
  bool bOwnLegacy[MAX_HUE_OWN_GROUPS];
  int iOwnCount = 0;
  int iKeep = -1;

  snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups"), GetBridgeIP(), GetBridgeUser());
  { // Block so payload and JSON tree are freed before the DELETE requests
    String payload = this->HueWebCommand(&szHueQueryUrl[0], NULL, 0, HTTP_GET); 
    if (payload.length() == 0) {
      global::errprintf_P(PSTR("HueHelper: HueFindOwnGroup: Failed to read Entertainment Groups\n"));
      return HUE_GROUP_LOOKUP_FAILED;
    }
    cJSON *json = cJSON_Parse(payload.c_str());
    if (json == NULL) {
      // Never fall through to creating a group here, that is what filled up bridges with duplicates
      global::errprintf_P(PSTR("HueHelper: HueFindOwnGroup: Could not parse group list (%u bytes, free heap %u), not creating a new group\n"), 
        (unsigned) payload.length(), (unsigned) ESP.getFreeHeap());
      return HUE_GROUP_LOOKUP_FAILED;
    }
    const char* pszErrDesc = NULL;
    if (!cJSON_IsObject(json) || hueGetErrorType(json, &pszErrDesc) != 0) {
      global::errprintf_P(PSTR("HueHelper: HueFindOwnGroup: Bridge returned an error for the group list: %s\n"), (pszErrDesc != NULL ? pszErrDesc : ""));
      cJSON_Delete(json);
      return HUE_GROUP_LOOKUP_FAILED;
    }
    const cJSON *json_group = NULL;
    cJSON_ArrayForEach(json_group, json) {
      if (json_group->string == NULL) 
        continue;
      bool bLegacy = false;
      if (hueIsOwnEntertainmentGroup(json_group, pszName, pszLegacyName, &bLegacy)) {
        _DBGPRINTF(PSTR("HueHelper: HueFindOwnGroup: Own Entertainment group id '%s'%s found\n"), json_group->string, (bLegacy ? " (old name)" : ""));
        if (iOwnCount < MAX_HUE_OWN_GROUPS) {
          iOwnGroups[iOwnCount] = atoi(json_group->string);
          bOwnLegacy[iOwnCount] = bLegacy;
          // Prefer a group with the current name, else the first (lowest ID) one
          if (iKeep < 0 || (bOwnLegacy[iKeep] && !bLegacy)) 
            iKeep = iOwnCount;
          iOwnCount++;
        }
      }
    }
    cJSON_Delete(json);
  }

  if (iKeep < 0) {
    _DBGPRINTF(PSTR("HueHelper: HueFindOwnGroup: No own Entertainment group found\n"));
    return HUE_NOT_INITIALIZED;
  }

  // Remove duplicates of THIS controller only (same device ID), never other groups
  for (int i = 0; i < iOwnCount; i++) {
    if (i == iKeep) 
      continue;
    snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d"), GetBridgeIP(), GetBridgeUser(), iOwnGroups[i]);
    String payload = this->HueWebCommand(&szHueQueryUrl[0], NULL, 0, HTTP_DELETE); 
    if (payload.length() > 0 && strstr(payload.c_str(), "\"success\"") != NULL) {
      global::errprintf_P(PSTR("HueHelper: HueFindOwnGroup: Deleted duplicate Entertainment group %d\n"), iOwnGroups[i]);
    } else {
      global::errprintf_P(PSTR("HueHelper: HueFindOwnGroup: Failed to delete duplicate Entertainment group %d\n"), iOwnGroups[i]);
    }
  }

  if (pbLegacy != NULL) *pbLegacy = bOwnLegacy[iKeep];
  return iOwnGroups[iKeep];
}
// ---

// Ask the bridge who streams. Never log the owner itself, it is a user name of the bridge.
// Returns 1 if this device streams, 0 if not, -1 if the bridge gave no clear answer.
int HueHelper::HueCheckStream() {
  char szHueQueryUrl[MAX_HUE_URLSIZE];
  snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d"), GetBridgeIP(), GetBridgeUser(), m_iHueEntertainmentGroupID);
  String payload = this->HueWebCommand(&szHueQueryUrl[0], NULL, 0, HTTP_GET);
  cJSON *json = (payload.length() > 0 ? cJSON_Parse(payload.c_str()) : NULL);
  const cJSON* json_stream = (json != NULL ? cJSON_GetObjectItemCaseSensitive(json, "stream") : NULL);
  const cJSON* json_owner = cJSON_GetObjectItemCaseSensitive(json_stream, "owner");
  const cJSON* json_active = cJSON_GetObjectItemCaseSensitive(json_stream, "active");
  bool bActive = cJSON_IsTrue(json_active);
  const char* pszOwner = "nobody";
  int iResult = (cJSON_IsFalse(json_active) ? 0 : (bActive ? 1 : -1));
  if (cJSON_IsString(json_owner) && json_owner->valuestring != NULL)
  {
    bool bOwn = (strcmp(json_owner->valuestring, GetBridgeUser()) == 0);
    pszOwner = (bOwn ? "this device" : "another app");
    if (bActive && !bOwn)
      iResult = 0;
  }
  global::errprintf_P(PSTR("HueHelper: Stream of entertainment group %d: active %s, owner %s\n"),
    m_iHueEntertainmentGroupID, (bActive ? "yes" : (json_active != NULL ? "NO" : "unknown")), pszOwner);
  if (json != NULL)
    cJSON_Delete(json);
  return iResult;
}
// Log model and software of the bridge, read without a user name
void HueHelper::HueLogBridgeInfo() {
  char szHueQueryUrl[MAX_HUE_URLSIZE];
  snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/config"), GetBridgeIP());
  String payload = this->HueWebCommand(&szHueQueryUrl[0], NULL, 0, HTTP_GET);
  cJSON *json = (payload.length() > 0 ? cJSON_Parse(payload.c_str()) : NULL);
  const char* pszKeys[3] = { "modelid", "swversion", "apiversion" };
  const char* pszValues[3] = { "?", "?", "?" };
  for (int i = 0; json != NULL && i < 3; i++) {
    const cJSON* json_value = cJSON_GetObjectItemCaseSensitive(json, pszKeys[i]);
    if (cJSON_IsString(json_value) && json_value->valuestring != NULL)
      pszValues[i] = json_value->valuestring;
  }
  global::errprintf_P(PSTR("HueHelper: Bridge model %s, software %s, API %s\n"), pszValues[0], pszValues[1], pszValues[2]);
  m_nHueBridgeSoftware = strtoul(pszValues[1], NULL, 10);
  if (json != NULL)
    cJSON_Delete(json);
}

// --- API version 2 of the bridge (HTTPS)
// Hands an answer to a JSON reader instead of storing it
class HueReaderStream : public Stream {
public:
  explicit HueReaderStream(HueJsonReader* pReader) : m_pReader(pReader) {}
  size_t write(uint8_t c) override { m_pReader->Feed((char) c); return 1; }
  size_t write(const uint8_t* pbBuf, size_t stLen) override {
    for (size_t i = 0; i < stLen; i++) m_pReader->Feed((char) pbBuf[i]);
    return stLen;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
private:
  HueJsonReader* m_pReader;
};

// One request, returns the HTTP code or an error below 0
static int hueRequest2(const char* pszResource, const char* pszPutData, HueJsonReader* pReader) {
  char szUrl[MAX_HUE_URLSIZE + 64];
  snprintf_P(szUrl, sizeof(szUrl), PSTR("https://%s/clip/v2/resource/%s"), pHueHelper->GetBridgeIP(), pszResource);
  // The certificate of the bridge is not checked: the old API, used next to this one, is not encrypted at all
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setConnectTimeout(3000);
  http.setTimeout(5000);
  if (!http.begin(client, szUrl))
    return -1;
  http.addHeader("hue-application-key", pHueHelper->GetBridgeUser());
  int iCode;
  if (pszPutData != NULL) {
    http.addHeader("Content-Type", "application/json");
    iCode = http.PUT((uint8_t*) pszPutData, strlen(pszPutData));
  } else {
    iCode = http.GET();
  }
  if (iCode == HTTP_CODE_OK && pReader != NULL) {
    HueReaderStream stream(pReader);
    int iRead = http.writeToStream(&stream);
    if (iRead < 0)
      iCode = iRead;
  }
  http.end();
  return iCode;
}

struct HueStart2 {
  int iGroupID;
  const char* pszStep;
  int iCode;
  SemaphoreHandle_t hDone;
};

// Finds our area and starts it. A task of its own: a TLS handshake needs more stack than TaskHueLoop has left
static void TaskHueStart2(void* pvParameters) {
  HueStart2* pStart = (HueStart2*) pvParameters;
  {
    HueAreaReader area(pStart->iGroupID, &m_hueArea);
    pStart->pszStep = "areas";
    pStart->iCode = hueRequest2("entertainment_configuration", NULL, &area);
  }
  if (pStart->iCode == HTTP_CODE_OK && m_hueArea.bFound) {
    HueServiceReader service(&m_hueArea);
    pStart->pszStep = "lights";
    pStart->iCode = hueRequest2("entertainment", NULL, &service);
  }
  if (pStart->iCode == HTTP_CODE_OK && hueAreaMapped(&m_hueArea) > 0) {
    char szResource[32 + HUE_UUID_LENGTH];
    snprintf_P(szResource, sizeof(szResource), PSTR("entertainment_configuration/%s"), m_hueArea.szID);
    pStart->pszStep = "start";
    pStart->iCode = hueRequest2(szResource, "{\"action\":\"start\"}", NULL);
  }
  xSemaphoreGive(pStart->hDone);
  vTaskDelete(NULL);
}

// Starts the stream of our area through API version 2. Sets m_hueArea.
static bool hueStartArea2() {
  HueStart2 start = { m_iHueEntertainmentGroupID, "task", 0, xSemaphoreCreateBinary() };
  unsigned long nBegin = millis();
  memset(&m_hueArea, 0, sizeof(m_hueArea));
  if (start.hDone != NULL) {
    if (xTaskCreatePinnedToCore(&TaskHueStart2, "TaskHueStart2", HUE_START2_STACK, &start, DEFAULT_TASK_PRIORITY + 1, NULL, SYSTEM_RUNNING_CORE) == pdPASS)
      xSemaphoreTake(start.hDone, portMAX_DELAY);
    vSemaphoreDelete(start.hDone);
  }
  int iMapped = hueAreaMapped(&m_hueArea);
  bool bStarted = (start.iCode == HTTP_CODE_OK && iMapped > 0);
  global::errprintf_P(PSTR("HueHelper: API version 2: group %d %s, %d of %d channel(s) with a light, last step '%s' code %d, %lu ms\n"),
    m_iHueEntertainmentGroupID, (bStarted ? "started" : "NOT started"), iMapped, m_hueArea.iChannels, start.pszStep, start.iCode, millis() - nBegin);
  return bStarted;
}

// Packets in the version the stream was started with
static size_t huePacketBegin(uint8_t* pbBuf) {
  return (m_bHueStream2 ? hueStream2Begin(pbBuf, m_bHueStreamSequence++, &m_hueArea) : hueStreamBegin(pbBuf));
}
static size_t huePacketAddLight(uint8_t* pbBuf, size_t stLen, int iLightID, uint8_t bRed, uint8_t bGreen, uint8_t bBlue) {
  return (m_bHueStream2 ?
    hueStream2AddLight(pbBuf, stLen, &m_hueArea, iLightID, bRed, bGreen, bBlue) :
    hueStreamAddLight(pbBuf, stLen, iLightID, bRed, bGreen, bBlue));
}
// ---

bool HueHelper::HueStartDtls() {
  char szHueQueryUrl[MAX_HUE_URLSIZE]; 
  char szHuePutData[MAX_HUE_PUTSIZE]; 
  char szHueGroupName[HUE_GROUP_NAME_MAX + 1]; 
  char szHueLegacyGroupName[HUE_GROUP_NAME_MAX + 1]; 
  char szLights[MAX_HUE_MAXLIGHTIDS];
  char szIntToStr[MAX_INT_TO_STR];
  bool bGroupFound = false;
  bool bGroupLegacyName = false;

  // The bridge refused to create our group recently (e.g. group table full): do not hammer it
  if (m_tHueGroupRetryAfter != 0) {
    if ((long)(millis() - m_tHueGroupRetryAfter) < 0) 
      return false;
    m_tHueGroupRetryAfter = 0;
  }
  
  if (!m_bHueBridgeLogged) {
    m_bHueBridgeLogged = true;
    this->HueLogBridgeInfo();
  }

  // Init Hue GroupName (current and legacy naming scheme)
  snprintf_P(szHueGroupName, sizeof(szHueGroupName), PSTR("AmbiBack %s"), global::GetDeviceID() );
  snprintf_P(szHueLegacyGroupName, sizeof(szHueLegacyGroupName), PSTR("AmbiBack Group %s"), global::GetDeviceID() );
  m_iHueEntertainmentGroupID = HUE_NOT_INITIALIZED;

  // --- 1. Check the remembered group first (small response, no full group list needed)
  int iStoredGroupID = global::m_pEepromHelper->GetSettingInt(HUE_GROUP_EEPROM_KEY, HUE_NOT_INITIALIZED, false);
  if (iStoredGroupID > 0) {
    int iCheck = this->HueCheckGroup(iStoredGroupID, szHueGroupName, szHueLegacyGroupName, &bGroupLegacyName);
    if (iCheck < 0) {
      global::errprintf_P(PSTR("HueHelper: HueStartDtls: Failed to verify stored Entertainment group %d\n"), iStoredGroupID);
      return false; 
    } else if (iCheck == 1) {
      _DBGPRINTF(PSTR("HueHelper: HueStartDtls: Reusing stored Entertainment group %d\n"), iStoredGroupID);
      bGroupFound = true; 
      m_iHueEntertainmentGroupID = iStoredGroupID;
    } else {
      _DBGPRINTF(PSTR("HueHelper: HueStartDtls: Stored Entertainment group %d is gone or not ours, searching\n"), iStoredGroupID);
      this->HueSaveGroupID(HUE_NOT_INITIALIZED);
    }
  }

  // --- 2. Search all groups by name (also removes duplicates of this controller)
  if (!bGroupFound) {
    int iFoundGroupID = this->HueFindOwnGroup(szHueGroupName, szHueLegacyGroupName, &bGroupLegacyName);
    if (iFoundGroupID == HUE_GROUP_LOOKUP_FAILED) {
      // FAILED! Retry later, but never create a group without a valid lookup
      return false; 
    } else if (iFoundGroupID != HUE_NOT_INITIALIZED) {
      bGroupFound = true; 
      m_iHueEntertainmentGroupID = iFoundGroupID;
    }
  }
  // --- 

  // --- Create Light IDs string
  szLights[0] = '\0';
  szIntToStr[0] = '\0';
  int iLightsCounter = 0; 
  // Limit to 10 Hue Lamps!
  for(int i=0; i < m_hue_devices_count && iLightsCounter < 10; i++) {
    if ( GetLightState(m_hue_devices[i]) == 1) {
      _DBGPRINTF(PSTR("HueHelper: HueStartDtls: Light enabled %d/%s\n"), m_hue_device_ids[i], m_hue_devices[i]);
      size_t stLightstLen = strlen(szLights);
      if (m_hue_device_ids[i] != HUE_NOT_INITIALIZED) {
        /* Append ID to string, bounded (the IDs come from the bridge and can be long) */
        int iAdded = snprintf(szLights + stLightstLen, sizeof(szLights) - stLightstLen, "%s\"%d\"",
                              (stLightstLen > 0 ? ", " : ""), m_hue_device_ids[i]);
        if (iAdded < 0 || (size_t)iAdded >= sizeof(szLights) - stLightstLen) {
          szLights[stLightstLen] = '\0';   /* does not fit, drop this light */
          break;
        }

        /*
        snprintf_P(szLights + stLightstLen, MAX_HUE_MAXID-stLightstLen, PSTR("%s\"%d\""), 
          (stLightstLen > 0 ? ", \n" : ""), 
          m_hue_device_ids[i]);
        */

        iLightsCounter++; 
      } else {
        global::errprintf_P(PSTR("HueHelper: HueStartDtls: Light enabled %s, but Hue Bridge ID is UNKNOWN\n"), m_hue_devices[i]);
      }
    }
  }
  _DBGPRINTF(PSTR("HueHelper: HueStartDtls: Added %d light to Entertainment Group %s\n"), iLightsCounter, szHueGroupName);
  if (iLightsCounter == 0) {
    m_pszHueLastError = "No Hue light is selected for this device.";
    global::errprintf_P(PSTR("HueHelper: HueStartDtls: No Hue light selected, nothing to stream (%d lights known)\n"), m_hue_devices_count);
    m_tHueGroupRetryAfter = millis() + HUE_NO_LIGHT_RETRY_MS;
    if (m_tHueGroupRetryAfter == 0) m_tHueGroupRetryAfter = 1;
    return false;
  }
  // ---

  // --- Create / Update Entertainment Group
  int iHttpMethod = 0; 
  size_t stPostLen = 0; 
  if (bGroupFound && m_iHueEntertainmentGroupID != HUE_NOT_INITIALIZED) {
    // Create URL
    snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d"),
                                GetBridgeIP(), 
                                GetBridgeUser(), 
                                m_iHueEntertainmentGroupID);
    // Create PUT Data (rename groups that still carry the old name)
    if (bGroupLegacyName) {
      _DBGPRINTF(PSTR("HueHelper: HueStartDtls: Renaming Entertainment group %d to '%s'\n"), m_iHueEntertainmentGroupID, szHueGroupName);
      stPostLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
        PSTR( "{\n"
              "\"name\": \"%s\",\n"
              "\"lights\": [\n"
                "%s\n"
              "]\n"
              "}\n"), szHueGroupName, szLights); 
    } else {
      stPostLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
        PSTR( "{\n"
              "\"lights\": [\n"
                "%s\n"
              "]\n"
              "}\n"), szLights); 
    }
    iHttpMethod = HTTP_PUT; 
  } else {
    // Create URL
    snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups"),
                                GetBridgeIP(), 
                                GetBridgeUser() );
    // Create POST Data
    stPostLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
      PSTR( "{\n"
            "\"type\": \"Entertainment\",\n"
            "\"name\": \"%s\",\n"
            "\"lights\": [\n"
              "%s\n"
            "],\n"
            "\"class\": \"TV\"\n"
            "}\n"), szHueGroupName, szLights); 

    iHttpMethod = HTTP_POST; 
  }

  { // do BLOCK due duplicated local variables
    String payload = this->HueWebCommand(&szHueQueryUrl[0], &szHuePutData[0], stPostLen, iHttpMethod); 
    if (payload.length() == 0) {
      global::errprintf_P(PSTR("HueHelper: HueStartDtls: Failed to turn Create/Set Hue Entertainment Group '%s' \n"), szHueGroupName);
      // FAILED!
      return false; 
    }
    cJSON *json = cJSON_Parse(payload.c_str());
    cJSON *json_success = (json != NULL ? cJSON_GetObjectItemCaseSensitive(json->child, "success") : NULL);
    if (json_success != NULL) {
      if (iHttpMethod == HTTP_POST) {
        cJSON *json_id = cJSON_GetObjectItemCaseSensitive(json_success, "id");
        if (cJSON_IsString(json_id) && json_id->valuestring != NULL) {
          _DBGPRINTF(PSTR("HueHelper: HueStartDtls: Entertainment Group '%s' ADDED with ID '%s'\n"), szHueGroupName, json_id->valuestring);
          // Set Entertainment GroupID
          m_iHueEntertainmentGroupID = atoi(json_id->valuestring);   
        }
      } else {
        _DBGPRINTF(PSTR("HueHelper: HueStartDtls: Entertainment Group %d UPDATED\n"), m_iHueEntertainmentGroupID);
      }
    } else {
      const char* pszErrDesc = "";
      int iErrType = (json != NULL ? hueGetErrorType(json, &pszErrDesc) : 0);
      if (iHttpMethod == HTTP_POST && 
          (iErrType == 301 || iErrType == 11 || strstr(pszErrDesc, "full") != NULL || strstr(pszErrDesc, "resources") != NULL)) {
        // Bridge supports at most 20 entertainment areas
        m_pszHueLastError = "Hue bridge has no free entertainment area (max. 20). Delete unused areas in the Hue app.";
        m_tHueGroupRetryAfter = millis() + HUE_GROUP_RETRY_FULL_MS;
        if (m_tHueGroupRetryAfter == 0) m_tHueGroupRetryAfter = 1;
        global::errprintf_P(PSTR("HueHelper: HueStartDtls: Cannot create Entertainment group '%s': Hue bridge has no free entertainment area (max. 20, error %d: %s). Delete unused areas in the Hue app. Retry in %d s\n"), 
          szHueGroupName, iErrType, pszErrDesc, HUE_GROUP_RETRY_FULL_MS / 1000);
      } else {
        m_pszHueLastError = "Failed to create or update the Hue entertainment area.";
        global::errprintf_P(PSTR("HueHelper: HueStartDtls: Entertainment Group %s FAILED (error %d: %s)\n"), 
          (iHttpMethod == HTTP_POST ? "ADD" : "UPDATE"), iErrType, pszErrDesc);
        if (iHttpMethod == HTTP_PUT) {
          // Group may have been removed meanwhile: search again on the next try
          this->HueSaveGroupID(HUE_NOT_INITIALIZED);
        }
      }
      m_iHueEntertainmentGroupID = HUE_NOT_INITIALIZED;
    }
    if (json != NULL) 
      cJSON_Delete(json);

    if (m_iHueEntertainmentGroupID == HUE_NOT_INITIALIZED) {
      // FAILED! (an unparsable POST answer is fine too: the next try finds the group by name)
      return false; 
    }
    // Remember the group so it is reused on the next start
    this->HueSaveGroupID(m_iHueEntertainmentGroupID);
  }
  // ---

  // --- Set Group ACTION
  // The color loop is a signal: lamps that keep running through the colors get no stream data
  // Get Groups URL
  snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d/action"),
                              GetBridgeIP(), 
                              GetBridgeUser(),
                              m_iHueEntertainmentGroupID);
  // Create PUT Data
  stPostLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
    PSTR( "{\n"
          "\"on\": true,"
          "\"hue\": 2000,"
          "\"effect\": \"colorloop\""
          "}\n")); 
                              
  { // Use Block due duplicated local vars                
    String payload = this->HueWebCommand(&szHueQueryUrl[0], &szHuePutData[0], stPostLen, HTTP_PUT); 
    if (payload.length() > 0) {
      // Parse JSON
      cJSON *json = cJSON_Parse(payload.c_str());
      if (json != NULL) {
        // Loop through devices
        cJSON *json_success = cJSON_GetObjectItemCaseSensitive(json->child, "success");
        if (json_success != NULL) {
          _DBGPRINTF(PSTR("HueHelper: HueStartDtls: SUCCESSFULLY set Action to Entertainment groups with Status: %s\n"), (json_success->string != NULL ? json_success->string : "NULL"));
        } else {
          global::errprintf_P(PSTR("HueHelper: HueStartDtls: FAILED to set Action to Entertainment group response: %s\n"), payload.c_str());
        }
        // Free JSON
        cJSON_Delete(json);
      } else {
        global::errprintf_P(PSTR("HueHelper: HueStartDtls: FAILED to set Action to Entertainment group #1\n") );
      }
    } else {
      global::errprintf_P(PSTR("HueHelper: HueStartDtls: FAILED to set Action to Entertainment group #2\n") );
  
      // FAILED!
      return false; 
    }
  }
  // --- 
  
  // --- Start through API version 2, unless the bridge has older software. After repeated failures
  // the old way is tried in between (e.g. too little memory for HTTPS)
  m_bHueStream2 = false;
  if (m_nHueBridgeSoftware == 0 || m_nHueBridgeSoftware >= HUE_BRIDGE_API2_SOFTWARE) {
    if (hueStartArea2()) {
      m_bHueStream2 = true;
      m_nHueStart2Fails = 0;
    } else if (++m_nHueStart2Fails < HUE_START2_TRIES) {
      m_pszHueLastError = "Hue bridge did not start the entertainment area (API version 2).";
      return false;
    } else {
      m_nHueStart2Fails = 0;
      global::errprintf_P(PSTR("HueHelper: API version 2 failed %d times in a row, using version 1\n"), HUE_START2_TRIES);
    }
  }
  // ---

  // --- Set enable streaming FLAG (API version 1)
  // Create URL
  snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d"),
                              GetBridgeIP(), 
                              GetBridgeUser(), 
                              m_iHueEntertainmentGroupID);
  // Create PUT Data
  size_t stPutLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, PSTR( "{\"stream\":{\"active\":true}}" )); 

  if (!m_bHueStream2) {
    String payload = this->HueWebCommand(&szHueQueryUrl[0], &szHuePutData[0], stPutLen, HTTP_PUT); 
    cJSON *json = (payload.length() > 0 ? cJSON_Parse(payload.c_str()) : NULL);
    const char* pszErrDesc = "no valid answer";
    int iErrType = (json != NULL ? hueGetErrorType(json, &pszErrDesc) : -1);
    bool bActivated = (cJSON_IsArray(json) && cJSON_GetObjectItemCaseSensitive(json->child, "success") != NULL);
    if (bActivated) {
      global::errprintf_P(PSTR("HueHelper: Activation of entertainment group %d accepted, %d light(s)\n"), m_iHueEntertainmentGroupID, iLightsCounter);
    } else {
      // Error 1 (unauthorized user) here while other requests work: the user was paired without a client key
      m_pszHueLastError = (iErrType == 1 ?
        "Hue bridge does not allow Entertainment for this pairing. Pair the bridge again." :
        "Hue bridge refused to start Entertainment streaming.");
      global::errprintf_P(PSTR("HueHelper: Activation of entertainment group %d REFUSED (error %d: %s)\n"), m_iHueEntertainmentGroupID, iErrType, pszErrDesc);
    }
    if (json != NULL)
      cJSON_Delete(json);
    if (!bActivated) {
      // FAILED!
      return false;
    }
  }
  this->HueCheckStream();

  // Init Secure Client for DTLS Streaming
  this->InitSecureClient(); 

  // Set DTLS Prepared State 
  this->SetHueDtlsPrepared(true); 

  // Init Light States!
  this->HueInitHueLightStatesDtls(); 

  // Successfully enabled DTLS Streaming, m_pszHueLastError is cleared after the handshake
  return true; 
}
void HueHelper::HueStopDtls() {
  char szHueQueryUrl[MAX_HUE_URLSIZE]; 
  char szHuePutData[MAX_HUE_PUTSIZE]; 

  if (WiFi.isConnected() == false) {
    global::errprintf_P(PSTR("HueHelper: HueStopDtls: Wifi Not Connected - SKIP HTTP Stuff\n"));
  } else {
  
  if (pHueHelper->GetHueDtlsPrepared() && pHueHelper->GetHueDtlsConnected()) {
    // Helper variables for DTLS Packet
    byte bufPacket[HUE_STREAM2_MAX_LENGTH]; 
    size_t bufLen = huePacketBegin(bufPacket);
  
    // Append Lights to DTLS Packet
    for(int i=0; i < m_hue_devices_count; i++) {
      // int iCurrentLightState = GetLightState(m_hue_devices[i]);
      if ( m_hue_device_state[i] /*iCurrentLightState */ == 1 ) {
        bufLen = huePacketAddLight(bufPacket, bufLen, m_hue_device_ids[i], 0, 0, 0);
      }
      // Set lightState to OFF!
      m_hue_device_state[i] = 0; 
    }

    _DBGPRINTF(PSTR("HueHelper: HueStopDtls: Send ZERO Color to Hue Bridge FIRST\n"));
  
    // Finally send to client
    pHueHelper->SendToSecureClient(bufPacket, bufLen);
  } else {
    _DBGPRINTF(PSTR("HueHelper: HueStopDtls: not connected anymore, disable streaming flag\n"));
  }

  // --- Disable streaming FLAG 
  // Create URL
  snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d"),
                              GetBridgeIP(), 
                              GetBridgeUser(), 
                              m_iHueEntertainmentGroupID);
  // Create PUT Data
  size_t stPutLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, PSTR( "{\"stream\":{\"active\":false}}" )); 

  {
    String payload = this->HueWebCommand(&szHueQueryUrl[0], &szHuePutData[0], stPutLen, HTTP_PUT); 
    if (payload.length() > 0) {
      // Parse JSON
      cJSON *json = cJSON_Parse(payload.c_str());
      if (json != NULL) {
        // Loop through devices
        cJSON *json_success = cJSON_GetObjectItemCaseSensitive(json->child, "success");
        if (json_success != NULL) {
          _DBGPRINTF(PSTR("HueHelper: HueStopDtls: SUCCESSFULLY send disable streaming flag: %s\n"), (json_success->string != NULL ? json_success->string : "NULL"));
        } else {
          global::errprintf_P(PSTR("HueHelper: HueStopDtls: FAILED disable streaming flag: %s\n"), payload.c_str());
        }
        // Free JSON
        cJSON_Delete(json);
      } else {
        global::errprintf_P(PSTR("HueHelper: HueStopDtls: FAILED disable streaming flag #1\n") );
      }
    } else {
      global::errprintf_P(PSTR("HueHelper: HueStopDtls: FAILED disable streaming flag #2\n"));
    }
  }
  // ---

  }

  // End DTLS Stream 
    // Set DTLS Connect State 
  if (this->GetHueDtlsConnected()) {
    _DBGPRINTF(PSTR("HueHelper: HueStopDtls: DisconnectSecureClient\n"));
    this->DisconnectSecureClient();
  }

  // Set DTLS Prepared State
  this->SetHueDtlsPrepared(false);

  if (WiFi.isConnected()) {
  
    // --- Disable Group ACTION
    // Get Groups URL
    snprintf_P(szHueQueryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/groups/%d/action"),
                                GetBridgeIP(), 
                                GetBridgeUser(),
                                m_iHueEntertainmentGroupID);
    // Create PUT Data
    size_t stPostLen = snprintf_P(szHuePutData, MAX_HUE_PUTSIZE, 
      PSTR( "{\n"
            "\"on\": false,"
            "\"effect\": \"none\""
            "}\n")); 
                                
    { // Use Block due duplicated local vars                
      String payload = this->HueWebCommand(&szHueQueryUrl[0], &szHuePutData[0], stPostLen, HTTP_PUT); 
      if (payload.length() > 0) {
        // Parse JSON
        cJSON *json = cJSON_Parse(payload.c_str());
        if (json != NULL) {
          // Loop through devices
          cJSON *json_success = cJSON_GetObjectItemCaseSensitive(json->child, "success");
          if (json_success != NULL) {
            _DBGPRINTF(PSTR("HueHelper: HueStopDtls: SUCCESSFULLY set Action of Entertainment group to OFF with Status: %s\n"), (json_success->string != NULL ? json_success->string : "NULL"));
          } else {
            global::errprintf_P(PSTR("HueHelper: HueStopDtls: FAILED to set Action of Entertainment group to OFF with response: %s\n"), payload.c_str());
          }
          // Free JSON
          cJSON_Delete(json);
        } else {
          global::errprintf_P(PSTR("HueHelper: HueStopDtls: FAILED to set Action to Entertainment group to OFF #1\n") );
        }
      } else {
        global::errprintf_P(PSTR("HueHelper: HueStopDtls: FAILED to set Action to Entertainment group to OFF #2\n") );
      }
    }
    // --- 
  }
}
void HueHelper::HueInitHueLightStatesDtls() {
  for(int i=0; i < m_hue_devices_count; i++) {
    m_hue_device_state[i] = GetLightState(m_hue_devices[i]);
    /*
    // Only disable configure lights
    if (m_hue_device_state[i] == 0) {
      _DBGPRINTF(PSTR("HueHelper: HueInitHueLightStatesDtls: Disable Light %s\n"), m_hue_devices[i]);
      pHueHelper->HueLightOff(i); 
    }
    */
  }
}

void TaskHueLoop(void * pvParameters) {
  String strResult; 
  char* pszHueBridgeIP = pHueHelper->GetBridgeIP() ; 
  char* pszHueBridgeUser = pHueHelper->GetBridgeUser() ; 
  _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: ENTER\n"));

  do {
    // Task is running!
    pHueHelper->SetTaskRunning(true);

    if ( pHueHelper->GetTaskMode() == HUE_TASK_MODE_INIT) {
      _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: HUE_TASK_MODE_INIT\n"));
      bool bAbort = false; 

// TODO: CHECK API LEVEL 
// Verify that the bridge has API version 1.22 or higher (check “apiversion” in the returned parameter when performing a GET on http://<ip-address>/api/config )

      // Do the work
      if (  pszHueBridgeIP != NULL && 
            pszHueBridgeUser != NULL && 
            *pszHueBridgeIP != '\0' && 
            *pszHueBridgeUser != '\0' && 
            pHueHelper->GetSupport() == 1
          ) {

        char szHueQuryUrl[MAX_HUE_URLSIZE]; 
        size_t stLen = snprintf_P(szHueQuryUrl, MAX_HUE_URLSIZE, PSTR("http://%s/api/%s/lights"),
                                    pszHueBridgeIP, 
                                    pszHueBridgeUser);

        String payload = pHueHelper->HueWebCommand(&szHueQuryUrl[0], NULL, 0, HTTP_GET); 
        if (payload.length() > 0) {
          _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: HUE_TASK_MODE_INIT SUCCESSFULLY received hue lights!\n"));

          // Use direct string parsing, save memory!
          char* pszBegin = (char*) payload.c_str(); // Skip first opening braket
          char* pszWorker = (char*) payload.c_str();
          const char* pszSearch = "\"swversion\"";      // Search string
          char* pszEnd = (char*) payload.c_str() + payload.length();   /* the terminating zero */
          char  szResult[MAX_HUE_MAXNAME];        // Result string
          size_t stLenPayload = payload.length(); // length of string to be searched
          size_t stLenSearch = strlen(pszSearch); // length of word to be searched
          size_t stLenWorker = 0;                 // length of partitonal string to be searched

          _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: HUE_TASK_MODE_INIT Received lights string (%d), FreeMEM: %dKB, do char based search\n"), stLenPayload, ESP.getFreeHeap() / 1024);
          // reset devices count
          m_hue_devices_count = 0; 

          while ((pszWorker = strstr(pszWorker, pszSearch)) != NULL) {
            // Found UniqueID string, copy search for beginning ID
            pszWorker += stLenSearch; // Move ahead of search str
            
            // Try to parse unique ID from string by search for next occurrence of the double quote 
            while (*pszWorker) {
              if (*pszWorker == '}') {
                pszWorker++; // Found Closing braket ID, next char
                stLenWorker = pszWorker - pszBegin;
                /* Last light: the chunk already ends with the closing braket. Never write at
                   or past pszEnd (the terminator, or past the String's buffer) */
                bool bLastChunk = (pszWorker + 1 >= pszEnd);
                if (!bLastChunk) {
                  *pszWorker = '}'; //close braket
                  *(pszWorker+1) = '\0'; //Terminate at this position
                }

                // Parse JSON
                cJSON *json = cJSON_Parse((const char*)pszBegin);
                if (json != NULL) {
                  const cJSON *json_light = NULL;
                  int iID = HUE_NOT_INITIALIZED; 
                  
                  _DBGPRINTF_ULTRA( PSTR("HueHelper: TaskHueLoop: HUE_TASK_MODE_INIT Found valid JSON TREE: '%s ...'\n"), pszBegin /*json_print*/ ); 

                  // Loop through devices
                  cJSON_ArrayForEach(json_light, json) {
                    /* One chunk can hold several lights: check the limit before every write */
                    if (m_hue_devices_count >= MAX_HUE_DEVICES)
                      break;
                    
                    // Get Hue device ID from ROOT
                    if (json_light->string != NULL)
                      iID = atoi(json_light->string);

                    cJSON *json_name = cJSON_GetObjectItemCaseSensitive(json_light, "name");
                    cJSON *json_uniqueid = cJSON_GetObjectItemCaseSensitive(json_light, "uniqueid");
                
                    if (cJSON_IsString(json_uniqueid) && json_uniqueid->valuestring != NULL && iID >= 0) {
                      _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: HUE_TASK_MODE_INIT Found Hue Device '%s' with ID '%d', Unqiue ID '%s' \n"),
                        (cJSON_IsString(json_name) && json_name->valuestring != NULL ? json_name->valuestring : "?"), iID, json_uniqueid->valuestring);
                
                      // add to deteced hue devices
                      size_t stLen = strlen(json_uniqueid->valuestring); 
                      snprintf_P(m_hue_devices[m_hue_devices_count], MAX_HUE_MAXID, PSTR("%s"),
                        (stLen <= 10 ? json_uniqueid->valuestring : json_uniqueid->valuestring + strlen(json_uniqueid->valuestring) - 10)
                      );
                      
                      // Internal HUE Number starts with 1, init variables
                      m_hue_device_ids[m_hue_devices_count] = iID; // m_hue_devices_count+1;  
                      m_hue_device_state[m_hue_devices_count] = 0;  
                      
                      // Increment Hue Number
                      m_hue_devices_count++; 
                    } else {
                      global::errprintf_P(PSTR("HueHelper: TaskHueLoop: JSON PARSE LIGHT NODE FAILED for ID '%d'\n"), iID);
                    }
                  }
                
                  // Free JSON
                  cJSON_Delete(json); 
                } else {
                  global::errprintf_P(PSTR("HueHelper: TaskHueLoop: JSON PARSE FAILED at %d\n"), pszBegin - payload.c_str() );
                
                  // Connect was unsuccessfull!
                  pHueHelper->SetHueConnected(false); 

                  // Abort further processing
                  bAbort = true; 

                  break; 
                }
                
                if (bLastChunk) {
                  /* Done: the outer strstr finds nothing more */
                  pszWorker = pszEnd;
                  pszBegin = pszEnd;
                  break;
                }
*pszWorker  = '{'; //open braket
*(pszWorker+1)= '"'; // FIX JSON Begin

                // Set new Begin Pointer
                pszBegin = pszWorker; 
    
                // Break the sub while loop
                break; 
              } else {
                // Go to next char
                pszWorker++; 
              }
            }

            // Check if LIMIT is reached!
            if (m_hue_devices_count >= MAX_HUE_DEVICES) {
              _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: HUE_TASK_MODE_INIT MAX(%d) HUE DEVICES REACHED , can not add more devices\n"), m_hue_devices_count);
              break; 
            }
          }

          if (bAbort == false) {
            // Connect was successfull!
            pHueHelper->SetHueConnected(true); 
  
            if (global::m_pLedHelper->GetLedMode() != LED_MODE_OFF) {
              // Continue to run TASK with LOOP Mode
              pHueHelper->SetTaskMode(HUE_TASK_MODE_LOOP); 
            }
          }
        } else {
          global::errprintf_P(PSTR("HueHelper: TaskHueLoop: FAILED to receive hue lights!\n"));
  
          // Connect was unsuccessfull!
          pHueHelper->SetHueConnected(false); 
        }
      } else {
        _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: HueIP/HueUser is NULL, or HueSupport disabled - nothing we can do...\n"));
  
        // Connect was unsuccessfull!
        pHueHelper->SetHueConnected(false); 
      }
      if (!pHueHelper->GetHueConnected()) {
        // Remove HTTP Helper from memory
        for(int i=0; i < MAX_HUE_HTTPHELPERS; i++)
          pHueHelper->DeInitHttpHelper(i); 
      }

      if (pHueHelper->GetTaskMode() != HUE_TASK_MODE_LOOP) {
        // Suspend ourselves.
        _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: Suspend TASK after HUE_TASK_MODE_INIT - handle %d \n"), handleTaskHueLoop);
        pHueHelper->SetTaskRunning(false);
        
        vTaskSuspend(handleTaskHueLoop);

        // Break Loop and start from top
        continue;
      }
    } 

    if ( pHueHelper->GetTaskMode() == HUE_TASK_MODE_LOOP) {
      // Do the work only if Hue Bridge and User are valid
      if (pszHueBridgeIP != NULL && 
          pszHueBridgeUser != NULL && 
          *pszHueBridgeIP != '\0' && 
          *pszHueBridgeUser != '\0'
          ) {

        // Reset Timer check helpers
        m_nHueTimeStart = 0;
        m_nHueTimeFPSCheck = millis() + 1000;
        m_nHueTimeDebug1 = 0;
        m_nHueTimeDebug2 = 0;
        m_nHueTimeFinish = 0;
        long nExtraSleep = 0;
        m_nHuePrepareFails = 0;  // fresh start of the loop: first attempt at once

        // Helper variables for DTLS Packet
        byte bufPacket[HUE_STREAM2_MAX_LENGTH]; 
        size_t bufLen = HUE_STREAM_HEADER_LENGTH;

        // Enter processing loop
        do {
          int iCurrenFrameLength = (!global::GetFirmwareRunning() ? (pHueHelper->GetHueUseDtls() ? pHueHelper->GetFrameLengthDtls() : m_nFrameLength) : 200 /* 5 FPS while OTA update */);
          int iLightsUpdated = 0; 

          if (  WiFi.isConnected() && 
                global::m_pLedHelper->GetLedMode() != LED_MODE_OFF && 
                pHueHelper->GetSupport() == 1 ) {
            // Handle DTLS Stuff
            if (pHueHelper->GetHueUseDtls()) {
              /* tell Hue Bridge that we are going to do DTLS */
              if (!pHueHelper->GetHueDtlsPrepared()) {
                // Wait before the next attempt after a refused activation, but keep the loop responsive
                if (m_nHuePrepareFails > 0 && (long)(millis() - m_tHuePrepareNext) < 0) {
                  _taskDelay(200);
                  continue;
                }
                // Disable fucking Watchdog!
                global::DisableSysCoreWatchDog();

                // Start prepared DTLS Streaming
                if (!pHueHelper->HueStartDtls()){
                  // Abort LOOP if DTLS not prepared, back off 1, 2, 4, 8, 16, 30 s
                  if (m_nHuePrepareFails < 6)
                    m_nHuePrepareFails++;
                  unsigned long nWaitMs = (m_nHuePrepareFails >= 6 ? 30000UL : (1000UL << (m_nHuePrepareFails - 1)));
                  m_tHuePrepareNext = millis() + nWaitMs;
                  global::errprintf_P(PSTR("HueHelper: TaskHueLoop: DTLS Prepare failed (%d in a row), next try in %lu s\n"), m_nHuePrepareFails, nWaitMs / 1000);
                  _taskDelay(200);
                  // Enable fucking Watchdog!
                  global::EnableSysCoreWatchDog(); 
                  continue;  
                }
                // Enable fucking Watchdog!
                global::EnableSysCoreWatchDog(); 
                m_nHuePrepareFails = 0;
                _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: DTLS Prepare DONE ...\n"));
# if defined(ESP32_DEBUG_FREEMEM)
                global::printEspMemUsage("HueHelper", "TaskHueLoop"); 
# endif
                
/*              } else {
                _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: DTLS Prepare already prepared ...\n"));*/
              }
  
              /* perform handshake stuff for DTLS */
              if (!pHueHelper->GetHueDtlsConnected()) {
                // Disable fucking Watchdog!
                global::DisableSysCoreWatchDog();
                
                // Start DTLS Handshake!
                if (!pHueHelper->ConnectSecureClient()){
                  // Stop DTLS
                  pHueHelper->HueStopDtls();
                  // Abort LOOP if DTLS not connected
                  global::errprintf_P(PSTR("HueHelper: TaskHueLoop: DTLS ConnectSecureClient failed, try again next LOOP ...\n"));
                  // The bridge needs a moment to end the stream before it can be started again
                  if (m_nHueConnectFails < 10)
                    m_nHueConnectFails++;
                  _taskDelay(1000 * m_nHueConnectFails);
                  // Enable fucking Watchdog!
                  global::EnableSysCoreWatchDog(); 
                  continue;  
                }
                // Enable fucking Watchdog!
                global::EnableSysCoreWatchDog(); 
                _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: DTLS ConnectSecureClient DONE ...\n"));
                m_nHueConnectFails = 0;
# if defined(ESP32_DEBUG_FREEMEM)
                global::printEspMemUsage("HueHelper", "TaskHueLoop"); 
# endif

                // --- Cache Configs after successfull connect!
                for(int n=0; n < m_hue_devices_count; n++) {
                  m_hue_device_var_enabled[n] = pHueHelper->GetLightState(m_hue_devices[n]);
                  if ( m_hue_device_var_enabled[n] == 1 ) {
                    pHueHelper->HueLoadLightConfig(n);
                  }
                }
                // --- 
              }
            }

            if ( pHueHelper->getNewLedData() || pHueHelper->GetHueUseDtls() /*always on Dtls*/ ) {
              // Count time now!
              m_nHueTimeStart = millis();
              
              // Set NewLedData to FALSE !
              pHueHelper->setNewLedData(false);
  
              // Reload settings of all lights if one has changed
              if (pHueHelper->getUpdateHueConfig()) {
                pHueHelper->setUpdateHueConfig(false);
                for(int i=0; i < m_hue_devices_count; i++)
                  pHueHelper->HueLoadLightConfig(i);
              }

              if (pHueHelper->GetHueUseDtls()) {
                bufLen = huePacketBegin(bufPacket);

                // A bridge that closed the session silently (restart, other app) is only noticed this way
                if ((long)(millis() - m_tHueStreamCheck) >= 0) {
                  m_tHueStreamCheck = millis() + HUE_STREAM_CHECK_MS;
                  if (pHueHelper->HueCheckStream() == 0) {
                    global::errprintf_P(PSTR("HueHelper: TaskHueLoop: the bridge does not stream our data any more, starting again ...\n"));
                    pHueHelper->DisconnectSecureClient();
                    pHueHelper->SetHueDtlsPrepared(false);
                    _taskDelay(1000);
                    continue;
                  }
                }

                // Calc Debug Time
                m_nHueTimeDebug1 = millis() - m_nHueTimeStart; 

                // Append Lights to DTLS Packet
                int iLightChanged = -1; 
                for(int i=0; i < m_hue_devices_count; i++) {
                  m_hue_device_var_enabled[i] = (m_nHueTimeFPSCheck == 0 || millis() > m_nHueTimeFPSCheck ? pHueHelper->GetLightState(m_hue_devices[i]) : m_hue_device_var_enabled[i] );
                  if (m_hue_device_state[i] != m_hue_device_var_enabled[i] ) {
                    iLightChanged = i; 
                    break; 
                  }
                  
                  // Continue with packet
                  if ( m_hue_device_var_enabled[i] == 1 ) {
                    // Calc Final RGB Color
                    RgbColor finalRgbColor = pHueHelper->HueLightCalcColor(i);
                    bufLen = huePacketAddLight(bufPacket, bufLen, m_hue_device_ids[i],
                      finalRgbColor.r, finalRgbColor.g, finalRgbColor.b);

                    iLightsUpdated++;

                    // --- Perform other tasks 
                    _taskYIELD(); 
                    // --- 
                  }
                }

                m_nHueTimeDebug2 = millis() - m_nHueTimeStart; // Calc Debug Time

                // Finally send to client
                pHueHelper->SendToSecureClient(bufPacket, bufLen);

                // --- Perform other tasks 
                _taskYIELD(); 
                // --- 

                if (iLightChanged >= 0) {
                  _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: Hue LightState %d changed, Restarting DTLS ...\n"), iLightChanged);
                  
                  // ReStart prepared DTLS Streaming | LightState is fixed there!
                  pHueHelper->HueStopDtls(); 
                  continue;
                }
              } else {
                // --- WAIT if LED Update is in process!
                while( global::m_pLedHelper->GetShowLedActive() ) {
                  _taskDelay(1);
                }
                // ---
                
                // Slow HTTP Mode 
                for(int i=0; i < m_hue_devices_count; i++) {
                  if ( pHueHelper->GetLightState(m_hue_devices[i]) == 1) {
                    if (m_hue_device_state[i] == 0) {
                      _DBGPRINTF(PSTR("HueHelper: TaskHueCode: Enable Light %s\n"), m_hue_devices[i]);
                      pHueHelper->HueLightOn(i); 
                    }
                    // Set Hue Color
                    m_nHueTimeDebug1 = millis() - m_nHueTimeStart; // Calc Debug Time
                    pHueHelper->HueLightSetColor(i); 
                    m_nHueTimeDebug2 = millis() - m_nHueTimeStart; // Calc Debug Time
                    iLightsUpdated++; 
                  } else {
                    if (m_hue_device_state[i] == 1) {
                      _DBGPRINTF(PSTR("HueHelper: TaskHueCode: Disable Light %s\n"), m_hue_devices[i]);
                      pHueHelper->HueLightOff(i); 
                    }
                  }
                }
              }
  
              // Calc Processed time
              m_nHueTimeFinish = millis() - m_nHueTimeStart;

              if (iLightsUpdated > 0) {
                // Increment Framecounter
                pHueHelper->IncrementCurrentFramesCtr(); 

                  // Calc extra Sleep time    
                nExtraSleep = iCurrenFrameLength - m_nHueTimeFinish;

                /* Output in ULTRA Debug, or every second only! */
                if (m_nHueTimeFPSCheck == 0 || millis() > m_nHueTimeFPSCheck ) {
                  pHueHelper->SetCurrentFps(pHueHelper->GetCurrentFramesCtr()); 
                  pHueHelper->SetCurrentFpsSkip(pHueHelper->GetCurrentFramesSkipCtr()); 

                  _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: PROCESSED in %d/%d/%d ms, Lights Updated %d, Fps %d, Skip %d, CurrenFrameLength %d, ExtraSleep %d ms\n"), 
                      m_nHueTimeDebug1, 
                      m_nHueTimeDebug2, 
                      m_nHueTimeFinish, 
                      iLightsUpdated, 
                      pHueHelper->GetCurrentFps(), 
                      pHueHelper->GetCurrentFpsSkip(), 
                      iCurrenFrameLength, 
                      nExtraSleep);

                  // Reset back to 0
                  pHueHelper->SetCurrentFramesCtr(0); 
                  pHueHelper->SetCurrentFramesSkipCtr(0); 
                  m_nHueTimeFPSCheck = millis() + 1000;
                }
                
                /* Sleep only if necessary */
                if (  m_nHueTimeFinish < iCurrenFrameLength &&
                      nExtraSleep > 0 ) {
                  _taskDelay(nExtraSleep);
                } else if (nExtraSleep < 0) {
                  // SKIP FRAME!
                  nExtraSleep = iCurrenFrameLength + nExtraSleep; 
                  if (nExtraSleep > 0) {
                    // _DBGPRINTF_ULTRA(PSTR("HueHelper: TaskHueLoop: SKIP FRAME %d/%d\n"), iCurrenFrameLength - m_nHueTimeFinish, nExtraSleep);
                    _taskDelay(nExtraSleep);
                  } else {
                    _DBGPRINTF_ULTRA(PSTR("HueHelper: TaskHueLoop: SKIP MORE THAN ONE FRAME %d\n"), nExtraSleep);
                  }
                  pHueHelper->IncrementCurrentFramesSkipCtr(); 
                }
              } else {
                 _DBGPRINTF_ULTRA(PSTR("HueHelper: TaskHueLoop: NO LIGHTS UPDATED, sleep for a while ...\n"));
                _taskDelay(1000);
              }
            } else {
              _DBGPRINTF_ULTRA(PSTR("HueHelper: TaskHueLoop: NO LED DATA...\n"));
              _taskDelay(iCurrenFrameLength);
              continue; 
            }
          } else {
            _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: LEDMode %d, HueSupport %s, WiFi Connected %s\n"), 
              global::m_pLedHelper->GetLedMode(),
              (pHueHelper->GetSupport() == 1 ? "ENABLED" : "DISABLED"),
              (WiFi.isConnected() ? "YES" : "NO"));

            if (pHueHelper->GetHueUseDtls() && pHueHelper->GetHueDtlsConnected()) {
              // Stop DTLS
              pHueHelper->HueStopDtls(); 
            } else {
              for(int i=0; i < m_hue_devices_count; i++) {
                if ( pHueHelper->GetLightState(m_hue_devices[i]) == 1) {
                  if (m_hue_device_state[i] == 1) {
                    _DBGPRINTF(PSTR("HueHelper: TaskHueCode: Disable Light  %s\n"), m_hue_devices[i]);
                    pHueHelper->HueLightOff(i); 
                  }
                } 
              }
            }
            
            break; 
          }
        } while(true);

        // Stop DTLS
        if (pHueHelper->GetHueUseDtls() && pHueHelper->GetHueDtlsConnected()) {
          pHueHelper->HueStopDtls();
        }
                  
      } else {
        _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: HueIP or HueUser is NULL, nothing we can do...\n"));
        // break;
      }
  
      // Remove HTTP Helper from memory
      for(int i=0; i < MAX_HUE_HTTPHELPERS; i++)
        pHueHelper->DeInitHttpHelper(i); 
    }

    if (pHueHelper->GetTaskMode() != HUE_TASK_MODE_INIT) {
      // Suspend ourselves.
      _DBGPRINTF(PSTR("HueHelper: TaskHueLoop: Suspend TASK after HUE_TASK_MODE_LOOP - handle %d \n"), handleTaskHueLoop);
      pHueHelper->SetTaskRunning(false);
      vTaskSuspend(NULL);

      // Break Loop and start from top
      continue; 
    }

    // --- Perform other tasks 
    _taskYIELD(); 
    // --- 
  } while(true);

  global::errprintf_P(PSTR("HueHelper: TaskHueLoop: EXIT\n"));    
}


// --- Color Convert helpers
RgbColor HsvToRgb(HsvColor hsv)
{
    RgbColor rgb;
    unsigned char region, remainder, p, q, t;

    if (hsv.s == 0)
    {
        rgb.r = hsv.v;
        rgb.g = hsv.v;
        rgb.b = hsv.v;
        return rgb;
    }

    region = hsv.h / 43;
    remainder = (hsv.h - (region * 43)) * 6; 

    p = (hsv.v * (255 - hsv.s)) >> 8;
    q = (hsv.v * (255 - ((hsv.s * remainder) >> 8))) >> 8;
    t = (hsv.v * (255 - ((hsv.s * (255 - remainder)) >> 8))) >> 8;

    switch (region)
    {
        case 0:
            rgb.r = hsv.v; rgb.g = t; rgb.b = p;
            break;
        case 1:
            rgb.r = q; rgb.g = hsv.v; rgb.b = p;
            break;
        case 2:
            rgb.r = p; rgb.g = hsv.v; rgb.b = t;
            break;
        case 3:
            rgb.r = p; rgb.g = q; rgb.b = hsv.v;
            break;
        case 4:
            rgb.r = t; rgb.g = p; rgb.b = hsv.v;
            break;
        default:
            rgb.r = hsv.v; rgb.g = p; rgb.b = q;
            break;
    }

    return rgb;
}
HsvColor RgbToHsv(RgbColor rgb)
{
    HsvColor hsv;
    unsigned char rgbMin, rgbMax;

    rgbMin = rgb.r < rgb.g ? (rgb.r < rgb.b ? rgb.r : rgb.b) : (rgb.g < rgb.b ? rgb.g : rgb.b);
    rgbMax = rgb.r > rgb.g ? (rgb.r > rgb.b ? rgb.r : rgb.b) : (rgb.g > rgb.b ? rgb.g : rgb.b);

    hsv.v = rgbMax;
    if (hsv.v == 0)
    {
        hsv.h = 0;
        hsv.s = 0;
        return hsv;
    }

    hsv.s = 255 * long(rgbMax - rgbMin) / hsv.v;
    if (hsv.s == 0)
    {
        hsv.h = 0;
        return hsv;
    }

    if (rgbMax == rgb.r)
        hsv.h = 0 + 43 * (rgb.g - rgb.b) / (rgbMax - rgbMin);
    else if (rgbMax == rgb.g)
        hsv.h = 85 + 43 * (rgb.b - rgb.r) / (rgbMax - rgbMin);
    else
        hsv.h = 171 + 43 * (rgb.r - rgb.g) / (rgbMax - rgbMin);

    return hsv;
}
// ---

#endif
