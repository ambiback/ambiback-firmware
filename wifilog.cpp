/* See wifilog.h */
#include "globalincludes.h"
#include "global.h"
#include "relaypace.h"
#include "wifilog.h"

#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
#include <ESPAsyncWebServer.h>
#include "esp_wifi.h"
#include "esp_private/wifi.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#define WIFILOG_ROWS 3600
#define WIFILOG_INTERVAL_MS 1000

struct wifilogrow {
  uint32_t tMs;         /* time since start */
  uint16_t txOk;        /* packets the access point acknowledged */
  uint16_t txFail;      /* packets given up after all retries */
  uint16_t rxAp;        /* data frames from the access point to this device */
  uint16_t rxApRetry;   /* of these repeated ones */
  uint16_t beacons;     /* beacons of the own access point, about 10 per second */
  uint16_t ownNet;      /* other frames of the own network */
  uint16_t foreign;     /* frames of other networks */
  uint16_t foreignRetry;
  uint32_t foreignBytes;
  int8_t foreignRssi;   /* strongest foreign frame, 0 = none */
  int8_t noise;         /* average noise floor, 0 = none measured */
  int8_t rssi;          /* own access point, 0 = not connected */
  uint8_t channel;
  uint8_t disconnects;  /* since the last record */
  uint8_t reason;       /* of the last disconnect */
  int16_t rttMs;        /* ping to the relay receiver, -1 = no answer */
  uint16_t timeouts;
  uint16_t inFps;
  uint16_t dropped;     /* frames left out by the pacing */
  uint16_t reconnects;
  uint16_t freeKb;      /* internal memory */
  int16_t temp;         /* chip; 53 on the ESP32 means that the sensor gave no value */
  uint8_t mac[6];       /* sender of the strongest foreign frame */
  uint16_t strong;      /* foreign frames stronger than WIFILOG_STRONG_DBM */
};
#define WIFILOG_STRONG_DBM -55

/* Where the last crash happened, kept over the restart in the RTC memory */
#define WIFILOG_CRASH_MAGIC 0x57434C31
struct wifilogcrash {
  uint32_t magic;
  uint32_t pc;
  uint32_t uptimeS;
  uint32_t len;
  uint32_t bt[24];
  char szReason[40];
};
RTC_NOINIT_ATTR static wifilogcrash s_crash;

static void wifiLogPanic(arduino_panic_info_t* pInfo, void*) {
  s_crash.magic = 0;
  s_crash.pc = (uint32_t)pInfo->pc;
  s_crash.uptimeS = (uint32_t)(esp_timer_get_time() / 1000000);
  uint32_t n = pInfo->backtrace_len;
  if (n > 24) n = 24;
  for (uint32_t i = 0; i < n; i++) s_crash.bt[i] = pInfo->backtrace[i];
  s_crash.len = n;
  uint32_t c = 0;
  for (; pInfo->reason != NULL && pInfo->reason[c] != 0 && c < sizeof(s_crash.szReason) - 1; c++) s_crash.szReason[c] = pInfo->reason[c];
  s_crash.szReason[c] = 0;
  s_crash.magic = WIFILOG_CRASH_MAGIC;
}

/* Counted up by the WiFi task and the event task, the main loop takes the differences */
struct wifilogcounters {
  uint32_t txOk, txFail, rxAp, rxApRetry, beacons, ownNet, foreign, foreignRetry, foreignBytes, noiseCount, disconnects, strong;
  int32_t noiseSum;
};
static volatile wifilogcounters s_cnt = {};
static volatile int s_iForeignRssi = -128;
static volatile uint8_t s_nReason = 0;
static uint8_t s_bssid[6] = {};
static uint8_t s_mac[6] = {};
static uint8_t s_macForeign[6] = {};      /* may mix two senders when a frame arrives while it is read */

static wifilogrow* s_pRows = NULL;            /* PSRAM, never freed: a web request may read it */
static volatile uint32_t s_nRows = 0;         /* written since the start of the recording */
static volatile int s_iWanted = 0;            /* set by the web handler */
static int s_iMode = 0;
static bool s_bEvent = false;
static int s_iErrTx = 0;
static int s_iErrPromis = 0;

