// DTLS 1.2 PSK client for the Hue Entertainment API, see huedtls.h
#if defined(ARDUINO)
# include "globalincludes.h"
#endif

#ifdef ENABLE_HUE
#include "huedtls.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#if defined(ARDUINO)
# include <lwip/sockets.h>
# include <fcntl.h>
# include <unistd.h>
#else
# include <arpa/inet.h>
# include <fcntl.h>
# include <sys/select.h>
# include <sys/socket.h>
# include <time.h>
# include <unistd.h>
#endif
#include "mbedtls/error.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/version.h"

// Members became private in mbedTLS 3
#if MBEDTLS_VERSION_MAJOR >= 3
# define HUE_SSL(member) MBEDTLS_PRIVATE(member)
#else
# define HUE_SSL(member) member
#endif

#if defined(ARDUINO)
static unsigned long hueMillis() { return millis(); }
static void hueSleep(unsigned long nMs) { vTaskDelay((nMs + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS); }
#else
static unsigned long hueMillis() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (unsigned long)(ts.tv_sec * 1000UL + ts.tv_nsec / 1000000UL);
}
static void hueSleep(unsigned long nMs) { usleep(nMs * 1000); }
#endif

// The bridge supports exactly this suite. The mbedTLS default list has more than 100 entries,
// and current bridge software was reported not to answer such a ClientHello at all.
static const int s_hueCiphers[] = { MBEDTLS_TLS_PSK_WITH_AES_128_GCM_SHA256, 0 };

static int hueHexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

HueDtls::HueDtls() {
  m_iSocket = -1;
  m_bInit = false;
  m_bConnected = false;
  m_nTimerStart = 0;
  m_nTimerInt = 0;
  m_nTimerFin = 0;
  m_nSendFailStart = 0;
  m_iError = 0;
  m_iAlert = -1;
  m_iState = 0;
  m_iErrno = 0;
  m_iAttempts = 0;
  m_nTx = 0;
  m_nRx = 0;
  m_nHandshakeMs = 0;
}

HueDtls::~HueDtls() {
  this->Close();
}

int HueDtls::BioSend(void* pCtx, const unsigned char* pbBuf, size_t stLen) {
  HueDtls* pThis = (HueDtls*) pCtx;
  int iRet = send(pThis->m_iSocket, pbBuf, stLen, 0);
  if (iRet < 0) {
    pThis->m_iErrno = errno;
    // No buffers: temporary on a busy WLAN
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOMEM || errno == ENOBUFS || errno == EINTR)
      return MBEDTLS_ERR_SSL_WANT_WRITE;
    // Answer to an earlier datagram (port closed), not a failure of this one
    if (errno == ECONNREFUSED)
      return (int) stLen;
    return MBEDTLS_ERR_NET_SEND_FAILED;
  }
  pThis->m_nTx++;
  return iRet;
}

int HueDtls::BioRecv(void* pCtx, unsigned char* pbBuf, size_t stLen) {
  HueDtls* pThis = (HueDtls*) pCtx;
  int iRet = recv(pThis->m_iSocket, pbBuf, stLen, 0);
  if (iRet < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return MBEDTLS_ERR_SSL_WANT_READ;
    pThis->m_iErrno = errno;
    // UDP: an ICMP error is no reason to give up, the retransmission timer decides
    if (errno == ECONNREFUSED)
      return MBEDTLS_ERR_SSL_WANT_READ;
    return MBEDTLS_ERR_NET_RECV_FAILED;
  }
  if (iRet == 0)    // Empty datagram, must not be taken for a closed connection
    return MBEDTLS_ERR_SSL_WANT_READ;
  pThis->m_nRx++;
  return iRet;
}

void HueDtls::TimerSet(void* pCtx, uint32_t nIntMs, uint32_t nFinMs) {
  HueDtls* pThis = (HueDtls*) pCtx;
  pThis->m_nTimerInt = nIntMs;
  pThis->m_nTimerFin = nFinMs;
  pThis->m_nTimerStart = hueMillis();
}

