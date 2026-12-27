// Include all needed files
#include "globalincludes.h"

#ifdef ENABLE_GOVEE
#include "goveehelper.h"
#include <errno.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <lwip/sockets.h>

/* Buffers of the task */
struct GoveeWork {
  int iSocket;
  GoveeBuffers buf;
  GoveeConfig config[GOVEE_MAX_LIGHTS];
  bool bTest[GOVEE_MAX_LIGHTS];
  LampFrame frame;
  uint32_t uFrameSeq, uFrameTime;
  char rx[513];
  /* Search */
  char szSearchIp[GOVEE_IP_MAX];
  uint32_t uSearchStart;
  int iSearchSent;
  bool bAutoSearched;
};

static bool goveeSendTo(int iSocket, const char* pszIp, uint16_t uPort, const char* pData, int iLen) {
  struct sockaddr_in to;
  memset(&to, 0, sizeof(to));
  to.sin_family = AF_INET;
  to.sin_port = htons(uPort);
  if (inet_pton(AF_INET, pszIp, &to.sin_addr) != 1) return false;
  return sendto(iSocket, pData, iLen, MSG_DONTWAIT, (struct sockaddr*)&to, sizeof(to)) == iLen;
}

static bool goveeSendLight(void* pCtx, const char* pszIp, const char* pData, int iLen) {
  return goveeSendTo(((GoveeWork*)pCtx)->iSocket, pszIp, GOVEE_CONTROL_PORT, pData, iLen);
}

static int goveeOpenSocket() {
  const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s < 0) return -1;
  int iOne = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &iOne, sizeof(iOne));
  /* The lights send their answers to this port, not to the port of the request */
  struct sockaddr_in own;
  memset(&own, 0, sizeof(own));
  own.sin_family = AF_INET;
  own.sin_port = htons(GOVEE_ANSWER_PORT);
  own.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(s, (struct sockaddr*)&own, sizeof(own)) != 0) {
    close(s);
    return -1;
  }
  return s;
}

GoveeHelper::GoveeHelper()
  : m_bSupport(0), m_bFps(GOVEE_FPS_DEFAULT), m_bShutdown(false), m_bTaskRunning(false), m_bTaskFailed(false), m_uTaskFailed(0),
    m_uChanged(0), m_iFound(0), m_bSearchRequest(false), m_search(GOVEE_SEARCH_IDLE),
    m_pCloudList(NULL), m_uCloudGeneration(0), m_uCloudTime(0), m_bCloudRequest(false), m_bCloudTask(false),
    m_cloud(GOVEE_CLOUD_IDLE), m_pszCloudError(""), m_uFrameSeq(0), m_uFrameTime(0) {
  m_mutex = xSemaphoreCreateMutex();
  portMUX_INITIALIZE(&m_frameMux);
  memset(m_config, 0, sizeof(m_config));
  memset(m_szApiKey, 0, sizeof(m_szApiKey));
  memset(m_bDirty, 0, sizeof(m_bDirty));
  memset(m_uTestStart, 0, sizeof(m_uTestStart));
  memset(m_uTestMs, 0, sizeof(m_uTestMs));
  memset(m_found, 0, sizeof(m_found));
  memset(m_szSearchIp, 0, sizeof(m_szSearchIp));
  memset(m_runtime, 0, sizeof(m_runtime));
  memset(&m_frame, 0, sizeof(m_frame));
}

/* --- Settings ----------------------------------------------------------------------- */

void GoveeHelper::LoadConfig(int iSlot, const char* pszConfig) {
  GoveeConfig cfg;
  if (iSlot < 0 || iSlot >= GOVEE_MAX_LIGHTS || !goveeConfigRead(pszConfig, &cfg)) return;
  this->Lock();
  m_config[iSlot] = cfg;
  this->Unlock();
}

void GoveeHelper::SetSupport(byte bNew, bool bSave) {
  m_bSupport = (bNew == 1 ? 1 : 0);
  if (bSave) global::m_pEepromHelper->SetSettingByte("GvSupport", m_bSupport);
}

