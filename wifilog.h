/*
 * Records once per second what happens on the WiFi link, to find out why it gets bad. Off after
 * a start, needs PSRAM (one hour, about 160 KB). The records stay in memory when the link is
 * dead and can be read later, a restart clears them.
 *
 *   /getwifilog?start=1   record, without listening to other stations
 *   /getwifilog?start=2   also listen to the channel (promiscuous mode, costs some CPU time)
 *   /getwifilog?stop=1
 *   /getwifilog?last=600  the last 600 records as CSV (default 300)
 *   /getwifilog?crash=1   place of the last crash, kept over the restart but not without power
 */
#ifndef WIFILOG_H
#define WIFILOG_H

class AsyncWebServerRequest;

/* Main loop */
void WifiLog_Loop();
void handleGetWifiLog(AsyncWebServerRequest *request);

#endif
