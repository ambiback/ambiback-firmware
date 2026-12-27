#ifdef ENABLE_GOVEE
#ifndef goveehelper_h
#define goveehelper_h

/* Sends the colors of the LED strip to Govee lights in the network (Govee LAN API).
   Packets: goveeprotocol.h, mapping: lampmap.h, start/stop of one light: goveelight.h.
   The task runs only while lights are in use or searched. */

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include "goveelight.h"
#include "goveecloud.h"

#define GOVEE_MAX_LIGHTS 4       /* each light is a WiFi packet per frame: 4 x 25 per second */
#define GOVEE_MAX_FOUND 8        /* lights listed after a search */
#define GOVEE_FPS_MIN 5
#define GOVEE_FPS_MAX 30
#define GOVEE_FPS_DEFAULT 25
#define GOVEE_SAVE_DELAY_MS 2000 /* write settings this long after the last change */
#define GOVEE_SEARCH_MS 3000
#define GOVEE_TEST_SECONDS 15    /* test light of two bars */
#define GOVEE_TEST_SECONDS_MAX 60
#define GOVEE_SHUTDOWN_MS 1500   /* longest wait for the lights before a restart */
#define GOVEE_TASK_STACK 4608
#define GOVEE_TASK_RETRY_MS 5000
#define GOVEE_CLOUD_STACK 10240      /* a TLS handshake needs much more than TaskGovee has */
#define GOVEE_CLOUD_CACHE_MS 60000   /* a search asks Govee at most once in this time */
#define GOVEE_CLOUD_BODY_MAX 262144
/* TLS takes about 45 KB in blocks of 17 KB, plus the stack. WiFi and the camera must not run out of
   internal memory meanwhile. With PSRAM the TLS memory comes from there. */
#define GOVEE_CLOUD_MIN_FREE 75000
#define GOVEE_CLOUD_MIN_BLOCK 20000
#define GOVEE_CLOUD_MIN_FREE_PSRAM 45000   /* internal memory on devices with PSRAM */
#define GOVEE_CLOUD_MIN_BLOCK_PSRAM 12000
#define GOVEE_CLOUD_PSRAM 100000           /* free PSRAM needed for that */

enum GoveeCloudState { GOVEE_CLOUD_IDLE, GOVEE_CLOUD_RUNNING, GOVEE_CLOUD_DONE, GOVEE_CLOUD_FAILED };
enum GoveeSearchState { GOVEE_SEARCH_IDLE, GOVEE_SEARCH_RUNNING, GOVEE_SEARCH_DONE };

/* What the task reports about one light */
struct GoveeRuntime {
  uint8_t state;      /* GoveeState */
  bool answered;
  uint8_t fps;
};

struct GoveeWork;     /* buffers of the task, only allocated while it runs */

class GoveeHelper {
public:
  GoveeHelper();

  /* Settings of one light as saved, at the start only */
  void LoadConfig(int iSlot, const char* pszConfig);

  byte GetSupport() const { return m_bSupport; }
  void SetSupport(byte bNew, bool bSave);
  byte GetFps() const { return m_bFps; }
  void SetFps(byte bNew, bool bSave);

  /* Slots 0..GOVEE_MAX_LIGHTS-1, an empty address means not in use. Safe from every task. */
  void GetConfig(int iSlot, GoveeConfig* pOut);
  void SetConfig(int iSlot, const GoveeConfig& cfg);
  int FindSlot(const char* pszIp, bool bOrFree);
  void DeleteConfig(int iSlot);
  GoveeRuntime GetRuntime(int iSlot) const { return m_runtime[iSlot]; }

  /* Test colors on a light with two bars, also while the LEDs are off. 0 ends them. */
  void StartTest(int iSlot, int iSeconds);
  int GetTestSeconds(int iSlot);           /* that are left */

  /* Search: starts it, the result is polled. pszIp NULL = whole network. */
  void StartSearch(const char* pszIp);
  GoveeSearchState GetSearchState() const { return m_search; }
  int GetFound(GoveeFound* pOut, int iMax);

