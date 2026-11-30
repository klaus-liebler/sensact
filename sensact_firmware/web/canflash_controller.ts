// "CAN-Bus-Stationen flashen" (intern canflash): diese ESP32-Station ueberträgt als Gateway ueber den CAN-Bus die Firmware
// einer CAN-Bus-Station (sensactUp/STM32F103, sensactHS08/STM32F407). Das Paket (build/<preset>/sensact_f103.bin
// bzw. sensact_f407.bin aus stm32_firmware) wird im Browser geprueft (Image-Kopf bei +0x100 bzw. +0x200, CRC32 wie
// stm32_firmware/boot/boot_protocol.hpp), ueber
// POST /files/spiffs/canflash.bin ins LittleFS geladen, dann startet RequestFlash die Uebertragung
// (main/node_canflasher.hh). Fortschritt kommt als NotifyStatus.
import { ScreenController } from "@klaus-liebler/web-components";
import { html, render } from "lit-html";
import { Ref, createRef, ref } from "lit-html/directives/ref.js";
import { canflash } from "@generated/wsprotocol_ts/ws-protocol";
import { IAppManagement } from "@klaus-liebler/web-components/typescript/utils/interfaces";

const PACKAGE_PATH = "/spiffs/canflash.bin";
const UPLOAD_URL = "/files" + PACKAGE_PATH;

// wie stm32_firmware/boot/boot_protocol.hpp (Layout je Board)
const HEADER_SIZE = 56;
const APP_MAGIC = 0x3150_4153;
const HEADER_VERSION = 1;
const BOARDS: Record<number, { name: string; headerOffset: number; maxSize: number }> = {
    1: { name: "sensactUp rev 0.2 (STM32F103)", headerOffset: 0x100, maxSize: 112 * 1024 },
    2: { name: "sensactHS08 (STM32F407)", headerOffset: 0x200, maxSize: 496 * 1024 },
};
const HEADER_OFFSETS = [0x100, 0x200];
const NODE_UNCONFIGURED = 255;

interface PackageInfo {
    name: string;
    station: number;
    size: number;
    crc: number;
    buildTime: Date;
    problem: string | null; // null: Paket in Ordnung
}

const CRC_TABLE = (() => {
    const t = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
        let c = i;
        for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
        t[i] = c >>> 0;
    }
    return t;
})();

// CRC des Images wie im Kopf: das Feld image_crc (Kopf + 16) zaehlt als 0
function imageCrc(image: Uint8Array, headerOffset: number): number {
    const crcOffset = headerOffset + 16;
    let crc = 0xffffffff;
    for (let i = 0; i < image.length; i++) {
        const b = i >= crcOffset && i < crcOffset + 4 ? 0 : image[i];
        crc = CRC_TABLE[(crc ^ b) & 0xff] ^ (crc >>> 8);
    }
    return (crc ^ 0xffffffff) >>> 0;
}

export function ParsePackage(image: Uint8Array): PackageInfo {
    if (image.length < HEADER_OFFSETS[0] + HEADER_SIZE) {
        return { name: "", station: 0, size: image.length, crc: 0, buildTime: new Date(0), problem: "Datei zu kurz für einen Image-Kopf" };
    }
    // Kopf an +0x100 (F103) oder +0x200 (F407); an +0x100 eines F407-Images stehen Vektoren, nie die Magic
    const magicAt = (o: number) =>
        image.length >= o + HEADER_SIZE && new DataView(image.buffer, image.byteOffset + o, 4).getUint32(0, true) == APP_MAGIC;
    const headerOffset = HEADER_OFFSETS.find(magicAt) ?? HEADER_OFFSETS[0];
    const v = new DataView(image.buffer, image.byteOffset + headerOffset, HEADER_SIZE);
    const nameBytes = image.subarray(headerOffset + 24, headerOffset + 56);
    const end = nameBytes.indexOf(0);
    const info: PackageInfo = {
        name: new TextDecoder("ascii").decode(end >= 0 ? nameBytes.subarray(0, end) : nameBytes),
        station: v.getUint16(8, true),
        size: v.getUint32(12, true),
        crc: v.getUint32(16, true),
        buildTime: new Date(v.getUint32(20, true) * 1000),
        problem: null,
    };
    const board = BOARDS[v.getUint16(6, true)];
    if (v.getUint32(0, true) != APP_MAGIC || v.getUint16(4, true) != HEADER_VERSION) {
        info.problem = "kein Paket für eine CAN-Bus-Station (Image-Kopf fehlt)";
    } else if (!board) {
        info.problem = `Paket für Board ${v.getUint16(6, true)}, bekannt sind sensactUp rev 0.2 (1) und sensactHS08 (2)`;
    } else if (board.headerOffset != headerOffset) {
        info.problem = `Image-Kopf bei +0x${headerOffset.toString(16)}, ${board.name} hat ihn bei +0x${board.headerOffset.toString(16)}`;
    } else if (info.size != image.length || image.length > board.maxSize) {
        info.problem = `Länge im Kopf ${info.size}, Datei ${image.length} (höchstens ${board.maxSize}) – Paket nicht versiegelt?`;
    } else if (imageCrc(image, headerOffset) != info.crc) {
        info.problem = "CRC des Pakets falsch – Paket beschädigt oder nicht versiegelt";
    }
    return info;
}

