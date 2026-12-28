/* See relaypace.h */
#include "globalincludes.h"
#include "global.h"
#include "relaypace.h"
#include "linkwatch.h"

#if defined(ESP32)
#include "ping/ping_sock.h"
#include "lwip/ip_addr.h"
#include "esp_timer.h"

#define RELAYPACE_INTERVAL_MS 500
#define RELAYPACE_TIMEOUT_MS 1000
#define RELAYPACE_MIN_FPS 8          /* never fewer frames per second than this */
#define RELAYPACE_TOP_FPS 100        /* "no limit": more than any sender delivers */
#define RELAYPACE_DOWN_PERCENT 70    /* slow ping: rate * 0.7 */
#define RELAYPACE_UP_FPS 3           /* fast ping RELAYPACE_GOOD_COUNT times in a row: rate + 3 */
#define RELAYPACE_GOOD_COUNT 2
#define RELAYPACE_IDLE_MS 5000       /* no frame for this long: stop the ping */

static esp_ping_handle_t s_hPing = NULL;
static uint32_t s_nPingIp = 0;
static volatile bool s_bPingRuns = false;
static volatile bool s_bAnswered = false;      /* the receiver answered at least once */
static volatile int s_iPaceFps = RELAYPACE_TOP_FPS;   /* set by the ping callbacks */
static volatile int s_iInFps = 0;
static volatile int s_iRttMs = -1;
static volatile int s_iGood = 0;
static volatile uint32_t s_nDropped = 0;
static volatile uint32_t s_nTimeouts = 0;
static volatile uint32_t s_tLastFrameMs = 0;   /* 32 bit, so the ping task reads it in one piece */
static int64_t s_tPrevFrameUs = 0;
static int32_t s_iFrameUsAvg = 0;
static int32_t s_iCredit = 1000;               /* 1000 = one frame may be sent, at most 2000 */

/* New WiFi connection when the link is dead (linkwatch.h). s_linkWatch belongs to the ping task,
   the other tasks only set or read the flags. */
#define LINKPROBE_COUNT 10
static LinkWatch s_linkWatch;
static volatile bool s_bWatchClear = false;
static volatile bool s_bProbeWanted = false;    /* ping task -> main loop */
static volatile bool s_bProbeRuns = false;
static volatile bool s_bProbeDone = false;      /* probe task -> ping task */
static volatile int s_iProbeSent = 0;
static volatile int s_iProbeReceived = 0;
static volatile bool s_bReconnectWanted = false; /* ping task -> main loop */
static volatile uint32_t s_nReconnects = 0;

static bool relayWatchOn() {
#if defined(ENABLE_RELAY)
  return global::GetRelayWifiReconnect() != 0 && global::GetAmbibackWifiDirectMode() == 0;
#else
  return false;
#endif
}

static int relayPaceLimitFps() {
  const int iMax = global::GetRelayMaxFps();
  return (iMax > 0 ? iMax : RELAYPACE_TOP_FPS);
}

/* The callbacks run in the ping task */
static void relayPaceSlower() {
  s_iGood = 0;
  int iBase = s_iPaceFps;
  const int iIn = s_iInFps;
  if (iIn > 0 && iBase > iIn) iBase = iIn;     /* start from what really goes out */
  int iNew = (iBase * RELAYPACE_DOWN_PERCENT) / 100;
  if (iNew < RELAYPACE_MIN_FPS) iNew = RELAYPACE_MIN_FPS;
  s_iPaceFps = iNew;
}

static void relayPaceIdleCheck(esp_ping_handle_t hdl) {
  if ((uint32_t)(esp_timer_get_time() / 1000) - s_tLastFrameMs > RELAYPACE_IDLE_MS) {
    s_bPingRuns = false;
    s_iPaceFps = RELAYPACE_TOP_FPS;
    s_iGood = 0;
    esp_ping_stop(hdl);
  }
}

