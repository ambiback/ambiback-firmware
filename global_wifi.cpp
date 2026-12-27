#include "globalincludes.h"
#include "global.h"
#include "udpserver.h"
#if defined(ENABLE_TCP)
# include "tcpserver.h"
#endif
#include "esp_wps.h"
#include "esp_wifi.h"
#include <GeneralUtils.h>
#include "esp_crc.h"
#include <mutex>
#include "esp_timer.h"
#include "debughelper.h"
// NAT and DHCP server headers. NAT is not available in ESP32 2.0.x.
#if defined(ENABLE_WIFI_NAT) && !(defined(ARDUINO_ESP32_RELEASE_2_0_0) || (defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR == 2))
# include "lwip/lwip_napt.h"
# include "lwip/ip.h"
# include "dhcpserver/dhcpserver.h"
# include "dhcpserver/dhcpserver_options.h"
# if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
#   include "esp_netif.h"
# else
#   include "tcpip_adapter.h"
# endif
#endif
void global::HandleWifiMode(void) {
  wifi_mode_t wifiMode = (global::GetWifiAPEnable() ? WIFI_MODE_APSTA : WIFI_MODE_STA);
  
  // Check WIFI Mode
  if (WiFi.getMode() != wifiMode) {
    WiFi.mode(wifiMode);
    _DBGPRINTF(PSTR("global:HandleWifiMode: WiFi.mode set to (%s), SoftAP Allowed: %s\n"),
      (global::GetWifiAPEnable() ? "WIFI_MODE_APSTA" : "WIFI_MODE_STA"),
# if defined(ENABLE_WIFI_AP)
      "YES"
# else
      "NO"
# endif  
    );
  } else {
    _DBGPRINTF(PSTR("global:HandleWifiMode: WiFi.mode already set to (%s), SoftAP Allowed: %s\n"),
      (global::GetWifiAPEnable() ? "WIFI_MODE_APSTA" : "WIFI_MODE_STA"),
# if defined(ENABLE_WIFI_AP)
      "YES"
# else
      "NO"
# endif  
    );
  }
}
static volatile bool s_bStaFailed = false;    /* an attempt failed or the connection was lost (event task) */
static volatile bool s_bTxPowerSet = false;

/* Highest transmit power in dBm, 0 = default of the driver. Applies at once; the driver forgets it
   when the WiFi stops, so it is set again after each connect. */
void global::ApplyWifiTxPower() {
  static int8_t iDefault = 0;
  static bool bChanged = false;
  if (iDefault == 0 && esp_wifi_get_max_tx_power(&iDefault) != ESP_OK) iDefault = 0;
  if (global::m_iWifiTxPower == 0 && !bChanged) return;
  bChanged = true;
  const esp_err_t err = esp_wifi_set_max_tx_power(global::m_iWifiTxPower == 0 ? (iDefault != 0 ? iDefault : 78) : (int8_t)(global::m_iWifiTxPower * 4));
  _DBGPRINTF(PSTR("global:ApplyWifiTxPower: %d dBm (%d)\n"), global::m_iWifiTxPower, (int)err);
}
void global::SetWifiTxPower(int iNew, bool bEpprom) {
  if (iNew != 0 && (iNew < 2 || iNew > 20)) return;
  global::m_iWifiTxPower = iNew;
  s_bTxPowerSet = false;      /* the main loop sets it within a second */
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("WifiTxPower", (byte)iNew);
}

/* Sets the WiFi radio options before the first connect. The 802.11b rates can only be changed
   while the WiFi is stopped, so this runs once per start, before WiFi.begin. Nothing happens
   with the defaults. */
void global::ApplyWifiRadioOptions(void) {
  if (global::m_bWifiRadioApplied)
    return;
  if ((WiFi.getMode() & WIFI_MODE_STA) == 0)
    return;
  global::m_bWifiRadioApplied = true;
  if (!global::m_bWifiNo11b && !global::m_bWifiNo11n)
    return;
  if (WiFi.isConnected()) {
    _DBGPRINTF(PSTR("global:ApplyWifiRadioOptions: already connected, options apply after a restart\n"));
    return;
  }
  if (global::m_bWifiNo11b) {
    esp_wifi_stop();
    global::m_iWifiRadioErr11b = (int)esp_wifi_config_11b_rate(WIFI_IF_STA, true);
    esp_wifi_start();
  }
  global::m_iWifiRadioErrProto = (int)esp_wifi_set_protocol(WIFI_IF_STA,
    WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | (global::m_bWifiNo11n ? 0 : WIFI_PROTOCOL_11N));
  _DBGPRINTF(PSTR("global:ApplyWifiRadioOptions: 11b rates %s (%d), 11n %s (%d)\n"),
    (global::m_bWifiNo11b ? "off" : "on"), global::m_iWifiRadioErr11b,
    (global::m_bWifiNo11n ? "off" : "on"), global::m_iWifiRadioErrProto);
}
void global::SetWifiNo11b(byte bNew, bool bEpprom) {
  global::m_bWifiNo11b = (bNew != 0);
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("WifiNo11b", (global::m_bWifiNo11b ? 1 : 0));
}
void global::SetWifiNo11n(byte bNew, bool bEpprom) {
  global::m_bWifiNo11n = (bNew != 0);
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("WifiNo11n", (global::m_bWifiNo11n ? 1 : 0));
}
/* Relay pacing settings (relaypace.cpp), here because global_relay.cpp is only built with ENABLE_RELAY */
void global::SetRelayPace(byte bNew, bool bEpprom) {
  global::m_bRelayPace = (bNew != 0 ? 1 : 0);
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("RlyPace", global::m_bRelayPace);
}
void global::SetRelayPaceBadMs(int iNew, bool bEpprom) {
  if (iNew < 30 || iNew > 2000) return;
  global::m_iRelayPaceBadMs = iNew;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingInt("RlyPaceBad", iNew);
}
void global::SetRelayPaceGoodMs(int iNew, bool bEpprom) {
  if (iNew < 5 || iNew > 1000) return;
  global::m_iRelayPaceGoodMs = iNew;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingInt("RlyPaceGood", iNew);
}
void global::SetRelayMaxFps(int iNew, bool bEpprom) {
  if (iNew != 0 && (iNew < 5 || iNew > 60)) return;
  global::m_iRelayMaxFps = iNew;
  if (bEpprom)
    global::m_pEepromHelper->SetSettingInt("RlyMaxFps", iNew);
}
void global::SetRelayWifiReconnect(byte bNew, bool bEpprom) {
  global::m_bRelayWifiReconnect = (bNew != 0 ? 1 : 0);
  if (bEpprom)
    global::m_pEepromHelper->SetSettingByte("RlyWifiReconn", global::m_bRelayWifiReconnect);
}
void global::HandleWifiConnectSetup(void) {
  WiFi.setAutoReconnect(false);     /* HandleWifiCheck does it */
  global::ApplyWifiRadioOptions();
  /* Try WIFI Connect */
  if (WiFi.SSID().length() > 0) {
    _DBGPRINTF(PSTR("global:HandleWifiConnectSetup: try WIFI connecting to %s ...\n"), WiFi.SSID().c_str() );
    WiFi.begin();
    _delay(1000); // give moment for background processing!
  } else {
    if (  global::GetWifiSSID() != NULL && global::GetWifiPassword() != NULL && strlen(global::GetWifiSSID()) > 0 ) {
      /* WIFI SSID/KEY Configured */
      _DBGPRINTF(PSTR("global:HandleWifiConnectSetup: WIFI SSID or KEY configured, try connecting to %s\n"), global::GetWifiSSID());
      global::ConnectWifiConfigured(global::GetWifiSSID(), global::GetWifiPassword(), true);
      _delay(1000); // give moment for background processing!
    } else {
      _DBGPRINTF(PSTR("global:HandleWifiConnectSetup: WIFI SSID EMPTY\n"));
    }
  }
}

void global::HandleWifiAPSetup(void) {
  // Set Mode if needed
  global::HandleWifiMode();

  // Handle AP Startup!
  if (global::GetWifiAPEnable()) {
    global::StartWifiAP();
  } else {
    global::StopWifiAP();
  }
}

