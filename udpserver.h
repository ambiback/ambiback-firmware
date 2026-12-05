#ifndef udphelper_h
#define udphelper_h

#include <WiFi.h>
#include "AsyncUDP.h"

#define UDP_HEADLEN 8
#define UDP_CHUNKSIZE 4
#define HTTP_DISCOVER_JSON_MAX 2048     // Size of the /discover answer


/* Counters of SendUdpMessage for /getdiagasjson. They count up since start. */
struct udpsendstats {
  uint32_t ok;       /* messages handed to the network */
  uint32_t fail;     /* messages the network did not take */
  uint32_t slow;     /* calls that took longer than 5 ms */
  uint32_t maxUs;    /* longest call since the last read */
  uint64_t sumUs;    /* time spent in all calls */
};
void UdpServer_GetSendStats(udpsendstats* pOut);

class UdpServer {
public:
    // Constructors
    UdpServer(int nPort);

    void StartServer();
    AsyncUDP* GetAsyncUdp() { return m_pAsyncUdp; }
    int GetPort() { return m_iPort; }
    inline unsigned long GetLastUpdate() { return m_lLastUpdate; }
    void SetLastUpdate(void);
#if defined(ENABLE_RELAY)
    bool SendUdpDiscoverBroadcast(void);
#endif
    /** HTTP discovery without blocking: StartHttpDiscover sends the broadcast and collects
        replies for ~2.5s, IsHttpDiscoverDone tells when the time is up,
        GetHttpDiscoverJson writes the JSON list into pszOut and returns its length */
    static void StartHttpDiscover(void);
    static bool IsHttpDiscoverDone(void);
    static size_t GetHttpDiscoverJson(char* pszOut, size_t stMax);
    bool SendUdpBroadcast(byte* pbBuf, size_t stBufLen);
    bool SendUdpMessage(byte* pbBuf, size_t stBufLen, IPAddress ip, int iPort);

    // Universal Pointer to UdpServer Obj
    static UdpServer* m_pUdpServer;
    esp_err_t GetLastErr(void) { return (m_pAsyncUdp != NULL ? m_pAsyncUdp->lastErr() : ERR_OK); };
private:
    // Declare helper variables
    AsyncUDP* m_pAsyncUdp;
    int m_iPort; 
    unsigned long m_lLastUpdate;
};


#endif 
