#ifndef goveelight_h
#define goveelight_h

/* Runs one Govee light: asks for its state, starts it, sends colors, puts it back at the end.
   Never waits: Tick() is called every few milliseconds and does what is due.
   No Arduino dependencies, host test: tests/govee_test.cpp */

#include "goveeprotocol.h"

#define GOVEE_QUERY_TRIES 2
#define GOVEE_QUERY_MS 1000          /* wait for the state before the light starts */
#define GOVEE_QUERY_LATE_MS 10000    /* ask again while running when it never answered */
#define GOVEE_GAP_MS 150             /* a H619A drops a command that follows the previous one too fast */
#define GOVEE_ENABLE_MS 20000        /* the light leaves segments mode after about a minute without it */
#define GOVEE_REFRESH_MS 1000        /* send the same colors again: UDP can get lost */
#define GOVEE_SINGLE_MS 100          /* colorwc at most 10 times per second */
#define GOVEE_TEST_MS 150            /* test light: a change of the settings shows at once */
#define GOVEE_KEEP_STATE_MS 5000     /* started again this soon: the state read before still counts */
#define GOVEE_RETRY_MS 250           /* pause after a packet that could not be sent */
#define GOVEE_GIVE_UP_MS 3000        /* stop commands: how long to try again */

enum GoveeState { GOVEE_IDLE, GOVEE_QUERY, GOVEE_START, GOVEE_STREAM, GOVEE_STOP };

/* False when the packet could not be sent (no memory in the WiFi driver, no network) */
typedef bool (*GoveeSend)(void* pCtx, const char* pszIp, const char* pData, int iLen);

/* Work buffers, shared by all lights */
struct GoveeBuffers {
  uint8_t rgb[GOVEE_MAX_SEGMENTS * 3];
  char packet[GOVEE_PACKET_MAX];
};

class GoveeLight {
public:
  GoveeLight() { memset(this, 0, sizeof(*this)); }

  GoveeState State() const { return m_state; }
  const char* Ip() const { return m_run.ip; }
  bool Answered() const { return m_bAnswered; }
  uint8_t Fps() const { return m_bFps; }

  /* bWant: the LED mode has colors for lamps. pFrame: colors of the strip, NULL while there are
     none yet; uSeq changes with every new frame. iFrameMs: shortest time between two frames.
     bTest: show the test colors of two bars, also without a frame and when switched off. */
  void Tick(uint32_t uNow, const GoveeConfig& cfg, bool bWant, bool bTest, const LampFrame* pFrame, uint32_t uSeq,
            int iFrameMs, GoveeBuffers& buf, GoveeSend pSend, void* pCtx) {
    CountFps(uNow);
    bTest = bTest && cfg.mode == GOVEE_MODE_BARS;
    bWant = cfg.ip[0] && (bTest || (bWant && cfg.enabled));
    /* The own copy of address and mode stays until the light is put back */
    const bool bKeep = bWant && strcmp(cfg.ip, m_run.ip) == 0 && cfg.mode == m_run.mode;

    if (m_state == GOVEE_IDLE) {
      if (!bWant || (pFrame == NULL && !bTest)) return;
      const bool bKnown = m_bBefore && strcmp(cfg.ip, m_run.ip) == 0 && uNow - m_uStopped < GOVEE_KEEP_STATE_MS;
      m_run = cfg;
      m_iTries = 0;
      if (!bKnown) {
        m_bBefore = m_bLate = m_bAnswered = m_bFullBrightness = false;
        Enter(GOVEE_QUERY, uNow);
      } else {
        Enter(GOVEE_START, uNow);
      }
    }
    if (m_state == GOVEE_QUERY) {
      if (!bKeep) { Enter(GOVEE_IDLE, uNow); return; }   /* nothing changed at the light yet */
      if (m_bBefore) {
        Enter(GOVEE_START, uNow + GOVEE_GAP_MS);
      } else if (Due(uNow)) {
        if (m_iTries >= GOVEE_QUERY_TRIES) {
          Enter(GOVEE_START, uNow);
        } else {
          /* Not sent: no network yet, that is no answer that failed to come */
          const bool bSent = pSend(pCtx, m_run.ip, GOVEE_STATUS, (int)sizeof(GOVEE_STATUS) - 1);
          if (bSent) m_iTries++;
          m_uNext = uNow + (bSent ? GOVEE_QUERY_MS : GOVEE_RETRY_MS);
        }
      }
    }
    if ((m_state == GOVEE_START || m_state == GOVEE_STREAM) && !bKeep)
      Enter(GOVEE_STOP, uNow + GOVEE_GAP_MS);
    if (m_state == GOVEE_START || m_state == GOVEE_STOP) Commands(uNow, buf, pSend, pCtx);
    if (m_state == GOVEE_STREAM && (pFrame != NULL || bTest)) Stream(uNow, cfg, (bTest ? NULL : pFrame), uSeq, iFrameMs, buf, pSend, pCtx);
  }

