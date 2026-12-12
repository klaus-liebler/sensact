# 4 Kommunikation

sensact hat zwei Kommunikationswege mit klar getrennten Aufgaben:

| Weg | Zwischen | Wofür | Eigenschaften |
|---|---|---|---|
| **CAN-Bus** | Stationen untereinander | Kommandos von App zu App | robust, echtzeitfähig, keine Zentrale, funktioniert ohne Netzwerk |
| **UDP-Brücke** (WLAN/Ethernet) | ESP32-Stationen ohne CAN ↔ Gateway am CAN-Bus | dieselben CAN-Frames wie auf dem Bus | signiert, Whitelist, nur bei `messageBus="udp"` |
| **WebSocket** (HTTPS, WLAN/Ethernet) | Browser ↔ ESP32-Station | Bedienen, Status, Diagnose, Updates | nur ESP32-Stationen, Login (derzeit abgeschaltet) |

Das Haus funktioniert vollständig ohne WLAN: Taster, Lampen, Rollläden und Automatiken laufen über CAN.
Nur die Stationen, die nicht am CAN-Bus hängen (Seitentür, Terrasse), brauchen für den Austausch mit dem
Rest des Hauses das Netz (s. [UDP-Brücke](#udp-brücke)).

## CAN-Bus

- **125 kbit/s**, 29-bit-IDs (Extended Frames), bis 8 Datenbytes.
- Physik: eine durchgehende Leitung durch das Haus, Transceiver je Station (z. B. SN65HVD230 auf dem
  sensactUp).
- Gleichberechtigte Teilnehmer: Jede Station sendet, wenn eine ihrer Apps ein Kommando an eine
  App auf einer anderen Station schickt. Die Arbitrierung des CAN-Busses regelt gleichzeitige Zugriffe.

### Nachrichtenformat im Betrieb („altes CAN-ID-Schema“)

In diesem Schema senden alle Stationen, deren Hausmodell `<house canIds="old">` sagt (Standard, wenn das
Attribut fehlt). Das Haus Sattlerstraße 16 steht seit 2026-12-12 auf `canIds="new"`.
Es kennt **nur Kommandos an Apps**:

```
 CAN-ID (29 bit)                         Daten (1..8 Byte)
┌──────────────────┬──────────────┐     ┌─────────┬──────────────────────────────┐
│ 0 (Typ = Kommando)│ Ziel-App-Nr. │     │ Kommando│ Parameter, little endian (≤7)│
│   Bits 28..10    │  Bits 9..0   │     │ Byte 0  │ Byte 1..7                    │
└──────────────────┴──────────────┘     └─────────┴──────────────────────────────┘
```

Beispiele:

| Bedeutung | CAN-ID | Daten |
|---|---|---|
| `TOGGLE` an `POWIT_L1_KTCH_C1` (Nr. 88) | `0x058` | `0F` |
| `ON(0)` an `POWIT_LX_FRON_W1` (Nr. 190) | `0x0BE` | `0C 00 00 00 00` |
| `HEARTBEAT(94)` an `STDBY_L0_TECH_48V` (Nr. 351) | `0x15F` | `19 5E 00 00 00` |
| `IDENTIFY(5000)` an die Knoten-App `SNSCT_L1_LVNG_UP` (Nr. 5 = Stationsnummer) | `0x005` | `20 88 13 00 00` |

Kommandonummern: `best_binary_buffers_schema/sensact_commandTypes.enums.cs` (z. B. `ON` = 12,
`TOGGLE` = 15, `HEARTBEAT` = 25, `IDENTIFY` = 32). Die Parameter jedes Kommandos und ihre Reihenfolge sind
generiert (`parseCommand.inc`), sodass Sender und Empfänger nie auseinanderlaufen.

Jede Station nimmt alle Kommando-Nachrichten an und prüft, ob die Ziel-App bei ihr läuft. Status und
Events gehen in diesem Schema **nicht** über den Bus; den Status einer App sieht man in der Weboberfläche
der Station, auf der sie läuft.

### Erweitertes Schema („neues CAN-ID-Schema“)

Eingeschaltet mit `<house canIds="new">` im Hausmodell: Der Nachrichtentyp steht in der ID, das
Kommando ebenfalls, die Daten sind volle 8 Byte Parameter.

```
 Bits 28..24        Bits 23..8                 Bits 7..0
┌───────────────┬──────────────────────────┬─────────────────────┐
│ Nachrichtentyp │ App-Nr. bzw. Stationsnr. │ Kommando / Event /  │
│                │ (Station: Bits 23..16)   │ Status-Kennung      │
└───────────────┴──────────────────────────┴─────────────────────┘
```

| Typ | Wert | Inhalt |
|---|---|---|
| `NodeEvent` | 0x00 | Station meldet sich (gestartet, bereit, Bootloader bereit) |
| `ApplicationEvent` | 0x01 | Ereignis einer App (z. B. `PONG`) |
| `NodeCommand` | 0x02 | Auftrag an eine Station (Reset, Daten in Zwischenspeicher, in Flash kopieren) |
| `NodeCommandAcknowledge` | 0x03 | Quittung dazu |
| `ApplicationCommand` | 0x04 | Kommando an eine App |
| `CommandAcknowledge` | 0x05 | Quittung eines App-Kommandos |
| `ApplicationStatus` | 0x06 | Status einer App |

Damit werden Status und Events hausweit sichtbar: Jede Station sendet den Status ihrer Apps bei jeder
Änderung und reihum eine App pro Sekunde; die ESP32-Stationen merken sich den Status **aller** Apps
des Hauses (Weboberfläche), und Apps können andere beobachten (`cRgbIndicator` mit `watch`, z. B.
gelbe Eck-LEDs im Wohnzimmer, solange ein Außenlicht an ist). `NodeCommand` und
`NodeCommandAcknowledge` (0x02/0x03, in beiden Schemata gleich) nutzt der
[CAN-Bootloader der STM32-Stationen](06-konfiguration-und-auslieferung.md#stm32f103-firmware-und-modell-als-ein-paket-über-can);
der Bootloader braucht für die Umstellung deshalb **keine Änderung**.

### Umstellung: empfangen in beiden Schemata, senden nach Hausmodell

Alle Stationen mit aktueller Firmware **empfangen beide Schemata**
(`cCANMessageBuilderParserDual`) und **senden** in dem, das `canIds` im Hausmodell vorgibt. Die
Unterscheidung ist eindeutig: Ein altes Kommando hat nur in den unteren 10 Bit der ID etwas stehen;
jede Nachricht des neuen Schemas hat darüber mindestens ein Bit gesetzt (Typ 0x01..0x1F oder, beim
NodeEvent, die Stationsnummer 1..255). Ablauf:

1. Alle Stationen bekommen die aktuelle Firmware, `canIds="old"` bleibt. Alles läuft wie bisher, egal
   in welcher Reihenfolge geflasht wird.
2. Erst wenn **jede** Station am Bus diese Firmware hat (auch Seitentür und Terrasse, falls sie
   Kommandos empfangen sollen): `canIds="new"` setzen, Pakete bauen und verteilen. Auch während der
   Verteilung verstehen sich alle, weil jede Station beides empfängt.
3. Zurück geht es genauso (`canIds="old"`).

Läuft auf einer Station noch Firmware von vor dem 2026-12-01 (empfängt nur das alte Schema), versteht sie
Kommandos und **Heartbeats** umgestellter Stationen nicht: ein Standby-Netzteil auf ihr schaltet dann ab.
Deshalb zuerst die Stationen mit Netzteilen für andere umstellen (`SNSCT_L3_TECH_HS_1`), das Gateway
`SNSCT_L0` zuletzt. Das Flashen über CAN geht in jeder Reihenfolge: `START_IAP` geht immer im alten
Schema hinaus, das alle Stationen empfangen.

### Diagnose

- Arbeitsbereich **CAN-Monitor** der Weboberfläche: liest mit, was die Station auf dem Bus sieht.
- F103-Stationen: Konsole (USART, 115200 Baud) mit Fehlerzählern von CAN, I2C und PCA9685; die LED am
  Knopf blinkt zweimal rot, wenn CAN gestört ist.
- `runware/udpmonitor`: älteres PC-Werkzeug zum Mitlesen.

## UDP-Brücke

ESP32-Stationen ohne CAN-Anschluss (Seitentür `SNSCT_NODE_SIDEDOOR`, Terrasse `SNSCT_NODE_TERRASSE`, später
z. B. ein Garagentor) tauschen ihre CAN-Frames per WLAN mit **einem Gateway** am CAN-Bus aus
(`SNSCT_L0`, Ethernet). Für die Apps ändert sich nichts: Sie senden und empfangen dieselben Frames wie
am Bus, in beiden CAN-ID-Schemata; die Brücke reicht `CAN-Id`, Länge und Daten unverändert durch.

```mermaid
flowchart LR
    S[Seitentür<br/>messageBus=udp] -- UDP 47110 --> G
    T[Terrasse<br/>messageBus=udp] -- UDP 47110 --> G
    G[SNSCT_L0<br/>udpGateway=true] -- CAN --> B[(CAN-Bus:<br/>alle anderen Stationen)]
```

### Hausmodell

| Attribut | Wo | Bedeutung |
|---|---|---|
| `messageBus="udp"` | `<station>` | Station spricht über die Brücke statt über CAN (Standard `can`). Nur ESP32 mit WLAN/Ethernet. |
| `udpGateway="true"` | `<station>` | diese Station ist das Gateway. Genau eine, sobald es eine `udp`-Station gibt; ESP32 am CAN-Bus mit Netz. |
| `bridgeCommands="deny"` | jede App | **kein Kommando an diese App geht über die Brücke**, in keiner Richtung (Standard `allow`). Für sicherheitsrelevante Aktoren, z. B. den Türöffner `POWIT_L1_UTIL_DOOR`: den schaltet nur der Fingerabdruckleser auf derselben Station; vom CAN-Bus, aus der Weboberfläche einer anderen Station oder von einem anderen Blatt aus geht es nicht. Nennt eine App über die Brücke hinweg eine solche App als Ziel, bricht der Builder ab. |

Eine neue WLAN-Station braucht keinen neuen Code: `messageBus="udp"` setzen, Paket der neuen Station und
**neues Paket des Gateways** bauen (es enthält Schlüssel und Whitelist aller Blätter).

### Ablauf

- **Stern, Unicast, ein Port (47110):** Blätter sprechen nur mit dem Gateway. Das Blatt findet es über
  den Hostnamen (`snsct-l0`: DNS, dann `snsct-l0.local`, dann mDNS) und löst bei Ausfall neu auf.
  Das Gateway lernt die Adressen der Blätter aus deren signierten Paketen. Jedes Blatt sendet
  mindestens jede Sekunde ein Paket (Lebenszeichen ohne Frames), das Gateway antwortet ebenso; nach 10 s
  Stille gilt die Gegenstelle als weg (Journal).
- **Gateway** (`cNodemaster` + `udp_bridge.hh`): alles, was es vom CAN-Bus empfängt, und alles, was es
  selbst sendet (auch Events, die nicht lokal verteilt werden), geht an die Blätter. Was von einem Blatt
  kommt und erlaubt ist, geht auf den CAN-Bus, an die eigenen Apps und an die **anderen** Blätter – nie
  zurück an die Quelle.
- **Blatt:** Der Nodemaster sendet statt über TWAI über die Brücke und behandelt deren Frames wie
  CAN-Empfang. WLAN-Stromsparen ist auf Blättern aus (`WIFI_PS_NONE`).
- Frames eines Tick-Ausschnitts (≈10 ms) gehen gebündelt in einem Paket (bis 32 Frames).
- Der Socket läuft in einer eigenen Task, verbunden über zwei Queues mit dem Nodemaster: das Netz kann den
  20-ms-Tick nie aufhalten. Ohne Netz verwirft die Brücke, statt alte Kommandos aufzustauen.

### Paket

```
'S' 'B' | Version 1 | Flags 0 | Quelle u16 | Ziel u16 | bootCounter u32 | seq u32 | Anzahl u8 |
  je Frame: CAN-Id u32, Länge u8, Daten[Länge] | HMAC-SHA256 (16 Byte) über alles davor
```

Little endian; Stationen sind die Stationsnummern (Nummer der Node-App). Code und Tests:
`espidf-components/sensact-middleware/udp_bridge_protocol.hh`,
`sensact-applicationmodel/host_test/tests/test_udp_bridge.cc`.

### Sicherheit

| Bedrohung | Schutz |
|---|---|
| Gefälschte Pakete im WLAN/LAN | HMAC-SHA256 mit einem Schlüssel je Blatt: `K_s = HMAC-SHA256(Hausschlüssel, "sensact-udp" ‖ Station u16)`. Ohne `K_s` kein gültiges Paket. |
| Mitgeschnittene Pakete wiederholen | Empfänger merkt sich je Gegenstelle das letzte `(bootCounter, seq)` und nimmt nur streng Größeres an. `bootCounter` steht im NVS und steigt bei jedem Start. Doppelte Pakete werden verworfen (`TOGGLE` ist nicht idempotent). |
| Kompromittiertes Blatt | Whitelist im Gateway, vom Builder aus dem Modell abgeleitet: Status/Events/Quittungen nur für Apps **auf** dem Blatt, Node-Events nur mit dessen Stationsnummer, Kommandos nur an Apps, die eine App des Blattes als Ziel nennt (ohne `deny`). `NodeCommand`/`-Ack` und Bootloader-Frames kreuzen die Brücke nie. Token-Bucket je Blatt (50 Frames/s, Burst 20). Ein Blatt kennt nur seinen eigenen Schlüssel. |
| Türöffner aus dem Haus/Netz schalten | `bridgeCommands="deny"`: Gateway sendet keine Kommandos an die App über die Brücke, und das Blatt verwirft sie zusätzlich selbst. |

**Schlüssel:** Der Builder erzeugt den Hausschlüssel (32 Byte, zufällig) einmalig als
`sensact-udp-house.key` (Hex) im Geheimnis-Ordner `Certificates.CertsDir` aus `builder/appsettings.json`
(bei Klaus `%USERPROFILE%\OneDrive - HSOS\certificates\`), **nie im Repo**. Ins Stationspaket kommen nur
abgeleitete Schlüssel: beim Blatt sein eigenes `K_s`, beim Gateway die `K_s` aller Blätter. Neuer
Hausschlüssel = Datei löschen, dann Pakete **aller** Brücken-Stationen neu bauen und verteilen.

**Grenzen:** Der Inhalt ist nicht verschlüsselt (wer im Netz mitliest, sieht, welche Lampe geschaltet
wird). Wer das Stationspaket lesen kann (Weboberfläche, `/files/station.pkg`), hat die Schlüssel darin –
das ist so viel Macht, wie die Weboberfläche der Station ohnehin gibt; mit abgeschaltetem Login (bis auf
Weiteres für alle Stationen, Stand 2026-12-11) kann das jeder im Heimnetz. `deny` gilt trotzdem, weil das Blatt selbst filtert.

### Diagnose

Firmware-Log (Terminal) und alle 10 s die Statuszeile des Nodemasters: `UDP gateway: 2/2 leaves up;
drops auth … replay … filter … rate … queue …` bzw. `UDP leaf: gateway snsct-l0 up, last rx 0s ago, …`.
Alle 60 s je Gegenstelle Adresse, letzte Antwort und Frame-Zähler. Verworfenes landet höchstens alle 10 s
im Journal (`UDP_BRIDGE_AUTH_FAIL`, `_REPLAY`, `_WHITELIST`, `_RATE_LIMIT`, `_QUEUE_FULL`, `_PEER_UP`,
`_PEER_LOST`).

**Status anderer Apps auf einem Blatt** (z. B. Eck-LED, die ein Außenlicht beobachtet) kommt nur mit
`canIds="new"`: im alten Schema gibt es keine Status-Frames, also auch keine über die Brücke.

## Browser ↔ Station

```mermaid
sequenceDiagram
    participant B as Browser
    participant S as ESP32-Station
    B->>S: HTTPS GET / (Login, falls eingeschaltet)
    S-->>B: Weboberfläche aus dem Stationspaket (webui.br)
    B->>S: WebSocket öffnen
    B->>S: RequestStatus(App-Nummern)
    S-->>B: ResponseStatus(je App 4 × uint16)
    B->>S: RequestCommand(App 125, TOGGLE, Parameter)
    S->>S: lokal ausführen oder auf den CAN-Bus
    S-->>B: NotifyStatus(App 125, …) bei jeder Änderung
```

- Transport: HTTPS mit einem Zertifikat je Station (signiert von einer privaten CA), WebSocket für
  alles Interaktive.
- Format: **BestBinaryBuffers** – Nachrichten werden als annotierter C#-Code beschrieben
  (`best_binary_buffers_schema/*.cs`), daraus entstehen C++ für die Firmware und TypeScript für die
  Oberfläche. Beide Seiten sprechen garantiert dasselbe Format.
- Namensräume (Plugins) der Station: `sensact` (Apps bedienen), `nodemaster` (Ein-/Ausgänge direkt),
  `canmonitor`, `journal`, `firmwarelog`, `systeminfo`, `wifimanager`, `usersettings`, je nach Station
  `fingerprint` u. a.
- Ein Kommando aus dem Browser nimmt denselben Weg wie eines von einer lokalen App: Läuft die Ziel-App
  auf einer anderen Station, geht es auf den CAN-Bus. So lässt sich von jeder ESP32-Station aus jede App
  im Haus schalten („Nur diese Station“ aus).