int HueDtls::TimerGet(void* pCtx) {
  HueDtls* pThis = (HueDtls*) pCtx;
  if (pThis->m_nTimerFin == 0)
    return -1;
  unsigned long nElapsed = hueMillis() - pThis->m_nTimerStart;
  if (nElapsed >= pThis->m_nTimerFin)
    return 2;
  return (nElapsed >= pThis->m_nTimerInt ? 1 : 0);
}

int HueDtls::Open(const char* pszIP, uint16_t nPort, const char* pszIdentity, const unsigned char* pbKey, size_t stKeyLen) {
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(nPort);
  if (inet_pton(AF_INET, pszIP, &addr.sin_addr) != 1)
    return HUE_DTLS_ERR_ADDRESS;

  m_iSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (m_iSocket < 0) {
    m_iErrno = errno;
    return HUE_DTLS_ERR_SOCKET;
  }
  if (connect(m_iSocket, (struct sockaddr*) &addr, sizeof(addr)) != 0) {
    m_iErrno = errno;
    return HUE_DTLS_ERR_SOCKET;
  }
  fcntl(m_iSocket, F_SETFL, fcntl(m_iSocket, F_GETFL, 0) | O_NONBLOCK);

  mbedtls_ssl_init(&m_ssl);
  mbedtls_ssl_config_init(&m_conf);
  mbedtls_ctr_drbg_init(&m_drbg);
  mbedtls_entropy_init(&m_entropy);
  m_bInit = true;

  static const char szSeed[] = "ambiback-hue";
  int iRet = mbedtls_ctr_drbg_seed(&m_drbg, mbedtls_entropy_func, &m_entropy, (const unsigned char*) szSeed, sizeof(szSeed) - 1);
  if (iRet != 0)
    return iRet;
  iRet = mbedtls_ssl_config_defaults(&m_conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_DATAGRAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (iRet != 0)
    return iRet;

  mbedtls_ssl_conf_rng(&m_conf, mbedtls_ctr_drbg_random, &m_drbg);
  mbedtls_ssl_conf_ciphersuites(&m_conf, s_hueCiphers);
#if MBEDTLS_VERSION_MAJOR >= 3
  mbedtls_ssl_conf_min_tls_version(&m_conf, MBEDTLS_SSL_VERSION_TLS1_2); // DTLS 1.2
  mbedtls_ssl_conf_max_tls_version(&m_conf, MBEDTLS_SSL_VERSION_TLS1_2);
#else
  mbedtls_ssl_conf_min_version(&m_conf, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3); // DTLS 1.2
  mbedtls_ssl_conf_max_version(&m_conf, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
#endif
  mbedtls_ssl_conf_handshake_timeout(&m_conf, HUE_DTLS_RETRANSMIT_MIN_MS, HUE_DTLS_RETRANSMIT_MAX_MS);
#if defined(MBEDTLS_SSL_SESSION_TICKETS)
  mbedtls_ssl_conf_session_tickets(&m_conf, MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
#endif
  iRet = mbedtls_ssl_conf_psk(&m_conf, pbKey, stKeyLen, (const unsigned char*) pszIdentity, strlen(pszIdentity));
  if (iRet != 0)
    return iRet;
  iRet = mbedtls_ssl_setup(&m_ssl, &m_conf);
  if (iRet != 0)
    return iRet;
  // No host name on purpose: an IP address is not valid in the server name extension (RFC 6066)
  mbedtls_ssl_set_bio(&m_ssl, this, HueDtls::BioSend, HueDtls::BioRecv, NULL);
  mbedtls_ssl_set_timer_cb(&m_ssl, this, HueDtls::TimerSet, HueDtls::TimerGet);
  return 0;
}

// Remembers the alert code if iRet says that the bridge sent one
void HueDtls::ReadAlert(int iRet) {
  if (iRet == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE && m_ssl.HUE_SSL(in_msg) != NULL)
    m_iAlert = m_ssl.HUE_SSL(in_msg)[1];
  else if (iRet == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || iRet == 0)
    m_iAlert = 0; // close_notify
}

int HueDtls::Connect(const char* pszIP, uint16_t nPort, const char* pszIdentity, const char* pszKeyHex, unsigned long nTimeoutMs) {
  unsigned char bKey[MBEDTLS_PSK_MAX_LEN];
  size_t stHexLen = strlen(pszKeyHex);
  unsigned long nStart = hueMillis();

  this->Close();
  m_iError = 0;
  m_iAlert = -1;
  m_iState = 0;
  m_iErrno = 0;
  m_iAttempts = 0;
  m_nTx = 0;
  m_nRx = 0;

  bool bKeyValid = (stHexLen > 0 && (stHexLen & 1) == 0 && stHexLen <= 2 * sizeof(bKey));
  for (size_t i = 0; bKeyValid && i < stHexLen; i += 2) {
    int iHigh = hueHexNibble(pszKeyHex[i]);
    int iLow = hueHexNibble(pszKeyHex[i + 1]);
    if (iHigh < 0 || iLow < 0)
      bKeyValid = false;
    else
      bKey[i / 2] = (unsigned char)((iHigh << 4) | iLow);
  }
  if (!bKeyValid || *pszIdentity == '\0') {
    memset(bKey, 0, sizeof(bKey));
    m_iError = HUE_DTLS_ERR_KEY;
    return m_iError;
  }

  int iRet;
  do {
    unsigned long nAttemptStart = hueMillis();
    bool bRetry = false;
    m_iAttempts++;
    iRet = this->Open(pszIP, nPort, pszIdentity, bKey, stHexLen / 2);
    if (iRet == 0) {
      do {
        iRet = mbedtls_ssl_handshake(&m_ssl);
        if (iRet != MBEDTLS_ERR_SSL_WANT_READ && iRet != MBEDTLS_ERR_SSL_WANT_WRITE)
          break;
        unsigned long nNow = hueMillis();
        if (nNow - nAttemptStart >= HUE_DTLS_ATTEMPT_MS || nNow - nStart >= nTimeoutMs) {
          iRet = MBEDTLS_ERR_SSL_TIMEOUT;
          break;
        }
        hueSleep(10);
      } while (true);
      m_iState = m_ssl.HUE_SSL(state);
      if (iRet == 0)
        break;
      this->ReadAlert(iRet);
      // A lost flight or an alert may be temporary (the bridge still starts the stream), local errors are not
      bRetry = (iRet == MBEDTLS_ERR_SSL_TIMEOUT || iRet == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE ||
                iRet == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || iRet == MBEDTLS_ERR_NET_RECV_FAILED || iRet == MBEDTLS_ERR_NET_SEND_FAILED);
    }
    this->Close();
    if (!bRetry || hueMillis() - nStart + 250 >= nTimeoutMs)
      break;
    hueSleep(250);
  } while (true);

  memset(bKey, 0, sizeof(bKey));
  m_nHandshakeMs = hueMillis() - nStart;
  if (iRet == MBEDTLS_ERR_SSL_TIMEOUT && m_nRx == 0)
    iRet = HUE_DTLS_ERR_NO_ANSWER;
  else if (iRet == MBEDTLS_ERR_SSL_TIMEOUT && m_iState == MBEDTLS_SSL_SERVER_CHANGE_CIPHER_SPEC)
    iRet = HUE_DTLS_ERR_REJECTED; // A server drops a Finished message it cannot decrypt without an answer
  m_iError = iRet;
  m_bConnected = (iRet == 0);
  m_nSendFailStart = 0;
  return iRet;
}

int HueDtls::Send(const uint8_t* pbBuf, size_t stLen) {
  if (!m_bConnected)
    return -1;

  // Process what the bridge sent, only this way alerts and close_notify are noticed
  unsigned char bRead[64];
  int iRet;
  int iLoop = 0;
  do {
    iRet = mbedtls_ssl_read(&m_ssl, bRead, sizeof(bRead));
  } while (iRet > 0 && ++iLoop < 8);
  if (iRet <= 0 && iRet != MBEDTLS_ERR_SSL_WANT_READ && iRet != MBEDTLS_ERR_SSL_WANT_WRITE) {
    this->ReadAlert(iRet);
    m_iError = (iRet == 0 ? MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY : iRet);
    this->Close();
    return m_iError;
  }

  iRet = mbedtls_ssl_write(&m_ssl, pbBuf, stLen);
  if (iRet >= 0) {
    m_nSendFailStart = 0;
    return iRet;
  }
  if (iRet == MBEDTLS_ERR_SSL_WANT_READ || iRet == MBEDTLS_ERR_SSL_WANT_WRITE || iRet == MBEDTLS_ERR_NET_SEND_FAILED) {
    unsigned long nNow = hueMillis();
    if (m_nSendFailStart == 0)
      m_nSendFailStart = (nNow != 0 ? nNow : 1);
    if (nNow - m_nSendFailStart < HUE_DTLS_SEND_FAIL_MS)
      return 0;
  }
  m_iError = iRet;
  this->Close();
  return iRet;
}

void HueDtls::Close() {
  if (m_bInit) {
    if (m_bConnected)
      mbedtls_ssl_close_notify(&m_ssl);
    mbedtls_ssl_free(&m_ssl);
    mbedtls_ssl_config_free(&m_conf);
    mbedtls_ctr_drbg_free(&m_drbg);
    mbedtls_entropy_free(&m_entropy);
    m_bInit = false;
  }
  m_bConnected = false;
  if (m_iSocket >= 0) {
    close(m_iSocket);
    m_iSocket = -1;
  }
}

const char* HueDtls::GetCipher() const {
  const char* pszCipher = (m_bConnected ? mbedtls_ssl_get_ciphersuite(&m_ssl) : NULL);
  return (pszCipher != NULL ? pszCipher : "none");
}

void HueDtls::GetErrorText(char* pszBuf, size_t stLen) const {
  switch (m_iError) {
    case 0: snprintf(pszBuf, stLen, "no error"); break;
    case HUE_DTLS_ERR_KEY: snprintf(pszBuf, stLen, "user or client key missing or not valid, pair the bridge again"); break;
    case HUE_DTLS_ERR_SOCKET: snprintf(pszBuf, stLen, "no UDP socket (errno %d)", m_iErrno); break;
    case HUE_DTLS_ERR_ADDRESS: snprintf(pszBuf, stLen, "bridge address is not an IPv4 address"); break;
    case HUE_DTLS_ERR_REJECTED: snprintf(pszBuf, stLen, "bridge answered but ignored the last message, user and client key probably do not match"); break;
    case HUE_DTLS_ERR_NO_ANSWER: snprintf(pszBuf, stLen, "no answer at all on UDP port %d", HUE_DTLS_PORT); break;
    default: mbedtls_strerror(m_iError, pszBuf, stLen); break;
  }
}

const char* HueDtls::AlertName(int iAlert) {
  switch (iAlert) {
    case -1: return "none";
    case 0: return "close_notify";
    case 10: return "unexpected_message";
    case 20: return "bad_record_mac";
    case 40: return "handshake_failure";
    case 47: return "illegal_parameter";
    case 50: return "decode_error";
    case 51: return "decrypt_error";
    case 70: return "protocol_version";
    case 71: return "insufficient_security";
    case 80: return "internal_error";
    case 90: return "user_canceled";
    case 115: return "unknown_psk_identity";
    default: return "other";
  }
}
#endif