static void wifiLogTxDone(uint8_t ifidx, uint8_t* data, uint16_t* len, bool bOk) {
  if (bOk) s_cnt.txOk = s_cnt.txOk + 1;
  else s_cnt.txFail = s_cnt.txFail + 1;
}

static void wifiLogRx(void* buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA) return;
  const wifi_promiscuous_pkt_t* p = (const wifi_promiscuous_pkt_t*)buf;
  if (p->rx_ctrl.sig_len < 24) return;
  const uint8_t* h = p->payload;
  const bool bRetry = (h[1] & 0x08) != 0;
  s_cnt.noiseSum = s_cnt.noiseSum + p->rx_ctrl.noise_floor;
  s_cnt.noiseCount = s_cnt.noiseCount + 1;
  if (memcmp(h + 10, s_bssid, 6) == 0) {          /* sent by the own access point */
    if (h[0] == 0x80) {
      s_cnt.beacons = s_cnt.beacons + 1;
    } else if (type == WIFI_PKT_DATA && memcmp(h + 4, s_mac, 6) == 0) {
      s_cnt.rxAp = s_cnt.rxAp + 1;
      if (bRetry) s_cnt.rxApRetry = s_cnt.rxApRetry + 1;
    } else {
      s_cnt.ownNet = s_cnt.ownNet + 1;
    }
  } else if (memcmp(h + 4, s_bssid, 6) == 0) {    /* sent to it */
    s_cnt.ownNet = s_cnt.ownNet + 1;
  } else {
    s_cnt.foreign = s_cnt.foreign + 1;
    if (bRetry) s_cnt.foreignRetry = s_cnt.foreignRetry + 1;
    s_cnt.foreignBytes = s_cnt.foreignBytes + p->rx_ctrl.sig_len;
    if (p->rx_ctrl.rssi > WIFILOG_STRONG_DBM) s_cnt.strong = s_cnt.strong + 1;
    if (p->rx_ctrl.rssi > s_iForeignRssi) {
      s_iForeignRssi = p->rx_ctrl.rssi;
      memcpy(s_macForeign, h + 10, sizeof(s_macForeign));
    }
  }
}

static void wifiLogEvent(arduino_event_id_t event, arduino_event_info_t info) {
  s_nReason = info.wifi_sta_disconnected.reason;
  s_cnt.disconnects = s_cnt.disconnects + 1;
}

