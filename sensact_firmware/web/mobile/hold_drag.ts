// Geste der runden Bedienknöpfe: kurz antippen = Klick; gedrückt halten (HOLD_MS) und dann hoch/runter
// ziehen = Wert einstellen (Dimmer: Helligkeit, Rollladen: Öffnung).
//
// Warum erst halten und nicht sofort ziehen: Die Knöpfe füllen die ganze Seite. Würde jede senkrechte
// Bewegung auf einem Knopf dimmen, könnte man die Seite nicht mehr scrollen und nicht mehr zum nächsten
// Stockwerk wischen. Bewegt sich der Finger vor Ablauf der Haltezeit, gehört die Geste dem Browser
// (Scrollen/Wischen); ist die Haltezeit um, gehört sie dem Knopf, und touchmove wird blockiert, damit der
// Browser nicht nachträglich doch noch scrollt.
//
// Der Wert ändert sich relativ zur Startposition des Fingers (kein Sprung beim Ansetzen); RANGE_PX
// Fingerweg entsprechen dem vollen Bereich 0..1. Reicht der Platz bis zum Bildrand dafür nicht (Knopf
// ganz unten, Lampe hell: nach unten ist kaum Weg bis "aus"), wird die Übersetzung in dieser Richtung
// feiner: der restliche Wertebereich verteilt sich auf den vorhandenen Weg bis EDGE_PX vor dem Rand,
// mindestens aber MIN_TRAVEL_PX.

export const HOLD_MS = 280;
const SLOP_PX = 10;
export const RANGE_PX = 220;
const EDGE_PX = 8;
const MIN_TRAVEL_PX = 48;

/** Fingerweg (px) für den Bereich vom Startwert bis 1 (nach oben) und bis 0 (nach unten). */
function travel(startValue: number, startY: number): { up: number; down: number } {
	const fit = (ideal: number, room: number) => Math.max(1, Math.min(ideal, Math.max(MIN_TRAVEL_PX, room)));
	return {
		up: fit((1 - startValue) * RANGE_PX, startY - EDGE_PX),
		down: fit(startValue * RANGE_PX, window.innerHeight - EDGE_PX - startY),
	};
}

export interface HoldDragHandlers {
	/** kurzer Tipp (auch Enter/Leertaste) */
	tap(): void;
	/** Haltezeit um: liefert den aktuellen Wert 0..1, ab dem gezogen wird; x/y = Finger (clientX/Y) */
	holdStart(x: number, y: number): number;
	/** Wert während des Ziehens, 0..1 */
	drag(value: number): void;
	/** Finger losgelassen (oder Geste abgebrochen), letzter Wert */
	release(value: number): void;
	/** gedrückt, Haltezeit läuft (für die Rückmeldung am Knopf) */
	arming?(on: boolean): void;
}

type Phase = "idle" | "pending" | "dragging";