  /* Answer to devStatus from the address of this light */
  void OnStatus(const GoveeStatus& s) {
    if (m_state == GOVEE_IDLE) return;
    m_bAnswered = true;
    if (m_bBefore || m_state == GOVEE_STOP) return;
    m_before = s;
    m_bBefore = true;
    /* It already shows our color and was switched on by us: only the brightness is still its own */
    m_bLate = (m_state != GOVEE_QUERY) && s.on;
    if (m_state != GOVEE_QUERY && !s.on) {
      /* It is off: the start never arrived, for example because it had no power. Again. */
      Enter(GOVEE_START, m_uNext);
      return;
    }
    m_bFullBrightness = m_bLate && s.brightness != 0 && s.brightness != 100;
  }

private:
  GoveeConfig m_run;        /* settings the light was started with */
  GoveeState m_state;
  GoveeStatus m_before;     /* state before the start */
  bool m_bBefore, m_bLate, m_bAnswered, m_bFullBrightness, m_bFailing;
  uint8_t m_bFps, m_bFpsCount;
  int m_iStep, m_iTries;
  uint32_t m_uNext, m_uStopped, m_uFrame, m_uEnable, m_uQuery, m_uSeq, m_uFailSince, m_uFpsTime;
  uint8_t m_aColor[3];

  bool Due(uint32_t uNow) const { return (int32_t)(uNow - m_uNext) >= 0; }

  void Enter(GoveeState state, uint32_t uNext) {
    m_state = state;
    m_iStep = 0;
    m_uNext = uNext;
    m_bFailing = false;
  }

  void CountFps(uint32_t uNow) {
    if (uNow - m_uFpsTime < 1000) return;
    m_uFpsTime = uNow;
    m_bFps = m_bFpsCount;
    m_bFpsCount = 0;
  }

  /* Command of a step; 0 = nothing to do in this step, -1 = no more steps */
  int Command(char* sz, size_t st) const {
    const bool bSegments = (m_run.mode != GOVEE_MODE_SINGLE);
    const bool bState = m_bBefore && !m_bLate;
    if (m_state == GOVEE_START) {
      switch (m_iStep) {
        case 0: return (bState && m_before.on) ? 0 : goveeTurn(true, sz, st);
        /* Full brightness only when the old one is known, or it could not be put back */
        case 1: return (m_bBefore && m_before.brightness != 0 && m_before.brightness != 100) ? goveeBrightness(100, sz, st) : 0;
        case 2: return bSegments ? goveeRazerSwitch(true, sz, st) : 0;
      }
    } else {
      switch (m_iStep) {
        /* The light then goes back to its scene or color by itself */
        case 0: return bSegments ? goveeRazerSwitch(false, sz, st) : 0;
        case 1: return (m_bBefore && m_before.brightness != 0) ? goveeBrightness(m_before.brightness, sz, st) : 0;
        case 2: return (bState && !bSegments) ? goveeColor(m_before.rgb[0], m_before.rgb[1], m_before.rgb[2], m_before.kelvin, sz, st) : 0;
        case 3: return (bState && !m_before.on) ? goveeTurn(false, sz, st) : 0;
      }
    }
    return -1;
  }