void global::StartWifiAP(void) {
# if defined(ENABLE_WIFI_AP)
  int iChannel = random(1, 13);
  char szApPassword[WLAN_KEY_MAX];
  if (global::IsWifiProvisioningActive()) {
    global::BuildGeneratedApPasswordFromMac(global::GetDeviceIDMac(), szApPassword, WLAN_KEY_MAX);
    WiFi.softAP(global::GetDeviceAPssid(), szApPassword, iChannel);
  } else {
    WiFi.softAP(global::GetDeviceAPssid(), global::GetDeviceAPpass(), iChannel);
  }
  IPAddress myIP = WiFi.softAPIP();
  _DBGPRINTF(PSTR("global:StartWifiAP: local WIFI SSID %s with password (%d chars) started on WIFI Channel %d, IP is %s\n"),
    global::GetDeviceAPssid(),
    (int) strlen(global::IsWifiProvisioningActive() ? szApPassword : global::GetDeviceAPpass()),
    iChannel,
    myIP.toString().c_str()
  );
#   if defined(ENABLE_WIFI_NAT)
  // Give DNS servers to AP side:
  esp_err_t err;
#     if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  // ESP32 3.x: Use esp_netif API
  esp_netif_t *ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  esp_netif_t *sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_dns_info_t dns_info;

  if (!ap_netif) {
    _ERRPRINTF(PSTR("global:StartWifiAP: Failed to get AP netif handle\n"));
  } else {
    err = esp_netif_dhcps_stop(ap_netif);
    _DBGPRINTF(PSTR("global:StartWifiAP: esp_netif_dhcps_stop: err %s\n"), esp_err_to_name(err));
    
    if (sta_netif) {
      err = esp_netif_get_dns_info(sta_netif, ESP_NETIF_DNS_MAIN, &dns_info);
      _DBGPRINTF(PSTR("global:StartWifiAP: esp_netif_get_dns_info: err %s . ip_dns: " IPSTR "\n"), esp_err_to_name(err), IP2STR(&dns_info.ip.u_addr.ip4));
    }

    // Use GOOGLE DNS!
    dns_info.ip.u_addr.ip4.addr = ipaddr_addr("8.8.8.8");
    dns_info.ip.type = IPADDR_TYPE_V4;
      
    err = esp_netif_set_dns_info(ap_netif, ESP_NETIF_DNS_MAIN, &dns_info);
    _DBGPRINTF(PSTR("global:StartWifiAP: esp_netif_set_dns_info ESP_NETIF_DNS_MAIN: err %s . ip_dns:" IPSTR "\n"), esp_err_to_name(err), IP2STR(&dns_info.ip.u_addr.ip4));
    
    dhcps_offer_t opt_val = OFFER_DNS; // supply a dns server via dhcps
    err = esp_netif_dhcps_option(ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &opt_val, sizeof(dhcps_offer_t));
    _DBGPRINTF(PSTR("global:StartWifiAP: esp_netif_dhcps_option: err %s\n"), esp_err_to_name(err));

    err = esp_netif_dhcps_start(ap_netif);
    _DBGPRINTF(PSTR("global:StartWifiAP: esp_netif_dhcps_start: err %s\n"), esp_err_to_name(err));
  }
#     else
  // ESP32 2.x: Use legacy tcpip_adapter API
  tcpip_adapter_dns_info_t ip_dns;

  err = tcpip_adapter_dhcps_stop(TCPIP_ADAPTER_IF_AP);
  _DBGPRINTF(PSTR("global:StartWifiAP: tcpip_adapter_dhcps_stop: err %s\n"), esp_err_to_name(err));
  err = tcpip_adapter_get_dns_info(TCPIP_ADAPTER_IF_STA, ESP_NETIF_DNS_MAIN, &ip_dns);
  _DBGPRINTF(PSTR("global:StartWifiAP: tcpip_adapter_get_dns_info: err %s . ip_dns: " IPSTR "\n"), esp_err_to_name(err), IP2STR(&ip_dns.ip.u_addr.ip4));

  // Use GOOGLE DNS!
  ip_dns.ip.u_addr.ip4.addr = ipaddr_addr("8.8.8.8");
  ip_dns.ip.type = IPADDR_TYPE_V4;
    
  err = tcpip_adapter_set_dns_info(TCPIP_ADAPTER_IF_AP, ESP_NETIF_DNS_MAIN, &ip_dns);
  _DBGPRINTF(PSTR("global:StartWifiAP: tcpip_adapter_set_dns_info ESP_NETIF_DNS_MAIN: err %s . ip_dns:" IPSTR "\n"), esp_err_to_name(err), IP2STR(&ip_dns.ip.u_addr.ip4));
  
  dhcps_offer_t opt_val = OFFER_DNS; // supply a dns server via dhcps
  tcpip_adapter_dhcps_option(ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &opt_val, 1);

  err = tcpip_adapter_dhcps_start(TCPIP_ADAPTER_IF_AP);
  _DBGPRINTF(PSTR("global:StartWifiAP: tcpip_adapter_dhcps_start: err %s\n"), esp_err_to_name(err));
#     endif
#   endif
# endif  
}
void global::StopWifiAP(void) {
  WiFi.softAPdisconnect(true);
  _DBGPRINTF(PSTR("global:StopWifiAP: local WIFI SSID %s stopped\n"),global::GetDeviceAPssid());
}

# if defined(ENABLE_WIFI_AP)

void global::SetWifiProvisioningToken(char* pszNew) {
  size_t strLen = 0;
  if (pszNew != NULL) {
    strLen = strlen(pszNew);
    if (strLen >= WIFI_PROVISIONING_TOKEN_MAX) {
      strLen = WIFI_PROVISIONING_TOKEN_MAX - 1;
    }
    memcpy(global::m_wifi_provisioning_token, pszNew, strLen);
    global::m_wifi_provisioning_token[strLen] = '\0';
  } else {
    global::m_wifi_provisioning_token[0] = '\0';
  }
}

void global::SetWifiProvisioningCredentials(char* pszSSID, char* pszPassword) {
  size_t strLen = 0;
  if (pszSSID != NULL) {
    strLen = strlen(pszSSID);
    if (strLen >= WLAN_SSID_MAX) {
      strLen = WLAN_SSID_MAX - 1;
    }
    memcpy(global::m_wifi_provisioning_ssid, pszSSID, strLen);
    global::m_wifi_provisioning_ssid[strLen] = '\0';
  } else {
    global::m_wifi_provisioning_ssid[0] = '\0';
  }

  strLen = 0;
  if (pszPassword != NULL) {
    strLen = strlen(pszPassword);
    if (strLen >= WLAN_KEY_MAX) {
      strLen = WLAN_KEY_MAX - 1;
    }
    memcpy(global::m_wifi_provisioning_password, pszPassword, strLen);
    global::m_wifi_provisioning_password[strLen] = '\0';
  } else {
    global::m_wifi_provisioning_password[0] = '\0';
  }

  _DBGPRINTF(PSTR("global:SetWifiProvisioningCredentials: staged SSID=%s passwordLen=%d\n"),
    global::m_wifi_provisioning_ssid,
    strlen(global::m_wifi_provisioning_password));
}

bool global::ValidateWifiProvisioningToken(char* pszToken) {
  if (pszToken == NULL || strlen(pszToken) == 0) {
    _DBGPRINTF(PSTR("global:ValidateWifiProvisioningToken: empty token\n"));
    return false;
  }
  bool bValid = strcmp(pszToken, global::m_wifi_provisioning_token) == 0;
  _DBGPRINTF(PSTR("global:ValidateWifiProvisioningToken: providedLen=%d storedLen=%d valid=%s\n"),
    strlen(pszToken),
    strlen(global::m_wifi_provisioning_token),
    (bValid ? "TRUE" : "FALSE"));
  return bValid;
}

void global::BuildGeneratedApPasswordFromMac(char* pszMac, char* pszOut, size_t stOutLen) {
  if (pszOut == NULL || stOutLen == 0) {
    return;
  }

  if (pszMac == NULL || strlen(pszMac) == 0) {
    pszOut[0] = '\0';
    return;
  }

  uint32_t crcMac = esp_crc32_le((uint32_t)AMBIBACK_AP_PASSWORD_SEED, (uint8_t const *)pszMac, strlen(pszMac));
  snprintf_P(pszOut, stOutLen, PSTR("%.12u"), crcMac);
}

unsigned long global::GetWifiProvisioningTimeoutMs(void) {
  return (unsigned long)global::m_bWifiProvisioningTimeoutMinutes * 60000UL;
}

unsigned long global::GetWifiProvisioningExpiresIn(void) {
  if (!global::m_bWifiProvisioningActive || global::m_lWifiProvisioningDeadline == 0) {
    return 0;
  }
  unsigned long timeNow = millis();
  if (timeNow >= global::m_lWifiProvisioningDeadline) {
    return 0;
  }
  return global::m_lWifiProvisioningDeadline - timeNow;
}

void global::ClearWifiProvisioning(void) {
  global::m_bWifiProvisioningActive = false;
  global::m_bWifiProvisioningPending = false;
  global::m_lWifiProvisioningStarted = 0;
  global::m_lWifiProvisioningDeadline = 0;
  global::m_wifi_provisioning_token[0] = '\0';
  global::m_wifi_provisioning_ssid[0] = '\0';
  global::m_wifi_provisioning_password[0] = '\0';
  global::m_bWifiProvisioningPhysical = false;
}

void global::StartWifiProvisioning(bool bForce) {
  if (!bForce && !global::GetWifiProvisioningEnabled()) {
    global::ClearWifiProvisioning();
    return;
  }

  if (global::m_bWifiProvisioningActive) {
    global::HandleWifiAPSetup();
    return;
  }

  uint32_t seedA = esp_random();
  uint32_t seedB = esp_random();

  global::m_bWifiProvisioningActive = true;
  global::m_bWifiProvisioningPending = false;
  global::m_lWifiProvisioningStarted = millis();
  global::m_lWifiProvisioningDeadline = global::m_lWifiProvisioningStarted + global::GetWifiProvisioningTimeoutMs();
  global::SetWifiTryWPS(false);
  global::SetForceWifiTryWPS(false);
  snprintf_P(global::m_wifi_provisioning_token, WIFI_PROVISIONING_TOKEN_MAX, PSTR("%08lX%08lX"), (unsigned long)seedA, (unsigned long)seedB);

  // Force-enable the SoftAP at runtime for the boot provisioning window without touching EEPROM.
  if (!global::GetWifiAPEnable()) {
    global::SetWifiAPEnable(1, false);
  }
  global::HandleWifiAPSetup();
}

