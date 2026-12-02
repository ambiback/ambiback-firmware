// DTLS 1.2 PSK client for the Hue Entertainment API (UDP port 2100).
// Plain mbedTLS and BSD sockets, no Arduino dependency, so it can be tested on a PC (tests/hue_dtls_test.cpp).
#ifndef huedtls_h
#define huedtls_h

#include <stddef.h>
#include <stdint.h>
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"

#define HUE_DTLS_PORT 2100
#define HUE_DTLS_ATTEMPT_MS 3500        // One handshake attempt, a lost flight is then retried on a new socket
#define HUE_DTLS_RETRANSMIT_MIN_MS 400  // First retransmission, doubles up to the maximum
#define HUE_DTLS_RETRANSMIT_MAX_MS 1600
#define HUE_DTLS_SEND_FAIL_MS 3000      // Sends may fail (no buffers) for this long before the session counts as lost

// Own error codes, outside of the mbedTLS range
#define HUE_DTLS_ERR_KEY -0x10001       // Client key missing or not hex
#define HUE_DTLS_ERR_SOCKET -0x10002
#define HUE_DTLS_ERR_ADDRESS -0x10003   // Bridge address is not an IPv4 address
#define HUE_DTLS_ERR_REJECTED -0x10005  // The bridge went silent after our Finished message: the client key does not match
#define HUE_DTLS_ERR_NO_ANSWER -0x10004 // Not one datagram received during the handshake

class HueDtls {
public:
    HueDtls();
    ~HueDtls();

    // Handshake with new sockets until it succeeds or iTimeoutMs is over. Returns 0 or an error code.
    int Connect(const char* pszIP, uint16_t nPort, const char* pszIdentity, const char* pszKeyHex, unsigned long nTimeoutMs);
    // > 0 sent, 0 dropped (network busy, try the next frame), < 0 session lost and closed
    int Send(const uint8_t* pbBuf, size_t stLen);
    void Close();
    bool Connected() const { return m_bConnected; }

    // Diagnostics of the last Connect/Send
    int GetLastError() const { return m_iError; }
    void GetErrorText(char* pszBuf, size_t stLen) const;
    int GetAlert() const { return m_iAlert; }               // Alert received from the bridge, -1 if none
    int GetHandshakeState() const { return m_iState; }      // mbedTLS handshake state when it failed
    int GetAttempts() const { return m_iAttempts; }
    unsigned GetSentDatagrams() const { return m_nTx; }
    unsigned GetReceivedDatagrams() const { return m_nRx; }
    unsigned long GetHandshakeMs() const { return m_nHandshakeMs; }
    int GetLastErrno() const { return m_iErrno; }
    const char* GetCipher() const;
    static const char* AlertName(int iAlert);

private:
    HueDtls(const HueDtls&);
    HueDtls& operator=(const HueDtls&);

    int Open(const char* pszIP, uint16_t nPort, const char* pszIdentity, const unsigned char* pbKey, size_t stKeyLen);
    void ReadAlert(int iRet);
    static int BioSend(void* pCtx, const unsigned char* pbBuf, size_t stLen);
    static int BioRecv(void* pCtx, unsigned char* pbBuf, size_t stLen);
    static void TimerSet(void* pCtx, uint32_t nIntMs, uint32_t nFinMs);
    static int TimerGet(void* pCtx);

    int m_iSocket;
    bool m_bInit;
    bool m_bConnected;
    mbedtls_ssl_context m_ssl;
    mbedtls_ssl_config m_conf;
    mbedtls_ctr_drbg_context m_drbg;
    mbedtls_entropy_context m_entropy;

    unsigned long m_nTimerStart;
    uint32_t m_nTimerInt;
    uint32_t m_nTimerFin;
    unsigned long m_nSendFailStart;

    int m_iError;
    int m_iAlert;
    int m_iState;
    int m_iErrno;
    int m_iAttempts;
    unsigned m_nTx;
    unsigned m_nRx;
    unsigned long m_nHandshakeMs;
};

#endif