/* Ping task: one ping to the receiver was answered or not */
static void relayWatchPing(bool bOk) {
  if (s_bWatchClear) {
    s_bWatchClear = false;
    s_linkWatch.Clear();
  }
  if (!relayWatchOn()) return;
  const uint32_t tNow = (uint32_t)(esp_timer_get_time() / 1000);
  const bool bProbe = s_linkWatch.OnPing(bOk, tNow);
  if (s_bProbeDone) {
    s_bProbeDone = false;
    if (s_linkWatch.OnProbe(s_iProbeSent, s_iProbeReceived, tNow))
      s_bReconnectWanted = true;
    s_bProbeRuns = false;
  } else if (bProbe && !s_bProbeRuns) {
    s_bProbeRuns = true;
    s_bProbeWanted = true;
  }
}

static void relayPaceOnSuccess(esp_ping_handle_t hdl, void* args) {
  uint32_t nMs = 0;
  esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &nMs, sizeof(nMs));
  s_iRttMs = (int)nMs;
  s_bAnswered = true;
  if ((int)nMs > global::GetRelayPaceBadMs()) {
    relayPaceSlower();
  } else if ((int)nMs < global::GetRelayPaceGoodMs()) {
    s_iGood = s_iGood + 1;
    if (s_iGood >= RELAYPACE_GOOD_COUNT) {
      s_iGood = 0;
      int iNew = s_iPaceFps + RELAYPACE_UP_FPS;
      if (iNew > RELAYPACE_TOP_FPS) iNew = RELAYPACE_TOP_FPS;
      s_iPaceFps = iNew;
    }
  } else {
    s_iGood = 0;
  }
  relayWatchPing(true);
  relayPaceIdleCheck(hdl);
}

static void relayPaceOnTimeout(esp_ping_handle_t hdl, void* args) {
  s_iRttMs = -1;
  s_nTimeouts = s_nTimeouts + 1;
  /* Only a receiver that answered before tells us something by not answering */
  if (s_bAnswered)
    relayPaceSlower();
  else
    s_iGood = 0;
  relayWatchPing(false);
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
  }
  s_iPaceFps = RELAYPACE_TOP_FPS;
  s_iGood = 0;
  s_bWatchClear = true;
  s_bPingRuns = true;
  esp_ping_start(s_hPing);
}

static void relayPaceStop() {
  if (s_hPing != NULL)
    esp_ping_stop(s_hPing);
  s_bPingRuns = false;
  s_iPaceFps = RELAYPACE_TOP_FPS;
  s_iGood = 0;
}

static int relayPaceTargetFps(bool bPace) {
  int iFps = (bPace ? s_iPaceFps : RELAYPACE_TOP_FPS);
  const int iLimit = relayPaceLimitFps();
  return (iFps > iLimit ? iLimit : iFps);
}

bool RelayPace_AllowSend(uint32_t ipv4) {
  const int64_t tNow = esp_timer_get_time();
  s_tLastFrameMs = (uint32_t)(tNow / 1000);

  /* Incoming frame rate, averaged over about 8 frames */
  int64_t tDelta = (s_tPrevFrameUs != 0 ? tNow - s_tPrevFrameUs : 0);
  s_tPrevFrameUs = tNow;
  if (tDelta > 1000000) tDelta = 1000000;
  if (tDelta > 0) {
    s_iFrameUsAvg = (s_iFrameUsAvg == 0 ? (int32_t)tDelta : (s_iFrameUsAvg * 7 + (int32_t)tDelta) / 8);
    if (s_iFrameUsAvg > 0) s_iInFps = (int)(1000000 / s_iFrameUsAvg);
  }

  const bool bPace = (global::GetRelayPace() != 0 && ipv4 != 0);
  if (bPace || (ipv4 != 0 && relayWatchOn())) {
    if (!s_bPingRuns || s_nPingIp != ipv4) relayPaceStart(ipv4);
  } else if (s_bPingRuns) {
    relayPaceStop();
  }

  /* Spread the allowed frames evenly: every frame adds credit for the time since the last one.
     The cap must stay above one frame: credit left over after a frame belongs to the next one.
     A cap of 1000 threw it away and let through only every 1st, 2nd or 3rd frame. */
  const int iFps = relayPaceTargetFps(bPace);
  s_iCredit += (int32_t)((tDelta * iFps) / 1000);
  if (s_iCredit > 2000) s_iCredit = 2000;
  if (s_iCredit >= 900) {      /* a little early is fine: frames do not arrive exactly on time */
    s_iCredit -= 1000;
    return true;
  }
  s_nDropped = s_nDropped + 1;
  return false;
}