const STATE_TEXT: Record<number, string> = {
    [canflash.FlashState.IDLE]: "bereit",
    [canflash.FlashState.WAIT_HELLO]: "Station startet in den Bootloader …",
    [canflash.FlashState.PROBE]: "frage den Bootloader ab …",
    [canflash.FlashState.HOLD]: "Bootloader gefunden",
    [canflash.FlashState.BEGIN]: "lösche den Flash der Station …",
    [canflash.FlashState.DATA]: "übertrage …",
    [canflash.FlashState.END]: "prüfe die CRC …",
    [canflash.FlashState.START]: "starte die Firmware …",
    [canflash.FlashState.DONE]: "fertig",
    [canflash.FlashState.FAILED]: "fehlgeschlagen",
};

const hex8 = (n: number) => (n >>> 0).toString(16).toUpperCase().padStart(8, "0");

export class CanFlashController extends ScreenController {
    private inpFile: Ref<HTMLInputElement> = createRef();
    private section: Ref<HTMLElement> = createRef();
    private pkg: PackageInfo | null = null;
    private file: File | null = null;
    private stationOverride = false;
    private station = 0;
    private force = false;
    private uploading = false;
    private message = "";
    private failure = ""; // Ablehnung oder Fehler beim Hochladen, rot angezeigt
    private status: canflash.ResponseStatus.Payload | null = null;

    constructor(appManagement: IAppManagement) {
        super(appManagement);
    }

    OnCreate(): void {
        this.appManagement.RegisterNamespace(this, canflash.NAMESPACE_ID);
    }
    protected OnFirstStart(): void {
        this.renderAll();
        this.requestStatus();
    }
    protected OnRestart(): void {
        this.renderAll();
        this.requestStatus();
    }
    OnPause(): void {}

    private get busy(): boolean {
        const s = this.status?.state;
        return this.uploading || (s !== undefined && s != canflash.FlashState.IDLE && s != canflash.FlashState.DONE && s != canflash.FlashState.FAILED);
    }

    OnMessage(namespaceId: number, messageTypeId: number, view: DataView): void {
        if (namespaceId != canflash.NAMESPACE_ID) return;
        switch (messageTypeId) {
            case canflash.ResponseStatus.TYPE_ID:
                this.status = canflash.ResponseStatus.decode(view, 0);
                break;
            case canflash.NotifyStatus.TYPE_ID:
                this.status = canflash.NotifyStatus.decode(view, 0);
                break;
            case canflash.ResponseFlash.TYPE_ID: {
                const r = canflash.ResponseFlash.decode(view, 0);
                this.message = r.accepted ? `Übertragung gestartet: ${r.message}` : "";
                this.failure = r.accepted ? "" : `Station hat abgelehnt: ${r.message}`;
                break;
            }
        }
        this.renderAll();
    }

    private requestStatus() {
        this.appManagement.SendFrame(canflash.NAMESPACE_ID, canflash.RequestStatus.encode({}, 0));
    }

    private async fileChosen() {
        const files = this.inpFile.value?.files;
        this.file = files && files.length > 0 ? files[0] : null;
        this.pkg = this.file ? ParsePackage(new Uint8Array(await this.file.arrayBuffer())) : null;
        if (this.pkg && !this.stationOverride) this.station = this.pkg.station;
        this.message = "";
        this.failure = "";
        this.renderAll();
    }

    private async startFlash() {
        if (!this.file || !this.pkg || this.pkg.problem) return;
        this.uploading = true;
        this.failure = "";
        this.message = "Paket wird auf diese Station hochgeladen …";
        this.renderAll();
        try {
            const response = await fetch(UPLOAD_URL, { method: "POST", body: this.file });
            if (!response.ok) throw new Error(`${response.status} ${await response.text()}`);
        } catch (e) {
            this.uploading = false;
            this.message = "";
            this.failure = `Hochladen fehlgeschlagen: ${e}`;
            this.renderAll();
            return;
        }
        this.uploading = false;
        this.message = "Übertragung wird gestartet …";
        this.renderAll();
        const bytes = canflash.RequestFlash.encode({
            path: PACKAGE_PATH,
            useStation: this.stationOverride,
            station: this.station,
            force: this.force,
        }, 0);
        this.appManagement.SendFrame(canflash.NAMESPACE_ID, bytes, 10000);
    }

    private cancel() {
        this.appManagement.SendFrame(canflash.NAMESPACE_ID, canflash.RequestCancel.encode({}, 0));
    }

    // Die Section fuellt NUR renderAll() (wie nodemaster_controller.ts). Rendert auch Template() den Body
    // hinein, legt lit-htmls render() eine zweite, unabhaengige Kopie daneben an: zwei Bloecke, deren
    // Eingaben (ref inpFile) nicht zum angezeigten Zustand passen.
    private renderAll() {
        if (this.section.value) render(this.Body(), this.section.value);
    }