void global::StopWifiProvisioning(void) {
  bool bApWasEnabled = global::GetWifiAPEnable();
  _DBGPRINTF(PSTR("global:StopWifiProvisioning: active=%d pending=%d apEnabled=%d stagedSSID=%s\n"),
    global::m_bWifiProvisioningActive,
    global::m_bWifiProvisioningPending,
    bApWasEnabled,
    global::GetWifiProvisioningSSID());
  global::ClearWifiProvisioning();
  if (bApWasEnabled) {
    global::SetWifiAPEnable(0, false);
    global::HandleWifiMode();
    global::StopWifiAP();
    _DBGPRINTF(PSTR("global:StopWifiProvisioning: SoftAP stopped, WiFi mode now=%d status=%s\n"),
      WiFi.getMode(),
      global::GetWifiStatusTxt(WiFi.status()));
  }
}

// Decides at boot whether the setup window opens. Configured devices stay closed
// unless the user power-cycles them several times in a row.
void global::HandleProvisioningBoot(void) {
  byte bPowerOns = 0;
  if (esp_reset_reason() == ESP_RST_POWERON) {
    bPowerOns = global::m_pEepromHelper->GetSettingByte("BootCnt", 0) + 1;
  }
  if (bPowerOns >= WIFI_PROVISIONING_POWER_CYCLES) {
    global::m_pEepromHelper->SetSettingByte("BootCnt", 0);
    global::OpenProvisioningByUser();
    return;
  }
  global::m_pEepromHelper->SetSettingByte("BootCnt", bPowerOns);

  if (strlen(global::GetWifiSSID()) == 0) {
    global::StartWifiProvisioning();
  } else if (global::GetWifiProvisioningEnabled()) {
    // Same end state as an expired window: the SoftAP stays off at runtime.
    global::SetWifiAPEnable(0, false);
  }
}

// Physical presence (button or power cycles) opens the window and allows a new claim.
void global::OpenProvisioningByUser(void) {
  if (global::m_bWifiProvisioningActive) {
    global::m_lWifiProvisioningDeadline = millis() + global::GetWifiProvisioningTimeoutMs();
    global::HandleWifiAPSetup();
  } else {
    global::StartWifiProvisioning(true);
  }
  global::m_bWifiProvisioningPhysical = true;
}

bool global::CanClaimDevice(void) {
  return global::m_bWifiProvisioningActive && (!global::IsDeviceClaimed() || global::m_bWifiProvisioningPhysical);
}

bool global::ValidateClaimKey(const char* pszKey) {
  if (pszKey == NULL || !global::IsDeviceClaimed() || strlen(pszKey) != DEVICE_CLAIM_KEY_LEN) {
    return false;
  }
  byte bDiff = 0;
  for (int i = 0; i < DEVICE_CLAIM_KEY_LEN; i++) {
    bDiff |= (byte)pszKey[i] ^ (byte)global::m_szClaimKey[i];
  }
  return bDiff == 0;
}

bool global::SetClaimKey(const char* pszKey, bool bEpprom) {
  if (pszKey == NULL || strlen(pszKey) != DEVICE_CLAIM_KEY_LEN) {
    return false;
  }
  for (int i = 0; i < DEVICE_CLAIM_KEY_LEN; i++) {
    if (!isxdigit((unsigned char)pszKey[i])) {
      return false;
    }
  }
  memcpy(global::m_szClaimKey, pszKey, DEVICE_CLAIM_KEY_LEN);
  global::m_szClaimKey[DEVICE_CLAIM_KEY_LEN] = '\0';
  if (bEpprom) {
    global::m_pEepromHelper->SetSettingString("ClaimKey", global::m_szClaimKey, DEVICE_CLAIM_KEY_LEN + 1);
  }
  return true;
}

void global::HandleWifiProvisioningWindow(void) {
  static bool bPowerCycleEnded = false;
  if (!bPowerCycleEnded && millis() > WIFI_PROVISIONING_POWER_CYCLE_MS) {
    bPowerCycleEnded = true;
    if (global::m_pEepromHelper->GetSettingByte("BootCnt", 0) != 0) {
      global::m_pEepromHelper->SetSettingByte("BootCnt", 0);
    }
  }

  if (!global::m_bWifiProvisioningActive) {
    return;
  }

  if (global::GetWifiProvisioningExpiresIn() == 0) {
    _DBGPRINTF(PSTR("global:HandleWifiProvisioningWindow: provisioning boot window expired, disabling AP\n"));
    global::StopWifiProvisioning();
  }
}
# endif

# if defined(ENABLE_WIFI_NAT)
// NAT functions are not available in ESP32 2.0.x Arduino framework (missing from precompiled lwip library)
// They work in ESP-IDF but not in Arduino framework versions 2.0.x
# if !(defined(ARDUINO_ESP32_RELEASE_2_0_0) || (defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR == 2))
void global::HandleWifiAPNAT(void) {
  if (global::GetWifiAPEnable()) {
    ip_napt_enable(WiFi.softAPIP(), 1);
    _DBGPRINTF(PSTR("global:HandleWifiAPNAT: Enabled IP NAT on AP Interface with IP %s\n"), WiFi.softAPIP().toString().c_str() );
  }
}
void global::AddPortMappingWifiAPNAT(u16_t sourcePort, u32_t destAddr, u16_t destPort) {
  /*  
   *   HTTP_PORT_FORWARD
  */
  uint32_t sourceAddr = WiFi.localIP();

  if (htonl(destAddr) > 0xC0A80401 && htonl(destAddr) < 0xC0A804FF) {
    // Perform Port Mapping  
    ip_portmap_add(IP_PROTO_TCP, sourceAddr, sourcePort, destAddr, destPort);
    _DBGPRINTF(PSTR("global:AddPortMappingWifiAPNAT: Add portforwarding from %d.%d.%d.%d:%d to %d.%d.%d.%d:%d\n"), 
      sourceAddr & 0xFF, (sourceAddr >> 8) & 0xFF, (sourceAddr >> 16) & 0xFF, (sourceAddr >> 24) & 0xFF,
      sourcePort,
      destAddr & 0xFF, (destAddr >> 8) & 0xFF, (destAddr >> 16) & 0xFF, (destAddr >> 24) & 0xFF,
      destPort
    );
    global::SetClientConnectedIsNat(true);
  } else {
    _DBGPRINTF(PSTR("global:AddPortMappingWifiAPNAT: SKIP portforwarding, not in internal network: %d.%d.%d.%d\n"), 
      destAddr & 0xFF, (destAddr >> 8) & 0xFF, (destAddr >> 16) & 0xFF, (destAddr >> 24) & 0xFF);
    global::SetClientConnectedIsNat(false);
  }
}
void global::RemovePortMappingWifiAPNAT(u16_t sourcePort) {
  ip_portmap_remove(IP_PROTO_TCP, sourcePort);
  _DBGPRINTF(PSTR("global:RemovePortMappingWifiAPNAT: Remove portforwarding for Port %d\n"), sourcePort);
  global::SetClientConnectedIsNat(false);
}
# else
// ESP32 2.0.x: NAT functions not available, provide stub implementations
void global::HandleWifiAPNAT(void) {
  _DBGPRINTF(PSTR("global:HandleWifiAPNAT: NAT not available in ESP32 2.0.x Arduino framework\n"));
}
void global::AddPortMappingWifiAPNAT(u16_t sourcePort, u32_t destAddr, u16_t destPort) {
  _DBGPRINTF(PSTR("global:AddPortMappingWifiAPNAT: NAT not available in ESP32 2.0.x Arduino framework\n"));
  global::SetClientConnectedIsNat(false);
}
void global::RemovePortMappingWifiAPNAT(u16_t sourcePort) {
  _DBGPRINTF(PSTR("global:RemovePortMappingWifiAPNAT: NAT not available in ESP32 2.0.x Arduino framework\n"));
  global::SetClientConnectedIsNat(false);
}
# endif
# endif
void global::HandleWifiWPS(void* pVoidEsp32wps_config) {
  // Cast pointer
  esp_wps_config_t* pEsp32wps_config = (esp_wps_config_t*)pVoidEsp32wps_config;
  
  /* Check for WPS Mode */
  if (global::GetWifiTryWPS()) {
    // Turn off control LED
    global::ToggleCtlLedOff();

    _DBGPRINTF("global:HandleWifiWPS: WIFI begin WPS ...\n");
      
    /* Disconnect again to be on safe side */
    global::WIFIDisconnect((char*) WiFi.SSID().c_str());

    // Set Mode if needed
    global::HandleWifiMode();
      
    esp_wifi_wps_enable(pEsp32wps_config);
#if defined(WIFI_SETSLEEP)
    // Do not use
    WiFi.setSleep(false);
#endif
    bool wpsSuccess = false; 
    _DBGPRINTF(PSTR("global:HandleWifiWPS: call esp_wifi_wps_start\n"));
    Serial.setDebugOutput(true);
    esp_err_t espRet = esp_wifi_wps_start(0);
    Serial.setDebugOutput(false);
    if (espRet == ESP_OK) {
      unsigned long timeWpsWaitStart = millis(); 
      _DBGPRINTF(PSTR("global:HandleWifiWPS: SUCCESS esp_wifi_wps_start Timeout %d\n"), DEFAULT_WPS_TIMOUT);

      do {
        if (WiFi.status() == WL_CONNECTED) {
          wpsSuccess = true; 
        } else {
          _DBGPRINTF(PSTR("global:HandleWifiWPS: WAIT for esp_wifi_wps_start %d / %d WPS Success = %s\n"), (global::g_timeNow-timeWpsWaitStart), DEFAULT_WPS_TIMOUT, (wpsSuccess ? "TRUE" : "FALSE"));
          _delay(1000); 
          global::TogglePwrLed();
          global::g_timeNow = millis(); 
        }
      } while (global::GetWifiTryWPS() && !wpsSuccess && (global::g_timeNow-timeWpsWaitStart) < DEFAULT_WPS_TIMOUT); // Loop until success or TIMEOUT hits 
      if (!wpsSuccess) {
        _DBGPRINTF(PSTR("global:HandleWifiWPS: WPS FAILED after Timeout %d', rebooting\n"), DEFAULT_WPS_TIMOUT );
        global::RebootController("wps"); 
      }
    } else {
      _DBGPRINTF(PSTR("global:HandleWifiWPS: FAIL esp_wifi_wps_start with return '%d'/'%s'\n"), espRet, GeneralUtils::errorToString(espRet) );
    }
    
    /* Check for result **/
    if(wpsSuccess && WiFi.SSID().length() > 0 && WiFi.psk().length() > 0 ) {
      _DBGPRINTF(PSTR("global:HandleWifiWPS: WPS Successfully connected to '%s', Key (%d chars), IP Address is: %s\n"), 
        WiFi.SSID().c_str(),
        (int) WiFi.psk().length(),
        WiFi.localIP().toString().c_str());

      // Save Settings to EEPROM no done in GLOBAL!
      global::SetWifiSSID((char*) WiFi.SSID().c_str()); 
      global::SetWifiPassword((char*) WiFi.psk().c_str()); 

      // Force Write Changes to EEPROM
      global::m_pEepromHelper->CommitChanges();
      _yield(); 

      // Perform Software Reset of device
      global::RebootController("wps");
      _delay(1000); 
    } else {
      _DBGPRINTF(PSTR("global:HandleWifiWPS: WPS Failed with timeout '%d'\n"), (millis() - global::g_timeWIFICheck));
    }
    
    /* disable WPS check */
    global::SetWifiTryWPS(false);
  }
}
/* --- Change of the WiFi network, rules in wifiswitch.h ---
   m_wifi_ssid / m_wifi_password are the network in use, s_wifiMain is the saved one. */
