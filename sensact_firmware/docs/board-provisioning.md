# Board-Provisioning

Ablauf, um ein neues physisches Board mit dieser Firmware in Betrieb zu nehmen.

## 1. Board anschließen und auslesen

```
cd builder
dotnet run -- PrepareContextWithRealHardware
```

Liest Chip-Typ, MAC-Adresse, Flash-Größe und PSRAM-Anbindung vom per USB verbundenen Board aus
(`esptool flash-id`)
und legt/aktualisiert die board-spezifische `board_info.json` unter
`%USERPROFILE%\OneDrive - HSOS\esp32_boards\<mac-dir>\board_info.json` an. Diese
Datei wird außerdem als "aktuell verbundenes Board" in den Projekt-Root kopiert
(`board_info.json` neben dieser Datei). Dieser Schritt ist auch Teil von `Pipeline`
und muss nicht separat aufgerufen werden, außer man will nur den Board-Status
prüfen/aktualisieren.

`board_info.json`-Schema (`BoardRecord`) – generischer, projektübergreifender Teil
des Board-Zustands (Backing für `IBuildContext.WebAdminPassword`/`BoardSettings`,
s. `rto5s/tools/builder/firmware_builder_common`). Epoch-Zeitstempel in Sekunden,
camelCase-Feldnamen:

```json
{
  "firstConnectedAtEpoch": 1789053000,
  "lastConnectedAtEpoch": 1789053835,
  "webAdminPassword": null,
  "boardSettings": {},
  "chipUid": null,
  "hostname": null,
  "mcuType": null,
  "boardTypeName": null,
  "boardTypeVersion": null,
  "mac": 57746244706752,
  "boardVersion": 0,
  "flashEncryptionKeyBurnedAndActivated": false,
  "flashSizeMiB": 8,
  "psram": "quad",
  "chipFeatures": "Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded PSRAM 2MB (AP_3v3)",
  "hardwareInfoSource": "esptool 2026-12-02"
}
```

**Chip, Flash und PSRAM kommen vom physischen Board, nicht aus der Konfiguration.** `mcuType`
(z. B. `ESP32-S3`), `flashSizeMiB` und `psram` (`none`, `quad`, `octal`) schreibt der
Provisionierungsschritt bei jedem USB-Anschluss neu; ein abweichender Handeintrag wird mit Warnung
ersetzt. PSRAM leitet er aus der eFuse-Angabe ab (ESP32-S3: 2/4 MB eingebaut = Quad, 8/16 MB =
Octal, keine Angabe = keins); wo das nicht sicher geht (ESP32/S2 mit externem PSRAM), bleibt
`psram` leer. Vor jedem Firmware-Build schreibt der Builder daraus `generated/cmake/sdkconfig.board`
(`CONFIG_IDF_TARGET`, `CONFIG_ESPTOOLPY_FLASHSIZE_*`, `CONFIG_SPIRAM*`); `esp32_firmware/CMakeLists.txt`
hängt es an `SDKCONFIG_DEFAULTS` und erzeugt eine nicht passende `sdkconfig` neu. **Fehlt einer der
drei Werte, bricht der Firmware-Build ab** – Board einmal per USB anschließen oder den Wert von Hand
eintragen, mit Begründung in `hardwareInfoSource`. Reine Stationspakete (`BuildPackage`) brauchen
die Werte nicht. Die System-Seite der Weboberfläche zeigt Flash, internen RAM und PSRAM zur Laufzeit.

`boardSettings` ist ein flaches String-Dictionary (generische Overrides, projekt-
übergreifend). Wohlbekannte Schlüssel (`FirmwareBuilder.Common.BoardSettingsKeys`):
`overrideHostname`, `overrideWifiApSsid`, `lastDebugProbeId`.

## 2. Node-ID / Board-Rolle festlegen

Nicht `board_info.json`, sondern das board-spezifische `sensact.json` (s. Abschnitt 3) legt per
`node_id` die Station fest. Deren Board-Typ steht im Hausmodell (`model/<Haus>.xml`,
`<station id="…" board="…">`) und bestimmt, welches Unterverzeichnis `esp32_firmware/main/hal/<BoardType>/` zur
Build-Zeit eingebunden wird (`HAL_DIR` in `generated/cmake/config.json`, `esp32_firmware/main/CMakeLists.txt`:
`INCLUDE_DIRS "hal/${HAL_DIR}"`). Apps und Erweiterungs-Chips kommen nicht aus dem Build, sondern
aus dem Stationspaket (s. architecture.md, "Stationskonfiguration"). `boardVersion` ist rein
beschreibend und beeinflusst die `NODE_ID` nicht. `board_name` (Anzeige, Default-Web-Passwort)
lebt in `sensact.json`, s. Abschnitt 3 – sensact-spezifisch, nicht Teil des
projektübergreifenden `board_info.json`-Vertrags.

