# AmbiBack Firmware

[English](README.md) · **Deutsch**

ESP32-Firmware für AmbiBack. Sie steuert LED-Streifen passend zum Bildschirminhalt und verbindet DreamScreen, Philips Hue, Kamera und Netzwerk-Clients.

Sie ist der Kern des [AmbiBack-Projekts](https://github.com/ambiback). [AmbiBack UI](https://github.com/ambiback/ambiback-ui) und [AmbiBack Manager](https://github.com/ambiback/ambiback-manager) konfigurieren und steuern das Gerät, [AmbiBack PC](https://github.com/ambiback/ambiback-pc) kann ihm Farbdaten senden.

## Status

- Version im Quellcode: 0.5.246.
- Alle 14 Gerätetypen bauen mit dem Arduino-ESP32-Core 3.3.7, den auch [AmbiBack Flasher](https://github.com/ambiback/ambiback-flasher) verwendet. Mit Core 2.0.8 bauen die 13 Typen mit klassischem ESP32; die M5Stack Unit CamS3 5MP (ESP32-S3) braucht Core 3.x. Andere Core-Versionen sind nicht getestet.
- AmbiBack-Geräte werden seit rund fünf Jahren nicht mehr verkauft. Dieses Repository dient dem Eigenbau und der Weiterentwicklung, ohne Produktsupport. Mehr auf [ambiback.de](https://www.ambiback.de/).

## Betriebsarten

- **VIDEO:** empfängt Farbdaten per UDP oder TCP von externen Anwendungen.
- **CAM:** ermittelt die Farben mit der Kamera des Moduls.
- **AMBIENT:** zeigt statische Farben und Szenen.
- **RELAY:** leitet LED-Daten an andere AmbiBack-Geräte weiter.
- **DEMO:** dient zum Testen.

## Unterstützte Gerätetypen

Das Zielgerät wird in `globalincludes.h` über `ESP32_DEVICE_TYPE` gewählt. Pro Build ist genau ein Typ aktiv:

`ESP32_BRIDGE`, `ESP32_NAKED`, `ESP32_WROOVER_CAM`, `ESP32_TTGO_CAM`, `ESP32_TTGO_CAM_MIC`, `ESP32_TTGO_CAM_JOURNAL`, `ESP32_TTGO_CAM_PLUS`, `ESP32_M5ST_CAM`, `ESP32_M5ST_CAM_X`, `ESP32_M5ST_ATOMLITE`, `ESP32_M5ST_ATOMMATRIX`, `ESP32_AMBIBACK_LEDV1`, `ESP32_M5ST_CAM_TIMER_X`, `ESP32_M5ST_CAMS3_5MP` (ESP32-S3)

## Bauteile

Diese Teile passen zu den Firmware-Zielen. Mit dem aktuellen Firmware-Stand sind sie noch nicht getestet. Tester gesucht: [Atom Lite mit WS2812B-Streifen](https://github.com/ambiback/ambiback-firmware/issues/33), [Kamera-Variante mit Timer Camera X und Atom Lite](https://github.com/ambiback/ambiback-firmware/issues/32) und [alle anderen Boards](https://github.com/ambiback/ambiback-firmware/issues/30).

- [M5Stack Atom Lite](https://www.amazon.de/dp/B0CTGKJPRW?tag=ambiback-21): LED-Controller, Ziel `ESP32_M5ST_ATOMLITE`, LED-Daten an GPIO 26. Der AtomS3 Lite wird nicht unterstützt.
- M5Stack Timer Camera X: Kamera, Ziel `ESP32_M5ST_CAM_TIMER_X`
- [M5Stack Unit CamS3-5MP (U174-B)](https://docs.m5stack.com/en/unit/Unit_CamS3-5MP): Kamera mit LED-Ausgang und Hue, Ziel `ESP32_M5ST_CAMS3_5MP`. Der LED-Streifen hängt am Grove-Anschluss (Daten an G20). G20 ist zugleich die USB-Leitung: Nach einem Neustart bleibt USB 10 Sekunden lang an, danach übernimmt der LED-Streifen den Pin. Wer später über USB flashen will, steckt das Modul ein und startet den Web Flasher innerhalb dieser 10 Sekunden oder setzt vor dem Einstecken den Jumper von G0 auf GND. Updates über WLAN funktionieren wie gewohnt. Noch nicht auf Hardware getestet, [Tester gesucht](https://github.com/ambiback/ambiback-firmware/issues/34).
- [BTF-LIGHTING WS2812B, 5 m, 60 LEDs/m](https://www.amazon.de/dp/B01CDTEJBG?tag=ambiback-21)
- [LEICKE Netzteil 5 V, 10 A](https://www.amazon.de/dp/B07YVBHH6K?tag=ambiback-21)
- [WAGO-Klemmen 221-415](https://www.amazon.de/dp/B078XL56P7?tag=ambiback-21)
- [Seeed Grove-Kabel, 4-polig](https://www.amazon.de/dp/B01CNZ9RJO?tag=ambiback-21)

Die vollständige Liste steht auf der [AmbiBack-Teileseite](https://www.ambiback.de/selbstbau/teile/). Die Platine von [Andy Hofmann](https://github.com/ezcGman) liegt in [ambiback-hardware](https://github.com/ambiback/ambiback-hardware). Sie nutzt `G33` für die LED-Daten, `LEDCTRL_PIN` muss daher vom Standard 26 geändert werden (ungetestet, [Tester gesucht](https://github.com/ambiback/ambiback-hardware/issues/1)). 3D-Druckdaten gibt es bei den [Baudaten](https://www.ambiback.de/selbstbau/druckdaten/).

*Die Amazon-Links sind Partnerlinks. Als Amazon-Partner verdiene ich an qualifizierten Verkäufen.*

## Basis-Weboberfläche

Das Gerät liefert eine kleine Seite ohne externe Abhängigkeiten, sie funktioniert also auch ohne Internet. Sie umfasst Modus, Helligkeit, Farbe und Bewegung, Ambient-Szenen, LED-Streifen, Kamerabild und Kameraeinstellungen, Eckpunkte, Relay-Ziel, Smart Home, Netzwerk und Geräteeinstellungen. Hue-Kopplung und die Zuordnung der Hue-Lampen gibt es nur in der vollen UI. **Open full UI** ganz oben öffnet sie mit der Adresse dieses Geräts, dafür ist Internet nötig. Der Browser kann nach Zugriff auf das lokale Netzwerk fragen oder ihn blockieren.

**Detect TV corners** (Kamerageräte): Zuerst den LED-Controller auswählen und den LED-Streifen einrichten, dann den Knopf drücken. Die LEDs leuchten etwa 20 Sekunden lang Seite für Seite, bei schwierigem Licht bis zu einer Minute. Ein dunkler Raum und eine Wand hinter dem TV helfen. Auf einer M5Stack Timer Camera X im dunklen Raum getestet (0.5.240).

<img src="docs/images/webui-camera.jpg" width="280" alt="Kamera-Bereich"> <img src="docs/images/webui-led.jpg" width="280" alt="Bereich Farbe und Bewegung">

## Bauen

Voraussetzungen sind die Arduino IDE oder `arduino-cli` mit ESP32-Board-Unterstützung sowie Node.js und Python für die Web-Oberfläche. Als externe Bibliotheken werden unter anderem AsyncTCP, ESPAsyncWebServer, FastLED und IRremoteESP8266 verwendet.

1. Abhängigkeiten der Web-Oberfläche in `web/` installieren: `npm install`
2. Die eingebetteten Web-Header erzeugen: `bash build-web.sh` (Windows: `build-web.bat`)
3. In `globalincludes.h` das Zielgerät wählen.
4. `AmbiBack.Controller.ino` kompilieren und flashen.

`ambiwebserver_html_raw.h` und `ambiwebserver_html_raw_min.h` werden erzeugt und nicht eingecheckt.

### Build-Einstellungen

Diese Werte lassen sich als Compiler-Flag überschreiben:

- `AMBIBACK_FIRMWARE_BASE_URL`: Basisadresse für Firmware-Updates. Der Gerätepfad wird automatisch angehängt. Standard ist der Firmware-Katalog auf GitHub Pages (`https://ambiback.github.io/ambiback-ui/firmware/esp32`), den das Deploy von ambiback-ui aus den GitHub-Releases baut. Setze für eigene Builds eine eigene Adresse.
- `AMBIBACK_SYSLOG_SERVER`: IP-Adresse des Syslog-Servers. Standardmäßig leer, der Wert lässt sich auch im Gerät setzen.
- `AMBIBACK_AP_PASSWORD_SEED`: 32-Bit-Startwert für das erzeugte Access-Point-Passwort, definiert in `globalincludes.h`. Der Standard `0x0000FFFF` behält das Passwort bestehender Geräte bei. Setze für eigene Builds einen eigenen Wert, checke ihn nicht ein und verwende im AmbiBack Manager denselben Wert.

## Govee-Leuchten

Der Controller kann seine Farben über WLAN an bis zu vier Govee-Leuchten senden, ohne App oder PC. Schalte dafür zuerst in der Govee-Home-App bei jeder Leuchte **LAN-Steuerung** ein. Je Leuchte gibt es zwei Modi: eine Farbe pro Segment (von Govee nicht dokumentiert, nicht bei jedem Modell möglich) oder eine Farbe für die ganze Leuchte (jedes Modell mit LAN-Steuerung). Eine Leuchte kann immer nur von einem Programm gesteuert werden. Auf `ESP32_M5ST_CAM` und `ESP32_TTGO_CAM_JOURNAL` nicht verfügbar, dort reicht der Speicher nicht. Mit einem API-Schlüssel deines Govee-Kontos (optional, in der Govee-Home-App zu beantragen) liest der Controller auch Namen und Segmentzahl deiner Leuchten bei Govee aus; die Farben bleiben immer in deinem Netz. Der Schlüssel liegt unverschlüsselt auf dem Controller. Die Einstellungen sind bisher nur über die Web-API erreichbar, siehe „Govee“ in [AGENTS.md](AGENTS.md). Noch nicht mit echter Hardware getestet.

## Sicherheit

Geräte mit Access Point öffnen ihr Einrichtungsfenster nur, wenn noch kein WLAN eingerichtet ist, oder nach einer Anforderung direkt am Gerät: die Taste 4 bis 7 Sekunden halten oder den Strom dreimal im Abstand weniger Sekunden einschalten. Der AmbiBack Manager koppelt sich dann mit dem Gerät und speichert einen Geräteschlüssel. Nach der Kopplung brauchen WLAN-Einrichtung, Access-Point- und Debug-Einstellungen, Neustart, WPS und Firmware-Updates diesen Schlüssel.

Verbleibende Grenzen: Die Ersteinrichtung ist nicht dagegen geschützt, dass jemand in Funkreichweite sich zuerst koppelt. Das erzeugte Access-Point-Passwort wird weiter aus der MAC-Adresse abgeleitet, ein eigener Startwert ist kein vollwertiger Schutz, und die Übertragung ist unverschlüsselt. LED- und Modussteuerung bleiben im lokalen Netz offen, und Gerätetypen ohne Access Point haben keine Kopplung. Betreibe die Geräte nur in einem vertrauenswürdigen Netz.

## Marken

Philips Hue, DreamScreen und Govee sind Marken ihrer jeweiligen Inhaber. Dieses Projekt steht in keiner Verbindung zu ihnen.

## Lizenz

Copyright (C) 2020-2026 Andre Lorbach

Dieses Programm ist freie Software und steht unter der [GNU General Public License Version 3](LICENSE). Es wird ohne jede Gewährleistung bereitgestellt.

Enthaltener Drittcode behält seine eigene Lizenz, siehe [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
