/*
 * Keeps the LED packets of the relay mode from piling up in the WiFi driver.
 *
 * The WiFi driver queues up to 32 packets. When the radio link gets slow it cannot send the
 * 30 to 40 LED packets per second any more: the queue fills and every packet (LED data, web
 * requests) waits almost a second. A small ping to the receiver every 500 ms measures that
 * wait. A slow ping lowers the number of frames sent per second to 70 %, two fast pings in a
 * row raise it by 3 again. In between the rate stays. The frames that are sent are spread
 * evenly over time.
 *
 * Settings (global.h): pacing on/off, the ping times for "slow" and "fast", and a fixed upper
 * limit of frames per second that also applies with pacing off (0 = no limit).
 * If the receiver never answers a ping, only the fixed limit applies.
 *
 * Option (off by default, setting relaywifireconnect): connect the WiFi again when most pings to
 * the receiver and to the gateway get lost although the station still counts as connected, see
 * linkwatch.h. Works with pacing off too, not with WiFi direct.
 */
#ifndef RELAYPACE_H
#define RELAYPACE_H

#include <stdint.h>

struct relaypacestats {
  int targetFps;      /* frames per second the pacing allows now (fixed limit included) */
  int inFps;          /* frames per second coming in */
  int rttMs;          /* last ping time, -1 = no answer */
  uint32_t dropped;   /* frames left out since start */
  uint32_t timeouts;  /* pings without answer since start */
  uint32_t reconnects; /* new WiFi connections because of lost pings since start */
};

/* Call once per LED frame before sending to ipv4 (network byte order, as IPAddress gives it).
   False: leave this frame out. */
bool RelayPace_AllowSend(uint32_t ipv4);
void RelayPace_GetStats(relaypacestats* pOut);
/* Main loop: probes the gateway and connects the WiFi again if needed */
void RelayPace_Loop();

#endif
