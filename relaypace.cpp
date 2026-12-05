/* See relaypace.h */
#include "globalincludes.h"
#include "relaypace.h"

#if defined(ESP32)
#include "ping/ping_sock.h"
#include "lwip/ip_addr.h"
#include "esp_timer.h"

#define RELAYPACE_INTERVAL_MS 500
#define RELAYPACE_TIMEOUT_MS 1000
#define RELAYPACE_BAD_MS 120      /* slower than this: send fewer frames */
#define RELAYPACE_GOOD_MS 50      /* faster than this ... */
#define RELAYPACE_GOOD_COUNT 4    /* ... this often in a row: send more frames again */
#define RELAYPACE_MAX_SKIP 3
#define RELAYPACE_IDLE_MS 5000    /* no frame for this long: stop the ping */

static esp_ping_handle_t s_hPing = NULL;
static uint32_t s_nPingIp = 0;
static volatile bool s_bPingRuns = false;
static volatile bool s_bAnswered = false;   /* the receiver answered at least once */
static volatile int s_iSkip = 0;
static volatile int s_iRttMs = -1;
static volatile int s_iGood = 0;
static volatile uint32_t s_nDropped = 0;
static volatile uint32_t s_nTimeouts = 0;
static volatile int64_t s_tLastFrameUs = 0;
static uint32_t s_nFrame = 0;

/* The callbacks run in the ping task */
static void relayPaceIdleCheck(esp_ping_handle_t hdl) {
  if (esp_timer_get_time() - s_tLastFrameUs > (int64_t)RELAYPACE_IDLE_MS * 1000) {
    s_bPingRuns = false;
    s_iSkip = 0;
    s_iGood = 0;
    esp_ping_stop(hdl);
  }
}

static void relayPaceOnSuccess(esp_ping_handle_t hdl, void* args) {
  uint32_t nMs = 0;
  esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &nMs, sizeof(nMs));
  s_iRttMs = (int)nMs;
  s_bAnswered = true;
  if (nMs > RELAYPACE_BAD_MS) {
    s_iGood = 0;
    if (s_iSkip < RELAYPACE_MAX_SKIP) s_iSkip = s_iSkip + 1;
  } else if (nMs < RELAYPACE_GOOD_MS) {
    s_iGood = s_iGood + 1;
    if (s_iGood >= RELAYPACE_GOOD_COUNT) {
      s_iGood = 0;
      if (s_iSkip > 0) s_iSkip = s_iSkip - 1;
    }
  } else {
    s_iGood = 0;
  }
  relayPaceIdleCheck(hdl);
}

static void relayPaceOnTimeout(esp_ping_handle_t hdl, void* args) {
  s_iRttMs = -1;
  s_nTimeouts = s_nTimeouts + 1;
  s_iGood = 0;
  /* Only a receiver that answered before tells us something by not answering */
  if (s_bAnswered && s_iSkip < RELAYPACE_MAX_SKIP) s_iSkip = s_iSkip + 1;
  relayPaceIdleCheck(hdl);
}

static void relayPaceStart(uint32_t ipv4) {
  if (s_hPing != NULL && s_nPingIp != ipv4) {
    esp_ping_stop(s_hPing);
    esp_ping_delete_session(s_hPing);
    s_hPing = NULL;
  }
  if (s_hPing == NULL) {
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    ip_addr_t target;
    IP_ADDR4(&target, (uint8_t)(ipv4 & 0xFF), (uint8_t)((ipv4 >> 8) & 0xFF), (uint8_t)((ipv4 >> 16) & 0xFF), (uint8_t)((ipv4 >> 24) & 0xFF));
    cfg.target_addr = target;
    cfg.count = ESP_PING_COUNT_INFINITE;
    cfg.interval_ms = RELAYPACE_INTERVAL_MS;
    cfg.timeout_ms = RELAYPACE_TIMEOUT_MS;
    cfg.data_size = 8;
    cfg.task_stack_size = 3072;
    esp_ping_callbacks_t cbs = { NULL, relayPaceOnSuccess, relayPaceOnTimeout, NULL };
    if (esp_ping_new_session(&cfg, &cbs, &s_hPing) != ESP_OK) {
      s_hPing = NULL;
      return;
    }
    s_nPingIp = ipv4;
    s_bAnswered = false;
    s_iSkip = 0;
    s_iGood = 0;
  }
  s_bPingRuns = true;
  esp_ping_start(s_hPing);
}

bool RelayPace_AllowSend(uint32_t ipv4) {
  s_tLastFrameUs = esp_timer_get_time();
  if (ipv4 == 0) return true;
  if (!s_bPingRuns || s_nPingIp != ipv4) relayPaceStart(ipv4);
  s_nFrame++;
  const int iSkip = s_iSkip;
  if (iSkip > 0 && (s_nFrame % (uint32_t)(iSkip + 1)) != 0) {
    s_nDropped = s_nDropped + 1;
    return false;
  }
  return true;
}

void RelayPace_GetStats(relaypacestats* pOut) {
  pOut->skip = s_iSkip;
  pOut->rttMs = s_iRttMs;
  pOut->dropped = s_nDropped;
  pOut->timeouts = s_nTimeouts;
}

#else

bool RelayPace_AllowSend(uint32_t ipv4) { return true; }
void RelayPace_GetStats(relaypacestats* pOut) { pOut->skip = 0; pOut->rttMs = -1; pOut->dropped = 0; pOut->timeouts = 0; }

#endif