static WifiSwitch s_wifiSwitch;
static wifinetwork s_wifiMain, s_wifiBackup, s_wifiNew;
static std::mutex s_wifiSwitchMutex;      /* loop, async_tcp */
static const char* s_pszSwitchState = "";
static const char* s_pszSwitchReason = "";
static volatile int s_iLastDisconnect = 0;

static void useWifiNetwork(const wifinetwork& net) {
  global::SetWifiSSID((char*) net.ssid, false);
  global::SetWifiPassword((char*) net.key, false);
}

/* Kept over a software restart: which network comes next, and how the last try ended */
#define WIFISWITCH_RTC_MAGIC 0x57535731
struct wifiswitchrtc { uint32_t magic; uint8_t onBackup; uint8_t failed; uint16_t reason; char ssid[33]; };
RTC_NOINIT_ATTR static wifiswitchrtc s_switchRtc;
static esp_timer_handle_t s_hTryTimer = NULL;

static void restartForWifi(bool bBackup, bool bFailed) {
  memset(&s_switchRtc, 0, sizeof(s_switchRtc));
  s_switchRtc.onBackup = bBackup;
  s_switchRtc.failed = bFailed;
  s_switchRtc.reason = (uint16_t)s_iLastDisconnect;
  if (bFailed) strlcpy(s_switchRtc.ssid, s_wifiNew.ssid, sizeof(s_switchRtc.ssid));
  s_switchRtc.magic = WIFISWITCH_RTC_MAGIC;
  DebugHelper::NoteRestart("wifiswitch");
  esp_restart();
}

/* End of the try in the timer task: does not depend on the main loop or the WiFi library */
static void tryTimeout(void* pArg) {
  if (s_wifiSwitch.IsTry() && WiFi.status() != WL_CONNECTED) restartForWifi(false, true);
}

/* From LoadSettings, after the main network was read */
void global::LoadWifiSwitch() {
  s_wifiMain.Set(global::GetWifiSSID(), global::GetWifiPassword());
  global::m_pEepromHelper->LoadWifiNetwork("WifiBakSSID", "WifiBakKEY", s_wifiBackup);
  const bool bRtc = s_switchRtc.magic == WIFISWITCH_RTC_MAGIC && esp_reset_reason() == ESP_RST_SW;
  s_switchRtc.magic = 0;
  if (bRtc && s_switchRtc.failed) {
    s_switchRtc.ssid[sizeof(s_switchRtc.ssid) - 1] = 0;
    s_wifiNew.Set(s_switchRtc.ssid, "");
    s_pszSwitchState = "failed";
    s_pszSwitchReason = wifiFailText(s_switchRtc.reason);
  }
  if (global::m_pEepromHelper->LoadWifiNetwork("WifiNewSSID", "WifiNewKEY", s_wifiNew)) {
    /* Out of the flash first: whatever happens now, the next start uses the main network */
    global::m_pEepromHelper->SaveWifiNetwork("WifiNewSSID", "WifiNewKEY", wifinetwork());
    s_pszSwitchState = "trying";
    s_pszSwitchReason = "";
    esp_timer_create_args_t args = {};
    args.callback = tryTimeout;
    args.name = "wifitry";
    if (esp_timer_create(&args, &s_hTryTimer) != ESP_OK || esp_timer_start_once(s_hTryTimer, WIFISWITCH_TRY_MS * 1000ULL) != ESP_OK) {
      s_pszSwitchState = "failed";      /* no way back without the timer: do not try */
      s_pszSwitchReason = "timeout";
      return;
    }
    s_wifiSwitch.StartTry(millis());
    useWifiNetwork(s_wifiNew);
  } else if (bRtc && s_switchRtc.onBackup && s_wifiBackup.Used()) {
    s_wifiSwitch.StartOnBackup(millis());
    useWifiNetwork(s_wifiBackup);
  }
}

const char* global::RequestWifiSwitch(const char* pszSsid, const char* pszKey) {
  std::lock_guard<std::mutex> lock(s_wifiSwitchMutex);
  if (s_wifiSwitch.IsTry()) return "busy";
  if (pszKey == NULL) {
    if (s_wifiBackup.Is(pszSsid)) pszKey = s_wifiBackup.key;
    else if (s_wifiMain.Is(pszSsid)) pszKey = s_wifiMain.key;
    else return "password missing";
  }
  const char* pszError = wifiNetworkError(pszSsid, pszKey);
  if (pszError != NULL) return pszError;
  wifinetwork net;
  net.Set(pszSsid, pszKey);
  if (!global::m_pEepromHelper->SaveWifiNetwork("WifiNewSSID", "WifiNewKEY", net)) {
    global::m_pEepromHelper->SaveWifiNetwork("WifiNewSSID", "WifiNewKEY", wifinetwork());
    return "not saved";
  }
  return NULL;
}

bool global::ForgetWifiBackup() {
  std::lock_guard<std::mutex> lock(s_wifiSwitchMutex);
  if (s_wifiSwitch.IsTry() || s_wifiSwitch.IsOnBackup()) return false;
  s_wifiBackup = wifinetwork();
  return global::m_pEepromHelper->SaveWifiNetwork("WifiBakSSID", "WifiBakKEY", s_wifiBackup);
}

void global::GetWifiSwitchInfo(wifiswitchinfo* pInfo) {
  std::lock_guard<std::mutex> lock(s_wifiSwitchMutex);
  strcpy(pInfo->szMain, s_wifiMain.ssid);
  strcpy(pInfo->szBackup, s_wifiBackup.ssid);
  strcpy(pInfo->szNew, s_wifiNew.ssid);
  pInfo->pszState = s_pszSwitchState;
  pInfo->pszReason = s_pszSwitchReason;
  pInfo->bOnBackup = s_wifiSwitch.IsOnBackup();
}

/* The restarts of "If Wi-Fi is lost" wait until the backup network had its turn */
bool global::HoldWifiRestart() { return s_wifiSwitch.HoldRestart(s_wifiBackup.Used()); }
/* Leaving a network ourselves (8) says nothing about why it did not work */
void global::NoteWifiDisconnect(int iReason) {
  if (iReason == WIFI_REASON_ASSOC_LEAVE) return;
  s_iLastDisconnect = iReason;
  s_bStaFailed = true;
}

/* Every second from the main loop, also while HandleWifiCheck is switched off */
void global::HandleWifiSwitch() {
  std::lock_guard<std::mutex> lock(s_wifiSwitchMutex);
  const bool bBefore = s_wifiSwitch.IsOnBackup();
  switch (s_wifiSwitch.Tick(WiFi.status() == WL_CONNECTED, s_wifiBackup.Used(), millis())) {
    case WifiSwitch::ACCEPT:
      _DBGPRINTF(PSTR("global:HandleWifiSwitch: new network %s works, saved\n"), s_wifiNew.ssid);
      s_pszSwitchState = "ok";
      if (s_wifiMain.Used() && !s_wifiMain.Is(s_wifiNew.ssid)) {
        s_wifiBackup = s_wifiMain;
        global::m_pEepromHelper->SaveWifiNetwork("WifiBakSSID", "WifiBakKEY", s_wifiBackup);
      }
      s_wifiMain = s_wifiNew;
      global::m_pEepromHelper->SaveWifiNetwork("WifiSSID", "WifiKEY", s_wifiMain);
      return;
    case WifiSwitch::BACK:
      restartForWifi(false, true);
      return;
    case WifiSwitch::OTHER:
      global::errprintf_P(PSTR("global:HandleWifiSwitch: WiFi lost for minutes, restart with %s\n"), (bBefore ? s_wifiMain.ssid : s_wifiBackup.ssid));
      restartForWifi(!bBefore, false);
      return;
    default:
      return;
  }
}