  void Commands(uint32_t uNow, GoveeBuffers& buf, GoveeSend pSend, void* pCtx) {
    while (Due(uNow)) {
      const int iLen = Command(buf.packet, sizeof(buf.packet));
      if (iLen < 0) {
        if (m_state == GOVEE_STOP) {
          m_uStopped = uNow;
          Enter(GOVEE_IDLE, uNow);
        } else {
          Enter(GOVEE_STREAM, uNow);
          m_uEnable = m_uQuery = uNow;
          m_uFrame = uNow - GOVEE_REFRESH_MS;   /* first colors at once */
        }
        return;
      }
      if (iLen > 0) {
        if (!pSend(pCtx, m_run.ip, buf.packet, iLen)) {
          if (!m_bFailing) { m_bFailing = true; m_uFailSince = uNow; }
          if (m_state == GOVEE_START || uNow - m_uFailSince < GOVEE_GIVE_UP_MS) { m_uNext = uNow + GOVEE_RETRY_MS; return; }
        } else {
          m_bFailing = false;
        }
        m_uNext = uNow + GOVEE_GAP_MS;
      }
      m_iStep++;
    }
  }

  /* pFrame NULL: test colors */
  void Stream(uint32_t uNow, const GoveeConfig& cfg, const LampFrame* pFrame, uint32_t uSeq, int iFrameMs,
              GoveeBuffers& buf, GoveeSend pSend, void* pCtx) {
    if (!Due(uNow)) return;
    const bool bSegments = (m_run.mode != GOVEE_MODE_SINGLE);
    int iLen = 0;
    if (m_bFullBrightness) {
      m_bFullBrightness = false;
      iLen = goveeBrightness(100, buf.packet, sizeof(buf.packet));
    } else if (!m_bAnswered && uNow - m_uQuery >= GOVEE_QUERY_LATE_MS) {
      m_uQuery = uNow;
      iLen = snprintf(buf.packet, sizeof(buf.packet), "%s", GOVEE_STATUS);
    } else if (bSegments && uNow - m_uEnable >= GOVEE_ENABLE_MS) {
      m_uEnable = uNow;
      iLen = goveeRazerSwitch(true, buf.packet, sizeof(buf.packet));
    }
    if (iLen > 0) {
      if (!pSend(pCtx, m_run.ip, buf.packet, iLen)) m_uNext = uNow + GOVEE_RETRY_MS;
      return;
    }

    if (!bSegments && iFrameMs < GOVEE_SINGLE_MS) iFrameMs = GOVEE_SINGLE_MS;
    if (pFrame == NULL) iFrameMs = GOVEE_TEST_MS;
    const uint32_t uPassed = uNow - m_uFrame;
    const bool bRefresh = uPassed >= (pFrame == NULL ? GOVEE_TEST_MS : GOVEE_REFRESH_MS);
    if (uPassed < (uint32_t)iFrameMs || (uSeq == m_uSeq && !bRefresh)) return;
    if (bSegments) {
      const int n = (pFrame == NULL ? lampTestBars(cfg.bars, buf.rgb, GOVEE_MAX_SEGMENTS) :
        m_run.mode == GOVEE_MODE_BARS ? lampMapBars(*pFrame, cfg.bars, buf.rgb, GOVEE_MAX_SEGMENTS) :
        lampMapSegments(*pFrame, cfg.layout, buf.rgb, GOVEE_MAX_SEGMENTS));
      lampScale(buf.rgb, n, cfg.brightness);
      iLen = goveeRazerColors(buf.rgb, n, buf.packet, sizeof(buf.packet));
    } else {
      lampMapSingle(*pFrame, cfg.layout, buf.rgb);
      lampScale(buf.rgb, 1, cfg.brightness);
      if (!bRefresh && memcmp(buf.rgb, m_aColor, 3) == 0) { m_uSeq = uSeq; return; }
      memcpy(m_aColor, buf.rgb, 3);
      iLen = goveeColor(buf.rgb[0], buf.rgb[1], buf.rgb[2], 0, buf.packet, sizeof(buf.packet));
    }
    m_uSeq = uSeq;
    /* A steady rhythm although Tick() comes a few ms late */
    m_uFrame = (bSegments && uPassed < 2 * (uint32_t)iFrameMs) ? m_uFrame + iFrameMs : uNow;
    if (iLen <= 0) return;
    if (pSend(pCtx, m_run.ip, buf.packet, iLen)) m_bFpsCount++;
    else m_uNext = uNow + GOVEE_RETRY_MS;
  }
};

#endif