void GoveeHelper::SetFps(byte bNew, bool bSave) {
  m_bFps = (bNew < GOVEE_FPS_MIN ? GOVEE_FPS_MIN : (bNew > GOVEE_FPS_MAX ? GOVEE_FPS_MAX : bNew));
  if (bSave) global::m_pEepromHelper->SetSettingByte("GvFps", m_bFps);
}

void GoveeHelper::GetConfig(int iSlot, GoveeConfig* pOut) {
  this->Lock();
  *pOut = m_config[iSlot];
  this->Unlock();
}

/* The flash is written by the main loop: it stops the LEDs for a moment, and a slider in the
   UI sends many changes */
void GoveeHelper::SetConfig(int iSlot, const GoveeConfig& cfg) {
  this->Lock();
  m_config[iSlot] = cfg;
  m_bDirty[iSlot] = true;
  m_uChanged = millis();
  this->Unlock();
}

void GoveeHelper::DeleteConfig(int iSlot) {
  GoveeConfig cfg;
  memset(&cfg, 0, sizeof(cfg));
  this->SetConfig(iSlot, cfg);
}

void GoveeHelper::StartTest(int iSlot, int iSeconds) {
  this->Lock();
  m_uTestStart[iSlot] = millis();
  m_uTestMs[iSlot] = (uint32_t)iSeconds * 1000;
  this->Unlock();
}

int GoveeHelper::GetTestSeconds(int iSlot) {
  this->Lock();
  const uint32_t uPassed = millis() - m_uTestStart[iSlot];
  if (uPassed >= m_uTestMs[iSlot]) m_uTestMs[iSlot] = 0;
  const int iLeft = (m_uTestMs[iSlot] ? (int)((m_uTestMs[iSlot] - uPassed + 999) / 1000) : 0);
  this->Unlock();
  return iLeft;
}

int GoveeHelper::FindSlot(const char* pszIp, bool bOrFree) {
  int iFound = -1;
  this->Lock();
  for (int i = 0; i < GOVEE_MAX_LIGHTS && iFound < 0; i++)
    if (m_config[i].ip[0] && strcmp(m_config[i].ip, pszIp) == 0) iFound = i;
  for (int i = 0; i < GOVEE_MAX_LIGHTS && iFound < 0 && bOrFree; i++)
    if (!m_config[i].ip[0]) iFound = i;
  this->Unlock();
  return iFound;
}

void GoveeHelper::Save() {
  for (int i = 0; i < GOVEE_MAX_LIGHTS; i++) {
    this->Lock();
    const bool bDirty = m_bDirty[i];
    const GoveeConfig cfg = m_config[i];
    m_bDirty[i] = false;
    this->Unlock();
    if (!bDirty) continue;
    char szKey[12], szConfig[GOVEE_CONFIG_MAX];
    ConfigKey(i, szKey);
    if (cfg.ip[0] == 0 || goveeConfigWrite(cfg, szConfig, sizeof(szConfig)) == 0) strcpy(szConfig, "-");
    global::m_pEepromHelper->SetSettingString(szKey, szConfig, sizeof(szConfig));
  }
}

void GoveeHelper::DiscardChanges() {
  this->Lock();
  memset(m_bDirty, 0, sizeof(m_bDirty));
  this->Unlock();
}

/* --- Search ------------------------------------------------------------------------- */

void GoveeHelper::StartSearch(const char* pszIp) {
  this->Lock();
  snprintf(m_szSearchIp, sizeof(m_szSearchIp), "%s", (pszIp != NULL ? pszIp : ""));
  m_bSearchRequest = true;
  m_iFound = 0;
  m_search = GOVEE_SEARCH_RUNNING;
  this->Unlock();
}

int GoveeHelper::GetFound(GoveeFound* pOut, int iMax) {
  this->Lock();
  const int n = (m_iFound < iMax ? m_iFound : iMax);
  memcpy(pOut, m_found, n * sizeof(GoveeFound));
  this->Unlock();
  return n;
}

