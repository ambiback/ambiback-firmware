# AmbiBack Controller - Agent Guide

**Quick links:** [Overview](#project-overview) · [Repository Split](#repository-split-main-vs-ambiback-ui) · [Architecture](#core-architecture) · [Key concepts](#key-concepts) · [Common tasks](#common-tasks) · [Parameter ranges](#parameter-ranges-and-preset-setters)

## Project Overview

**AmbiBack Controller** is an ESP32-based ambient backlighting system that synchronizes RGB LED strips with on-screen content. It can operate in multiple modes:
- **VIDEO Mode**: Receives color data over network (UDP/TCP) from external applications
- **CAM Mode**: Uses onboard camera to capture screen content and extract colors in real-time
- **AMBIENT Mode**: Static color, themed scenes, or health scenes (12–15: 40 Hz Gamma, 10 Hz Alpha, 34 Hz Gamma Red, Rotlicht Abend)
- **RELAY Mode**: Forwards LED data to other AmbiBack devices
- **DEMO Mode**: Test/demo functionality

**Current Version**: 0.5.246

### Multibuild Project

This is a **multibuild project** that produces different firmware binaries based on preprocessor options defined in `globalincludes.h`. Only one `ESP32_DEVICE_TYPE` is active per build (uncomment the desired device, comment others). The preprocessor conditionals (`#if`, `#elif`, `#ifdef`) throughout the codebase select which modules, pins, and features are compiled for each device.

**All device types listed in `globalincludes.h` (lines 95–110) are valid targets:**
- `ESP32_BRIDGE` – Bridge/relay device
- `ESP32_NAKED` – Naked module
- `ESP32_WROOVER_CAM` – ESP32 Wroover with camera
- `ESP32_TTGO_CAM` – TTGO camera module
- `ESP32_TTGO_CAM_MIC` – TTGO camera + microphone
- `ESP32_TTGO_CAM_JOURNAL` – TTGO T-Journal
- `ESP32_TTGO_CAM_PLUS` – TTGO camera Plus
- `ESP32_M5ST_CAM` – M5Stack ESP32CAM
- `ESP32_M5ST_CAM_X` – M5Stack CAM X (OV2660)
- `ESP32_M5ST_ATOMLITE` – M5Stack Atom Lite
- `ESP32_M5ST_ATOMMATRIX` – M5Stack Atom Matrix
- `ESP32_AMBIBACK_LEDV1` – AmbiBack LED module
- `ESP32_M5ST_CAM_TIMER_X` – M5Stack CAM Timer X (OV3660)
- `ESP32_M5ST_CAMS3_5MP` – M5Stack Unit CamS3-5MP (ESP32-S3, camera module with its own image processor, driver MEGA_CCM). Only ESP32-S3 target. Its LED pin G20 is the USB D+ line: USB stays on for 10 s after a restart (longer while serial data arrives), then the LED strip takes the pin (`LEDCTRL_PIN_SHARES_USB`, `LEDHelper::AttachSharedUsbLedPort`). It always runs its own auto exposure and gain: manual mode gives a black picture, so exposure presets have no effect. Sensor differences live in `src/esp32cam/internal/sensor_compat.cpp` (`isMegaCcm`).

**Important for code optimization:** All code paths guarded by `ESP32_DEVICE_TYPE` or related feature flags are valid and in use for at least one build target. Do **not** remove or simplify these paths during optimization, dead-code elimination, or refactoring. Code that appears unused for the currently selected device may be required for other device types.

### Repository Split: Main vs ambiback-ui

The project is split into **two repositories** (or logically two areas when committing):

| Location | Contents |
|----------|----------|
| **Main repo** (`AmbiBack.Controller`) | Firmware (Arduino/C++), embedded web UI (`web/`), API handlers, firmware proxy endpoints, `AGENTS.md` |
| **ambiback-ui** | Standalone React/Vite UI; capabilities gating; Firmware tab; API client (`getFirmwareIndex`, `autoUpdate`, etc.) |

- **Firmware and device API** changes (e.g. `ambiwebserver_*.cpp`, `firmwarebaseurl`, `getfirmwareindex`, `web/HTML_MIN/index.html`) → commit to the **main** repo.
- **React UI** changes (e.g. `FirmwarePage.jsx`, `useCapabilities.js`, `ModeControls.jsx`, `api/client.js`, `Layout.jsx`) → commit to the **ambiback-ui** repo.
- **Default rule for UI-only work**: if the request is about the modern UI, frontend, page layout, React components, or other standalone app behavior, update **only** `ambiback-ui`.
- **Legacy embedded UI**: `web/HTML/` and `web/HTML_MIN/` are the firmware-hosted legacy UI. Do **not** change them for UI-only work unless the user explicitly asks for the embedded web UI, firmware-hosted pages, `web/`, or legacy parity.
- When adding new API endpoints or parameters that the React UI will use, implement them in the main repo first, then consume them in ambiback-ui.
- See `ambiback-ui/AGENTS.md` for ambiback-ui–specific workflows and structure.

### UI Ownership Decision Rule

- Requests mentioning `UI`, `frontend`, `page`, `layout`, `React`, or the modern app default to **`ambiback-ui` only**.
- Requests mentioning embedded web UI, firmware-hosted pages, `web/`, `web/HTML/`, or `web/HTML_MIN/` target the **legacy embedded UI** in the main repo.
- If a change needs new firmware/API support for the modern UI, update the API in the main repo first, then update `ambiback-ui`.
- Only update both UIs when the request explicitly asks for legacy parity or otherwise makes both surfaces part of scope.

## Agent Workflow

### KEY WORD SUMMARIZE

When the user requests **"SUMMARIZE"** (or uses the keyword `SUMMARIZE`), the agent should:

1. **Analyze all changes made in the current session**:
   - Review all file modifications (edits, creations, deletions)
   - Identify the scope and nature of changes
   - Understand the purpose and impact of modifications

2. **Create a squashed commit message**:
   - Format: Conventional commit style preferred
   - Structure:
     ```
     <type>(<scope>): <subject>
     
     <body>
     
     <footer>
     ```
   - Types: `feat`, `fix`, `docs`, `refactor`, `test`, `chore`, etc.
   - Scope: Component affected (e.g., `led`, `camera`, `wifi`, `web`, `docs`)

3. **Output the commit message copy-ready**:
   - Print the complete commit message in a code block
   - Ensure it's formatted for direct copy-paste into git
   - Include all relevant details about what was changed and why
   - List affected files if helpful for context

**Example Usage:**
```
User: SUMMARIZE

Agent: [Analyzes session changes and outputs:]

```
feat(docs): Add comprehensive AGENTS.md guide for future AI agents

Added detailed documentation covering:
- Project architecture and component overview
- Build configuration and device types
- Key concepts (LED modes, camera processing, WiFi)
- Code patterns and common tasks
- Network protocols and integration points
- Debugging tips and known limitations

This guide will help future AI agents quickly understand
the codebase structure and common workflows.

Files changed:
- AGENTS.md (created, 406 lines)
```
```

**Important Notes:**
- The commit message should be **concise but descriptive**
- Focus on **what** was changed and **why** (if clear from context)
- Group related changes together
- Use present tense ("Add" not "Added")
- Keep subject line under 72 characters when possible
- Body can be more detailed, explaining the rationale

### Firmware builds for local device tests

When the user requests a test on local hardware or firmware for such a test, **build firmware locally for every required device type and only those types**.

1. Identify the controllers that need new firmware for the test. Match their reported hardware or known model to the target IDs in `build/devices.json`.
2. Build the current working tree once per distinct required target using `build/ci_build.py --device <id>` with the appropriate build arguments. For example, a camera-only test on an M5Stack Timer X needs only `m5camtx`. Include a relay receiver build only when the test requires new firmware on that receiver.
3. Verify that each build produced its firmware binary. Report the target, result and binary path, or the specific failure. Host tests alone cannot supply firmware for hardware testing.

Keep the full device matrix in CI. A local test build does not require a commit, push or pull request. Flashing via USB or OTA and publishing builds require separate user authorization.

### CI verification for pull requests

For authorized pull requests, `release-builds.yml` builds the device matrix in parallel. Monitor the `build (<device>)` and `package` checks with `gh pr checks <number> --watch`. Inspect failures with `gh run view <run-id> --log-failed`. A targeted local build can help diagnose a failure.

- Add the `test-build` label only with user approval because it publishes the build to the web flasher.
- Report build results separately from tests performed on hardware.

## Core Architecture

### Main Entry Point
- **`AmbiBack.Controller.ino`**: Main Arduino sketch containing `setup()` and `loop()`
  - Initializes all subsystems
  - Handles WiFi, button presses, system checks
  - Main event loop coordinates all components

### Key Components

#### 1. LED Management (`ledhelper.h/cpp`)
- Controls WS2812B RGB LED strips via FastLED library
- Handles color processing, smoothing, brightness control
- Manages LED modes (OFF, VIDEO, CAM, AMBIENT, RELAY, DEMO)
- **Ambient mode**: When `AmbientPreset` ≠ 0, **TaskAmbientCode** runs; `UpdateAmbientFrame()` writes to `m_leds_next` (presets 1–11: scenes; 12–15: health modes). Health presets use fixed per-preset cadence (40/10/34 Hz or breathing) with the unified `ambientAlphaStyleValue()` intensity model.
- **Cam-to-LED mapping**: maps sector CRGB buffer to strip (`SetLedBufferFromCamSectors`, `camCalcNextLedStep*`); uses `global::m_pCamProcessor` for cam mode/detail
- Frame smoothing and color boost algorithms

#### 2. Web Server (`ambiwebserver.h/cpp`)
- AsyncWebServer on port 80
- RESTful API for configuration and control
- Serves web interface (mobile-responsive)
- Handles OTA firmware updates
- Camera image streaming (JPEG, BMP, MJPEG)

#### 3. Global State (`global.h/cpp`)
- Centralized state management
- WiFi configuration and management
- Settings persistence coordination
- System-wide helper functions
- Debug/logging infrastructure

#### 4. EEPROM Storage (`eepromhelper.h/cpp`)
- Persistent settings storage using ESP32 Preferences API
- Settings include: WiFi credentials, LED configuration, camera settings, presets
- Auto-save mechanism (5 second timeout)

#### 5. Camera Processing (when `ENABLE_CAM` defined)
- **CamProcessor** (`camprocessor.h/cpp`): Image → sector colors. JPEG decode, sector geometry (`camCalcCamPointAreas`), color extraction (`camCalcColorsFromCamPoints`), frame stats, cam smoothing, mutex for capture/snapshot. Output: sector CRGB buffer; no dependency on LEDHelper.
- **LEDHelper** provides cam-to-LED mapping only (sector buffer → `m_leds_next`) and calls `CamTask_Start()` when in CAM mode.
- **Cam task** (`camtask.h` + implementation in `camprocessor.cpp`): owns the camera capture FreeRTOS task and handle; **TaskCamCode** orchestrates capture → CamProcessor (decode + sector colors) → LEDHelper::SetLedBufferFromCamSectors → wake ProcessLedNextStep. `CamTask_Start()` / `CamTask_Delete()` are implemented in camprocessor.cpp so builds that do not compile a separate camtask.cpp (e.g. USBFlasher) still link.
- **sectorgeometry.h**: shared types (`campoint`, `rectangle`, `CAMPOINTS`, `CAM_SECTOR_COUNT`, etc.) used by CamProcessor, LEDHelper (cam-to-LED mapping), and Hue.
- ESP32-CAM integration (OV2640/OV3660 sensors), adaptive exposure/gain, black detection.

#### 6. Network Communication
- **UDP Server** (`udpserver.h/cpp`): Port 1337 for LED data packets
- **TCP Server** (`tcpserver.h/cpp`): Port 1337 for LED sync (optional)
- **Serial Input** (`serialhelper.h/cpp`): Serial port LED data (optional)

#### 7. Smart Home Integration
- **Hue Helper** (`huehelper.h/cpp`): Philips Hue bridge integration (DTLS support)
- **Govee Helper** (`goveehelper.h/cpp`): Govee lights over the Govee LAN API, see [Govee](#govee)
- **DreamScreen** (`dreamscreen.h/cpp`): DreamScreen protocol emulation/compatibility

## File Structure

```
AmbiBack.Controller/
├── AmbiBack.Controller.ino    # Main sketch entry point
├── global.h/cpp               # Global state and utilities
├── globalincludes.h           # Build configuration, defines, includes
├── sectorgeometry.h           # Shared sector/cam types (campoint, rectangle, CAMPOINTS, etc.)
├── ledhelper.h/cpp            # LED strip control, cam-to-LED mapping (SetLedBufferFromCamSectors), calls CamTask_Start in CAM mode
├── camtask.h                  # Camera capture task API (CamTask_Start, CamTask_Delete); implementation in camprocessor.cpp
├── src/tjpgd/                 # Fast JPEG decoder (TJpgDec R0.03), only with CAM_FAST_JPEG
├── camprocessor.h/cpp         # Camera image → sector colors (when ENABLE_CAM)
├── ambiwebserver.h/cpp        # Web server and API
├── ambiwebserver_api.cpp      # setparam/setparameter handlers, JSON endpoints (validate value ranges here)
├── global_presets.cpp         # SetXxxPreset() setters; many clamp min/max (e.g. SetAmbientPreset 0–12)
├── eepromhelper.h/cpp         # Settings persistence
├── udpserver.h/cpp             # UDP network server
├── relaypace.h/cpp             # Relay mode: leaves LED frames out while packets pile up in the WiFi driver (ping to the receiver)
├── wifilog.h/cpp               # Record of the WiFi link per second for the search for faults (`/getwifilog`)
├── wifiswitch.h                # Change of the WiFi network with a way back (no Arduino dependencies)
├── linkwatch.h                 # When a dead WiFi link is worth a new connection (no Arduino dependencies)
├── tcpserver.h/cpp             # TCP network server (optional)
├── serialhelper.h/cpp          # Serial input handler (optional)
├── irhelper.h/cpp              # IR remote support (optional)
├── huehelper.h/cpp             # Philips Hue integration (optional)
├── goveehelper.h/cpp           # Govee lights: task, settings, search (optional)
├── goveelight.h                # Start, stream and stop of one Govee light (no Arduino dependencies)
├── goveecloud.h               # Names and segments from the Govee account (no Arduino dependencies)
├── jsonreader.h               # Reads JSON byte by byte, for long answers (Hue, Govee)
├── goveeprotocol.h             # Packets of the Govee LAN API, settings of a light (no Arduino dependencies)
├── lampmap.h                   # LED strip colors -> lamp segments, for Govee and further lamp types
├── dreamscreen.h/cpp           # DreamScreen protocol (optional)
├── syslog.h/cpp                # Syslog debugging (optional)
├── ambiwebserver_html.h        # Wrapper for embedded web UI (includes generated header)
├── AI/                         # AI-generated task files and documentation
│   └── CODE_REVIEW.md          # Code review and analysis documents
├── ambiback-ui/                # Optional external React UI (talks to device API; separate build)
└── web/                        # Web interface assets (source of truth for embedded UI)
    ├── HTML/                   # Full UI source (edit here)
    ├── HTML_MIN/               # Minimal UI source (edit here)
    ├── convert.py, convert.sh  # Generate headers from HTML/ and HTML_MIN/
    └── AGENTS.md               # Web build workflow
```

### AI Tasks Folder

The `AI/` folder is designated for AI-generated task files, documentation, and analysis reports. When AI agents create:
- Code reviews
- Analysis documents
- Task lists
- Generated documentation
- Other AI-generated artifacts

These files should be placed in the `AI/` folder to keep the project root organized and clearly distinguish AI-generated content from source code.

## Build Configuration

### Device Type Selection
Set `ESP32_DEVICE_TYPE` in `globalincludes.h` (lines 95–110) to target specific hardware. Exactly one device define should be active per build. All listed device types are valid; see the **Multibuild Project** section above for the full list and the warning about preserving device-specific code paths during optimization.

### Feature Flags
Key compile-time features controlled by defines:
- `ENABLE_CAM`: Camera support
- `ENABLE_VIDEO`: Video mode (network LED data)
- `ENABLE_HUE`: Philips Hue integration
- `ENABLE_GOVEE`: Govee lights. On for all device types except `ESP32_M5ST_CAM` and `ESP32_TTGO_CAM_JOURNAL` (camera without PSRAM, too little free memory)
- `ENABLE_DREAMSCREEN`: DreamScreen protocol
- `ENABLE_IR`: IR remote support
- `ENABLE_SERIAL_INPUT`: Serial port LED data
- `ENABLE_TCP`: TCP server support
- `ENABLE_WIFI_AP`: Access Point mode
- `ENABLE_WIFI_NAT`: NAT for AP mode
- `ENABLE_SSD1306`: OLED display support
- `ENABLE_RELAY`: Relay mode (forward to other devices)
- `DISABLE_BLUETOOTH`: Disable BT to free memory

### Pin Definitions
Each device type has specific pin assignments in `globalincludes.h`:
- `LEDCTRL_PIN`: Primary LED data pin
- `LEDCTRL_PIN_SEC`: Secondary LED data pin (optional)
- `BTN_PIN`: Button input
- `PWRLED_PIN`: Power indicator LED
- `CTLLED_PIN`: Control indicator LED
- `IRRECV_PIN`: IR receiver pin
- Camera pins defined in `globaldefinesttgo.h` for TTGO modules

## Key Concepts

### LED Modes
- **LED_MODE_OFF (0)**: LEDs disabled
- **LED_MODE_VIDEO (1)**: Network-driven (UDP/TCP/Serial)
- **LED_MODE_AMBIENT (2)**: Ambient lighting (behavior depends on **Ambient Preset**, see below)
- **LED_MODE_CAM (3)**: Camera-based color extraction
- **LED_MODE_RELAY (4)**: Forward data to other devices
- **LED_MODE_DEMO (5)**: Demo/test mode

### Ambient Presets (when in AMBIENT mode)
Controlled by `AmbientPreset` (0–15). **TaskAmbient** runs in `ledhelper.cpp` when preset ≠ 0.

- **0 (Solid)**: No animation; uses stored ambient RGB (sliders / setcolor). TaskAmbient is suspended.
- **1–11 (Scenes)**: Themed animations (Fire, Christmas, Ocean, Rainbow, etc.). `UpdateAmbientFrame()` in `ledhelper.cpp`; frame rate set by **AmbientSpeed**; **AmbientIntensity** scales colors.
- **12–15 (Health Scenes)**: All use the unified `ambientAlphaStyleValue(intensity, wave)` helper. **AmbientIntensity** sets the floor of the pulse: `1` means the pulse decays only to ~99% of peak (minimal change), `100` means it decays all the way to black. Peak brightness is always bounded by the global **Brightness** setting. Speed is ignored for 12–14 (fixed cadence); preset 15 still uses Speed.
  - **12 (40 Hz Gamma)**: Blue square-wave pulse at **40 Hz** (12.5 ms half-period). To verify the rate: enable **Ultra Debug** in the web UI; Serial will print e.g. `40Hz Gamma: 40.0 Hz (target 40), half-period 12.50 ms`. See [Debugging Tips](#debugging-tips).
  - **13 (10 Hz Alpha)**: Red sine-wave pulse at **10 Hz** (~8.3 ms per frame, 12 frames/cycle).
  - **14 (34 Hz Gamma Red)**: Red square-wave pulse at **34 Hz** (14.7 ms half-period). Based on Lee et al. (2021) finding that 34–38 Hz red light is effective for gamma entrainment.
  - **15 (Rotlicht Abend)**: Red breathing scene; **Speed** controls the rate (`periodMs = 5000 / speed`; default speed 5 = 1 Hz).

### Health Ambient Modes (research background)

Presets 12–14 are inspired by flickering light stimulation (FLS) and brain-wave entrainment research. **Not medical advice**; intended for informational and experimental use only.

- **Gamma entrainment**: Studies link reduced gamma oscillations to conditions such as Alzheimer’s disease, and suggest that flickering light may entrain gamma waves. In mice, 40 Hz FLS reduced amyloid burden; in humans, optimal parameters may differ.
- **Lee et al. (2021)** investigated optimal color, intensity, and frequency for gamma entrainment in humans. Key findings: red light entrained gamma most effectively; 34–38 Hz entrained stronger and more widespread gamma than 40–50 Hz; 400 cd/m² white light at 34–38 Hz was most optimal with tolerable adverse effects.
- **Reference**: Lee, K., Park, Y., Suh, S.W. et al. Optimal flickering light stimulation for entraining gamma waves in the human brain. *Sci Rep* 11, 16206 (2021). https://www.nature.com/articles/s41598-021-95550-1

### Camera Modes (when in CAM mode)
- **LED_MODE_CAM_SINGLE (0)**: Single color from entire screen
- **LED_MODE_CAM_BAR (1)**: Light bar (top/bottom zones)
- **LED_MODE_CAM_DETAIL (2)**: Detailed multi-zone color mapping

### Camera threading rules
- **Frames:** `esp_camera_fb_get` and driver init/deinit only while holding `camMutexLock()`. Web requests never touch the driver: TaskStream copies the JPEG (`snapRequest` / `snapTake` in `ambiwebserver.cpp`) and returns the buffer before it releases the mutex. Never wait for the camera in async_tcp (5 s watchdog).
- **Geometry:** only TaskCam rebuilds it (`camCalcCamPointAreas`). Setters just store values and set `setCameraPointsUpdated(true)`. Other tasks read it between `camGeoLock()` / `camGeoUnlock()`.
- **Sensor registers:** every function of `esp32cam::CameraClass` that talks to the sensor holds a `SensorLock`.
- **Buffers** used by the LED task or TaskCam (smoothing, black detection) have a fixed size and are never freed.
- **Picture size:** take it from the JPEG (`jpegSize` in `jpegsize.h`), never only from `getWidth()` / `fb->width`. That is the size the driver asked for; the Unit CamS3-5MP delivers 640x480 while 320x240 is set.
- JPEG decoding (`CamProcessor::camDecodeJpeg`) uses the TJpgDec in the ROM, it works on all Arduino core versions. `CAM_FAST_JPEG` (only the CamS3) takes the newer version in `src/tjpgd` instead: with it and the other core a frame needs about 9 ms instead of about 31 ms, for 7 KB more memory during the decoding. Host test: `tests/tjpgd_test.cpp`.
- `CAM_TASK_CORE`: core of TaskCam, normally the one of the LEDs. The CamS3 uses the WiFi core; there TaskCam must pause at least 1 ms per frame, else the idle watchdog restarts the device.
- CamS3: the camera clock is limited to 20 MHz (`GetCamFreqMhz`). Its module gives about 26 frames per second then, the processing would allow more.

### Web handlers (async_tcp)
- Handlers run in the async_tcp task (5 s watchdog). Never wait or block there.
- Work that takes seconds (WiFi scan, `/discover`): start it, then answer with `beginChunkedResponse` and return `RESPONSE_TRY_AGAIN` from the filler until the result is there (AsyncTCP asks again on every poll). The client still sees one normal request.
- LED effects (e.g. `setcolorblink`) are handed to the LED loop (`LEDHelper::RequestColorBlink`, run in `HandleLeds()`).
- Strings shared between tasks (`AmbiWebServer` status/update strings, DreamScreen network name) are fixed buffers; read them with the copy functions, never keep a pointer.

### Relay pacing, WiFi radio options, smooth fade
Advanced settings for weak WiFi links (`setparam`, listed in `/getparamatersasjson`). Background: `AI/WIFI_RELAY_STUTTER.md`.
- `relaypace` (0/1, default 1), `relaypacebadms` (30 to 2000, default 120), `relaypacegoodms` (5 to 1000, default 50, below the bad value), `relaymaxfps` (0 = no limit, 5 to 60): only with `ENABLE_RELAY`. The sender pings the receiver every 500 ms. A slow ping lowers the frames per second to 70 %, two fast pings raise them by 3. `relaymaxfps` also applies with pacing off. Sent frames are spread evenly (`relaypace.cpp`).
- `relaywifireconnect` (0/1, default 0, experimental): connects the WiFi again when half of the pings to the receiver and to the gateway get lost although the station counts as connected (`linkwatch.h`, host test `tests/linkwatch_test.cpp`). The LEDs stop for some seconds. Pause between two attempts 30 to 60 seconds. With `wififailhandling` set to restart, the device restarts instead. Works with `relaypace` off, not with WiFi direct. Counter: `relayreconnects` in `/getdiagasjson`.
- `/getstatusasjson`: `resetreason`; after a restart by the firmware itself (`software`) also `restartcause` (`requested`, `update`, `lowmemory`, `nossid`, `wifilost`, `wififails`, `wps`, `serial`, `factoryreset`) and `restartafter` (seconds it had run). New calls of `global::RebootController` need such a word.
- `wifitxpower` (dBm, 0 = default of the driver, 2 to 20): highest transmit power, applies at once. `/getdiagasjson` has the value in use (`wifitxpowerqdbm`, quarter dBm).
- **Connecting again** happens only in `global::HandleWifiCheck` (main loop). The event task (`handleWiFiEvents`) only notes, the automatic of the Arduino library is off: WiFi.begin from two tasks at the same time crashed in the WiFi library (2026-12-26). Never call `WiFi.begin`, `reconnect` or `disconnect` from an event handler or web handler; use `global::WifiReconnect()` in the loop.
- `wifino11b`, `wifino11n` (0/1, default 0): set in `global::ApplyWifiRadioOptions` once per start, before the first `WiFi.begin`. The 802.11b rates can only be changed while the WiFi is stopped, so a change takes effect after a restart.
- `fadesmooth` (0/1, default 0): a new frame fades from the color shown now instead of jumping to the previous target first, and the fade length follows the average time between frames (`CalcDynamicDelayLength`) instead of the last one.

### TV corner detection
`camdetect.cpp` (runs inside TaskCam) lights one LED side at a time and sums up the difference images "side on minus off". The camera queues its frames (`CAMERA_GRAB_WHEN_EMPTY`, smoother LEDs in CAM mode), so each measurement only takes a frame whose driver timestamp (`Frame::getTimestampUs`) is newer than the LED change. `tvdetect.cpp` finds the TV edge of each side (steepest bright-to-dark step), fits a line and intersects the four lines. The corners are then set 1.25 % of the image size inside of the edge and rounded towards the center (`TVD_INSET`): the pixels right behind the edge are still lit, and sectors that see the glow of their own LEDs keep them on when the TV is dark. No Arduino dependencies; host test with rendered scenes: `tests/tvdetect_test.cpp`.

### WiFi Modes
- **Station Mode**: Connects to existing WiFi network
- **Access Point Mode**: Creates own network for configuration
- **WPS Mode**: WiFi Protected Setup for easy connection
- **WiFi Direct**: Direct connection to relay devices

### Button Functions
Button press duration determines action:
- **< 1.5s**: Short press (configurable function)
- **1.5-7.5s**: Reboot
- **7.5-15s**: Enter WPS mode
- **> 15s**: Factory reset
- **Hold on startup**: Firmware reset

### Color Processing Pipeline
1. **Capture**: Camera frame or network data
2. **Extract**: Color from screen zones (top/bottom/left/right)
3. **Pre-process**: Color correction, boost, minimum luminosity
4. **Smooth**: Frame smoothing to reduce flicker
5. **Post-process**: Side brightness, fade effects
6. **Display**: Send to LED strip via FastLED

## Important Code Patterns

### Settings Management
```cpp
// Get setting with default
byte value = global::m_pEepromHelper->GetSettingByte("SettingName", defaultValue);

// Set setting (auto-saves after timeout)
global::m_pLedHelper->SetBrightness(255, true); // true = save to EEPROM
```

### LED Color Setting
```cpp
// Set individual LED
pLedhelper->SetLedColorByIdx(index, white, red, green, blue);

// Update all LEDs
pLedhelper->ShowLedColors();
```

### Debug Output
```cpp
_DBGPRINTF(PSTR("Message: %d\n"), value);           // Normal debug
_DBGPRINTF_ULTRA(PSTR("Verbose: %d\n"), value);      // Ultra verbose
_ERRPRINTF(PSTR("Error: %d\n"), value);              // Error message
```

### WiFi Event Handling
WiFi events handled in `handleWiFiEvents()` function:
- Connection/disconnection
- WPS success/failure
- IP address assignment
- AP client connections

## Configuration System

### EEPROM Storage
- Uses ESP32 Preferences API
- 4096 bytes total storage
- Auto-save after 5 seconds of changes
- Factory reset clears all settings

### Settings Categories
1. **WiFi**: SSID, password, AP settings
2. **LED**: Count, brightness, color correction, setup geometry
3. **Ambient**: Preset (0–12), speed (1–10), intensity (1–100)
4. **Camera**: Resolution, exposure, color thresholds, points
5. **Hue**: Bridge IP, user, light mappings
   **Govee**: `GvSupport`, `GvFps`, `GvLight0`..`GvLight3` (one string per light, `goveeConfigWrite`), `GvApiKey`
6. **DreamScreen**: Group, emulation settings
7. **System**: Device name, ID, debug settings

### Web API Endpoints
- `GET /`: Main web interface
- `GET /api/status`: System status JSON
- `GET /getdiagasjson`: diagnosis: average camera times of the last second in µs (`camcaptureus` waiting for the picture, `camdecodeus` decoding with colors, `camframeus` whole frame), internal memory and PSRAM (free, largest block, lowest value since start), WiFi power save mode and channel, counters of the UDP messages sent (ok, failed, slower than 5 ms, longest and total time), state of the relay pacing (`relaypace.cpp`: allowed and incoming frames per second, ping time), WiFi radio options and their ESP-IDF return codes, run time and free stack of each task (run times count up: ask twice and take the difference)
- `POST /setwifi` (form fields `ssid`, `password`; empty password: open network, no password field: the saved one of the main or backup network): the device restarts and tries the network for 60 seconds. Connected: it becomes the main network and the previous one the backup. Not connected or power lost: back to the main network. Later, when the network in use is gone for 3 minutes, the other one is tried, in turns; a restart of any other kind begins with the main network. Each change is a restart (`restartcause` `wifiswitch`); the end of a try comes from an esp_timer, not from the main loop. The restarts of `wififailhandling` wait until the backup had its turn. Rules in `wifiswitch.h`, host test `tests/wifiswitch_test.cpp`. Needs the device key when claimed.
- `GET /getwifi`: `{"success","error","ssid","main","backup","onbackup","state","new","reason","uptime"}`. `state` since the start: empty, `trying`, `ok`, `failed`; `reason`: `notfound`, `password`, `timeout` (a guess from the driver). `POST /deletewifibackup` removes the backup. `wifiswitch` in `/getparamatersasjson` tells that these calls exist.
- `GET /getwifilog?start=1|2`, `?stop=1`, `?last=600`: record of the WiFi link, one row per second for up to an hour in PSRAM (CSV: packets acknowledged and failed, retries, beacons, noise, other networks, disconnect reason). 2 also listens to the channel. Off after a start, see `wifilog.h`
- `GET /api/parameters` or `GET /getparamatersasjson`: All settings JSON
- `GET /setparam?param=<name>&value=<value>`: Parameter set (e.g. `param=setambientpreset&value=12`). Handled by `handleSetParameter` in `ambiwebserver_api.cpp`.
- `GET /setpreset?param=<name>&value=<value>`: Preset set for color/brightness/motion/cam/hue (not ambient). Handled by `handleSetParameterPresets`.
- `POST /api/setparameter`: Update setting (JSON body); same validation as setparam in `ambiwebserver_api.cpp`
- `POST /api/setcolor`: Set LED color
- `POST /api/reboot`: Reboot device
- `POST /api/wps`: Start WPS
- `GET /cam.jpg`: Camera JPEG snapshot
- `GET /cam.mjpeg`: MJPEG stream
- `GET /camdetect[?start=1]`: TV corner detection, returns `{"state":0..3,"message":""}` (idle, running, ok, failed)
- `POST /update`: OTA firmware update

### Parameter ranges and preset setters
When adding new valid values (e.g. ambient preset 12), update **all** of the following or the device may reject the value or store the wrong one:
1. **ambiwebserver_api.cpp**: range checks in both code paths that handle the param (e.g. `iNew <= 12` for `setambientpreset`). Missing this → "ERROR, invalid value".
2. **global_presets.cpp**: the setter’s clamp (e.g. `SetAmbientPreset`: `if (iIndex > 12) iIndex = 12`). If the API passes 12 but the setter still clamps to 11, the response can say "Successfully set new value 12" while the stored value is 11. Always extend the clamp when extending the preset range.

## Network Protocols

### UDP LED Data Packet Format
```
[Header: 8 bytes]
- Sequence number
- LED count
- Mode flags
- Reserved

[LED Data: 3 bytes per LED]
- Red, Green, Blue
```

### TCP LED Sync
Similar format to UDP, used for reliable transmission.

### Serial LED Data
Binary protocol with header and chunked data for reliable transmission.

## Memory Management

### Critical Memory Constraints
- **Minimum Free Memory**: 20KB (triggers warnings)
- **OTA Minimum**: 40KB (for firmware updates)
- **PSRAM**: Used for camera buffers when available
- **Heap Monitoring**: Regular checks every 5 seconds

### Memory Optimization
- Bluetooth disabled by default (`DISABLE_BLUETOOTH`)
- Camera buffer count configurable (2-5 buffers)
- Frame smoothing uses PSRAM when available
- Dynamic allocation with `heap_caps_malloc()` for PSRAM

## Common Tasks

### Adding a New Device Type
1. Define device constant in `globalincludes.h` (e.g., `ESP32_MY_DEVICE 40`)
2. Add `#elif ESP32_DEVICE_TYPE == ESP32_MY_DEVICE` block
3. Define pins, features, device name, network name
4. Set appropriate feature flags

### Adding a New LED Mode
1. Define mode constant in `globalincludes.h`
2. Add case in `LEDHelper::SetLedMode()`
3. Implement mode logic in `LEDHelper::HandleLeds()`
4. Add web UI controls in `ambiwebserver.cpp`

### Adding a New Setting
1. Add getter/setter in `global.h` (or `ledhelper.h` if LED-specific)
2. Implement in corresponding `.cpp` file
3. Add EEPROM key in getter/setter implementation
4. Add web API handler in `ambiwebserver.cpp` and/or `ambiwebserver_api.cpp`
5. **If the setting has a numeric range**: (a) ensure both handler paths in `ambiwebserver_api.cpp` accept the new range; (b) if there is a setter in `global_presets.cpp` (or similar) that clamps the value, extend that clamp too—otherwise the API may report success but the stored value is wrong.
6. Update the correct UI surface if needed:
   - `ambiback-ui` for modern React UI work.
   - `web/HTML/` or `web/HTML_MIN/` only when the embedded legacy UI is explicitly in scope.

### Adding a New Ambient Preset
1. Add a new `case` (e.g. 13) in `UpdateAmbientFrame()` in `ledhelper.cpp`; implement RGB logic per LED/frame.
2. If the preset needs fixed timing (e.g. 40 Hz), in `TaskAmbientCode()` branch on preset and use `_delayMicroseconds(...)` instead of `_taskDelay(frameMs)`.
3. **Extend API validation** in `ambiwebserver_api.cpp`: search for `setambientpreset` and increase the allowed range (e.g. `iNew <= 12` → `iNew <= 13`). Both code paths that handle this param must allow the new value.
4. **Extend the setter clamp** in `global_presets.cpp`: in `SetAmbientPreset()`, update the upper clamp (e.g. `if (iIndex > 12)` → `if (iIndex > 13)`). If you skip this, the API can return success but the stored value will be clamped to the old max (e.g. 12 sent, 11 stored).
5. If the preset must be exposed in the modern UI, update `ambiback-ui/src/pages/AmbientPage.jsx` (`AMBIENT_PRESETS`).
6. Update `web/HTML/include_ambient.html` only if the embedded legacy UI is explicitly part of scope, then run `web/convert.sh` to regenerate embedded HTML headers.
7. Optionally update comments in `global.h` / `global.cpp` for `m_iAmbientPreset`.

### Debugging WiFi Issues
- Check `handleWiFiEvents()` for connection events
- Enable `ENABLE_NORMAL_DEBUG` for verbose output
- Use WPS mode for easy setup
- Check `DEFAULT_WIFI_CONNECT_TIMEOUT` (20 seconds)
- Monitor `g_timeWIFITryConnectCount` for retry attempts

### Camera Troubleshooting
- Check camera initialization in `global::InitCam()`
- Verify sensor type (`CAM_SENSOR_OV2640` or `CAM_SENSOR_OV3660`)
- Monitor frame rate via `GetCurrentCamFps()`
- Adjust resolution/performance settings if memory issues
- Check black detection thresholds if colors not activating

## Integration Points

### External Applications
- Send UDP packets to port 1337 with LED color data
- Format: Header (8 bytes) + LED data (3 bytes per LED)
- Sequence numbers for packet ordering
- Supports up to 256 LEDs per strip

### Philips Hue
- Requires Hue bridge IP and username
- Supports DTLS for secure communication
- Streams with HueStream version 2: `TaskHueStart2` finds the area and its channels through CLIP v2 (HTTPS, `huearea.h` reads the answer byte by byte) and starts it; groups, lights and the stream check still use API version 1. Version 1 packets (`huestream.h`) are only for bridge software before 1948086000 and after three failed starts. Lamps that keep running through the color loop get no stream data. Host test: `tests/hue_area_test.cpp`
- Maps LED zones to Hue lights
- Configurable via web interface

### Govee
Colors for Govee lights over the LAN API (UDP). "LAN Control" must be switched on for each light in the Govee Home app, and only one program can drive a light at a time.
- **Colors**: `LEDHelper::GoveePublishFrame` hands over the finished colors of the LED strip (modes VIDEO, CAM, AMBIENT without the flicker presets 12-14; also with relay). `lampmap.h` maps them to the segments. The device needs no LED strip of its own, but the LED setup (horizontal, vertical, direction) must be set. DreamScreen as the source (mode RELAY) does not reach Govee.
- **Three modes** per light: `0` segments ("razer" packets, not documented by Govee, not on every model), `1` single color (`colorwc`, every model, at most 10 per second), `2` two bars: models that are two light bars but one device (H6056, H6047). One half of the segments follows the left side, the other half the right side.
- **Known models** (`goveeModel` in `goveeprotocol.h`, the same list as in AmbiBack PC): a new light gets its number of segments from there, before the number of the Govee account. H6056 and H6047 start in mode 2, also when they were saved by an older version with an untouched layout.
- **Limits**: 4 lights, 128 segments per light, 5-30 frames per second (default 25, 5 while an update runs).
- **Task** `TaskGovee` runs only while a light is in use or searched (4.5 KB stack, about 3 KB buffers). It never waits: `GoveeLight::Tick()` does what is due. Web handlers only change settings, the main loop writes them to the flash 2 s after the last change.
- **Start and stop**: before the start the light is asked for its state, at the end it is put back (brightness, on/off, in single color mode the color). Between those commands are 150 ms, a H619A drops them otherwise. A light that never answers only leaves segments mode. A planned restart waits up to 1.5 s for this (`GoveeHelper::Shutdown`); after a power loss the light keeps the last color or leaves segments mode by itself after about a minute.
- **New address**: a light that does not answer is searched once by its id, the new address is saved.
- **API** (answers are JSON, errors are text with `ERROR, ...`):
  - `/getparamatersasjson`: `goveesupportenabled` (the key is only there when the firmware supports Govee), `goveefps`, `goveemaxlights`, `goveemaxsegments`. `/getstatusasjson`: `goveeenabled`, `goveelights` (switched on), `goveerunning`.
  - `/setparam`: `setgoveesupport` (0/1), `setgoveefps` (5-30)
  - `/getgoveelights`: `{"lights":[{"slot","ip","id","sku","name","enabled","mode","brightness","top","right","bottom","left","direction","barsegments","barsswapped","leftflip","rightflip","test","state","answered","fps"}],"search":0..2,"found":[{"ip","id","sku","slot"}]}`. `state`: off, starting, running, stopping. `answered` 0 while running: LAN Control is probably off. `search`: 0 none yet, 1 running, 2 done. `slot` of a found light is -1 when it is not in use yet.
  - `/setgoveekey?key=` saves the API key of the Govee account and asks for its lights, an empty key removes it. `/goveecloud` asks again. Both need the device key when claimed. Then poll `/getgoveelights` until `cloud.state` is not 1.
  - `/getgoveelights` also has `"cloud":{"key":0/1,"state":0..3,"error":"","devices":[{"id","sku","name","segments"}]}`. `state`: 0 not asked, 1 running, 2 done, 3 failed. `error`: `key` (refused), `limit` (too many requests), `network`, `memory`, `answer`. Compare ids without separators and case. A device that is in this list but not in `found` probably has LAN Control switched off. `segments` 0: unknown or one color only.
  - `/testgoveelight?slot=` (mode 2 only) shows for 15 s the left bar blue, the right bar orange and the top of both white, also while the LEDs are off. `seconds` 0-60, 0 ends it. `test` in `/getgoveelights` are the seconds left.
  - `/goveesearch` or `/goveesearch?ip=` starts a search (3 s), then poll `/getgoveelights`
  - `/addgoveelight?ip=`, `/setgoveelight?slot=`, both with any of `enabled` 0/1, `mode` 0-2, `brightness` 1-100, `top`, `right`, `bottom`, `left` (segments per side, sum 1-128), `direction` 1-8 (like the LED setup), `barsegments` 1-30 (of one bar), `barsswapped` 0/1 (the first half of the segments is the right bar), `leftflip`, `rightflip` 0/1 (the first segment of the bar is at the bottom), `name`; `/deletegoveelight?slot=`. All answer like `/getgoveelights`. Search, add and delete need the device key once the device is claimed.
- **Govee account** (optional, `goveecloud.h`): the LAN API knows only model and id. With the user's API key (Govee Home app, "Apply for API Key") the controller asks `openapi.api.govee.com` for names and segments: after the key is set, with `/goveesearch` (at most once a minute) and with `/goveecloud`. Without a key nothing is sent to Govee, and colors always go over the LAN. The certificate is checked (Amazon Root CA 1 in `goveecloud.h`): if Govee changes its root, `error` is `network`. The key is stored unencrypted in the flash and never given out or logged. New lights get name and layout from the answer, saved lights only a missing name: the number of segments of Govee is not always the real one (H619A).
  The request runs in `TaskGoveeCloud` (10 KB stack) and needs about 45 KB more for TLS, so it only starts with 75 KB of free internal memory, otherwise `error` is `memory`. On devices with PSRAM the TLS memory comes from there (`tlsCalloc` in `global.cpp`) and 45 KB are enough, so it also works while the camera runs. The list is kept in memory only, after a restart it is asked again with the next search.
- Host test: `tests/govee_test.cpp`. Without hardware: `tools/fake_lamps.py` in ambiback-mobile simulates a light.
- **Further lamp types** (WLED, LIFX, ...): reuse `LampFrame`/`LampLayout` and `GoveePublishFrame` as the source of colors.

### DreamScreen
- Emulates DreamScreen protocol on UDP port 8888
- Compatible with DreamScreen-compatible applications
- Group-based control

## Build and Deployment

### Prerequisites
- Arduino IDE with ESP32 board support
- Required libraries (see dependencies)
- Appropriate ESP32 board selected

### Dependencies
- FastLED (LED control)
- ESPAsyncWebServer (web server)
- AsyncTCP (async networking)
- ESP32-CAM libraries (camera support)
- Preferences (EEPROM storage)

### Generate web headers (before first compile)
The embedded web UI is built from `web/HTML/` and `web/HTML_MIN/`; the generated headers are not in the repo. **Before compiling firmware**, generate them:

- From the `web/` directory run: `./convert.sh` (or `bash convert.sh` on Windows).
- This creates `ambiwebserver_html_raw.h` and `ambiwebserver_html_raw_min.h` in the project root.
- Requires Python 3 and Node.js (for minification). Use `--no-minify` with `convert.py` if Node is unavailable (larger firmware).
- If the headers are missing, the build fails on `#include "ambiwebserver_html_raw.h"` (or `_min`). See `web/AGENTS.md` for the full web build workflow.

### Compilation
1. Generate web headers (see above) if not already done.
2. Set `ESP32_DEVICE_TYPE` in `globalincludes.h`
3. Configure feature flags as needed
4. Compile in Arduino IDE
5. Upload via USB or OTA only when authorized by the user.

Agents follow [Firmware builds for local device tests](#firmware-builds-for-local-device-tests) or [CI verification for pull requests](#ci-verification-for-pull-requests) according to the requested task.

### Compiler Size Optimization
Copy `platform.local.txt` to Arduino ESP32 package:
`C:\Users\<User>\AppData\Local\Arduino15\packages\esp32\hardware\esp32\<version>\platform.local.txt`
Or locate path from Arduino IDE verbose compile output.
Flags: -Os, -ffunction-sections, -fdata-sections, -Wl,--gc-sections
Estimated savings: 5-15 KB.

### OTA Updates
- Web interface: `/update` endpoint
- Update server: `https://ambiback.github.io/ambiback-ui/firmware/esp32/<device>/` (`index.json`, `<version>/update.bin`). The ambiback-ui deploy builds it from the GitHub releases (v0.5.231 and later) and adds `firmware/releases.json` with the release notes. A tag push (`v*`) starts that deploy (`notify-ui` job, secret `UI_DISPATCH_TOKEN`).
- `/autoupdate?version=` downloads over https without a certificate check (`WiFiClientSecure::setInsecure`). `/getfirmwareindex` is fetched in the main loop (paused request), never in async_tcp.
- Automatic version checking
- Rollback on failure

## Testing

### LED Testing
- Use DEMO mode for basic LED functionality
- Test each side independently
- Verify color accuracy and brightness

### Camera Testing
- Check frame capture rate
- Verify color extraction accuracy
- Test different resolutions
- Validate black detection

### Network Testing
- UDP packet reception
- TCP connection handling
- Web interface responsiveness
- OTA update process

## Known Limitations

1. **Memory**: Limited by ESP32 RAM (varies by board)
2. **LED Count**: Maximum 256 LEDs per strip
3. **Camera FPS**: Limited by processing power (typically 10-30 FPS)
4. **Network Range**: WiFi range limitations
5. **Concurrent Connections**: Single TCP client at a time

## Future Enhancements

Potential areas for improvement:
- Multi-strip support (currently single strip)
- Higher camera frame rates
- Additional smart home integrations
- Machine learning for better color extraction
- WebRTC for remote camera viewing

## Debugging Tips

1. **Enable Debug Output**: Set `ENABLE_NORMAL_DEBUG` in `globalincludes.h`
2. **Serial Monitor**: Use 115200 baud rate
3. **Syslog**: Configure syslog server for remote logging
4. **Memory Monitoring**: Watch for low memory warnings
5. **WiFi Events**: Monitor connection state changes
6. **Frame Rate**: Check FPS counters in status output
7. **"Success but wrong value"**: If setparam returns success but the device uses the wrong value (e.g. preset 12 becomes 11), the setter in `global_presets.cpp` is likely still clamping to the old max. Update the clamp in the corresponding `SetXxxPreset()` (or similar) function.
8. **Verify 40 Hz Gamma rate**: Set preset to 12 (40 Hz Gamma), enable **Ultra Debug** (web UI or debug settings). Open Serial at 115200 baud; about once per second you should see e.g. `40Hz Gamma: 40.0 Hz (target 40), half-period 12.50 ms`. Significant deviation (e.g. &lt;38 or &gt;42 Hz) may indicate task starvation or timing drift.

## Code Style Notes

- Uses `PSTR()` macro for string constants (program memory)
- Hungarian notation for variables (e.g., `m_bVariable`, `m_iVariable`)
- Static class members for global state
- Extensive use of preprocessor conditionals for feature flags
- Error handling via return values and status flags

## Important Constants

- `UDP_PORT`: 1337
- `TCP_PORT`: 1337
- `HTTP_PORT`: 80
- `MAX_LEDS`: 256
- `EEPROM_SIZE`: 4096 bytes
- `DEFAULT_SERIAL_RATE`: 115200
- `DEFAULT_FRAME_LENGTH`: 10 (LEDs per frame)
- `DEFAULT_DELAY_LENGTH`: 40ms

---

**Last Updated**: Based on version 0.4.227
**Maintainer**: See git history for contributors
