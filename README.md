# AmbiBack Firmware

**English** · [Deutsch](README.de.md)

ESP32 firmware for AmbiBack. It drives LED strips to match the screen content and connects DreamScreen, Philips Hue, a camera and network clients.

It is the core of the [AmbiBack project](https://github.com/ambiback). [AmbiBack UI](https://github.com/ambiback/ambiback-ui) and [AmbiBack Manager](https://github.com/ambiback/ambiback-manager) configure and control the device, and [AmbiBack PC](https://github.com/ambiback/ambiback-pc) can send it color data.

## Status

- Version in the source: 0.5.245.
- All 14 device types compile with Arduino ESP32 core 3.3.7, the version used by [AmbiBack Flasher](https://github.com/ambiback/ambiback-flasher). Core 2.0.8 builds the 13 classic ESP32 types; the M5Stack Unit CamS3 5MP (ESP32-S3) needs core 3.x. Other core versions have not been tested.
- AmbiBack devices have not been on sale for around five years. This repository is for DIY use and further development, with no product support. More at [ambiback.de](https://www.ambiback.de/).

## Operating modes

- **VIDEO:** receives color data over UDP or TCP from external applications.
- **CAM:** determines colors using the module's camera.
- **AMBIENT:** shows static colors and scenes.
- **RELAY:** forwards LED data to other AmbiBack devices.
- **DEMO:** for testing.

## Supported device types

The target is selected through `ESP32_DEVICE_TYPE` in `globalincludes.h`. Exactly one type is active per build:

`ESP32_BRIDGE`, `ESP32_NAKED`, `ESP32_WROOVER_CAM`, `ESP32_TTGO_CAM`, `ESP32_TTGO_CAM_MIC`, `ESP32_TTGO_CAM_JOURNAL`, `ESP32_TTGO_CAM_PLUS`, `ESP32_M5ST_CAM`, `ESP32_M5ST_CAM_X`, `ESP32_M5ST_ATOMLITE`, `ESP32_M5ST_ATOMMATRIX`, `ESP32_AMBIBACK_LEDV1`, `ESP32_M5ST_CAM_TIMER_X`, `ESP32_M5ST_CAMS3_5MP` (ESP32-S3)

## Parts

These parts match the firmware targets. They have not yet been tested with the current firmware. Testers wanted: [Atom Lite with a WS2812B strip](https://github.com/ambiback/ambiback-firmware/issues/33), [camera build with Timer Camera X and Atom Lite](https://github.com/ambiback/ambiback-firmware/issues/32), and [any other board](https://github.com/ambiback/ambiback-firmware/issues/30).

- [M5Stack Atom Lite](https://www.amazon.de/dp/B0CTGKJPRW?tag=ambiback-21): LED controller, target `ESP32_M5ST_ATOMLITE`, LED data on GPIO 26. The AtomS3 Lite is not supported.
- M5Stack Timer Camera X: camera, target `ESP32_M5ST_CAM_TIMER_X`
- [M5Stack Unit CamS3-5MP (U174-B)](https://docs.m5stack.com/en/unit/Unit_CamS3-5MP): camera with LED output and Hue, target `ESP32_M5ST_CAMS3_5MP`. The LED strip uses the Grove port (data on G20). G20 is also the USB line: after a restart USB stays on for 10 seconds, then the LED strip takes the pin. To flash over USB later, plug in and start the web flasher within these 10 seconds, or put the jumper from G0 to GND before plugging in. Updates over Wi-Fi work as usual. Not tested on hardware yet, [testers wanted](https://github.com/ambiback/ambiback-firmware/issues/34).
- [BTF-LIGHTING WS2812B, 5 m, 60 LEDs/m](https://www.amazon.de/dp/B01CDTEJBG?tag=ambiback-21)
- [LEICKE 5 V, 10 A power supply](https://www.amazon.de/dp/B07YVBHH6K?tag=ambiback-21)
- [WAGO 221-415 terminals](https://www.amazon.de/dp/B078XL56P7?tag=ambiback-21)
- [Seeed Grove cable, 4-pin](https://www.amazon.de/dp/B01CNZ9RJO?tag=ambiback-21)

The full list is on the [AmbiBack parts page](https://www.ambiback.de/en/diy/parts/). The PCB by [Andy Hofmann](https://github.com/ezcGman) is in [ambiback-hardware](https://github.com/ambiback/ambiback-hardware). It uses `G33` for LED data, so `LEDCTRL_PIN` has to be changed from the default 26 (untested, [testers wanted](https://github.com/ambiback/ambiback-hardware/issues/1)). 3D print files are on the [build files page](https://www.ambiback.de/en/diy/3d-print/).

*The Amazon links are affiliate links. As an Amazon Associate I earn from qualifying purchases.*

## Basic web interface

The device serves a small page without external dependencies, so it also works without internet. It covers mode, brightness, color and motion, ambient scenes, LED strip setup, camera preview and settings, corner points, relay target, smart home, network and device settings. Hue pairing and the assignment of Hue lights are only in the full UI. **Open full UI** at the top opens it with the address of this device, which needs internet. The browser may ask for access to the local network or block it.

**Detect TV corners** (camera devices): select the LED controller and set up the LED strip first, then press the button. The LEDs light up side by side for about 20 seconds, up to a minute in difficult light. A dark room and a wall behind the TV help. Tested on an M5Stack Timer Camera X in a dark room (0.5.240).

<img src="docs/images/webui-camera.jpg" width="280" alt="Camera section"> <img src="docs/images/webui-led.jpg" width="280" alt="Color and motion section">

## Building

You need the Arduino IDE or `arduino-cli` with ESP32 board support, plus Node.js and Python for the web interface. External libraries include AsyncTCP, ESPAsyncWebServer, FastLED and IRremoteESP8266.

1. Install the web dependencies in `web/`: `npm install`
2. Generate the embedded web headers: `bash build-web.sh` (Windows: `build-web.bat`)
3. Select the target device in `globalincludes.h`.
4. Compile and flash `AmbiBack.Controller.ino`.

`ambiwebserver_html_raw.h` and `ambiwebserver_html_raw_min.h` are generated and not checked in.

### Build settings

These values can be overridden as compiler flags:

- `AMBIBACK_FIRMWARE_BASE_URL`: base address for firmware updates. The device path is appended automatically. The default is the firmware catalog on GitHub Pages (`https://ambiback.github.io/ambiback-ui/firmware/esp32`), which the ambiback-ui deploy builds from the GitHub releases. For your own builds, set your own address.
- `AMBIBACK_SYSLOG_SERVER`: IP address of the syslog server. Empty by default, and it can also be set on the device.
- `AMBIBACK_AP_PASSWORD_SEED`: 32-bit seed for the generated access point password, defined in `globalincludes.h`. The default `0x0000FFFF` keeps the password of existing devices. For your own builds, set your own value, do not commit it, and use the same value in AmbiBack Manager.

## Govee lights

The controller can send its colors to up to four Govee lights over Wi-Fi, without an app or a PC. Switch on **LAN Control** for each light in the Govee Home app first. Two modes are possible for each light: one color per segment (undocumented by Govee, not available on every model) or one color for the whole light (every model with LAN Control). Only one program can control a light at a time. Not available on `ESP32_M5ST_CAM` and `ESP32_TTGO_CAM_JOURNAL`, which have too little memory. With an API key of your Govee account (optional, apply for it in the Govee Home app) the controller also reads the names and the number of segments of your lights from Govee; the colors always stay in your network. The key is stored unencrypted on the controller. The settings are so far only reachable through the web API, see "Govee" in [AGENTS.md](AGENTS.md). Not tested on hardware yet.

## Security

Devices with an access point open their setup window only when no Wi-Fi is configured, or after a physical request: hold the button for 4 to 7 seconds, or switch the power on three times within a few seconds each. AmbiBack Manager then pairs with the device and stores a device key. After pairing, Wi-Fi setup, access point and debug settings, reboot, WPS and firmware updates require this key.

Remaining limits: the first setup is not protected against someone in radio range who pairs first. The generated access point password is still derived from the MAC address, a custom seed is not full protection, and traffic is unencrypted. LED and mode control stay open on the local network, and device types without an access point have no pairing. Run devices only on a trusted network.

## Trademarks

Philips Hue, DreamScreen and Govee are trademarks of their respective owners. This project is not affiliated with them.

## License

Copyright (C) 2020-2026 Andre Lorbach

This program is free software under the [GNU General Public License version 3](LICENSE). It comes with no warranty.

Included third-party code keeps its own license, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