static void wifiLogSet(int iMode) {
  if (iMode != 0 && s_pRows == NULL)
    s_pRows = (wifilogrow*)heap_caps_calloc(WIFILOG_ROWS, sizeof(wifilogrow), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (s_pRows == NULL) {
    s_iWanted = 0;
    return;
  }
  if (iMode != 0 && s_iMode == 0) s_nRows = 0;
  if (!s_bEvent) {
    s_bEvent = true;
    WiFi.onEvent(wifiLogEvent, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  }
  s_iErrTx = (int)esp_wifi_set_tx_done_cb(iMode != 0 ? &wifiLogTxDone : NULL);
  if (iMode == 2) {
    esp_wifi_get_mac(WIFI_IF_STA, s_mac);
    wifi_promiscuous_filter_t filter = {};
    filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
    esp_wifi_set_promiscuous_filter(&filter);
    esp_wifi_set_promiscuous_rx_cb(&wifiLogRx);
    s_iErrPromis = (int)esp_wifi_set_promiscuous(true);
  } else if (s_iMode == 2) {
    s_iErrPromis = (int)esp_wifi_set_promiscuous(false);
  }
  s_iMode = iMode;
}

static uint16_t cap16(uint32_t n) { return (uint16_t)(n > 0xFFFF ? 0xFFFF : n); }

void WifiLog_Loop() {
  static uint32_t s_tLast = 0;
  static wifilogcounters s_prev = {};
  static relaypacestats s_prevPace = {};
  static bool s_bPanicHandler = false;
  if (!s_bPanicHandler) {
    s_bPanicHandler = true;
    set_arduino_panic_handler(&wifiLogPanic, NULL);
  }
  if (s_iWanted != s_iMode) wifiLogSet(s_iWanted);
  if (s_iMode == 0) return;
  const uint32_t tNow = (uint32_t)(esp_timer_get_time() / 1000);
  if (tNow - s_tLast < WIFILOG_INTERVAL_MS) return;
  s_tLast = tNow;

  wifilogcounters c;
  c.txOk = s_cnt.txOk; c.txFail = s_cnt.txFail; c.rxAp = s_cnt.rxAp; c.rxApRetry = s_cnt.rxApRetry;
  c.beacons = s_cnt.beacons; c.ownNet = s_cnt.ownNet; c.foreign = s_cnt.foreign; c.foreignRetry = s_cnt.foreignRetry;
  c.foreignBytes = s_cnt.foreignBytes; c.noiseCount = s_cnt.noiseCount; c.noiseSum = s_cnt.noiseSum; c.disconnects = s_cnt.disconnects; c.strong = s_cnt.strong;
  relaypacestats pace;
  RelayPace_GetStats(&pace);

  wifilogrow row = {};
  row.tMs = tNow;
  row.txOk = cap16(c.txOk - s_prev.txOk);
  row.txFail = cap16(c.txFail - s_prev.txFail);
  row.rxAp = cap16(c.rxAp - s_prev.rxAp);
  row.rxApRetry = cap16(c.rxApRetry - s_prev.rxApRetry);
  row.beacons = cap16(c.beacons - s_prev.beacons);
  row.ownNet = cap16(c.ownNet - s_prev.ownNet);
  row.foreign = cap16(c.foreign - s_prev.foreign);
  row.foreignRetry = cap16(c.foreignRetry - s_prev.foreignRetry);
  row.foreignBytes = c.foreignBytes - s_prev.foreignBytes;
  const uint32_t nNoise = c.noiseCount - s_prev.noiseCount;
  row.noise = (int8_t)(nNoise > 0 ? (c.noiseSum - s_prev.noiseSum) / (int32_t)nNoise : 0);
  const int iForeign = s_iForeignRssi;
  if (iForeign != -128) memcpy(row.mac, s_macForeign, sizeof(row.mac));
  row.strong = cap16(c.strong - s_prev.strong);
  s_iForeignRssi = -128;
  row.foreignRssi = (int8_t)(iForeign == -128 ? 0 : iForeign);
  row.disconnects = (uint8_t)(c.disconnects - s_prev.disconnects);
  row.reason = s_nReason;
  wifi_ap_record_t ap;
  if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
    row.rssi = ap.rssi;
    row.channel = ap.primary;
    memcpy(s_bssid, ap.bssid, sizeof(s_bssid));
  }
  row.rttMs = (int16_t)(pace.rttMs > 32767 ? 32767 : pace.rttMs);
  row.timeouts = cap16(pace.timeouts - s_prevPace.timeouts);
  row.inFps = cap16((uint32_t)pace.inFps);
  row.dropped = cap16(pace.dropped - s_prevPace.dropped);
  row.reconnects = cap16(pace.reconnects);
  row.freeKb = cap16(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024);
  row.temp = (int16_t)temperatureRead();
  s_prev = c;
  s_prevPace = pace;

  s_pRows[s_nRows % WIFILOG_ROWS] = row;
  s_nRows = s_nRows + 1;
}

static size_t wifiLogLine(uint32_t nIdx, char* psz, size_t stMax) {
  const wifilogrow r = s_pRows[nIdx % WIFILOG_ROWS];
  const int i = snprintf(psz, stMax, "%lu.%lu,%u,%u,%u,%u,%u,%u,%u,%u,%lu,%d,%d,%d,%u,%u,%u,%d,%u,%u,%u,%u,%u,%d,%02x:%02x:%02x:%02x:%02x:%02x,%u\n",
    (unsigned long)(r.tMs / 1000), (unsigned long)(r.tMs % 1000 / 100), r.txOk, r.txFail, r.rxAp, r.rxApRetry, r.beacons, r.ownNet,
    r.foreign, r.foreignRetry, (unsigned long)r.foreignBytes, r.foreignRssi, r.noise, r.rssi, r.channel, r.disconnects, r.reason,
    r.rttMs, r.timeouts, r.inFps, r.dropped, r.reconnects, r.freeKb, r.temp,
    r.mac[0], r.mac[1], r.mac[2], r.mac[3], r.mac[4], r.mac[5], r.strong);
  return (i > 0 && (size_t)i < stMax ? (size_t)i : 0);
}

void handleGetWifiLog(AsyncWebServerRequest *request) {
  if (request->hasParam("start")) s_iWanted = (request->getParam("start")->value().toInt() == 2 ? 2 : 1);
  if (request->hasParam("stop")) s_iWanted = 0;
  if (request->hasParam("crash")) {
    if (s_crash.magic != WIFILOG_CRASH_MAGIC || s_crash.len > 24) {
      request->send(200, "text/plain", "none\n");
      return;
    }
    char szCrash[400];
    s_crash.szReason[sizeof(s_crash.szReason) - 1] = 0;
    int i = snprintf(szCrash, sizeof(szCrash), "%s after %lu s, pc 0x%08lx, backtrace", s_crash.szReason, (unsigned long)s_crash.uptimeS, (unsigned long)s_crash.pc);
    for (uint32_t n = 0; n < s_crash.len && i > 0 && i < (int)sizeof(szCrash) - 12; n++)
      i += snprintf(szCrash + i, sizeof(szCrash) - i, " 0x%08lx", (unsigned long)s_crash.bt[n]);
    request->send(200, "text/plain", szCrash);
    return;
  }
  if (request->hasParam("start") || request->hasParam("stop") || s_pRows == NULL) {
    char sz[160];
    snprintf(sz, sizeof(sz), "{\"wanted\":%d,\"mode\":%d,\"rows\":%lu,\"psram\":%d,\"errtx\":%d,\"errlisten\":%d}\n",
      s_iWanted, s_iMode, (unsigned long)s_nRows, psramFound() ? 1 : 0, s_iErrTx, s_iErrPromis);
    request->send(200, "application/json", sz);
    return;
  }
  int iLast = (request->hasParam("last") ? request->getParam("last")->value().toInt() : 300);
  if (iLast < 1) iLast = 1;
  if (iLast > WIFILOG_ROWS - 60) iLast = WIFILOG_ROWS - 60;    /* the oldest ones may be overwritten while sending */
  const uint32_t nEnd = s_nRows;
  uint32_t nNext = (nEnd > (uint32_t)iLast ? nEnd - (uint32_t)iLast : 0);
  bool bHead = true;
  request->send(request->beginChunkedResponse("text/csv", [nEnd, nNext, bHead](uint8_t* pBuf, size_t stMax, size_t stIndex) mutable -> size_t {
    size_t stLen = 0;
    if (bHead) {
      static const char szHead[] = "t,txok,txfail,rxap,rxapretry,beacons,ownnet,foreign,foreignretry,foreignbytes,foreignrssi,noise,rssi,channel,disconnects,reason,rtt,timeouts,infps,dropped,reconnects,freekb,temp,foreignmac,strong\n";
      if (stMax < sizeof(szHead)) return RESPONSE_TRY_AGAIN;
      memcpy(pBuf, szHead, sizeof(szHead) - 1);
      stLen = sizeof(szHead) - 1;
      bHead = false;
    }
    while (nNext < nEnd) {
      char sz[240];
      const size_t st = wifiLogLine(nNext, sz, sizeof(sz));
      if (stLen + st > stMax) return (stLen > 0 ? stLen : RESPONSE_TRY_AGAIN);
      memcpy(pBuf + stLen, sz, st);
      stLen += st;
      nNext++;
    }
    return stLen;
  }));
}

#else
#include <ESPAsyncWebServer.h>
void WifiLog_Loop() {}
void handleGetWifiLog(AsyncWebServerRequest *request) { request->send(404, "text/plain", "not supported"); }
#endif