export function attachHoldDrag(el: HTMLElement, h: HoldDragHandlers): () => void {
	let phase: Phase = "idle";
	let pointerId = -1;
	let startX = 0;
	let startY = 0;
	let startValue = 0;
	let way = { up: RANGE_PX, down: RANGE_PX };
	let value = 0;
	let timer = -1;
	// nach Halten oder Bewegen keinen Klick mehr auslösen (der Browser schickt ihn trotzdem)
	let suppressClick = false;

	const clearTimer = () => {
		if (timer >= 0) clearTimeout(timer);
		timer = -1;
	};

	// Bewegen/Loslassen werden am Fenster verfolgt, nicht am Knopf: Chrome nimmt dem Knopf die (implizite
	// wie die mit setPointerCapture gesetzte) Zeigererfassung wieder weg, sobald sich der Finger während
	// der Haltezeit auch nur ein paar Pixel bewegt hat -- die Geste brach dann mit lostpointercapture ab.
	const toIdle = () => {
		clearTimer();
		if (phase === "pending") h.arming?.(false);
		if (phase !== "idle") {
			window.removeEventListener("pointermove", onMove, true);
			window.removeEventListener("pointerup", onUp, true);
			window.removeEventListener("pointercancel", onCancel, true);
		}
		phase = "idle";
		pointerId = -1;
	};

	const onDown = (e: PointerEvent) => {
		if (e.button !== 0 || phase !== "idle") return;
		phase = "pending";
		pointerId = e.pointerId;
		startX = e.clientX;
		startY = e.clientY;
		suppressClick = false;
		window.addEventListener("pointermove", onMove, true);
		window.addEventListener("pointerup", onUp, true);
		window.addEventListener("pointercancel", onCancel, true);
		h.arming?.(true);
		timer = window.setTimeout(() => {
			timer = -1;
			if (phase !== "pending") return;
			h.arming?.(false);
			phase = "dragging";
			suppressClick = true;
			startValue = value = h.holdStart(startX, startY);
			way = travel(startValue, startY);
			navigator.vibrate?.(12);
		}, HOLD_MS);
	};

	function onMove(e: PointerEvent) {
		if (e.pointerId !== pointerId) return;
		if (phase === "pending") {
			if (Math.hypot(e.clientX - startX, e.clientY - startY) > SLOP_PX) {
				// Scrollen oder Wischen: die Geste gehört dem Browser
				suppressClick = true;
				toIdle();
			}
		} else if (phase === "dragging") {
			const dy = startY - e.clientY; // > 0: nach oben
			const v = dy >= 0 ? startValue + (dy / way.up) * (1 - startValue) : startValue + (dy / way.down) * startValue;
			value = Math.max(0, Math.min(1, v));
			h.drag(value);
		}
	}

	function onUp(e: PointerEvent) {
		if (e.pointerId !== pointerId) return;
		if (phase === "dragging") h.release(value);
		toIdle();
	}

	function onCancel(e: PointerEvent) {
		if (e.pointerId !== pointerId) return;
		suppressClick = true;
		if (phase === "dragging") h.release(value);
		toIdle();
	}

	// Muss nicht-passiv sein: nur so lässt sich das Scrollen des Browsers verhindern. touchmove geht
	// immer an das Element, auf dem der Finger aufgesetzt hat, also an diesen Knopf.
	// Auch während der Haltezeit blockieren, solange der Finger nahe am Startpunkt bleibt: Ein ruhig
	// gehaltener Finger zittert immer ein paar Pixel. Bleibt das erste touchmove unblockiert, beginnt der
	// Browser zu scrollen und schickt danach nur noch nicht abbrechbare touchmove -- dann scrollt nach
	// Ablauf der Haltezeit die Seite, statt dass sich der Regler bewegt. Wandert der Finger weiter als
	// SLOP_PX, gehört die Geste dem Browser (Scrollen, Stockwerk wechseln).
	const onTouchMove = (e: TouchEvent) => {
		if (!e.cancelable || phase === "idle") return;
		if (phase === "pending") {
			const t = e.touches.length === 1 ? e.touches[0] : null;
			if (!t || Math.hypot(t.clientX - startX, t.clientY - startY) > SLOP_PX) return;
		}
		e.preventDefault();
	};

	const onClick = (e: MouseEvent) => {
		if (suppressClick) {
			suppressClick = false;
			e.preventDefault();
			e.stopPropagation();
			return;
		}
		h.tap();
	};

	const onContextMenu = (e: Event) => e.preventDefault();

	el.addEventListener("pointerdown", onDown);
	el.addEventListener("touchmove", onTouchMove, { passive: false });
	el.addEventListener("click", onClick);
	el.addEventListener("contextmenu", onContextMenu);
	return () => {
		toIdle();
		el.removeEventListener("pointerdown", onDown);
		el.removeEventListener("touchmove", onTouchMove);
		el.removeEventListener("click", onClick);
		el.removeEventListener("contextmenu", onContextMenu);
	};
}
