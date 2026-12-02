#ifndef ambiwebserver_h
#define ambiwebserver_h

// Http Server includes
#include <AsyncTCP.h>

#if defined(ENABLE_CAM)
# define RESIZE_IMAGE_PREVIEW   // Defined if Image should be resized before preview!
#endif

#include <ESPAsyncWebServer.h>
#define WEBSERVERCLASS AsyncWebServer

#define WEB_STATUS_MSG_MAX      512   // = MAX_STATUS_MSG_SIZE, the largest status message
#define WEB_UPDATE_ERROR_MAX    96
#define WEB_UPDATE_VERSION_MAX  64

class AmbiWebServer {
public:
    // Constructors
    AmbiWebServer(int nPort);

    // Declare helper functions
    void StartServer(); 
    WEBSERVERCLASS* GetServer() { return pWebServer; }
    bool GetInitDone() { return m_bInit; }
    /* These strings are written and read by different tasks (loop, async_tcp,
       update task). They live in fixed buffers; readers get a copy made under m_mux. */
    void SetLastStatusMessage(const char* szNewmessage);
    void SetLastStatusMessage(const char* szNewmessage, int szLen);
    /* Copies the message to pszOut and clears it. false if there is none */
    bool TakeLastStatusMessage(char* pszOut, size_t stMax);
    void SetUpdateError(const char* szUpdateError);
    void SetUpdateError(const char* szUpdateError, int szLen);
    void GetUpdateError(char* pszOut, size_t stMax);
    void SetUpdateVersion(const char* szUpdateVersion);
    void SetUpdateVersion(const char* szUpdateVersion, int szLen);
    void GetUpdateVersion(char* pszOut, size_t stMax);
    void handleClient();


    // Universal Pointer to WebServer Obj
    static AmbiWebServer* m_pWebServer;
private:
    // Declare private functions
    void InitServer(); 

    // Declare helper variables
    bool m_bInit;
    int m_nPort; 
    WEBSERVERCLASS* pWebServer;
    void setLockedString(char* pszDest, size_t stDestMax, const char* pszSrc, int iLen);
    void getLockedString(const char* pszSrc, char* pszOut, size_t stMax);
    portMUX_TYPE m_mux;
    char m_szLastStatusMessage[WEB_STATUS_MSG_MAX];
    char m_szUpdateError[WEB_UPDATE_ERROR_MAX];
    char m_szUpdateVersion[WEB_UPDATE_VERSION_MAX];
};

#endif