/* State of the connection for HandleWifiCheck (main loop) */
static bool s_bStaLost = false;
static bool s_bStaStuck = false;
static bool s_bStaWasConnected = false;
static uint32_t s_tStaLostCount = 0;

/* From the main loop only: connect to the same network again */
void global::WifiReconnect() {
  s_bStaFailed = false;
  WiFi.reconnect();
  global::SetWifiTryConnect(true);
  global::g_timeWIFITryConnect = millis();
}

void global::HandleWifiCheck() {
#if defined(ENABLE_WIFI_AP)
  global::HandleWifiProvisioningWindow();
#endif

  if (!global::GetWifiConnectCheck()) {
      _DBGPRINTF_ULTRA(PSTR("global:HandleWifiCheck: WifiEnableCheck is DISABLED\n"));
      /* Update global::g_timeWIFICheck */
      global::g_timeWIFICheck = millis();
  } else {
    /* Update global::g_timeWIFICheck */
    global::g_timeWIFICheck = millis();

    /* WIFI Checking Code */
    if (WiFi.status() == WL_CONNECTED) {
      s_bStaWasConnected = true;
      s_bStaStuck = false;
      if (s_bStaLost) {
        s_bStaLost = false;
        global::SetWifiTryConnect(false);
        global::SetWifiTryReConnect(false);
        global::g_timeWIFITryConnectCount = 0;
        global::ToggleCtlLedOn();
      }
      if (!s_bTxPowerSet) {
        s_bTxPowerSet = true;
        global::ApplyWifiTxPower();
      }
      if (!global::GetWifiConnected()) {
        /* Set Connected State */
        global::SetWifiConnected(true);
        global::SetWifiTryConnect(false);
        global::SetWifiTryReConnect(false);
        
        // Make sure we reset WifiTry counter
        global::g_timeWIFITryConnectCount = 0;

        // Turn ON Power LED 
        global::ToggleCtlLedOn();

        _DBGPRINTF(PSTR("global:HandleWifiCheck: WIFI Succcessfully connected to '%s', IP Address is: %s\n"),
          WiFi.SSID().c_str(), 
          WiFi.localIP().toString().c_str());

        // Start Network Services if first time!
        if (!global::GetNetworkStarted()) {
          // Start Servers now!
          global::HandleStartServers();
#if defined(ENABLE_RELAY)
          UdpServer::m_pUdpServer->SendUdpDiscoverBroadcast();
#endif
          global::SetNetworkStarted(true); 
          _DBGPRINTF(PSTR("global:HandleWifiCheck: Network Services started\n"));  
        }

        // Turn off control LED
        global::ToggleCtlLedOn();

        // Scan available Networks
        global::WIFIScanChannels();
      } else {
        /* Ten checks (seconds) in a row: the name is also empty for a moment while the WiFi connects again */
        static byte iNoSsid = 0;
        if (WiFi.SSID().length() == 0 && !global::GetWifiTryWPS()) iNoSsid++;
        else iNoSsid = 0;
        if (iNoSsid >= 10) {
          _ERRPRINTF(PSTR("global:HandleWifiCheck: FATAL ERROR, WIFI Status is CONNECTED but SSID is empty! FORCE REBOOT NOW\n"));
          global::RebootController("nossid");
          _delay(1000); 
        }
      }
    } else {
      /* Any other state, also WL_STOPPED of newer cores. This is the only place that connects again:
         the event task only notes (NoteWifiDisconnect), the automatic of the library is off. */
      if (!s_bStaLost) {
        s_bStaLost = true;
        s_bTxPowerSet = false;
        s_tStaLostCount = millis();
        if (s_bStaWasConnected && global::GetWifiFailHandling() == WIFI_FAIL_REBOOT && !global::HoldWifiRestart()) {
          global::errprintf_P(PSTR("global:HandleWifiCheck: Disconnected: REBOOT\n"));
          global::RebootController("wifilost");
          _delay(1000);
        }
      }
      /* Without a network set up there is nothing to fail (setup by access point or WPS) */
      if (global::GetWifiSSID() == NULL || global::GetWifiSSID()[0] == '\0')
        s_tStaLostCount = millis();
      if ((millis() - s_tStaLostCount) > DEFAULT_WIFI_CONNECT_TIMEOUT) {
        s_tStaLostCount = millis();
        global::g_timeWIFITryConnectCount++;
        if ((global::g_timeWIFITryConnectCount > DEFAULT_WIFI_REBOOT_AFTER_FAILS &&
             global::GetWifiFailHandling() == WIFI_FAIL_RECONNECTREBOOT && !global::HoldWifiRestart()) ||
            global::g_timeWIFITryConnectCount > DEFAULT_WIFI_FORCE_REBOOT_AFTER_FAILS) {
          global::errprintf_P(PSTR("global:HandleWifiCheck: Reconnect failed %d times, REBOOT\n"), (int)global::g_timeWIFITryConnectCount);
          global::RebootController("wififails");
          _delay(1000);
        }
      }
      /* The access point refused or was not found: next try after 3 s, not only after the timeout */
      if (s_bStaFailed && (millis() - global::g_timeWIFITryConnect) > 3000) {
        s_bStaFailed = false;
        global::SetWifiTryConnect(false);
        global::SetWifiTryReConnect(false);
      }
      if (!global::GetWifiTryConnect() && !global::GetWifiTryReConnect()) {
        if (s_bStaStuck || (int)WiFi.status() == 254 /* WL_STOPPED */) {
          s_bStaStuck = false;
          _DBGPRINTF(PSTR("global:HandleWifiCheck: FORCE DISCONNECT!\n"));
          global::WIFIDisconnect(NULL);
        }

        // Set Mode if needed
        global::HandleWifiMode();
                  
        // Check if WIFI is configured
        if (  global::GetWifiSSID() == NULL || 
              global::GetWifiPassword() == NULL ||
              strlen(global::GetWifiSSID()) == 0 ){
          /* WIFI SSID/KEY Not Configured */
          _DBGPRINTF(PSTR("global:HandleWifiCheck: WIFI SSID or KEY not configured ...\n"));
                
          if (  global::GetForceWifiTryWPS() == true ) {
            /* Force WPS first time */
            _DBGPRINTF(PSTR("global:HandleWifiCheck: First Loop, forcing WPS Mode once ...\n"));
            global::SetWifiTryWPS(true);
            global::SetWifiTryConnect(false);
            global::SetWifiTryReConnect(false);

            /* We need to disconnect WIFI in anycase */
            global::WIFIDisconnect(NULL);
            // Set Mode if needed
            global::HandleWifiMode();
          } else {
            _DBGPRINTF(PSTR("global:HandleWifiCheck: ForceWifiTryWPS=false...\n"));
          }
        } else {
          // Toggle control LED On
          global::ToggleCtlLedOn(); 

#if defined(WIFI_SETSLEEP)
          // Disable WIFI Sleeps!
          WiFi.setSleep(false);
#endif

          /* Try WIFI Connect */
          global::ApplyWifiRadioOptions();
          _DBGPRINTF(PSTR("global:HandleWifiCheck: try WIFI connecting to %s (key %d chars)...\n"), global::GetWifiSSID(), (int) strlen(global::GetWifiPassword()));
          s_bStaFailed = false;
          WiFi.begin(global::GetWifiSSID(), global::GetWifiPassword());

          global::SetWifiTryConnect(true);
          global::g_timeWIFITryConnect = millis();
        }

        // Force WPS Done
        global::SetForceWifiTryWPS(false);
      } else {
        // Toggle control LED
        global::ToggleCtlLed(255,128,0); 

        // Do fancy LED blink stuff
        unsigned long timePassed = (millis() - global::g_timeButtonPressed); 
        if (timePassed > 0) {
          if ((timePassed / 500) % 2 == 0) {
            global::TogglePwrLed(48,192,255); 
          }
        }
         
        // Check for timeout
        if ( (millis() - global::g_timeWIFITryConnect) > DEFAULT_WIFI_CONNECT_TIMEOUT) {
          _DBGPRINTF(PSTR("global:HandleWifiCheck: WIFI timeout connecting to %s (key %d chars), retry ...\n"), global::GetWifiSSID(), (int) strlen(global::GetWifiPassword()));
          s_bStaStuck = true;     /* no answer at all: WiFi off and on before the next try */
          global::SetWifiTryConnect(false);
          global::SetWifiTryReConnect(false);
        }
      }
    }
  }
}
bool global::ConnectWifiConfigured(char* szSSID, char* szKEY, bool bAsync) {
  unsigned long timeNow = millis();
  unsigned long timeWifiWaitStart = millis();
  unsigned long timeWifiRetry = millis();

  // Disable WIFI Checking
  global::SetWifiConnectCheck(false);
  _DBGPRINTF(PSTR("global:ConnectWifiConfigured: begin SSID=%s passwordLen=%d async=%d currentStatus=%s currentMode=%d currentSSID=%s\n"),
    (szSSID != NULL ? szSSID : "[NULL]"),
    (szKEY != NULL ? strlen(szKEY) : 0),
    bAsync,
    global::GetWifiStatusTxt(WiFi.status()),
    WiFi.getMode(),
    WiFi.SSID().c_str());
  
  // Disconnect from current WIFI!
  if (WiFi.status() == WL_CONNECTED) {
    global::WIFIDisconnect((char*) WiFi.SSID().c_str());
    _DBGPRINTF(PSTR("global:ConnectWifiConfigured: disconnected previous STA, status=%s mode=%d\n"),
      global::GetWifiStatusTxt(WiFi.status()),
      WiFi.getMode());
  }

  // Set Mode if needed
  global::HandleWifiMode();
  global::ApplyWifiRadioOptions();
  _DBGPRINTF(PSTR("global:ConnectWifiConfigured: after HandleWifiMode status=%s mode=%d apEnabled=%d apIP=%s\n"),
    global::GetWifiStatusTxt(WiFi.status()),
    WiFi.getMode(),
    global::GetWifiAPEnable(),
    WiFi.softAPIP().toString().c_str());

#if defined(WIFI_SETSLEEP)
  // Do not use
  WiFi.setSleep(false);
#endif

  // Wait for connection
  bool wifiSuccess = false;
  
  if (bAsync) {
    _DBGPRINTF(PSTR("global:ConnectWifiConfigured: ASYNC WiFi.begin to %s (key %d chars) ...\n"), szSSID, (int) (szKEY != NULL ? strlen(szKEY) : 0));
    WiFi.begin(szSSID, szKEY);
    _delay(1000);
  } else {
    timeNow = millis();
    timeWifiWaitStart = millis();
    do {
      if (WiFi.status() == WL_CONNECTED) {
        _DBGPRINTF(PSTR("global:ConnectWifiConfigured: Successfully connected to %s - %d / %d\n"), szSSID, (timeNow - timeWifiWaitStart), DEFAULT_WIFI_CONNECT_TIMEOUT);
        wifiSuccess = true;
      } else if ( ( WiFi.status() == WL_IDLE_STATUS || 
                    WiFi.status() == WL_DISCONNECTED )
                  && (timeWifiRetry+(DEFAULT_WIFI_CONNECT_TIMEOUT/2)) < millis()) {
        _DBGPRINTF(PSTR("global:ConnectWifiConfigured trigger WIFI Begin ... \n"));
        // WiFi.disconnect();
        WiFi.begin(szSSID, szKEY);
        timeWifiRetry = millis();
      } else {
        // WiFi.begin(szSSID, szKEY);
          _DBGPRINTF(PSTR("global:ConnectWifiConfigured WAIT for connect to %s (Status %s) - %d / %d\n"), szSSID, global::GetWifiStatusTxt(WiFi.status()), (timeNow - timeWifiWaitStart), DEFAULT_WIFI_CONNECT_TIMEOUT);
        _delay(1000);
        global::TogglePwrLed();
        timeNow = millis();
      }
    } while (!wifiSuccess && (timeNow - timeWifiWaitStart) < DEFAULT_WIFI_CONNECT_TIMEOUT); // Loop until success or TIMEOUT hits
  }

  // Enable WIFI Checking
  global::SetWifiConnectCheck(true);

  _DBGPRINTF(PSTR("global:ConnectWifiConfigured: done success=%d finalStatus=%s finalSSID=%s localIP=%s mode=%d\n"),
    (WiFi.status() == WL_CONNECTED ? 1 : 0),
    global::GetWifiStatusTxt(WiFi.status()),
    WiFi.SSID().c_str(),
    WiFi.localIP().toString().c_str(),
    WiFi.getMode());

  if (WiFi.status() == WL_CONNECTED)
    return true;
  else
    return false;
}
void global::WIFIDisconnect(char* pszCurrentSSID) {
  unsigned long timeNow; 
  unsigned long timeWifiWaitStart; 
  int iDbgCount = 1;
  
  WiFi.mode(WIFI_OFF);
  WiFi.disconnect(true);
  _DBGPRINTF(PSTR("global:WIFIDisconnect disconnect from %s \n"), (pszCurrentSSID != NULL ? pszCurrentSSID : "[NULL]") );
  // Wait for disconnect
  timeNow = millis();
  timeWifiWaitStart = millis();
  
  do {
      if (iDbgCount % 10 == 0) {
        _DBGPRINTF(PSTR("global:WIFIDisconnect WAIT for disconnect from %s - %d / %d\n"), (pszCurrentSSID != NULL ? pszCurrentSSID : WiFi.SSID().c_str()), (timeNow-timeWifiWaitStart), DEFAULT_WIFI_CONNECT_TIMEOUT);
      }
      _delay(100);
      timeNow = millis();
      iDbgCount++;
  } while ( WiFi.isConnected() && (timeNow-timeWifiWaitStart) < DEFAULT_WIFI_CONNECT_TIMEOUT ); // Loop until success or TIMEOUT hits

  // Set Connected States
  global::SetWifiDirectConnected(false);
  global::SetWifiConnected(false);
}
void global::WIFIScanChannels() {
  _DBGPRINTF(PSTR("global::WIFIScanChannels: Trigger SCAN\n"));
  unsigned long timeNow = millis();
  int n = WiFi.scanNetworks(true, true);  // run WiFi.scanNetworks ASYNC!
}
bool global::WIFIConnect(char* pszNewSSID, char* pszNewKEY) {
  bool wifiSuccess = false; 
  unsigned long timeNow; 
  unsigned long timeWifiWaitStart;
  unsigned long timeWifiRetry = millis();
  int iDbgCount = 1;

  // Disable WIFI Checking
  global::SetWifiConnectCheck(false);
  
  _DBGPRINTF(PSTR("global:WIFIConnect: Connect to network %s (key %d chars) \n"), pszNewSSID, (int) (pszNewKEY != NULL ? strlen(pszNewKEY) : 0) );

  // Set Mode if needed
  global::HandleWifiMode();
  
  // Begin new WIFI SYNC
  WiFi.begin(pszNewSSID, pszNewKEY);

  // Wait for connect
  timeNow = millis(); 
  timeWifiWaitStart = millis(); 
  do {
    if (WiFi.status() == WL_CONNECTED) {
      _DBGPRINTF(PSTR("global:WIFIConnect: Successfully connected to %s - %d / %d\n"), pszNewSSID, (timeNow - timeWifiWaitStart), DEFAULT_WIFI_CONNECT_TIMEOUT);
      wifiSuccess = true;
    } else if ( ( WiFi.status() == WL_IDLE_STATUS || 
                  WiFi.status() == WL_DISCONNECTED )
                && (timeWifiRetry+(DEFAULT_WIFI_CONNECT_TIMEOUT/2)) < millis()) {
      _DBGPRINTF(PSTR("global:WIFIConnect: Trigger WIFI Begin to network %s (key %d chars) \n"), pszNewSSID, (int) (pszNewKEY != NULL ? strlen(pszNewKEY) : 0) );
      WiFi.begin(pszNewSSID, pszNewKEY);
      timeWifiRetry = millis();
    } else {
      if (iDbgCount % 10 == 0) {
        _DBGPRINTF(PSTR("global:WIFIConnect: WAIT for connect to %s (Status %s) - %d / %d\n"), pszNewSSID, global::GetWifiStatusTxt(WiFi.status()), (timeNow-timeWifiWaitStart), DEFAULT_WIFI_CONNECT_TIMEOUT);
        global::TogglePwrLed();
      }
    }
    _delay(100);
    timeNow = millis(); 
    iDbgCount++;
  } while (!wifiSuccess && (timeNow-timeWifiWaitStart) < DEFAULT_WIFI_CONNECT_TIMEOUT); // Loop until success or TIMEOUT hits 

  // Enable WIFI Checking
  global::SetWifiConnectCheck(true);

  // return results
  _DBGPRINTF(PSTR("global:WIFIConnect: Result: %s - Time %d\n"), (wifiSuccess ? "TRUE" : "FALSE"), (timeNow-timeWifiWaitStart));
  return wifiSuccess;
}

