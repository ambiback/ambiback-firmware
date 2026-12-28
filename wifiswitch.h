/*
 * Change of the WiFi network with a way back. No Arduino dependencies, host test:
 * tests/wifiswitch_test.cpp
 *
 * A new network is only tried: it is stored apart, taken out of the flash at the next start and
 * used for that start. Connected: it becomes the main network, the previous one stays as backup.
 * Not connected in time: back to the main network. A power loss during the try ends the same way.
 * Later: when the network in use is gone for some minutes, the other one is tried, in turns.
 * Every change of the network is a restart: with the WiFi library still busy with one network, a
 * change to another one did not work (camera controller, 2026-12-26: stuck without any network).
 */
#ifndef WIFISWITCH_H
#define WIFISWITCH_H

#include <stdint.h>
#include <string.h>

#define WIFISWITCH_TRY_MS 60000UL      /* since the start of the try; the WiFi needs some seconds of it */
#define WIFISWITCH_LOST_MS 180000UL    /* longer than most routers need for a restart */

struct wifinetwork {
  char ssid[33];
  char key[65];
  wifinetwork() { ssid[0] = 0; key[0] = 0; }
  bool Used() const { return ssid[0] != 0; }
  bool Is(const char* psz) const { return Used() && strcmp(ssid, psz) == 0; }
  /* False, and nothing changed, when it does not fit */
  bool Set(const char* pszSsid, const char* pszKey) {
    const size_t s = strlen(pszSsid), k = strlen(pszKey);
    if (s >= sizeof(ssid) || k >= sizeof(key)) return false;
    memcpy(ssid, pszSsid, s + 1);
    memcpy(key, pszKey, k + 1);
    return true;
  }
};

/* Error text for a new network, NULL when it is fine. No key: open network. */
inline const char* wifiNetworkError(const char* pszSsid, const char* pszKey) {
  const size_t s = strlen(pszSsid), k = strlen(pszKey);
  if (s == 0 || s > 32) return "invalid ssid";
  if (k == 0) return NULL;
  if (k < 8 || k > 64) return "invalid password";
  if (k == 64 && strspn(pszKey, "0123456789abcdefABCDEF") != 64) return "invalid password";
  return NULL;
}

/* Why a try failed, from the last reason of the driver */
inline const char* wifiFailText(int iReason) {
  switch (iReason) {
    case 201: case 210: case 211: case 212: return "notfound";
    case 2: case 14: case 15: case 202: case 204: return "password";
    default: return "timeout";
  }
}

class WifiSwitch {
public:
  enum Action { NONE, ACCEPT, BACK, OTHER };

  WifiSwitch() : m_bTry(false), m_bOnBackup(false), m_tSince(0) {}
  void StartTry(uint32_t tNow) { m_bTry = true; m_bOnBackup = false; m_tSince = tNow; }
  void StartOnBackup(uint32_t tNow) { m_bTry = false; m_bOnBackup = true; m_tSince = tNow; }
  void Cancel(uint32_t tNow) { m_bTry = false; m_bOnBackup = false; m_tSince = tNow; }
  bool IsTry() const { return m_bTry; }
  bool IsOnBackup() const { return m_bOnBackup; }
  /* A restart now would skip the network that has not had its turn */
  bool HoldRestart(bool bHasBackup) const { return m_bTry || (bHasBackup && !m_bOnBackup); }

  /* About once a second */
  Action Tick(bool bConnected, bool bHasBackup, uint32_t tNow) {
    if (m_bTry) {
      if (!bConnected && tNow - m_tSince < WIFISWITCH_TRY_MS) return NONE;
      m_bTry = false;
      m_tSince = tNow;
      return bConnected ? ACCEPT : BACK;
    }
    if (bConnected || !bHasBackup) { m_tSince = tNow; return NONE; }
    if (tNow - m_tSince < WIFISWITCH_LOST_MS) return NONE;
    m_tSince = tNow;
    m_bOnBackup = !m_bOnBackup;
    return OTHER;
  }

private:
  bool m_bTry, m_bOnBackup;
  uint32_t m_tSince;
};

#endif