  /* Govee account: names and segments, see goveecloud.h. The key itself is never given out. */
  bool SetApiKey(const char* pszKey, bool bSave);   /* empty = remove, false when it cannot be a key */
  bool HasApiKey() const { return m_szApiKey[0] != 0; }
  void StartCloud(bool bForce);
  GoveeCloudState GetCloudState() const { return m_cloud; }
  const char* GetCloudError() const { return m_pszCloudError; }
  int GetCloudCount();
  bool GetCloudDevice(int iIndex, GoveeCloudDevice* pOut);
  bool FindCloudDevice(const char* pszId, GoveeCloudDevice* pOut);

  /* New colors of the LED strip. Called by the LED tasks: copies and returns. */
  void PublishFrame(const void* pRgb, size_t numLeds, byte bHorizontal, byte bVertical, byte bDirection);

  static void ConfigKey(int iSlot, char szKey[12]) { snprintf(szKey, 12, "GvLight%d", iSlot); }

  void Loop();              /* main loop: starts the task, writes changed settings */
  void Shutdown();          /* before a restart: puts the lights back, waits for it */
  void DiscardChanges();    /* factory reset */

private:
  static void TaskCode(void* pv);
  static void CloudTaskCode(void* pv);
  void CloudTask();
  void CloudLoop();
  void CloudEnd(uint32_t uGeneration, GoveeCloudList* pList, const char* pszError);
  void NameFromCloud(int iSlot);
  void Task();
  bool IsActive() const;
  bool IsNeeded();
  void Receive(GoveeWork* w);
  void Search(GoveeWork* w, uint32_t uNow);
  void AddFound(const char* pszIp, const GoveeFound& found);
  void Save();
  void Lock() { xSemaphoreTake(m_mutex, portMAX_DELAY); }
  void Unlock() { xSemaphoreGive(m_mutex); }

  volatile byte m_bSupport;
  volatile byte m_bFps;
  volatile bool m_bShutdown;
  volatile bool m_bTaskRunning;
  volatile bool m_bTaskFailed;             /* no memory or socket at m_uTaskFailed: wait before the next try */
  uint32_t m_uTaskFailed;

  SemaphoreHandle_t m_mutex;               /* m_config, m_found, m_bDirty, m_uTest.., search request */
  GoveeConfig m_config[GOVEE_MAX_LIGHTS];
  bool m_bDirty[GOVEE_MAX_LIGHTS];
  uint32_t m_uChanged;
  uint32_t m_uTestStart[GOVEE_MAX_LIGHTS], m_uTestMs[GOVEE_MAX_LIGHTS];   /* m_uTestMs 0 = no test */
  GoveeFound m_found[GOVEE_MAX_FOUND];
  int m_iFound;
  bool m_bSearchRequest;
  char m_szSearchIp[GOVEE_IP_MAX];
  volatile GoveeSearchState m_search;

  /* m_mutex: key, list, request. The list is only allocated after an answer. */
  char m_szApiKey[GOVEE_KEY_MAX];
  GoveeCloudList* m_pCloudList;
  uint32_t m_uCloudGeneration;             /* counts the changes of the key: an answer for an old key is dropped */
  uint32_t m_uCloudTime;
  bool m_bCloudRequest;
  volatile bool m_bCloudTask;
  volatile GoveeCloudState m_cloud;
  const char* volatile m_pszCloudError;    /* "", "key", "limit", "network", "memory" or "answer" */

  GoveeLight m_light[GOVEE_MAX_LIGHTS];    /* used by the task only */
  GoveeRuntime m_runtime[GOVEE_MAX_LIGHTS];

  portMUX_TYPE m_frameMux;                 /* m_frame, m_uFrameSeq, m_uFrameTime */
  LampFrame m_frame;
  uint32_t m_uFrameSeq;
  uint32_t m_uFrameTime;
};

#endif
#endif