void global::HandleStartServers() {
  // Starting Servers now
  _DBGPRINTF(PSTR("global:HandleStartServers: Start Network Services \n"));  
  if (UdpServer::m_pUdpServer != NULL)
    UdpServer::m_pUdpServer->StartServer();
#if defined(ENABLE_TCP)
  if (TcpServer::m_pTcpServer != NULL)
    TcpServer::m_pTcpServer->StartServer();
#endif
  if (global::m_pWebServer != NULL)
    global::m_pWebServer->StartServer();
#if defined(ENABLE_DREAMSCREEN)
  global::StartServerDreamScreen();
#endif
#if defined(ESP32_DEBUG_FREEMEM)
  global::printEspMemUsage("global:HandleStartServers", "start servers"); 
#endif
#if defined(ENABLE_WIFI_NAT)
  global::HandleWifiAPNAT();
#endif

  /* Special, Read last LED Mode!
  * Autostart CAMERA if enabled last time 
  * If ENABLE_DBLRBT_WPS is defined, LedMode is set to LED_MODE_OFF when doublreboot is detected!
  */
  byte bLastLedMode = global::m_pEepromHelper->GetSettingByte("LedMode", LED_MODE_OFF);
  if (global::GetRestoreLastLedMode() &&
      (bLastLedMode == LED_MODE_CAM || bLastLedMode == LED_MODE_AMBIENT)) {
    global::m_pLedHelper->SetLedMode(bLastLedMode);
  }
}

