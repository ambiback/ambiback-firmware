#ifndef debughelper_h
#define debughelper_h

#include "globalincludes.h"
#include <stdarg.h>

/* DebugHelper: debug/serial/syslog output, reboot, remote LED mode.
 * Call sites keep using global::* which delegate here. */

class DebugHelper {
public:
  static void dbgprintf_P(PGM_P pMsg, va_list va);
  static void dbgprintf(const char* pMsg, va_list va);
  static void errprintf(PGM_P pMsg, va_list va);
  static void errprintf_P(const char* pMsg, va_list va);
  static void printfserial(const char* fmt, va_list args);
  static void flushserial();
  static void heap_caps_alloc_failed_hook(size_t requested_size, uint32_t caps, const char* function_name);
  static int dbgprintf_esp(const char* fmt, va_list args);
  static void SetDebugSyslogServer(char* pszNew);
  /* pszWhy: short word for /getstatusasjson after the restart (restartcause) */
  static void RebootController(const char* pszWhy = "unknown");
  static void NoteRestart(const char* pszWhy);
  /* Why the firmware restarted itself last time and after how many seconds. False: it did not. */
  static bool GetRestartCause(const char** ppszWhy, uint32_t* pUptimeS);
  static void SetRemoteLEDMode(char* pszRemote, byte bLedMode);
};

#endif