void GoveeHelper::AddFound(const char* pszIp, const GoveeFound& found) {
  this->Lock();
  int iKnown = -1;
  for (int i = 0; i < GOVEE_MAX_LIGHTS; i++)
    if (m_config[i].ip[0] && strcmp(m_config[i].ip, pszIp) == 0) iKnown = i;
  for (int i = 0; i < GOVEE_MAX_LIGHTS && found.id[0]; i++) {
    GoveeConfig& c = m_config[i];
    if (!c.ip[0]) continue;
    /* The router gave the light another address, or it was added by address only */
    const bool bMoved = strcmp(c.id, found.id) == 0 && iKnown < 0;
    const bool bNamed = (i == iKnown && c.id[0] == 0);
    if (!bMoved && !bNamed) continue;
    snprintf(c.ip, sizeof(c.ip), "%s", pszIp);
    snprintf(c.id, sizeof(c.id), "%s", found.id);
    snprintf(c.sku, sizeof(c.sku), "%s", found.sku);
    if (bNamed && goveeUntouched(c) && goveeModel(c.sku) != NULL) goveeUseModel(&c, 0);
    this->NameFromCloud(i);
    m_bDirty[i] = true;
    m_uChanged = millis();
    break;
  }
  int i = 0;
  while (i < m_iFound && strcmp(m_found[i].ip, pszIp) != 0) i++;
  if (i < GOVEE_MAX_FOUND) {
    const bool bNew = (i == m_iFound);
    if (bNew || found.id[0]) {
      m_found[i] = found;
      snprintf(m_found[i].ip, sizeof(m_found[i].ip), "%s", pszIp);
    }
    if (bNew) m_iFound++;
  }
  this->Unlock();
}

void GoveeHelper::Search(GoveeWork* w, uint32_t uNow) {
  this->Lock();
  if (m_bSearchRequest) {
    m_bSearchRequest = false;
    memcpy(w->szSearchIp, m_szSearchIp, sizeof(w->szSearchIp));
    w->uSearchStart = uNow;
    w->iSearchSent = 0;
  }
  this->Unlock();
  if (m_search != GOVEE_SEARCH_RUNNING) return;

  const uint32_t uPassed = uNow - w->uSearchStart;
  /* Three times: UDP can get lost, above all as multicast */
  if (w->iSearchSent < 3 && uPassed >= (uint32_t)w->iSearchSent * 500) {
    w->iSearchSent++;
    if (w->szSearchIp[0]) {
      goveeSendTo(w->iSocket, w->szSearchIp, GOVEE_SCAN_PORT, GOVEE_SCAN, sizeof(GOVEE_SCAN) - 1);
      goveeSendTo(w->iSocket, w->szSearchIp, GOVEE_CONTROL_PORT, GOVEE_STATUS, sizeof(GOVEE_STATUS) - 1);
    } else {
      struct in_addr ifc;
      ifc.s_addr = (uint32_t)WiFi.localIP();
      setsockopt(w->iSocket, IPPROTO_IP, IP_MULTICAST_IF, &ifc, sizeof(ifc));
      goveeSendTo(w->iSocket, GOVEE_GROUP, GOVEE_SCAN_PORT, GOVEE_SCAN, sizeof(GOVEE_SCAN) - 1);
    }
  }
  if (uPassed >= GOVEE_SEARCH_MS) {
    this->Lock();
    if (!m_bSearchRequest) m_search = GOVEE_SEARCH_DONE;
    this->Unlock();
  }
}

/* --- Task --------------------------------------------------------------------------- */

void GoveeHelper::Receive(GoveeWork* w) {
  for (int i = 0; i < 8; i++) {   /* a flood of packets must not keep the lights waiting */
    struct sockaddr_in from;
    socklen_t stFrom = sizeof(from);
    const int n = recvfrom(w->iSocket, w->rx, sizeof(w->rx) - 1, MSG_DONTWAIT, (struct sockaddr*)&from, &stFrom);
    if (n < 0) return;
    w->rx[n] = 0;
    char szIp[GOVEE_IP_MAX];
    if (inet_ntop(AF_INET, &from.sin_addr, szIp, sizeof(szIp)) == NULL) continue;
    GoveeFound found;
    GoveeStatus status;
    memset(&found, 0, sizeof(found));
    if (goveeParseScan(w->rx, &found)) {
      if (m_search == GOVEE_SEARCH_RUNNING) this->AddFound(szIp, found);
    } else if (goveeParseStatus(w->rx, &status)) {
      for (int j = 0; j < GOVEE_MAX_LIGHTS; j++)
        if (strcmp(m_light[j].Ip(), szIp) == 0) m_light[j].OnStatus(status);
      /* Searched by address: a light can answer this and not the scan */
      if (m_search == GOVEE_SEARCH_RUNNING && strcmp(w->szSearchIp, szIp) == 0) this->AddFound(szIp, found);
    }
  }
}