void global::DeInitSyslogClient() {
  // Free memory
  if (global::m_pSyslog != NULL) {
    delete global::m_pSyslog;
    global::m_pSyslog = NULL;
  }
}

void global::InitSyslogClient() {
  // DeInit first
  global::DeInitSyslogClient();

  if (strlen(global::m_DebugSyslogServer) > 0) {
    // Create new syslog instance with LOG_KERN facility
    global::m_pSyslog = new Syslog(global::m_DebugSyslogServer, global::m_iDebugsyslogport, NETWORK_NAME, global::GetDebugSyslogAppName() /*SYSLOG_APP_NAME*/, LOG_KERN, SYSLOG_PROTO_BSD);
  } else {
    global::m_pSyslog = NULL;
  }
}

void global::SetWifiSSID(char* pszNew, bool bEpprom) {
  size_t strLen = 0;
  if (pszNew != NULL) {
    strLen = strnlen(pszNew, WLAN_SSID_MAX - 1);   /* values from NVS, WPS or a relay answer can be longer */
    memcpy(global::m_wifi_ssid, pszNew, strLen);
    global::m_wifi_ssid[strLen] = '\0';
  } else {
    global::m_wifi_ssid[strLen] = '\0';
  }
  _DBGPRINTF(PSTR("global:SetWifiSSID=%s/%s(%d)\n"), (pszNew != NULL ? pszNew : "NULL"), global::m_wifi_ssid, strLen);
  // Store into EEPROM
  if (bEpprom)
    global::m_pEepromHelper->SetSettingString(WLAN_SSID_START, global::m_wifi_ssid, WLAN_SSID_MAX);
  /* Saved by WPS, serial, provisioning: this is the main network now, a try is over */
  if (bEpprom) {
    std::lock_guard<std::mutex> lock(s_wifiSwitchMutex);
    s_wifiMain.Set(global::m_wifi_ssid, "");
    s_wifiSwitch.Cancel(millis());
    s_pszSwitchState = "";
  }
}

void global::SetWifiPassword(char* pszNew, bool bEpprom) {
  size_t strLen = 0;
  if (pszNew != NULL) {
    strLen = strnlen(pszNew, WLAN_KEY_MAX - 1);   /* values from NVS, WPS or a relay answer can be longer */
    memcpy(global::m_wifi_password, pszNew, strLen);
    global::m_wifi_password[strLen] = '\0';
  } else {
    global::m_wifi_password[strLen] = '\0';
  }
  _DBGPRINTF(PSTR("global:SetWifiPassword=%s (%d chars)\n"), (pszNew != NULL ? "set" : "NULL"), (int) strLen);

  // Store into EEPROM
  if (bEpprom)
    global::m_pEepromHelper->SetSettingString(WLAN_KEY_START, global::m_wifi_password, WLAN_KEY_MAX);
  if (bEpprom) {
    std::lock_guard<std::mutex> lock(s_wifiSwitchMutex);
    strlcpy(s_wifiMain.key, global::m_wifi_password, sizeof(s_wifiMain.key));
  }
}

void global::SetDeviceAPssid(char* pszNew, bool bEpprom) {
  size_t strLen = strlen(pszNew);
  if (strLen > WLAN_SSID_MAX - 1)
    strLen = WLAN_SSID_MAX - 1; // Limit to max size
  if (strLen > 0) {
    // Get SSID from settings
    memcpy(global::m_wifi_ap_ssid, pszNew, strLen);
    global::m_wifi_ap_ssid[strLen] = '\0';
  } else {
    // Use default SSID
    snprintf_P(global::m_wifi_ap_ssid, WLAN_SSID_MAX, PSTR("AmbiBack %s"), global::GetDeviceIDMac());
    bEpprom = true; // SAVE!
  }

  _DBGPRINTF(PSTR("global:SetDeviceAPssid=%s/%s(%d)\n"), pszNew, global::m_wifi_ap_ssid, strLen);
  // Store into EEPROM
  if (bEpprom)
    global::m_pEepromHelper->SetSettingString("APSSID", global::m_wifi_ap_ssid, WLAN_SSID_MAX);
}

void global::SetDeviceAPpass(char* pszNew, bool bEpprom) {
  size_t strLen = strlen(pszNew);
  if (strLen > WLAN_KEY_MAX - 1)
    strLen = WLAN_KEY_MAX - 1; // Limit to max size
  
  if (strLen > 0) {
    // Get KEY from settings
    memcpy(global::m_wifi_ap_password, pszNew, strLen);
    global::m_wifi_ap_password[strLen] = '\0';
  } else {
# if defined(ENABLE_WIFI_AP)
    global::BuildGeneratedApPasswordFromMac(global::GetDeviceIDMac(), global::m_wifi_ap_password, WLAN_KEY_MAX);
    bEpprom = true; // SAVE!
# else
    global::m_wifi_ap_password[0] = '\0'; // Devices without AP have no generated password
# endif
  }
  _DBGPRINTF(PSTR("global:SetDeviceAPpass: given %d chars, active %d chars\n"), (int) strLen, (int) strlen(global::m_wifi_ap_password));

  // Store into EEPROM
  if (bEpprom)
    global::m_pEepromHelper->SetSettingString("APKEY", global::m_wifi_ap_password, WLAN_KEY_MAX);
}

void global::SetWifiAPEnable(byte bNew, bool bEpprom) {
  global::m_wifi_ap_enabled = (bNew == 0 ? false : true);
  _DBGPRINTF(PSTR("global:SetWifiAPEnable Value=%d\n"), bNew);
  
  // Write to EEPROM!
  if (bEpprom) {
    global::m_pEepromHelper->SetSettingByte("AmbiBackUseAP", bNew);

    // HANDLE Wifi AP Enable SWITCH only when EEPROM saved!
    if (global::m_wifi_ap_enabled == false) {
      _DBGPRINTF(PSTR("global: SetWifiAPEnable: AP DISABLED\n"));
      global::StopWifiAP();
    } else {
      _DBGPRINTF(PSTR("global: SetWifiAPEnable: AP ENABLED\n"));
      global::StartWifiAP();
    }
  }
}

void global::SetRestoreLastLedMode(byte bNew, bool bEpprom) {
  global::m_bRestoreLastLedMode = (bNew == 0 ? false : true);
  _DBGPRINTF(PSTR("global:SetRestoreLastLedMode Value=%d\n"), bNew);

  if (bEpprom) {
    global::m_pEepromHelper->SetSettingByte("LedModeRest", (global::m_bRestoreLastLedMode ? 1 : 0));
  }
}

# if defined(ENABLE_WIFI_AP)
void global::SetWifiProvisioningEnabled(byte bNew, bool bEpprom) {
  bool bWasEnabled = global::m_bWifiProvisioningEnabled;
  global::m_bWifiProvisioningEnabled = (bNew == 0 ? false : true);
  _DBGPRINTF(PSTR("global:SetWifiProvisioningEnabled Value=%d\n"), bNew);

  if (bEpprom) {
    global::m_pEepromHelper->SetSettingByte("ProvEnabled", (global::m_bWifiProvisioningEnabled ? 1 : 0));
  }

  if (bWasEnabled && !global::m_bWifiProvisioningEnabled && global::IsWifiProvisioningActive()) {
    global::StopWifiProvisioning();
  }
}

void global::SetWifiProvisioningTimeoutMinutes(byte bNew, bool bEpprom) {
  if (bNew < WIFI_PROVISIONING_BOOT_WINDOW_MIN_MINUTES) {
    bNew = WIFI_PROVISIONING_BOOT_WINDOW_MIN_MINUTES;
  } else if (bNew > WIFI_PROVISIONING_BOOT_WINDOW_MAX_MINUTES) {
    bNew = WIFI_PROVISIONING_BOOT_WINDOW_MAX_MINUTES;
  }

  global::m_bWifiProvisioningTimeoutMinutes = bNew;
  _DBGPRINTF(PSTR("global:SetWifiProvisioningTimeoutMinutes Value=%d\n"), bNew);

  if (bEpprom) {
    global::m_pEepromHelper->SetSettingByte("ProvToutMin", bNew);
  }

  if (global::IsWifiProvisioningActive()) {
    global::m_lWifiProvisioningDeadline = global::m_lWifiProvisioningStarted + global::GetWifiProvisioningTimeoutMs();
    if (global::GetWifiProvisioningExpiresIn() == 0) {
      global::StopWifiProvisioning();
    }
  }
}
# endif

void global::SetDeviceName(char* pszNew, bool bEpprom) {
  size_t strLen = strlen(pszNew);
  if ( strLen > (DEVICE_NAME_MAX - 1))
    strLen = (DEVICE_NAME_MAX - 1); // Limit to max size
  memcpy(global::m_devicename, pszNew, strLen);
  global::m_devicename[strLen] = '\0';
  _DBGPRINTF(PSTR("global:SetDeviceName=%s/%s(%d)\n"), pszNew, global::m_devicename, strLen);

  // Store into EEPROM
  if (bEpprom)
    global::m_pEepromHelper->SetSettingString(DEVICE_NAME_START, global::m_devicename, DEVICE_NAME_MAX);
}