    private PackageTemplate = (p: PackageInfo) => html`
        <tr><td>Station im Paket</td><td>${p.name} (Station ${p.station})</td></tr>
        <tr><td>Größe, CRC32</td><td>${p.size} Byte, ${hex8(p.crc)}</td></tr>
        <tr><td>Gebaut</td><td>${p.buildTime.toLocaleString("de-DE")}</td></tr>
        <tr><td>Prüfung</td><td>${p.problem ? html`<span class="dangerous">${p.problem}</span>` : "Paket in Ordnung"}</td></tr>
    `;

    private StatusTemplate = () => {
        const s = this.status;
        if (!s) return html`<tr><td>Zustand</td><td>unbekannt</td></tr>`;
        const percent = s.size > 0 ? Math.floor((s.done * 100) / s.size) : 0;
        let result = "";
        if (s.state == canflash.FlashState.DONE) {
            result = s.upToDate
                ? `Station ${s.station} hatte ${s.packageName} schon (CRC32 ${hex8(s.crc)}) – nur gestartet`
                : `Station ${s.station} startet ${s.packageName}`;
        } else if (s.state == canflash.FlashState.FAILED) {
            result = s.error;
        }
        return html`
            <tr><td>Zustand</td><td>${STATE_TEXT[s.state] ?? s.state}${s.size > 0 && s.state != canflash.FlashState.IDLE ? ` – ${s.packageName} an Station ${s.station}` : ""}</td></tr>
            <tr><td>Fortschritt</td><td><progress value=${percent} max="100"></progress> ${s.done} / ${s.size} Byte</td></tr>
            ${result ? html`<tr><td>Ergebnis</td><td class=${s.state == canflash.FlashState.FAILED ? "dangerous" : ""}>${result}</td></tr>` : ""}
        `;
    };

    private Body = () => html`
        <table>
            <tbody>
                <tr>
                    <td>1. Paket (.bin der Station) wählen</td>
                    <td><input type="file" ${ref(this.inpFile)} accept=".bin" ?disabled=${this.busy} @change=${() => this.fileChosen()}></td>
                </tr>
                ${this.pkg ? this.PackageTemplate(this.pkg) : ""}
                <tr>
                    <td>2. Station am Bus</td>
                    <td>
                        <label><input type="checkbox" .checked=${this.stationOverride} ?disabled=${this.busy}
                            @change=${(e: Event) => { this.stationOverride = (e.target as HTMLInputElement).checked; if (!this.stationOverride && this.pkg) this.station = this.pkg.station; this.renderAll(); }}/>
                            andere Station als im Paket:</label>
                        <input type="number" min="0" max="255" style="width:70px" .value=${String(this.station)} ?disabled=${!this.stationOverride || this.busy}
                            @change=${(e: Event) => { this.station = Math.max(0, Math.min(255, Number((e.target as HTMLInputElement).value))); this.renderAll(); }}/>
                        ${this.stationOverride && this.station == NODE_UNCONFIGURED ? html`<div>255: Station ohne gültige Firmware – sie nach dem Start aus- und wieder einschalten.</div>` : ""}
                    </td>
                </tr>
                <tr>
                    <td>3. Optionen</td>
                    <td><label><input type="checkbox" .checked=${this.force} ?disabled=${this.busy}
                        @change=${(e: Event) => { this.force = (e.target as HTMLInputElement).checked; }}/>
                        auch übertragen, wenn die Station dieses Paket schon hat</label></td>
                </tr>
                <tr>
                    <td>4. Flashen</td>
                    <td>
                        <input type="button" class="primary" value="Über CAN flashen" ?disabled=${this.busy || !this.pkg || this.pkg.problem != null}
                            @click=${() => this.startFlash()}/>
                        <input type="button" value="Abbrechen" ?disabled=${!this.busy || this.uploading} @click=${() => this.cancel()}/>
                        <span>${this.message}</span>
                        ${this.failure ? html`<div class="dangerous">${this.failure}</div>` : ""}
                    </td>
                </tr>
                ${this.StatusTemplate()}
                <tr>
                    <td>Hinweis</td>
                    <td>Die Station bekommt per CAN das Kommando, in ihren Bootloader zu starten, und wartet dort 10 s. Antwortet sie nicht
                    (Firmware defekt), die Station nach dem Start aus- und wieder einschalten: Der Bootloader wartet nach jedem Einschalten 1 s.
                    Die Übertragung dauert bei 125 kbit/s etwa 20 s. Im manuellen Modus der Ein-/Ausgänge läuft sie nicht.</td>
                </tr>
            </tbody>
        </table>
    `;

    public Template = () => html`
        <h1>CAN-Bus-Stationen flashen</h1>
        <div class="danger-zone">
            <h1 class="dangerous">Achtung: ersetzt die Firmware einer Station am CAN-Bus</h1>
            <section ${ref(this.section)}></section>
        </div>
    `;
}