void RelayPace_GetStats(relaypacestats* pOut) {
  pOut->targetFps = relayPaceTargetFps(global::GetRelayPace() != 0 && s_bPingRuns);
  pOut->inFps = s_iInFps;
  pOut->rttMs = s_iRttMs;
  pOut->dropped = s_nDropped;
  pOut->timeouts = s_nTimeouts;
  pOut->reconnects = s_nReconnects;
}

/* Runs in the task of the probe */
static void relayProbeOnEnd(esp_ping_handle_t hdl, void* args) {
  uint32_t nSent = 0, nReceived = 0;
  esp_ping_get_profile(hdl, ESP_PING_PROF_REQUEST, &nSent, sizeof(nSent));
  esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &nReceived, sizeof(nReceived));
  esp_ping_delete_session(hdl);
  s_iProbeSent = (int)nSent;
  s_iProbeReceived = (int)nReceived;
  s_bProbeDone = true;
}

static bool relayProbeStart() {
  const uint32_t nGateway = (uint32_t)WiFi.gatewayIP();
  if (nGateway == 0) return false;
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  ip_addr_t target;
  IP_ADDR4(&target, (uint8_t)(nGateway & 0xFF), (uint8_t)((nGateway >> 8) & 0xFF), (uint8_t)((nGateway >> 16) & 0xFF), (uint8_t)((nGateway >> 24) & 0xFF));
  cfg.target_addr = target;
  cfg.count = LINKPROBE_COUNT;
  cfg.interval_ms = RELAYPACE_INTERVAL_MS;
  cfg.timeout_ms = RELAYPACE_TIMEOUT_MS;
  cfg.data_size = 8;
  cfg.task_stack_size = 3072;
  esp_ping_callbacks_t cbs = { NULL, NULL, NULL, relayProbeOnEnd };
  esp_ping_handle_t hProbe = NULL;
  if (esp_ping_new_session(&cfg, &cbs, &hProbe) != ESP_OK) return false;
  if (esp_ping_start(hProbe) != ESP_OK) {
    esp_ping_delete_session(hProbe);
    return false;
  }
  return true;
}

void RelayPace_Loop() {
  if (s_bProbeWanted) {
    s_bProbeWanted = false;
    if (!relayProbeStart())
      s_bProbeRuns = false;     /* no memory or no gateway: asked again later */
  }
  if (s_bReconnectWanted) {
    s_bReconnectWanted = false;
    if (relayWatchOn() && WiFi.status() == WL_CONNECTED) {
      s_nReconnects = s_nReconnects + 1;
      global::errprintf_P(PSTR("RelayPace: WiFi loses most packets, connect again (%u)\n"), (unsigned)s_nReconnects);
      global::WifiReconnect();
    }
  }
}

#else

bool RelayPace_AllowSend(uint32_t ipv4) { return true; }
void RelayPace_GetStats(relaypacestats* pOut) { pOut->targetFps = 0; pOut->inFps = 0; pOut->rttMs = -1; pOut->dropped = 0; pOut->timeouts = 0; pOut->reconnects = 0; }
void RelayPace_Loop() {}

#endif
