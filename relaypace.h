/*
 * Keeps the LED packets of the relay mode from piling up in the WiFi driver.
 *
 * The WiFi driver queues up to 32 packets. When the radio link gets slow it cannot send the
 * 30 to 40 LED packets per second any more: the queue fills and every packet (LED data, web
 * requests) waits almost a second. A small ping to the receiver every 500 ms measures that
 * wait. While it is high, RelayPace_AllowSend lets only every second, third or fourth frame
 * pass, so the queue drains and the LEDs show current frames again.
 *
 * If the receiver never answers a ping, nothing is limited.
 */
#ifndef RELAYPACE_H
#define RELAYPACE_H

#include <stdint.h>

struct relaypacestats {
  int skip;           /* 0 = every frame is sent, 1 = every second, ... 3 = every fourth */
  int rttMs;          /* last ping time, -1 = no answer */
  uint32_t dropped;   /* frames left out since start */
  uint32_t timeouts;  /* pings without answer since start */
};

/* Call once per LED frame before sending to ipv4 (network byte order, as IPAddress gives it).
   False: leave this frame out. */
bool RelayPace_AllowSend(uint32_t ipv4);
void RelayPace_GetStats(relaypacestats* pOut);

#endif