/* The LED mode has colors for lamps. Not the flickering scenes 12..14: at 25 frames per second
   a light would show a wrong, slower flicker. */
bool GoveeHelper::IsActive() const {
  if (m_bSupport != 1 || m_bShutdown || global::m_pLedHelper == NULL) return false;
  switch (global::m_pLedHelper->GetLedMode()) {
    case LED_MODE_VIDEO:
    case LED_MODE_CAM:     return true;
    case LED_MODE_AMBIENT: return global::GetAmbientPreset() < 12 || global::GetAmbientPreset() > 14;
    default:               return false;
  }
}

bool GoveeHelper::IsNeeded() {
  if (m_bShutdown) return false;
  const bool bActive = this->IsActive();
  bool bNeeded = false;
  for (int i = 0; i < GOVEE_MAX_LIGHTS; i++) bNeeded = bNeeded || this->GetTestSeconds(i) > 0;
  this->Lock();
  bNeeded = bNeeded || m_bSearchRequest;
  for (int i = 0; i < GOVEE_MAX_LIGHTS && bActive; i++)
    bNeeded = bNeeded || (m_config[i].ip[0] && m_config[i].enabled);
  this->Unlock();
  return bNeeded;
}

void GoveeHelper::TaskCode(void* pv) {
  ((GoveeHelper*)pv)->Task();
  vTaskDelete(NULL);
}

