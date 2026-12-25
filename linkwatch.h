/*
 * Decides when a dead WiFi link is worth a new connection. No Arduino dependencies,
 * host test: tests/linkwatch_test.cpp
 *
 * Seen with a camera controller: some minutes to hours after connecting, nearly all packets get
 * lost although the station still counts as connected and the signal is good. Only connecting
 * again helps. relaypace.cpp feeds the pings to the relay receiver in here:
 * - half of the last 20 pings lost: ask for a probe of the gateway (10 pings),
 * - the probe loses half as well: the own link is bad, connect again. If the gateway answers,
 *   only the receiver is gone (switched off, restarting) and nothing happens.
 * A gateway that never answered a ping proves nothing, then there is no new connection.
 * Pause after a new connection: 30 seconds, 60 seconds when the link gets bad again within 5 minutes
 * after the pause. Never longer: while the link is dead there is no light, so trying again costs
 * nothing. (It was doubled up to 30 minutes, a bad hour then stayed dark for most of the time.)
 */
#ifndef LINKWATCH_H
#define LINKWATCH_H

#include <stdint.h>

#define LINKWATCH_WINDOW 20
#define LINKWATCH_PAUSE_MIN_MS 30000UL
#define LINKWATCH_PAUSE_MAX_MS 60000UL
#define LINKWATCH_SOON_MS 300000UL
#define LINKWATCH_PROBE_BAD_MS 15000UL    /* at least this long between two probes of a bad link */
#define LINKWATCH_PROBE_LEARN_MS 60000UL  /* good link: ask until the gateway answered once */

class LinkWatch {
public:
  /* Forget the pings, e.g. when they start again. The pause stays. */
  void Clear() { m_nBits = 0; m_iCount = 0; }

  /* One ping to the receiver. True: probe the gateway now. */
  bool OnPing(bool bOk, uint32_t tNow) {
    m_nBits = ((m_nBits << 1) | (bOk ? 0 : 1)) & ((1UL << LINKWATCH_WINDOW) - 1);
    if (m_iCount < LINKWATCH_WINDOW) m_iCount++;
    if (m_iCount < LINKWATCH_WINDOW) return false;
    const bool bBad = Lost() * 2 >= LINKWATCH_WINDOW;
    if (!bBad && m_bGateway) return false;
    if (bBad && m_bConnected && tNow - m_tConnect < m_nPause) return false;
    if (m_bProbed && tNow - m_tProbe < (bBad ? LINKWATCH_PROBE_BAD_MS : LINKWATCH_PROBE_LEARN_MS)) return false;
    m_bProbed = true;
    m_tProbe = tNow;
    return true;
  }

  /* Result of the probe. True: connect again now. */
  bool OnProbe(int iSent, int iReceived, uint32_t tNow) {
    const bool bKnown = m_bGateway;
    if (iReceived > 0) m_bGateway = true;
    if (iSent <= 0 || iReceived * 2 > iSent) return false;
    if (!bKnown && iReceived == 0) return false;
    /* The receiver may have come back while the probe ran */
    if (m_iCount < LINKWATCH_WINDOW || Lost() * 2 < LINKWATCH_WINDOW) return false;
    if (m_bConnected) {
      const uint32_t nSince = tNow - m_tConnect;
      if (nSince < m_nPause) return false;
      if (nSince < m_nPause + LINKWATCH_SOON_MS)
        m_nPause = (m_nPause * 2 > LINKWATCH_PAUSE_MAX_MS ? LINKWATCH_PAUSE_MAX_MS : m_nPause * 2);
      else
        m_nPause = LINKWATCH_PAUSE_MIN_MS;
    }
    m_bConnected = true;
    m_tConnect = tNow;
    Clear();
    return true;
  }

  int Lost() const {
    int i = 0;
    for (uint32_t n = m_nBits; n != 0; n &= n - 1) i++;
    return i;
  }

private:
  uint32_t m_nBits = 0;       /* the last pings, 1 = lost */
  int m_iCount = 0;
  bool m_bGateway = false;    /* the gateway answered at least once */
  bool m_bProbed = false;
  uint32_t m_tProbe = 0;
  bool m_bConnected = false;  /* there was a new connection because of this */
  uint32_t m_tConnect = 0;
  uint32_t m_nPause = LINKWATCH_PAUSE_MIN_MS;
};

#endif