void global::TogglePwrLedOn(byte bRed, byte bGreen, byte bBlue, bool bState) {
  global::TogglePwrLedOn(bRed, bGreen, bBlue, bState, false);
}
void global::TogglePwrLedOn(byte bRed, byte bGreen, byte bBlue, bool bState, bool bDirect) {
  if (PWRLED_PIN >= 0) {
#if defined(USE_WS2812_CONTROL_LEDS)
    if (global::m_pLedHelper != NULL) {
      global::m_pLedHelper->setPowerLedOn(bState);
# if defined(USE_WS2812_POWER_LED) && USE_WS2812_POWER_LED == 1
      g_bPwrLedState = bState;
      g_bPwrRed = bRed;
      g_bPwrGreen = bGreen;
      g_bPwrBlue = bBlue;

      // Wait until old task is finished
      int iTimeout = 0;
      while ( global::m_pTaskManager->StatusTask(&runTaskFlashPwrLed) == TaskState_Running && iTimeout < 1000) {
        _delay(1);
        iTimeout++;
      }

      // Debug output
      _DBGPRINTF(PSTR("TogglePwrLedOn: ENTER (waited %d)\n"), iTimeout);

      global::m_pTaskManager->StartTask(&runTaskFlashPwrLed); // start with turning it on
      // Give TASK a chance to start !
      global::m_pTaskManager->Loop(); // Handle Task Scheduler Tasks
#else
      // Peform the LED toggle
      global::m_pLedHelper->toggleLed(LED_PWRIDX, WS2812_CONTROL_LEDS_BRIGHTNESS, 0, bRed, bGreen, bBlue, (bDirect ? 1 : WS2812_CONTROL_LEDS_STEPS), bState);
#endif
    }
#else
    // activate Power LED
    digitalWrite(PWRLED_PIN, PWRLED_PIN_ON);
#endif
  }
}
void global::TogglePwrLedOn() {
  global::TogglePwrLedOn(false);
}
void global::TogglePwrLedOn(bool bDirect) {
  if (PWRLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    global::TogglePwrLedOn(0, 255, 0, true, bDirect);
#else
    // activate Power LED
    digitalWrite(PWRLED_PIN, PWRLED_PIN_ON);
#endif
  }
}
void global::TogglePwrLedMsg() {
  if (PWRLED_PIN >= 0) {
    for (int i = 0; i < 4; i++) {
#ifdef USE_WS2812_CONTROL_LEDS
      global::TogglePwrLedOn(0, 255, 0, false);
      delay(125);
      global::TogglePwrLedOn(0, 255, 0, true);
      delay(125);
#else
      // activate Power LED
      digitalWrite(PWRLED_PIN, PWRLED_PIN_OFF);
      delay(125);
      digitalWrite(PWRLED_PIN, PWRLED_PIN_ON);
      delay(125);
#endif
    }
  }
}

void global::TogglePwrLedOff() {
  if (PWRLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    global::TogglePwrLedOn(0, 255, 0, false);
#else
    // activate Power LED
    digitalWrite(PWRLED_PIN, PWRLED_PIN_OFF);
#endif
  }
}
void global::TogglePwrLed() {
  if (PWRLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    if (global::m_pLedHelper->getPowerLedOn())
      global::TogglePwrLedOff();
    else
      global::TogglePwrLedOn();
#else
    if (digitalRead(PWRLED_PIN) == PWRLED_PIN_OFF) {
      // activate Power LED
      digitalWrite(PWRLED_PIN, PWRLED_PIN_ON);
    } else {
      // deactivate Power LED
      digitalWrite(PWRLED_PIN, PWRLED_PIN_OFF);
    }
#endif
  }
}
void global::TogglePwrLed(byte bRed, byte bGreen, byte bBlue){
  if (PWRLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    if (global::m_pLedHelper->getPowerLedOn())
      global::TogglePwrLedOn(bRed, bGreen, bBlue, false);
    else
      global::TogglePwrLedOn(bRed, bGreen, bBlue, true);
#else
    if (digitalRead(PWRLED_PIN) == PWRLED_PIN_OFF) {
      // activate Power LED
      digitalWrite(PWRLED_PIN, PWRLED_PIN_ON);
    } else {
      // deactivate Power LED
      digitalWrite(PWRLED_PIN, PWRLED_PIN_OFF);
    }
#endif
  }
}
void global::ToggleCtlLedOn(byte bRed, byte bGreen, byte bBlue, bool bState){
  if (CTLLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    if (global::m_pLedHelper != NULL) {
      global::m_pLedHelper->setControlLedOn(bState);
#if defined(USE_WS2812_CONTROL_LED) && USE_WS2812_CONTROL_LED == 1
      g_bCtlLedState = bState;
      g_bCtlRed = bRed;
      g_bCtlGreen = bGreen;
      g_bCtlBlue = bBlue;

      // Wait until old task is finished
      int iTimeout = 0;
      while ( global::m_pTaskManager->StatusTask(&runTaskFlashCtlLed) == TaskState_Running && iTimeout < 1000) {
        _delay(1);
        iTimeout++;
      }

      // Debug output
      _DBGPRINTF(PSTR("ToggleCtlLedOn: ENTER (waited %d)\n"), iTimeout);

      global::m_pTaskManager->StartTask(&runTaskFlashCtlLed); // start with turning it on
      // Give TASK a chance to start !
      global::m_pTaskManager->Loop(); // Handle Task Scheduler Tasks
#endif
    }
#else
    // activate Control LED
    digitalWrite(CTLLED_PIN, HIGH);
#endif
  }
}
void global::ToggleCtlLedOn() {
  if (CTLLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    global::ToggleCtlLedOn(255, 255, 0, true);
#else
    // activate Ctl LED
    digitalWrite(CTLLED_PIN, HIGH);
#endif
  }
}
void global::ToggleCtlLedOff() {
  if (CTLLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    global::ToggleCtlLedOn(255, 255, 0, false);
#else
    // activate Power LED
    digitalWrite(CTLLED_PIN, LOW);
#endif
  }
}
void global::ToggleCtlLed() {
  if (CTLLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    if (global::m_pLedHelper->getControlLedOn())
      global::ToggleCtlLedOff();
    else
      global::ToggleCtlLedOn();
#else
    if (digitalRead(CTLLED_PIN) == LOW) {
      // activate Ctl LED
      digitalWrite(CTLLED_PIN, HIGH);
    } else {
      // deactivate Ctl LED
      digitalWrite(CTLLED_PIN, LOW);
    }
#endif
  }
}
void global::ToggleCtlLed(byte bRed, byte bGreen, byte bBlue) {
  if (CTLLED_PIN >= 0) {
#ifdef USE_WS2812_CONTROL_LEDS
    if (global::m_pLedHelper->getControlLedOn())
      global::ToggleCtlLedOn(bRed, bGreen, bBlue, false);
    else
      global::ToggleCtlLedOn(bRed, bGreen, bBlue, true);
#else
    if (digitalRead(CTLLED_PIN) == LOW) {
      // activate Ctl LED
      digitalWrite(CTLLED_PIN, HIGH);
    } else {
      // deactivate Ctl LED
      digitalWrite(CTLLED_PIN, LOW);
    }
#endif
  }
}

char* global::GetWifiStatusTxt(int iStatus) {
  char* pszWifiStatus;
  switch (iStatus) {
    case WL_NO_SHIELD:
      pszWifiStatus = (char*) PSTR("No Shield");
      break;
    case WL_IDLE_STATUS:
      pszWifiStatus = (char*) PSTR("Idle");
      break;
    case WL_NO_SSID_AVAIL:
      pszWifiStatus = (char*) PSTR("No SSID available");
      break;
    case WL_SCAN_COMPLETED:
      pszWifiStatus = (char*) PSTR("Scan completed");
      break;
    case WL_CONNECTED:
      pszWifiStatus = (char*) PSTR("Connected");
      break;
    case WL_CONNECT_FAILED:
      pszWifiStatus = (char*) PSTR("Connect failed");
      break;
    case WL_CONNECTION_LOST:
      pszWifiStatus = (char*) PSTR("Connect lost");
      break;
    case WL_DISCONNECTED:
      pszWifiStatus = (char*) PSTR("Disconnected");
      break;
    default:
      pszWifiStatus = (char*) PSTR("UNKNOWN");
  }

  return pszWifiStatus;
}

char* global::GetWifiAuthTxt(int iStatus) {
  char* pszWifiauth;
  switch (iStatus) {
    case WIFI_AUTH_OPEN:
      pszWifiauth = (char*) PSTR("OPEN");
      break;
    case WIFI_AUTH_WEP:
      pszWifiauth = (char*) PSTR("WEP");
      break;
    case WIFI_AUTH_WPA_PSK:
      pszWifiauth = (char*) PSTR("WPA PSK");
      break;
    case WIFI_AUTH_WPA2_PSK:
      pszWifiauth = (char*) PSTR("WPA2 PSK");
      break;
    case WIFI_AUTH_WPA_WPA2_PSK:
      pszWifiauth = (char*) PSTR("WPA WPA2 PSK");
      break;
    case WIFI_AUTH_WPA2_ENTERPRISE:
      pszWifiauth = (char*) PSTR("WPA2 ENTERPRISE");
      break;
    case WIFI_AUTH_WPA3_PSK:
      pszWifiauth = (char*) PSTR("WPA3 PSK");
      break;
    case WIFI_AUTH_WPA2_WPA3_PSK:
      pszWifiauth = (char*) PSTR("WPA2 WPA3 PSK");
      break;
    case WIFI_AUTH_WAPI_PSK:
      pszWifiauth = (char*) PSTR("WIFI AUTH WAPI PSK");
      break;
    default:
      pszWifiauth = (char*) PSTR("WIFI AUTH UNKNOWN");
  }

  return pszWifiauth;
}