**`esp32_firmware/main/hal/<BoardType>/` wird von Hand gepflegt (je Board-Typ einmal, nicht je Station):**
das Verzeichnis enthält genau eine Datei, `board_init.hh`, die eine Klasse
`sensact::BoardInit : IBoardInit` (s. `esp32_firmware/main/hal/board_init_interface.hh`)
definiert. Sie legt fest, welche `iHAL`-Implementierung (`hal_sensact*.hh`)
verwendet wird, wie die `AbstractBusmaster`-Instanzen (I2C-Busmaster,
GPIO-Busmaster, …) mit der physischen Hardware verdrahtet sind, und welche
`iHost`-Instanzen (`cApplicationHost`, `cGatewayHost`, `cIoHost`) für diesen Node
aktiv sind. Details siehe [architecture.md](architecture.md#board-init).

Für eine **neue Station** mit einem vorhandenen Board-Typ ist kein Code nötig: Station im
Hausmodell anlegen (`<station id="<NODE_ID>" number="…" board="<BoardType>">` in
`model/<Haus>.xml`, neue Stationen hinten anfügen), Board per USB vorbereiten und flashen
(`Pipeline --model <Haus>`). Der Board-Typ der `NODE_ID` kommt aus dem XML
(`builder/NodeIdBoardTypeCatalog.cs` liest ihn dort; nur `MONITORING` steht dort fest).

Nur für einen **neuen Board-Typ** muss `esp32_firmware/main/hal/<BoardType>/board_init.hh` von Hand angelegt
werden (bestehendes Verzeichnis eines ähnlichen Boards als Vorlage), zusammen mit dem
`<board>`-Eintrag in `model/catalog.xml`.

## 3. Sensact-spezifisches `sensact.json`

Zusätzlich zu `board_info.json` liest der Builder (`ISensactContext`/`SensactContextLoader.cs`)
ein board-spezifisches `sensact.json` (`<boardsDir>\<mac-dir>\sensact.json`):

```json
{
  "node_id": "SNSCT_L3_WORK_HS",
  "board_settings": { "web": {}, "firmware": {} }
}
```

`node_id` wird als HAL-Include-Verzeichnisname verwendet; der Hostname wird daraus abgeleitet (sofern
nicht per `board_settings.overrideHostname` überschrieben): klein, ohne `SNSCT_`/`NODE_`, Bindestriche
statt Unterstrichen, `snsct-` davor (`SNSCT_L0` → `snsct-l0`, s. `SensactBuildContext.HostnameFromNodeId`).
Das Standard-Kennwort der Weboberfläche bleibt an der Stationskennung (`<node_id klein>_admin`); ein
Board-Zertifikat, das nicht auf den Hostnamen lautet, stellt `GenerateCertificates` neu aus. `board_settings.web`/`board_settings.firmware` sind sensact-
spezifische Key-Value-Overrides (App-/Web-Defines) – nicht Teil des projektübergreifenden
`board_info.json`-Vertrags. Muss beim erstmaligen Anlegen eines Boards von Hand angelegt werden.

## 4. Generieren, bauen, flashen

```
cd builder
dotnet run -- Pipeline --model Sattlerstrasse16
```

Führt nacheinander Hausmodell-Codegenerierung, ws-protocol-/Runtimeconfig-Generierung,
Zertifikatserzeugung (falls nötig), Web-Build und ESP-IDF-Build/Flash aus (vollständige
Phasenliste s. [build-process.md](build-process.md)). Muss aus einer echten
`cmd.exe`/PowerShell-Umgebung laufen, nicht aus git-bash (s. Troubleshooting in
[build-process.md](build-process.md)).

## 5. Zertifikate & Flash-Encryption

- Board-Zertifikat (`esp32.pem.crt`/`esp32.pem.key`) wird beim ersten
  `GenerateCertificates`-Lauf automatisch erzeugt (selbstsigniert, signiert von
  der Root-CA unter `OneDrive - HSOS\certificates`), falls noch nicht vorhanden.
- Ein Flash-Encryption-Key wird ebenfalls lazy erzeugt, falls noch nicht vorhanden.
  Der verschlüsselte Flash-Pfad selbst ist aber bewusst **nicht implementiert**:
  `FlashFirmware` bricht mit einer klaren Fehlermeldung ab, falls
  `flashEncryptionKeyBurnedAndActivated` im Board-Archiv gesetzt ist. Geflasht
  wird ausschließlich unverschlüsselt.

## 6. Build ohne physisches Board (offline)

Um für eine beliebige `NODE_ID` (z.B. `SNSCT_NODE_SIDEDOOR`) einen kompletten Build
durchzuführen, ohne dass das Board angeschlossen ist und ohne dessen echte MAC zu
kennen, ruft `PipelineOffline --nodeId <NODE_ID>` intern zuerst
`PrepareContextWithCommandLineArguments` auf – wählt ein synthetisches Board-Archiv
aus (eine aus der `NODE_ID` deterministisch abgeleitete, als "locally administered"
markierte Fake-MAC – niemals eine echte Hersteller-MAC, s.
`SensactBuildContext.EnsureBoardForOfflineNodeId`). Danach laufen die übrigen
Schritte wie gewohnt:

```
dotnet run --project builder -- PipelineOffline --nodeId SNSCT_NODE_SIDEDOOR --model Sattlerstrasse16
# oder einzeln:
dotnet run --project builder -- PrepareContextWithCommandLineArguments --nodeId SNSCT_NODE_SIDEDOOR
dotnet run --project builder -- PipelineOffline --model Sattlerstrasse16
```

Legt bei Bedarf ein neues Board-Archiv unter `<boardsDir>\<fake-mac-dir>\` mit
Default-`board_info.json` und passender `sensact.json` an (inkl. eigenem Zertifikat,
s. Abschnitt 5) und überschreibt den Repo-Root-Cache (`board_info.json`), genau wie
`PrepareContextWithRealHardware` es für ein echtes Board täte. Gleiche `NODE_ID` ->
gleiche Fake-MAC -> gleiches Archiv, das Zertifikat wird also nicht bei jedem Lauf
neu erzeugt. Flashen (`FlashFirmware`) ergibt für ein solches Board naturgemäß
keinen Sinn und ist nicht Teil von `PipelineOffline`.

## Offene Punkte

- Für einen neuen Board-TYP gibt es keinen automatisierten Weg, ein `esp32_firmware/main/hal/<BoardType>/`-
  Verzeichnis aus einer Vorlage zu erzeugen – das ist reine Handarbeit.
