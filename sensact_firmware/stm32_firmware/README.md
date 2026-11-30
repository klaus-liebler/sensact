# stm32_firmware – CAN-Bus-Stationen auf STM32F103 und STM32F407 (rto5s)

Neue Firmware für die CAN-Bus-Stationen (nur CAN, kein Ethernet). Sie ersetzt die Altfirmware
(`../firmwareCubeIDE/modules`). Ein Projekt für beide Boards; das Preset wählt Board und Chip:

| Board | Chip | Stationen | Preset |
|---|---|---|---|
| **sensactUp Rev 0.2** (Unterputz) | STM32F103CBT6, 128 KB Flash, 20 KB RAM | `SNSCT_L1_LVNG_UP`, `SNSCT_L1_KTCH_UP`, `SNSCT_L3_WORK_HS` | `lvng`, `ktch`, `l3work` |
| **sensactHS08** (Hutschiene, „Lochblech“) | STM32F407VET6, 512 KB Flash, 128 KB RAM | `SNSCT_L3_TECH_HS_1` (Spitzboden) | `l3tech` |

- **Betriebssystem und Treiber:** [rto5s](https://github.com/klaus-liebler/rto5s) (C++26, GCC 16) mit
  den Chip-Ports `port/stm32f103` und `port/stm32f407` (Taktbaum, GPIO, USART, I2C, bxCAN, Timer,
  IWDG; I2C, USART, bxCAN und IWDG der ersten Generation teilen sich beide in `port/stm32`). Die
  Konfiguration jedes Treibers ist ein Template-Argument und wird zur Compile-Zeit gegen das
  Referenzhandbuch (RM0008, RM0090) und das Datenblatt geprüft. Die Silicon-Errata (ES096, ES0182)
  sind eingearbeitet.
- **Board-Schnittstelle:** [src/board/board.hpp](src/board/board.hpp) – Ein-/Ausgänge nach InOutId,
  die I2C-Erweiterungen (PCA9685, PCA9555), Status-LED; je Board `src/board/<board>.hpp/.cpp`.
- **Apps:** dieselben wie auf den ESP32-Stationen (`espidf-components/sensact-applicationmodel`), also
  eine Implementierung mit einer Testsuite. Weggelassen werden nur Sound, Milight, Fingerprint und
  Jalousie-Timer (`SENSACT_WITHOUT_...`).
- **Konfiguration:** die Stationskonfiguration (BestBinaryBuffers) aus dem XML-Hausmodell,
  einkompiliert: Firmware und Modell sind ein Paket, das ein CAN-Bootloader entgegennimmt (s. Flashen).

## Bauen

Voraussetzungen: GCC 16 (MSYS2 ucrt64), CMake, Ninja, .NET (Builder); `rto5s` und
`espidf-components` als Nachbarn von `sensact` ausgecheckt (`C:\repos\rto5s`,
`C:\repos\espidf-components`).

```
cd sensact_firmware
dotnet run --project builder -- GenerateCanStationFiles --model Sattlerstrasse16 --nodeId SNSCT_L1_LVNG_UP
cd stm32_firmware
cmake --preset lvng && cmake --build --preset lvng          # -> build/lvng/sensact_f103.elf / .bin
```

Für die Küche: `--nodeId SNSCT_L1_KTCH_UP` und Preset `ktch`; L3 TECH: `--nodeId SNSCT_L3_TECH_HS_1`,
Preset `l3tech` (-> `build/l3tech/sensact_f407.elf / .bin`). Der Builder schreibt neben
`station_config.bin` die Stationsnummer (`station_number.txt`) für den Image-Kopf und das Board der
Station (`board.txt`): CMake bricht ab, wenn das Preset für ein anderes Board baut. Nach jeder Änderung am Hausmodell
den Builder-Schritt erneut ausführen; CMake baut dann neu.

Stand 2026-11-24 (LVNG): Flash 53,7 KB von 128 KB, davon 8 KB Stationskonfiguration. RAM 14,9 KB
von 20 KB: Stacks 3 + 1 KB, Init-Heap 8 KB, davon 5,3 KB belegt.

## Flashen

Firmware und Stationskonfiguration (Hausmodell) sind **ein Paket**: `build/<preset>/sensact_f103.bin`
(F407: `sensact_f407.bin`).
Es liegt ab 0x0800'4000 hinter dem **CAN-Bootloader** (erste 16 KB) und kommt über den CAN-Bus auf die
Station. Ein Update nur des Hausmodells gibt es nicht. Protokoll und Speicheraufteilung:
[boot/boot_protocol.hpp](boot/boot_protocol.hpp).

```
cmake --preset lvng && cmake --build --preset lvng        # Paket, vom Build versiegelt (Laenge, CRC32)
python -I tools/sensact_f103_flash.py info build/lvng/sensact_f103.bin
python -I tools/sensact_f103_flash.py flash build/lvng/sensact_f103.bin --interface gs_usb   # USB-CAN-Adapter
```

`flash` schickt `START_IAP` an die Knoten-App (Station 5 = LVNG, 6 = KTCH, 3 = L3 TECH): die Firmware
setzt ein Flag (F103 im Backup-Register BKP_DR1, F407 im Backup-SRAM) und startet neu, der Bootloader wartet dann 10 s statt 1 s. Das Werkzeug hält
ihn mit QUERY fest, löscht nur die nötigen Seiten, überträgt 7 Byte je Frame mit Quittung nach je 16
Frames (54 KB in etwa 15 s), prüft CRC und Image-Kopf und startet die Firmware. Hat die Station das Paket
schon (gleiche CRC), startet es sie nur (`--force` überträgt trotzdem). Ein Paket für eine andere
Station lehnt der Bootloader ab, bevor er etwas löscht. Weitere Befehle: `query --station 5`,
`reboot --station 5 [--bootloader]`. CAN-Adapter über python-can (`pip install python-can`):
`--interface gs_usb` (candleLight), `slcan --channel COM5`, `pcan --channel PCAN_USBBUS1`, ...

**Über die Weboberfläche einer ESP32-Station** (Gateway, ohne PC am Bus): jede ESP32-Station am selben
CAN-Bus hat den Arbeitsbereich **„CAN-Bus-Stationen flashen“** (Gruppe Gerät, `/canflash`):

1. `sensact_f103.bin` wählen – die Seite liest den Image-Kopf (Station, Name, Größe, CRC32, Bauzeit)
   und prüft das Paket wie `info`.
2. Station bei Bedarf überschreiben (Standard: die aus dem Paket; 255 = Station ohne gültige Firmware,
   sie dann aus- und einschalten), „auch übertragen, wenn die Station dieses Paket schon hat“ = `--force`.
3. „Über CAN flashen“: das Paket geht per `POST /files/spiffs/canflash.bin` (angemeldet) ins LittleFS der
   ESP32-Station, dann überträgt sie es; Zustand, Fortschritt und Ergebnis kommen live auf die Seite.

Der Ablauf ist derselbe wie beim Werkzeug, als hardwarefreier Sende-Automat
[boot/boot_sender.hpp](boot/boot_sender.hpp) (nicht blockierend, ohne Heap); auf dem ESP32 bindet ihn
`sensact_firmware/esp32_firmware/main/node_canflasher.hh` ein (Antworten aus dem Nodemaster-Empfang, `poll()` im
20-ms-Takt, ws-Namespace `canflash`). Im manuellen Modus der Seite „Ein-/Ausgänge“ laufen die Hosts
nicht – dann auch keine Übertragung.

**Bootloader** ([bootloader/](bootloader/main.cpp), rto5s-Treiber ohne Kernel, F103 ~5,5 KB, F407 ~6,2 KB;
Presets `bootloader` und `bootloader-f407`):

- nach jedem Reset: Firmware prüfen (Kopf, Vektoren, CRC32), HELLO senden, **1 s** auf ein Kommando
  warten (**10 s** nach `START_IAP`), jedes Kommando an die Station verlängert auf 10 s; dann Peripherie
  und Takt zurück in den Reset-Zustand und in die Firmware springen. Die Reset-Flags bleiben stehen.
- ohne gültige Firmware (leer, abgebrochenes Update) bleibt er, bis eine übertragen ist, und meldet
  sich als Station 255: `flash ... --station 255`. Status-LED: 2,5 Hz im Fenster, 10 Hz ohne Firmware.
- Firmware hängt (meldet sich nicht auf `START_IAP`): `flash ... --wait 120` starten und die Station aus-
  und einschalten – das 1-s-Fenster nach dem Reset reicht.
- `RESET` an die Knoten-App startet die Station einfach neu.

**Erstmals** (oder für den Bootloader selbst) per **SWD** (Stecker P1: SWDIO, GND, SWCLK; ohne NRST,
also „connect under reset“ mit Taster SW2) mit ST-Link und STM32CubeProgrammer:

```
cd bootloader && cmake --preset bootloader && cmake --build --preset bootloader && cd ..
STM32_Programmer_CLI -c port=SWD mode=UR -e all -w build/bootloader/sensact_f103_boot.bin 0x08000000 -w build/lvng/sensact_f103.bin 0x08004000 -v -rst
```

**F407** (sensactHS08): Bootloader in Sektor 0 (16 KB), Firmware ab 0x0800'4000 in den Sektoren 1..7,
Image-Kopf bei +0x200 (hinter 98 Vektoren). Das Werkzeug, die Weboberfläche und das Gateway finden
den Kopf an +0x100 oder +0x200 und prüfen ihn gegen das Board. Der Bootloader löscht nur die nötigen
Sektoren (62 KB: Sektoren 1..4, höchstens 2,6 s laut DS8626) und schreibt wortweise; die
Warteschleife beim Löschen läuft aus dem RAM und bedient dabei den Watchdog. Der ART-Cache bleibt im
Bootloader aus. Erstmals per SWD (20-poliger ARM-Debug-Stecker, DAPLink und OpenOCD):

```
cd bootloader && cmake --preset bootloader-f407 && cmake --build --preset bootloader-f407 && cd ..
# build/bootloader-f407/sensact_f407_boot.bin an 0x08000000, build/l3tech/sensact_f407.bin an 0x08004000
```

SWD bleibt eingeschaltet. Die Altfirmware des F103 schaltete es ab (`SWJ_DISABLE`), deshalb ist beim ersten Mal
der Reset-Modus nötig. Seriell über den ROM-Bootloader am Stecker P4 (TX PA9, RX PA10, BOOT0, NRST,
3,3 V) geht weiterhin: BOOT0 high, Reset, dieselben zwei Dateien an dieselben Adressen.

Tests des Protokolls (Empfangsautomat, CRC, Sende-Automat des Gateways und Werkzeug gegen den
Empfangsautomaten, mit verlorenen Frames und Quittungen; ohne Hardware, normaler PC-Compiler):
`cmake -S host_test -B build/host_test -G Ninja && cmake --build build/host_test && ctest --test-dir build/host_test`.

Konsole: USART1 an P4, 115200 Baud. Sie zeigt Start, Stationsname, angelegte Apps, Kommandos
(lokal/CAN) und jede Minute die Fehlerzähler von CAN, I2C und PCA9685.

## Platine sensactHS08 (L3 TECH)

Belegung aus der Altfirmware, wie sie am 2017-07-30 auf die Station kam (sensact-Commit 4340689,
`SENSACTHS08`): [src/board/sensacths08.hpp](src/board/sensacths08.hpp). Die CubeIDE-Kopie ordnet die
Station `SENSACTHS07` zu (CAN2 an PB12/PB13) – falsch, das sind die RMII-Pins des Ethernet.

- Grundplatine „STM32F4VE Black Board“ (STM32F407VET6). 8-MHz-Quarz, 168 MHz. CAN1 an PD0/PD1, Konsole
  USART1 an PA9/PA10. Status-LED D2 an PA6 (aktiv low); D3 an PA7, Taster K0/K1 an PE4/PE3, K_UP an PA0.
- Bus 1 **BB** (Button-Bus): I2C3 an PA8/PC9, PCA9555 0x20..0x23 (Hausmodell `IN0..IN3`), alle 20 ms
  gelesen ([pca9555_bank.hpp](src/pca9555_bank.hpp)); Taster gegen GND, low = aktiv.
- Bus 2 **RB** (Relay-Bus): I2C1 an PB8/PB9, PCA9685 0x40..0x42 (`OUT0..OUT2`): 0x40 die Dimmer RB.0..8,
  0x41/0x42 die Relais der Rollläden und die Schaltausgänge.
- Das Modul an 0x40 hat MOSFETs hinter den Ausgängen (Altlast): die Firmware gibt seine Werte invertiert
  aus (`dimmer_module_with_mosfets` in sensacths08.hpp). Nach dem Tausch gegen ein Modul ohne MOSFETs
  (Ansteuerung wie sensactUp/LDD) dort auf `false` setzen.
- Beide Busse 50 kHz, interne Pull-ups wie die Altfirmware. Kein Ethernet, kein MP3-Modul, kein Drehgeber.

## Platine sensactUp Rev 0.2

Aus der Leiterplatte (`pcb/sensactUp` im Initial-Commit `4491598`) abgelesen und gegen die
Altfirmware geprüft. Im Code steht das in [src/board/sensactup02.hpp](src/board/sensactup02.hpp); die
Pin-Datenbank von rto5s lehnt dort jeden Pin ab, der das Signal nicht hat.

| Pin | Funktion | Hausmodell (Bus 0 `INTERNAL`, Index = 16 x Port + Pin) |
|---|---|---|
| PB0, PB1, PA6, PA7, PA4, PA5, PA2, PA3 | Eingänge IO1–IO8 (Stecker O1 Pin 9–16), aktiv low | `IO1`…`IO8` = 16, 17, 6, 7, 4, 5, 2, 3 |
| PB15 / PB3 | Taster Drehgeber E1 / Stecker P19 | `ROT1_PUSH` 31, `ROT2_PUSH` 19 |
| PB14 | Optokoppler-Eingang U4 (P17) | `OPTO1` 30 |
| PA0/PA1 (TIM2), PB4/PB5 (TIM3 Partial Remap) | Drehgeber E1 / P19 | `ROTENC0`, `ROTENC1` |
| PB8, PB7, PB6, PB9 (TIM4 PWM, 1,1 kHz) | TPL7407L → O1 Pin 1, 3, 5, 7 | `O1` 24, `O3` 23, `O5` 22, `O7` 25 |
| PC13, PC14, PC15 | TPL7407L → O1 Pin 2, 4, 6 (an/aus) | `O2` 45, `O4` 46, `O6` 47 |
| PB13 | Optokoppler-Ausgang U7 (P18), aktiv low | `OPTO2` 29 |
| PB10/PB11 | I2C2 (4k7 Pull-ups, Stecker P11, DS2482), **50 kHz** | Bus 1 `BB`: PCA9685 `PCA0` 0x40 (`BB.0`–`BB.15`), `PCA1` 0x41 (`BB.16`–) |
| PA11/PA12 | CAN → SN65HVD230, 125 kbit/s | |
| PA9/PA10 | USART1 (P4) | |
| PB12 | Status-LED, aktiv low | |
| PA8, PA15 | WS2812-Kette (TIM1_CH1 + DMA), Versorgung U1 (SHDN) | Feature `rgbLed` (5 LEDs), s. u. |
| PD0 | 12-MHz-Oszillator (HSE-Bypass) → 72 MHz | |

**WS2812** (TIM1_CH1 + DMA1 Kanal 5, Versorgung U1 nur bei Licht, aus 2 s nach dem letzten):
- **D4 am Knopf – Rückmeldung** der Firmware: nach Taster/Drehgeber die Helligkeit eines lokalen
  Dimmers (warmweiß, 2,5 s, ausblendend), grün = anderes lokales Ziel, blau = Kommando über CAN;
  zweimal kurz rot alle 5 s = ein PCA9685 antwortet nicht oder CAN gestört.
- **Ecken D5–D8 – Signal-App** `rgbIndicator` aus dem Hausmodell (`SIGNL_L1_LVNG_CORNERS`): Dauerlicht
  (Orientierungslicht) und Muster (Türklingel, Alarm, …), von jeder Station über CAN schaltbar.
- **Alle – IDENTIFY** (Kommando an die Knoten-App): blau blinkend, um eine Station zu finden.

Status-LED (PB12): im Normalbetrieb **aus**. Bei einem Problem ein Blinkcode, N kurze Blinks alle 4 s,
bei mehreren der schwerste: 1 = ein PCA9685 antwortet nicht, 2 = CAN gestört (error passive/bus off),
3 = CAN nicht gestartet (12-MHz-Oszillator ausgefallen), 4 = keine gültige Konfiguration. Dieselben
Fälle zeigt D4 am Knopf als zweimal kurz rot.

## Aufbau

- **App-Thread** (Priorität 2): CAN-Kommandos sofort (Interrupt weckt ihn), alle 20 ms der App-Takt
  ([app_host.cpp](src/app_host.cpp), wie `cApplicationHost` der ESP32-Basis), CAN-Sendepuffer, LED,
  Watchdog.
- **IO-Thread** (Priorität 4): die PCA9685 ([pca9685_bank.hpp](src/pca9685_bank.hpp)) und PCA9555
  ([pca9555_bank.hpp](src/pca9555_bank.hpp)) aller I2C-Busse des Boards.
- **I2C mit langen Kabeln:** Die Apps setzen nur Sollwerte; der IO-Thread überträgt geänderte Kanäle,
  liest jede Sekunde MODE1/MODE2 (ein durch Störung zurückgesetzter Chip wird neu eingerichtet) und
  schreibt alle 10 s alles neu. Jeder fehlgeschlagene Transfer stellt den Bus wieder her: bis zu
  neun SCL-Takte, die Sequenz aus ES096 2.8.7 gegen den hängenden BUSY-Zustand, SWRST. Ein
  fehlender Chip wird alle 200 ms erneut versucht. Ein gestörter Bus hält nie den App-Takt auf.
  Die Altfirmware wiederholte im App-Takt bis zu zehnmal und setzte nie SWRST.
- **Watchdog** (IWDG, 2–4 s): bedient nur, solange beide Threads laufen.
- **Speicher:** rto5s hat keinen Heap. Die Apps legen ihre Objekte beim Start mit `new` an; dafür gibt
  es einen festen Bereich ([heap.cpp](src/heap.cpp)), der danach versiegelt wird. Ein `new` im
  Betrieb hält den Knoten an, der Watchdog startet ihn neu.
- **CAN:** altes CAN-ID-Schema mit 29-bit-IDs wie die ESP32-Stationen (`USE_NEW_CAN_ID = false`):
  Kommandos an fremde Apps gehen auf den Bus, Kommandos an lokale Apps direkt an die App. In
  diesem Schema gibt es keine Status- und Event-Nachrichten.
- **Nicht unterstützt:** Ton, Uhrzeit (zeitgesteuerte Apps laufen auf ESP32-Stationen),
  gespeicherte App-Parameter, PCA9555-Eingänge am sensactUp.

## LEDs und Blinkcodes

**Status-LED** (sensactUp: orange, PB12; sensactHS08: D2, PA6; beide aktiv low) – im
Normalbetrieb **aus**.

| Muster | Wer | Bedeutung |
|---|---|---|
| aus | Firmware | alles in Ordnung |
| **1×** kurz, alle 4 s | Firmware | ein I2C-Chip (PCA9685/PCA9555) antwortet nicht |
| **2×** kurz, alle 4 s | Firmware | CAN gestört: error passive (Fehlerzähler ≥ 128) oder bus off |
| **3×** kurz, alle 4 s | Firmware | CAN nicht gestartet (Quarz/HSE ausgefallen oder CAN-Init fehlgeschlagen) |
| **4×** kurz, alle 4 s | Firmware | keine gültige Stationskonfiguration (keine Apps) |
| schnell, 5 Hz | Firmware | IDENTIFY (Kommando an die Knoten-App) |
| 2,5 Hz | Bootloader | Wartefenster (1 s nach jedem Reset, 10 s nach START_IAP oder einem Kommando) |
| 10 Hz | Bootloader | keine gültige Firmware: wartet, bis eine übertragen ist |

Ein Blink ist 200 ms an, 300 ms aus; bei mehreren Problemen zählt das schwerste (höchste Nummer).
Die ersten 3 s nach dem Start meldet die Firmware keinen I2C-Fehler (die Chips werden eingerichtet).

**RGB-LEDs** (nur sensactUp: D4 neben dem Knopf, dahinter die vier Ecken; der sensactHS08 hat
keine). Von unten nach oben, die obere Ebene gewinnt:

| Muster | LED | Bedeutung |
|---|---|---|
| Farbe der App | Ecken (und D4) | was die Apps setzen (`rgbIndicator`: Türklingel 3× weiß, Alarm rot blinkend, Hinweis blau pulsierend, OK grün, Fehler rot) |
| **2× kurz rot, alle 5 s** | D4 | Fehler – irgendeiner der Codes 1–3 der Status-LED; welcher, zeigt die Status-LED oder die Konsole (`CAN tec=… rec=…`, `PCA9685 n/m … failures=…`) |
| warmweiß, 2,5 s, ausblendend | D4 | nach Taster/Drehgeber: Helligkeit des lokalen Dimmers |
| kurz gedimmtes Orange | D4 | der lokale Dimmer wurde ausgeschaltet |
| kurz grün | D4 | Kommando an eine andere lokale App |
| kurz blau | D4 | Kommando über CAN an eine andere Station |
| alle blau, 2 Hz | alle | IDENTIFY |

**Konsole** (USART1, 115200 Baud): in den ersten 2 Minuten alle 5 s, danach jede Minute
`CAN tec=… rec=… busoff=… rx_dropped=… tx_dropped=…` und je Bus der Zustand der I2C-Chips. Jedes
über CAN empfangene Kommando erscheint als `CAN CMD <App> cmd=<n>`.

## Diagnose: Drehgeber-Flanken

Mit `SENSACT_ENCODER_TRACE=ON` (nur zum Messen, eigenes Build-Verzeichnis) protokolliert die Firmware jede
Flanke von Spur A (PA0) und B (PA1) des Drehgebers E1 per EXTI mit Zeitstempel und gibt sie nach einer
Drehpause aus (`ENC +<µs>:<AB> ...`, [src/encoder_trace.hpp](src/encoder_trace.hpp)):

```
cmake -S . -B build/l3work_trace --preset l3work -DSENSACT_ENCODER_TRACE=ON
cmake --build build/l3work_trace          # PATH mit C:/opt/msys64/ucrt64/bin, wie das Preset
```

Ein gesunder Drehgeber läuft je Rastung `11→10→00→01→11` oder umgekehrt; s. known-issues T20.

## Emulator

Renode mit der Platine ([emulation/sensactup02.repl](emulation/sensactup02.repl): rto5s-Plattform des
F103, 72 MHz, bxCAN, zwei PCA9685 nach eigenem Modell [PCA9685.cs](emulation/PCA9685.cs)):

```
python -I emulation/run.py build/lvng/sensact_f103.elf --seconds 15 \
   --setup "sysbus.gpioPortA OnGPIO 2 true" \
   --at "7:sysbus.gpioPortA OnGPIO 2 false" --at "7.15:sysbus.gpioPortA OnGPIO 2 true" \
   --at "11:sysbus.i2c2.pca0 Dump"
```

Ohne `--bootloader` startet die Firmware direkt (VTOR 0x08004000); mit
`--bootloader build/bootloader/sensact_f103_boot.elf` läuft der Bootloader vorweg
([sensactup02_boot.resc](emulation/sensactup02_boot.resc)), wartet 1 s und startet sie
(`--expect "starting firmware"`). Backup-Register und Flash-Controller des F1 hat das Modell nicht: das
10-s-Fenster und das Flashen selbst prüfen die Host-Tests (`host_test/`).

Mit `--at "T:sysbus.canInjector Send 0x0000016B \"0F\""` speist ein zweiter Knoten am CAN-Hub
([CanInjector.cs](emulation/CanInjector.cs)) Kommandos ein (ID = App-Nummer, erstes Byte das Kommando),
`sysbus.canInjector Received` zeigt, was die Station gesendet hat; `--at "T:dump board::rgb_frame 5"`
liest die zuletzt an die WS2812 gesendeten Farben. TIM1 und DMA1 sind die eigenen Modelle aus rto5s.

`--expect` mehrfach mit demselben Text verlangt ihn so oft, `--min-seconds` hält den Lauf mindestens so
lange offen (damit spätere `--at` noch drankommen). Unbeaufsichtigt: `START_IAP` über CAN, der
Bootloader meldet sich ein zweites Mal und startet die Firmware erneut (Exit-Code 0):

```
python -I emulation/run.py build/lvng/sensact_f103.elf --bootloader build/bootloader/sensact_f103_boot.elf \
   --seconds 40 --setup "sysbus.gpioPortA OnGPIO 2 true" \
   --at "8:sysbus.canInjector Send 0x00000005 \"01\"" --at "12:sysbus.canInjector Received" --min-seconds 12.5 \
   --expect "sensact bootloader" --expect "sensact bootloader" --expect "START_IAP" --expect "sealed" --expect "sealed"
```

Das Backup-Register fehlt dem Modell: der Bootloader wartet danach 1 s statt 10 s.

Der Sende-Automat des Gateways gegen den echten Bootloader im Emulator:
[emulation/flash_over_can.py](emulation/flash_over_can.py) startet Renode, wartet auf die Firmware und
verbindet `build/host_test/sender_pipe` (der Automat über stdin/stdout) mit dem canInjector. Mit dem
Paket, das die Station schon hat, läuft der ganze Ablauf bis zum Neustart der Firmware (START_IAP,
HELLO, QUERY, gleiche CRC, START):

```
python -I emulation/flash_over_can.py build/lvng/sensact_f103.elf --bootloader build/bootloader/sensact_f103_boot.elf \
   --package build/lvng/sensact_f103.bin --sender build/host_test/sender_pipe.exe
```

Eine echte Übertragung (`--force`) braucht den Flash-Controller des F1, den das Modell nicht hat.

Damit erprobt: Laden der Stationskonfiguration (18 Apps), ein Tastendruck IO7 schaltet den Dimmer
W1 ein, und PCA0 Kanal 12 steht danach auf voll an (MODE1 0x20, MODE2 0x04, PRE_SCALE 14). Kommandos an
fremde Apps (Rollladen J1, Steckdose C1) und Heartbeats gehen auf den CAN-Bus. Renode kennt keine
Pull-ups: Eingänge vor dem Start auf high setzen (`--setup`), sonst gelten alle Taster als gedrückt.

sensactHS08 ([emulation/sensacths08.repl](emulation/sensacths08.repl): rto5s-Plattform des F407, die
vier PCA9555 nach eigenem Modell [PCA9555.cs](emulation/PCA9555.cs), die drei PCA9685, das
Flash-Interface nach dem rto5s-Modell `STM32F4_FLASH.cs`, Backup-SRAM). Taster drücken mit
`sysbus.i2c3.in<n> Press <pin>` / `Release <pin>`:

```
python -I emulation/run.py build/l3tech/sensact_f407.elf --platform sensacths08 --seconds 9 \
   --at "3:sysbus.i2c3.in0 Press 3" --at "3.3:sysbus.i2c3.in0 Release 3" --at "5:sysbus.i2c1.out2 Dump"
python -I emulation/flash_over_can.py build/l3tech/sensact_f407.elf --platform sensacths08 \
   --bootloader build/bootloader-f407/sensact_f407_boot.elf --package build/l3tech/sensact_f407.bin \
   --sender build/host_test/sender_pipe.exe --force
```

Damit erprobt (2026-11-29): 63 Apps, alle sieben Chips bereit, BB.3 schaltet POWIT_L2_BEDR_P3 (0x42
Kanal 14 voll an), 0x40 invertiert; die echte Übertragung über CAN (START_IAP, 10-s-Fenster aus dem
Backup-SRAM, 4 Sektoren gelöscht, 8896 Frames, CRC, Start der neuen Firmware). Renodes eingebautes
F4-Flash-Modell startet bei `CR |= STRT` kein Löschen – darum das eigene in rto5s.

## Offen

- **Am Gerät erproben:** Verhalten bei abgezogenem und gestörtem I2C-Kabel (Konsole: `recover`,
  `reinits`). Drehgeber seit 2026-11-29 als Quadratur ×4 mit Hysterese (`src/rotary_detent.hpp`,
  Host-Test `host_test/test_rotary_detent.cpp`): an der langen Leitung von L3_WORK kamen vorher
  Störschritte als Rastung in der falschen Richtung an (Encoder-Modus TI1, Zähler/2 abgerundet).
- **Siliziumrevision des Chips:** Revision Z/B (ab 2008) verträgt laut ES096 2.2.9 Code neuerer
  Compiler nicht. Bei einer Platine von 2015 ist das unwahrscheinlich; die Kennung auf dem Gehäuse
  prüfen (Y, X, 1, 2, 3 sind in Ordnung).
- **Bootloader am Gerät erproben** (known-issues T18), auch über die Weboberfläche einer ESP32-Station
  als Gateway (Host-Tests und Emulator bestanden, am Bus noch nicht).
- **sensactHS08 am Gerät:** Polarität der Dimmer an 0x40, Zuordnung der
  Taster BB.n zu den PCA9555 (die INT-Leitungen PE13..PE15 werden nicht gebraucht).
- PCA9555-Eingänge am sensactUp, Status-/Event-Nachrichten mit dem neuen CAN-ID-Schema.
