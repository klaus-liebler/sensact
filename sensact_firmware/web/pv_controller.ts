import { ScreenController } from "@klaus-liebler/web-components";
import { html, render } from "lit-html";
import { Ref, createRef, ref } from "lit-html/directives/ref.js";

import { hoymiles } from "@generated/wsprotocol_ts/ws-protocol";
import { IAppManagement } from "@klaus-liebler/web-components/typescript/utils/interfaces";

// Photovoltaik: Live-Daten des Hoymiles-Wechselrichters an dieser Station (nRF24, s. Board-Init
// SensactUpControl und ESP-IDF-Komponente hoymiles). Die Station schickt nach jeder Abfrage
// NotifyLiveData; beim Oeffnen holt RequestLiveData sofort den letzten Stand.
type LiveData = hoymiles.NotifyLiveData.Payload;

const fmt = (v: number, digits = 0) => (Number.isFinite(v) ? v.toLocaleString("de-DE", { minimumFractionDigits: digits, maximumFractionDigits: digits }) : "–");

export class PvController extends ScreenController {
	private data: LiveData | null = null;
	private receivedAt = 0;
	private section: Ref<HTMLElement> = createRef();
	private ageTimer: ReturnType<typeof setInterval> | null = null;

	public constructor(appManagement: IAppManagement) {
		super(appManagement);
	}

	OnCreate(): void {
		this.appManagement.RegisterNamespace(this, hoymiles.NAMESPACE_ID);
	}

	OnFirstStart(): void {
		this.request();
		this.ageTimer = setInterval(() => this.renderAll(), 1000);
	}

	protected OnRestart(): void {
		this.request();
		if (!this.ageTimer) this.ageTimer = setInterval(() => this.renderAll(), 1000);
	}

	OnPause(): void {
		if (this.ageTimer) clearInterval(this.ageTimer);
		this.ageTimer = null;
	}

	private request() {
		this.appManagement.SendFrame(hoymiles.NAMESPACE_ID, hoymiles.RequestLiveData.encode({}, 0));
	}

	OnMessage(namespaceId: number, messageTypeId: number, view: DataView): void {
		if (namespaceId != hoymiles.NAMESPACE_ID) return;
		switch (messageTypeId) {
			case hoymiles.ResponseLiveData.TYPE_ID:
				this.data = hoymiles.ResponseLiveData.decode(view, 0);
				break;
			case hoymiles.NotifyLiveData.TYPE_ID:
				this.data = hoymiles.NotifyLiveData.decode(view, 0);
				break;
			default:
				return;
		}
		this.receivedAt = Date.now();
		this.renderAll();
	}

	private renderAll() {
		if (this.section.value) render(this.LiveTemplate(), this.section.value);
	}

	public Template = () => html`
		<style>
			.pv-tiles { display: grid; grid-template-columns: repeat(auto-fill, minmax(11rem, 1fr)); gap: 0.75rem; }
			.pv-tile { border: 1px solid currentColor; border-radius: 6px; padding: 0.6rem 0.8rem; opacity: 0.95; }
			.pv-tile .v { font-size: 1.8rem; font-variant-numeric: tabular-nums; }
			.pv-tile .l { font-size: 0.8rem; opacity: 0.75; }
			.pv-state { margin: 0.5rem 0 1rem; }
		</style>
		<div class="buttons"><button class="withsvg" @click=${() => this.request()}>⟳ Aktualisieren</button></div>
		<section ${ref(this.section)}>${this.LiveTemplate()}</section>
	`;

	private LiveTemplate = () => {
		const d = this.data;
		if (!d) return html`<p>Noch keine Daten vom Wechselrichter. Die Station fragt ihn alle paar Sekunden ab.</p>`;
		const ageS = Math.round((d.dataAgeMs + (Date.now() - this.receivedAt)) / 1000);
		const state = !d.reachable ? `nicht erreichbar, letzte Daten vor ${ageS} s` : d.producing ? "speist ein" : "erreichbar, speist nicht ein";
		return html`
			<p class="pv-state">Wechselrichter: <b>${state}</b></p>
			<div class="pv-tiles">
				<div class="pv-tile"><div class="v">${fmt(d.ac.pac)} W</div><div class="l">Leistung AC</div></div>
				<div class="pv-tile"><div class="v">${fmt(d.totals.yieldDay)} Wh</div><div class="l">Ertrag heute</div></div>
				<div class="pv-tile"><div class="v">${fmt(d.totals.yieldTotal, 1)} kWh</div><div class="l">Ertrag gesamt</div></div>
				<div class="pv-tile"><div class="v">${fmt(d.totals.temperatureC, 1)} °C</div><div class="l">Temperatur</div></div>
				<div class="pv-tile"><div class="v">${fmt(d.ac.uac, 1)} V</div><div class="l">Netz · ${fmt(d.ac.frequency, 2)} Hz</div></div>
				<div class="pv-tile"><div class="v">${fmt(d.totals.efficiencyPct, 1)} %</div><div class="l">Wirkungsgrad</div></div>
			</div>
			<h1>Module</h1>
			<table class="autowidth">
				<thead><tr><th>Eingang</th><th>Leistung</th><th>Spannung</th><th>Strom</th><th>heute</th><th>gesamt</th></tr></thead>
				<tbody>
					${d.dc.map((c, i) => html`<tr><td>${i + 1}</td><td>${fmt(c.pdc)} W</td><td>${fmt(c.udc, 1)} V</td><td>${fmt(c.idc, 2)} A</td><td>${fmt(c.yieldDay)} Wh</td><td>${fmt(c.yieldTotal, 1)} kWh</td></tr>`)}
				</tbody>
			</table>`;
	};
}
