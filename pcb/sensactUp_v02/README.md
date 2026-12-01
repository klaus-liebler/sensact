# sensactUp Rev 0.2 – der Platinenstand, der im Haus läuft

Eingefrorener Stand der Unterputz-Platine **sensactUp Rev 0.2** (STM32F103CB, KiCad-Projekt von 2015/2016),
so wie sie im Haus eingebaut ist: Stationen in **LVNG** (Wohnen), **KTCH** (Küche) und **WORK** (Arbeiten).
In der Firmware heißt das Board `SensactUp02` (`sensact_firmware/stm32_firmware`, Stationen z. B.
`SNSCT_L1_LVNG_UP`, `SNSCT_L1_KTCH_UP`).

Der Ordner ist absichtlich eine Kopie und kein Verweis auf die Git-Historie: Wer eine Station reparieren
oder nachbauen will, findet Schaltplan, Layout und Gerber hier, ohne den passenden Commit suchen zu müssen.
Die aktuelle Weiterentwicklung liegt in `pcb/sensactUp` (KiCad 6 und neuer); dieser Ordner wird nicht
weiterentwickelt.

| Ordner | Inhalt |
|---|---|
| `pcb/sensactUp` | Schaltplan (`*.sch`), Layout (`sensactUp.kicad_pcb`), Netzliste, Bauteil-Bibliotheken des Projekts, `gerber/` (Fertigungsdaten) |
| `pcb/kicad-libs` | die Footprint-Bibliotheken von damals, auf die das Projekt relativ verweist (`../kicad-libs`) |

Die Struktur `pcb/…` entspricht dem damaligen Repository, damit die relativen Bibliothekspfade beim Öffnen
in KiCad stimmen. KiCads lokale Historie (`.history/`) wird nicht versioniert.
