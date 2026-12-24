# Stutter in relay mode: measurements and assessment

Written 2026-12-06, firmware 0.5.242 (PR #28). Measured on one setup only.

## Setup

- Sender: M5Stack Timer Camera X (`ESP32_M5ST_CAM_TIMER_X`), CAM mode, about 38 camera frames per second, relay by UDP (`ambibackrelaymode` 1): one packet per LED frame (8 + 4 × LEDs bytes).
- Receiver: AmbiBack bridge (`ESP32_NAKED`), firmware 0.5.241, same access point. It shows 100 LED frames per second (`framelength` 10 ms) and fades each received frame in over the time since the previous frame (`CalcDynamicDelayLength`, at least 30 ms). The `framedelay` of 90 ms read once was such a momentary value, not a fixed setting.
- Access point: channel 12, 802.11b/g/n. Signal: camera -44 to -47 dBm, bridge -57 to -63 dBm.
- Arduino core 3.3.7 (ESP-IDF 5.5). WiFi power save off (`WIFI_SETSLEEP`).
- Tools: `/getdiagasjson` on the camera, `/getstatusasjson` on the bridge (`netfps`, `netdrpfps`), ping from a PC on the same network. Scripts polled every 5 to 7 seconds.

## What happens

1. For some minutes after a start or a WiFi reconnect, the link is fast: ping 10 to 30 ms, 37 frames per second reach the bridge.
2. Then the radio link gets slow. The camera keeps sending about 37 packets per second, more than the link can carry.
3. The WiFi driver queues up to 32 packets (`dynamic_tx_buf_num = 32`, fixed in the core's `WiFiGeneric.cpp`). The queue stays full. Every packet, LED data and web requests alike, waits up to about one second.
4. The queued packets take about 20 KB of internal memory. Free internal memory drops from 64 KB to about 44 KB, at times to 25 KB.

The memory drop is a result of the backlog, not its cause. The stutter the user sees is the LEDs showing frames that are up to a second old, arriving unevenly.

## Measurements

### Before the change (no pacing)

| | fast phase | slow phase |
|---|---|---|
| Ping PC to camera | 12 to 32 ms | 350 to 914 ms |
| Free internal memory | 64 to 67 KB | 39 to 44 KB, lowest 24.6 KB |
| Frames reaching the bridge | 34 to 38 per second | 13 to 34 per second, all delayed, some dropped |
| `writeTo` (UDP send) | 0.2 ms | 0.2 ms, fails about once per 5 s |

The slow phase started after 160, 190, 265 and 650 s in four runs.

### Ruled out

| Suspect | Test | Result |
|---|---|---|
| WiFi power save | `wifips` read on the device | 0 (off) |
| Camera clock | 10, 16 and 20 MHz | no difference |
| CPU load on core 0 (WiFi) | task run times | about 90 % idle |
| Web requests | requests during the fast phase | ping up to about 130 ms only, no slow phase |
| Memory leak since 2023 | PSRAM and internal memory over 20 min, code review of the CAM + UDP relay path | no leak. One small leak outside this path: `Syslog` frees no AsyncUDP when syslog is switched off and on (under 100 bytes per switch, older than 2023) |
| Signal strength | RSSI during the change to slow | unchanged (-44 to -47 dBm) |
| 802.11b rates | `?wifitest=1`, 15 min and 1 h | 15 min fast once, but 10 min then slow in the 1 h run |
| 802.11n / AMPDU aggregation | `?wifitest=2` (link negotiated 802.11g), 15 min | 12 min fast, then slow |

### Sector table in PSRAM

The camera's sector table (`camCalcCamPointAreas`) now always lives in PSRAM. Frame rate unchanged at 38 per second, 63 to 71 KB of internal memory free after start.

### Pacing (`relaypace.cpp`)

The camera pings the receiver every 500 ms. Ping above 120 ms (or no answer) sends only every second, third or fourth frame. Four pings below 50 ms in a row step back one level.

Two hours, without any reconnect:

| | first 5 min | following 1 h 55 min (slow phase) |
|---|---|---|
| Frames sent per second | 37 | 13 to 19 on average, at least 9 |
| Pacing active | sometimes | 88 to 100 % of the samples |
| Ping PC to camera | 15 to 25 ms | 63 to 103 ms on average; 18 of 956 samples above 250 ms |
| Free internal memory | 57 to 61 KB | mostly above 50 KB, lowest 32 KB |
| Failed UDP sends | 0 | 1 |

The slow phase did not end by itself in two hours. No restart, the camera stayed reachable all the time.

### WiFi reconnect during the slow phase

`?wifireconnect=1`: after about 30 s 37 frames per second again, about 4 minutes later slow again. In one later run the link was slow right after the reconnect.

### Test switch `?wifitest`

The first version (`esp_wifi_set_protocol` on a running connection) had no effect. The current one stops the WiFi, sets the 802.11b rates (`esp_wifi_config_11b_rate`) and the protocol, and connects again. The driver accepted both settings without errors. But in two of four attempts the camera did not connect within 45 s and restarted itself (safety restart in `HandlePausedRequests`). Fit for tests only.

### Spot check during a slow phase

| Target | Ping from the PC, average | Range |
|---|---|---|
| Router | 0 ms | |
| Camera | 92 ms | 8 to 329 ms |
| Bridge | 85 ms | 42 to 126 ms |

The bridge had been running for 22 hours without a reconnect. Its ping in a fast phase was never measured, so this does not prove that the bridge or the router is involved.

## Open questions

- What triggers the slow phase? Not the signal, not 802.11b, not 802.11n. Left: the access point (channel 12, other networks or clients, its rate control), the bridge, or the WiFi driver of the camera.
- Is the bridge slow too, or only busy? Next tests: ping the bridge in a fast phase for comparison; restart the bridge during a slow phase and see whether the camera gets fast again; change the router channel.
- Does the pacing look smooth with the TV on? All pacing runs so far were with a dark picture.

## Assessment: is the change enough?

**For the stutter: probably yes, but not confirmed by eye.**

- The backlog is gone. Without pacing the bridge got frames up to one second late. With pacing it gets fresh frames 10 to 20 times per second.
- The bridge fades each frame in over the time since the previous frame. With even frames this joins up. But a frame that arrives before the fade has ended first jumps to the previous target (`ProcessLedNextStep`), and pacing made the frame times uneven. That is the likely cause of the remaining stutter (see 0.5.243 below).
- The memory no longer drops with the backlog (lowest 32 KB in two hours, without pacing 25 KB within 14 minutes).
- No risk for setups without the problem: as long as the ping stays fast, every frame is sent. A receiver that never answers ping is not limited (same behaviour as before).

**Not solved:**

- The slow link itself. During a slow phase only about half the frames reach the LEDs. Fast changes in the picture (flashes, cuts) can be left out or arrive a few frames later than in the fast phase.
- The frame rate jumps between about 10 and 37 per second while the ping varies, so the time between frames varies too.

**Before merging:**

1. Watch the LEDs with the TV on during a slow phase (pacing on). That is the actual test of the change.
2. Remove the test switches `?wifitest` and `?wifireconnect` from `/getdiagasjson`. They answered their question, can disconnect or restart the device, and need no login. The read-only diagnosis stays.
3. Untested: other device types, devices without PSRAM, relay by TCP (not paced), receivers that do not answer ping.

## Follow-up: 0.5.243 (PR #29)

User feedback on 0.5.242 with the TV on: no long delay any more, but now and then still a little stuttering.

Changes:

- Pacing lowers the frames per second to 70 % on a slow ping and raises them by 3 after two fast pings. The frames sent are spread evenly (credit per elapsed time) instead of every second to fourth frame.
- Settings: `relaypace`, `relaypacebadms`, `relaypacegoodms`, `relaymaxfps` (fixed upper limit), `wifino11b`, `wifino11n` (set once per start before the first connect), `fadesmooth` (bridge: fade from the color shown now, fade length = average of the last frame times).
- The test switch `?wifitest` is gone.

Measured on the same setup, camera and bridge on 0.5.243, `fadesmooth` on the bridge:

| Phase | Frames sent per second (5-min averages) | Frames at the bridge | Ping PC to camera | Lowest free internal memory |
|---|---|---|---|---|
| 25 min, defaults | 27 to 33 (lowest sample 10) | 27 to 34 | 46 to 77 ms on average, two samples near 700 ms | 54.8 KB |
| 20 min, `wifino11b` = 1 | 8 to 20 | 2 to 19 | 58 to 122 ms on average, many pings lost | 53.9 KB |

- With the default settings, more frames reached the bridge than with the pacing of 0.5.242 in its slow phases (13 to 19 per second). The link state differs from run to run, so this is one comparison, not proof.
- `wifino11b` = 1: three restarts, each connected within 7 s, the driver accepted the setting (return code 0). But the link got much worse: the bridge received fewer frames than the camera sent (packets lost), pings from the PC were lost, and after 19 minutes the camera answered only 2 of 30 pings. Back to normal after `wifino11b` = 0 and a restart. Keep this option off; it stays for tests only.
- Whether `fadesmooth` removes the remaining stutter can only be judged by eye.


## Follow-up: credit cap and step size (2026-12-06, evening)

User feedback with the TV on: runs well, little difference between the variants below.

### Bug: the pacing threw away leftover credit

With 37 frames per second coming in and 21 to 28 allowed, the camera sent 18.5 (30 min, camera up 8 hours). The credit was capped at one frame before the send decision, so the part left over after a frame was lost. Only every 1st, 2nd or 3rd frame got through (37, 18.5 or 12 per second). Fixed in c5a8892: the cap is now two frames. A simulation of the old and new cap confirmed it.

### Three runs in the slow phase

Same setup, 30 minutes each, polled every 10 to 14 s. Values are 5-minute averages from the start of the slow phase.

| Version | Frames sent per second | At the bridge | Ping PC to camera (average) | Bridge samples below 15 |
|---|---|---|---|---|
| with the bug (fixed every 2nd frame) | 18.5 | 17 to 20 | 39 to 58 ms | 14 % |
| fixed, rise +3 | 16 to 18 | 16 to 19 | 62 to 94 ms | 25 % |
| fixed, rise +1 (9d6b35e) | 14.6 | 15.2 | 44 to 122 ms | 43 % |

- The fix works (sent = allowed), but brings no more frames: the link carries about 18 to 20 per second. Fixed, the pacing reaches that limit, the ping gets slow and the rate swings between about 11 and 32.
- Rising by 1 instead of 3 gave fewer frames and no calmer ping. Reverted (7588aca), +3 stays.
- The bug run was the calmest: a steady rate just below the limit disturbs less than regulating up and down. `relaymaxfps` = 20 would give the same, but also caps the fast phase (37 frames per second). Not set; default stays "no limit".
- Lowest free internal memory: 21 to 27 KB, each time at the change to the slow phase, before the pacing had lowered the rate. One run per variant; the link differs from evening to evening.

### WiFi state in the slow phase

Read from `/getdiagasjson` during a slow phase: `wifiphymode` 4 (802.11n HT20), `wifiproto` 7 (b/g/n), RSSI -45 dBm, power save off. The connection does not fall back to a worse mode; there is nothing to raise. What gets slow is below that (rate control or retries of the driver), which the public API does not show.

The load is tiny: 37 packets of 8 + 4 × LEDs bytes per second, far below 1 Mbit/s. The driver queue does not fill because of too much data, but because packets wait for the air or are repeated.

Ideas not built (the user decided to stop here):

- **Reconnect automatically in a long slow phase:** measured, it gives about 4 minutes of fast phase, and every reconnect interrupts the LEDs for some seconds.
- **Fixed send rate:** `esp_wifi_internal_set_fix_rate` (private API, `esp_private/wifi.h`) switches off the driver's rate choice and works on a running connection. It returns `ESP_ERR_NOT_SUPPORTED` while TX AMPDU is on, and the Arduino core 3.3.7 builds with `CONFIG_ESP_WIFI_AMPDU_TX_ENABLED` 1. So it would only work together with `wifino11n` = 1 (802.11b/g). It only helps if the driver's rate choice is the problem, not a busy channel or the access point.
- Still open from above: change the router channel, restart the bridge during a slow phase.

## Follow-up: automatic new connection (2026-12-23)

Three failures of the same camera controller were measured, 45, less than 27 and about 11 minutes after connecting. This is worse than the slow phase above: 95 to 100 % of the pings to the camera got lost, 1 to 4 frames per second reached the receiver.

- Only the camera is cut off. The receiver on the same access point and channel and the access point itself (a powerline WiFi adapter, not the router) lost no ping at the same time.
- Restarting the access point (up for 324 days) did not help, the next failure came about 11 minutes later. Turning the camera off for 18 s did not help either.
- A new WiFi connection helped within 12 s.
- Signal of the camera -43 to -50 dBm. The cause is still open: the camera's WiFi driver or how it gets on with this access point. Next test: the camera on another access point.

New option `relaywifireconnect`, off by default: see `linkwatch.h`. It repairs the link, it does not remove the cause.

First runs on the camera, with a pause of 2 minutes between two attempts: 4 failures in about 70 minutes, each ended by the device itself. Three lasted 40 to 50 s. Once the new connection failed again after about 20 s, and because of the pause that took 1 min 45 s. So the first pause is now 30 s.