void GoveeHelper::Task() {
  /* Internal memory: PSRAM would slow down every frame, and it is not on all devices */
  GoveeWork* w = (GoveeWork*)heap_caps_calloc(1, sizeof(GoveeWork), MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
  if (w != NULL) w->iSocket = goveeOpenSocket();
  if (w == NULL || w->iSocket < 0) {
    _ERRPRINTF(PSTR("GoveeHelper: Task: no %s\n"), (w == NULL ? "memory" : "socket"));
    free(w);
    this->Lock();
    m_bSearchRequest = false;
    if (m_search == GOVEE_SEARCH_RUNNING) m_search = GOVEE_SEARCH_DONE;
    m_uTaskFailed = millis();
    m_bTaskFailed = true;
    m_bTaskRunning = false;
    this->Unlock();
    return;
  }

  byte bMode = LED_MODE_OFF;
  uint32_t uModeSince = millis();
  while (true) {
    const uint32_t uNow = millis();
    const bool bActive = this->IsActive();
    const byte bModeNow = global::m_pLedHelper->GetLedMode();
    if (bModeNow != bMode) {
      bMode = bModeNow;
      uModeSince = uNow;
    }
    this->Lock();
    memcpy(w->config, m_config, sizeof(w->config));
    this->Unlock();
    for (int i = 0; i < GOVEE_MAX_LIGHTS; i++) w->bTest[i] = (!m_bShutdown && this->GetTestSeconds(i) > 0);
    if (w->uFrameSeq != m_uFrameSeq) {
      portENTER_CRITICAL(&m_frameMux);
      w->frame = m_frame;
      w->uFrameSeq = m_uFrameSeq;
      w->uFrameTime = m_uFrameTime;
      portEXIT_CRITICAL(&m_frameMux);
    }
    /* Video and camera: not the last colors of the mode before. A fixed ambient color comes only once,
       and it can come before the mode changes. */
    const bool bFrame = w->uFrameSeq != 0 &&
      (bMode == LED_MODE_AMBIENT || (int32_t)(w->uFrameTime - uModeSince) >= 0);

    this->Receive(w);
    this->Search(w, uNow);
    const int iFrameMs = (global::GetFirmwareRunning() ? 200 /* 5 FPS while OTA update */ : 1000 / m_bFps);
    bool bBusy = (m_search == GOVEE_SEARCH_RUNNING && !m_bShutdown);
    for (int i = 0; i < GOVEE_MAX_LIGHTS; i++) {
      GoveeLight& l = m_light[i];
      l.Tick(uNow, w->config[i], bActive, w->bTest[i], (bFrame ? &w->frame : NULL), w->uFrameSeq, iFrameMs, w->buf, goveeSendLight, w);
      GoveeRuntime& r = m_runtime[i];
      r.state = (uint8_t)l.State();
      r.answered = l.Answered();
      r.fps = (l.State() == GOVEE_STREAM ? l.Fps() : 0);
      bBusy = bBusy || l.State() != GOVEE_IDLE;
      /* No answer: maybe the router gave it another address, AddFound takes it over */
      if (l.State() == GOVEE_STREAM && !l.Answered() && w->config[i].id[0] && !w->bAutoSearched && m_search != GOVEE_SEARCH_RUNNING) {
        w->bAutoSearched = true;
        this->StartSearch(NULL);
      }
    }

    if (!bBusy && !this->IsNeeded()) {
      this->Lock();
      const bool bEnd = !m_bSearchRequest;
      if (bEnd) m_bTaskRunning = false;   /* from here on Loop() can start a new task */
      this->Unlock();
      if (bEnd) break;
    }

    /* Sleeps until an answer comes or the next step is due */
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(w->iSocket, &fds);
    struct timeval tv = { 0, (bActive ? 5 : 20) * 1000 };
    if (select(w->iSocket + 1, &fds, NULL, NULL, &tv) != 0) vTaskDelay(1);   /* never without a pause, also on errors */
  }
  close(w->iSocket);
  free(w);
}

/* --- Govee account ------------------------------------------------------------------ */

bool GoveeHelper::SetApiKey(const char* pszKey, bool bSave) {
  if (pszKey[0] && !goveeKeyValid(pszKey)) return false;
  this->Lock();
  snprintf(m_szApiKey, sizeof(m_szApiKey), "%s", pszKey);
  free(m_pCloudList);
  m_pCloudList = NULL;
  m_uCloudGeneration++;
  m_bCloudRequest = false;
  m_cloud = GOVEE_CLOUD_IDLE;
  m_pszCloudError = "";
  this->Unlock();
  if (bSave) {
    char szSave[GOVEE_KEY_MAX];
    snprintf(szSave, sizeof(szSave), "%s", (pszKey[0] ? pszKey : "-"));   /* "-" is no valid key: none */
    global::m_pEepromHelper->SetSettingString("GvApiKey", szSave, sizeof(szSave));
  }
  return true;
}

void GoveeHelper::StartCloud(bool bForce) {
  this->Lock();
  const bool bFresh = (m_cloud == GOVEE_CLOUD_DONE && millis() - m_uCloudTime < GOVEE_CLOUD_CACHE_MS);
  if (m_szApiKey[0] && m_cloud != GOVEE_CLOUD_RUNNING && (bForce || !bFresh)) {
    m_bCloudRequest = true;
    m_cloud = GOVEE_CLOUD_RUNNING;
    m_pszCloudError = "";
  }
  this->Unlock();
}

int GoveeHelper::GetCloudCount() {
  this->Lock();
  const int n = (m_pCloudList != NULL ? m_pCloudList->count : 0);
  this->Unlock();
  return n;
}

bool GoveeHelper::GetCloudDevice(int iIndex, GoveeCloudDevice* pOut) {
  this->Lock();
  const bool bOk = (m_pCloudList != NULL && iIndex >= 0 && iIndex < m_pCloudList->count);
  if (bOk) *pOut = m_pCloudList->device[iIndex];
  this->Unlock();
  return bOk;
}

bool GoveeHelper::FindCloudDevice(const char* pszId, GoveeCloudDevice* pOut) {
  this->Lock();
  const GoveeCloudDevice* p = goveeCloudFind(m_pCloudList, pszId);
  if (p != NULL) *pOut = *p;
  this->Unlock();
  return p != NULL;
}

/* A light without a name gets the one of the Govee Home app. Segments are not touched: the user
   may have counted them, and the number of Govee is not always the one of the LAN mode.
   Called with the lock. */
void GoveeHelper::NameFromCloud(int iSlot) {
  GoveeConfig& c = m_config[iSlot];
  const GoveeCloudDevice* p = goveeCloudFind(m_pCloudList, c.id);
  if (!c.ip[0] || c.name[0] || p == NULL || !p->name[0]) return;
  memcpy(c.name, p->name, sizeof(c.name));
  m_bDirty[iSlot] = true;
  m_uChanged = millis();
}

/* Takes over pList */
void GoveeHelper::CloudEnd(uint32_t uGeneration, GoveeCloudList* pList, const char* pszError) {
  this->Lock();
  if (uGeneration == m_uCloudGeneration) {
    if (pszError[0] == 0) {   /* after an error the list from before stays */
      GoveeCloudList* pOld = m_pCloudList;
      m_pCloudList = pList;
      pList = pOld;
      for (int i = 0; i < GOVEE_MAX_LIGHTS; i++) this->NameFromCloud(i);
    }
    m_uCloudTime = millis();
    m_pszCloudError = pszError;
    m_cloud = (pszError[0] ? GOVEE_CLOUD_FAILED : GOVEE_CLOUD_DONE);
  }
  this->Unlock();
  free(pList);
}

/* Hands the answer to the parser instead of storing it */
class GoveeCloudStream : public Stream {
public:
  explicit GoveeCloudStream(GoveeCloudReader* pReader) : m_pReader(pReader), m_stTotal(0) {}
  size_t write(uint8_t c) override { return this->write(&c, 1); }
  size_t write(const uint8_t* pb, size_t st) override {
    m_stTotal += st;
    if (m_stTotal > GOVEE_CLOUD_BODY_MAX) return 0;   /* ends the download */
    for (size_t i = 0; i < st; i++) m_pReader->Feed((char)pb[i]);
    return st;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
private:
  GoveeCloudReader* m_pReader;
  size_t m_stTotal;
};

/* With PSRAM the TLS library allocates there (tlsCalloc in global.cpp) */
static bool goveeCloudHasPsram() {
  return psramFound() && heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_SPIRAM) >= GOVEE_CLOUD_PSRAM;
}

/* The list of devices of the account. Returns "" or the error. */
static const char* goveeCloudFetch(const char* pszKey, GoveeCloudList* pList, int* piCode) {
  WiFiClientSecure client;
  client.setCACert(GOVEE_CLOUD_CA);
  client.setHandshakeTimeout(10);
  HTTPClient http;
  http.setConnectTimeout(5000);
  http.setTimeout(8000);
  if (!http.begin(client, "https://" GOVEE_CLOUD_HOST GOVEE_CLOUD_PATH)) return "network";
  http.addHeader("Govee-API-Key", pszKey);
  *piCode = http.GET();   /* follows no redirects: the key stays with this host */
  const char* pszError = "";
  if (*piCode == 401 || *piCode == 403) pszError = "key";
  else if (*piCode == 429) pszError = "limit";
  else if (*piCode < 0) pszError = "network";
  else if (*piCode != HTTP_CODE_OK) pszError = "answer";
  else {
    GoveeCloudReader reader(pList);
    GoveeCloudStream stream(&reader);
    const int iRead = http.writeToStream(&stream);
    if (!reader.Ok()) pszError = (iRead < 0 ? "network" : "answer");
  }
  http.end();
  return pszError;
}

void GoveeHelper::CloudTaskCode(void* pv) {
  ((GoveeHelper*)pv)->CloudTask();
  vTaskDelete(NULL);
}

void GoveeHelper::CloudTask() {
  char szKey[GOVEE_KEY_MAX];
  this->Lock();
  memcpy(szKey, m_szApiKey, sizeof(szKey));
  const uint32_t uGeneration = m_uCloudGeneration;
  this->Unlock();
  GoveeCloudList* pList = (GoveeCloudList*)calloc(1, sizeof(GoveeCloudList));
  int iCode = 0;
  const uint32_t uStart = millis();
  const char* pszError = (pList == NULL ? "memory" : goveeCloudFetch(szKey, pList, &iCode));
  memset(szKey, 0, sizeof(szKey));
  _DBGPRINTF(PSTR("GoveeHelper: CloudTask: code %d, error '%s', %d light(s), %lu ms, stack free %u\n"), iCode, pszError,
    (pList != NULL ? pList->count : 0), (unsigned long)(millis() - uStart), (unsigned int)uxTaskGetStackHighWaterMark(NULL));
  this->CloudEnd(uGeneration, pList, pszError);
  m_bCloudTask = false;
}

/* Main loop: starts the request */
void GoveeHelper::CloudLoop() {
  if (!m_bCloudRequest || m_bCloudTask || m_bShutdown) return;
  this->Lock();
  m_bCloudRequest = false;
  const uint32_t uGeneration = m_uCloudGeneration;
  this->Unlock();
  const size_t stFree = heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
  const size_t stBlock = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
  const bool bPsram = goveeCloudHasPsram();
  const size_t stNeedFree = (bPsram ? GOVEE_CLOUD_MIN_FREE_PSRAM : GOVEE_CLOUD_MIN_FREE);
  const size_t stNeedBlock = (bPsram ? GOVEE_CLOUD_MIN_BLOCK_PSRAM : GOVEE_CLOUD_MIN_BLOCK);
  const char* pszError = "";
  if (WiFi.status() != WL_CONNECTED) pszError = "network";
  else if (stFree < stNeedFree || stBlock < stNeedBlock || global::GetFirmwareRunning()) pszError = "memory";
  else {
    m_bCloudTask = true;
    if (xTaskCreatePinnedToCore(&CloudTaskCode, "TaskGoveeCloud", GOVEE_CLOUD_STACK, this, DEFAULT_TASK_PRIORITY, NULL, SYSTEM_RUNNING_CORE) == pdPASS) return;
    m_bCloudTask = false;
    pszError = "memory";
  }
  _ERRPRINTF(PSTR("GoveeHelper: CloudLoop: not started, %s (free %u, block %u)\n"), pszError, (unsigned int)stFree, (unsigned int)stBlock);
  this->CloudEnd(uGeneration, NULL, pszError);
}

/* --- Called from other tasks -------------------------------------------------------- */

void GoveeHelper::PublishFrame(const void* pRgb, size_t numLeds, byte bHorizontal, byte bVertical, byte bDirection) {
  if (m_bSupport != 1) return;
  if (numLeds > LAMP_FRAME_LEDS) numLeds = LAMP_FRAME_LEDS;
  portENTER_CRITICAL(&m_frameMux);
  memcpy(m_frame.rgb, pRgb, numLeds * 3);
  m_frame.count = (uint16_t)numLeds;
  m_frame.horizontal = bHorizontal;
  m_frame.vertical = bVertical;
  m_frame.direction = bDirection;
  m_uFrameTime = millis();
  if (++m_uFrameSeq == 0) m_uFrameSeq = 1;   /* 0 = none yet */
  portEXIT_CRITICAL(&m_frameMux);
}

void GoveeHelper::Loop() {
  const uint32_t uNow = millis();
  this->Lock();
  bool bSave = false;
  for (int i = 0; i < GOVEE_MAX_LIGHTS; i++) bSave = bSave || m_bDirty[i];
  bSave = bSave && uNow - m_uChanged >= GOVEE_SAVE_DELAY_MS;
  this->Unlock();
  if (bSave) this->Save();
  this->CloudLoop();

  if (m_bTaskRunning || !this->IsNeeded()) return;
  if (m_bTaskFailed && uNow - m_uTaskFailed < GOVEE_TASK_RETRY_MS) return;
  m_bTaskFailed = false;
  m_bTaskRunning = true;
  if (xTaskCreatePinnedToCore(&TaskCode, "TaskGovee", GOVEE_TASK_STACK, this, DEFAULT_TASK_PRIORITY + 1, NULL, SYSTEM_RUNNING_CORE) != pdPASS) {
    _ERRPRINTF(PSTR("GoveeHelper: Loop: no memory for the task\n"));
    m_uTaskFailed = uNow;
    m_bTaskFailed = true;
    m_bTaskRunning = false;
  }
}

void GoveeHelper::Shutdown() {
  m_bShutdown = true;
  const uint32_t uStart = millis();
  while (m_bTaskRunning && millis() - uStart < GOVEE_SHUTDOWN_MS) delay(10);
  this->Save();
}
#endif
