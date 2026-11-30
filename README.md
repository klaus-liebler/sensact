# sensact

Verteilte Hausautomatisierung – Hardware, Firmware, Werkzeuge und Weboberfläche.

Stationen an einem gemeinsamen CAN-Bus lesen Taster und Drehgeber und schalten Licht, Rollläden, Pumpen
und Signale. Die kleinste Einheit ist die **App** (Taster, Lampe, Rollladen …) mit einer hausweit
eindeutigen Nummer; Apps schicken einander Kommandos, egal auf welcher Station sie laufen. Was wo
verdrahtet ist, beschreibt ein **XML-Hausmodell**, aus dem Konfiguration und Weboberfläche jeder Station
erzeugt werden.

**Dokumentation: [docs/README.md](docs/README.md)** – Fachkonzepte, Bedienung im Haus,
Weboberfläche, Betrieb und Änderungen.

## Inhalt des Repos

| Ordner | Inhalt |
|---|---|
| [`docs/`](docs/README.md) | Fachkonzepte und Nutzerdokumentation |
| [`sensact_firmware/`](sensact_firmware/README.md) | ESP32-S3-Basis-Firmware, Builder, Editor, Hausmodell (`model/`), Weboberfläche – mit Entwicklerdokumentation |
| [`sensact_firmware/stm32_firmware/`](sensact_firmware/stm32_firmware/README.md) | Firmware der sensactUp-Stationen (STM32F103) auf rto5s |
| [`espidf-components/sensact-applicationmodel/`](espidf-components/sensact-applicationmodel/README.md) | die Apps (gemeinsam für ESP32 und STM32F103) mit Host-Tests |
| `espidf-components/sensact-middleware/`, `sensact-hal/`, `sensactcommon/` | CAN-Codec, HAL-Basis, gemeinsame Typen |
| ~~`firmware/`~~ | Altfirmware (`sensact_firmware_stm32`, `firmwareCubeIDE`) und CAN-Werkzeuge: am 2026-11-30 entfernt, nur noch in der git-Historie |
| `pcb/` | Platinen (KiCad) |
| `doc/` | Datenblätter |
| `runware/` | PC-Werkzeuge (UDP-Monitor) |

## Hardware

- **SensactHS** – Hutschienenmontage im Verteiler (Technikstationen mit I2C-Erweiterungen für Ein- und Ausgänge)
- **SensactUP** – Unterputzmontage im Raum (Taster, Drehgeber, Signal-LEDs)
- Spezialstationen für Fingerabdruckleser (Seitentür) und Außenbereich (Terrasse)
