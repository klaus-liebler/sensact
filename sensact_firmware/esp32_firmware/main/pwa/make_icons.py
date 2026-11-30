"""Sensact-Logo: SVG (Browser-Tab) und PNG-Icons (installierbare mobile Bedienung) erzeugen.

    python -I main/pwa/make_icons.py

Ein zweifarbiges "S" aus zwei Boegen: oben cyan = sense (Taster, Sensoren), unten warm = act
(Licht, Rolllaeden), auf dem dunklen Grund der mobilen Seite (#070f1c, web/mobile/mobile_app.ts).
Die Geometrie steht nur hier; daraus entstehen

  logo.svg                 abgerundetes Quadrat, Favicon (web/index.html bettet es als data:-URL ein)
  sensact-192.png/-512.png abgerundetes Quadrat mit transparenten Ecken (Manifest purpose "any")
  sensact-maskable-512.png randlos, Motiv in der sicheren Zone (Manifest purpose "maskable")

Die PNGs bettet die Firmware ein (main/CMakeLists.txt, main/pwa/pwa_routes.hh).
"""
import math
from pathlib import Path

from PIL import Image, ImageDraw

BG = (7, 15, 28)          # #070f1c
SENSE = (56, 189, 248)    # #38bdf8
ACT = (255, 196, 92)      # #ffc45c
SS = 4                    # Supersampling

# Geometrie in Einheiten des Quadrats (0..1), y nach unten (wie SVG und PIL)
R = 0.15                  # Radius beider Boegen
C_UP = (0.5, 0.5 - R)     # die Boegen beruehren sich in der Mitte (0.5, 0.5)
C_DN = (0.5, 0.5 + R)
W = 0.105                 # Strichstaerke
OPEN = 30                 # Oeffnung der Enden in Grad (S-Form)
CORNER = 0.22             # Eckradius des abgerundeten Quadrats


def pt(c, deg):
    a = math.radians(deg)
    return (c[0] + R * math.cos(a), c[1] + R * math.sin(a))


# Winkel im Uhrzeigersinn ab 3 Uhr (PIL-Konvention). Oberer Bogen: vom Ende oben rechts gegen den
# Uhrzeigersinn ueber oben und links bis zur Mitte unten (90 Grad). Unterer Bogen: von der Mitte oben
# (270 Grad) im Uhrzeigersinn ueber rechts und unten bis unten links.
UP_START, UP_END = 90, 360 - OPEN          # PIL zeichnet im Uhrzeigersinn von start nach end
DN_START, DN_END = 270, 180 - OPEN


def svg() -> str:
    k = 64  # viewBox 0..64
    f = lambda p: f"{p[0] * k:.2f} {p[1] * k:.2f}"
    up_a, up_b = pt(C_UP, UP_END), pt(C_UP, UP_START)    # Ende oben rechts -> Mitte
    dn_a, dn_b = pt(C_DN, DN_START), pt(C_DN, DN_END)    # Mitte -> Ende unten links
    r, w = R * k, W * k
    rgb = lambda c: "#%02x%02x%02x" % c
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {k} {k}">'
        f'<rect width="{k}" height="{k}" rx="{CORNER * k:.2f}" fill="{rgb(BG)}"/>'
        f'<g fill="none" stroke-width="{w:.2f}" stroke-linecap="round">'
        f'<path d="M{f(up_a)}A{r:.2f} {r:.2f} 0 1 0 {f(up_b)}" stroke="{rgb(SENSE)}"/>'
        f'<path d="M{f(dn_a)}A{r:.2f} {r:.2f} 0 1 1 {f(dn_b)}" stroke="{rgb(ACT)}"/>'
        f"</g></svg>"
    )


def draw_s(d: ImageDraw.ImageDraw, s: int, scale: float):
    """Das S, um die Mitte auf `scale` skaliert."""
    def tr(p):
        return ((0.5 + (p[0] - 0.5) * scale) * s, (0.5 + (p[1] - 0.5) * scale) * s)
    w = W * scale * s
    for c, a0, a1, col in ((C_UP, UP_START, UP_END, SENSE), (C_DN, DN_START, DN_END, ACT)):
        cx, cy = tr(c)
        r = R * scale * s
        d.arc((cx - r - w / 2, cy - r - w / 2, cx + r + w / 2, cy + r + w / 2), a0, a1, fill=col, width=round(w))
        for a in (a0, a1):  # runde Enden
            ex, ey = tr(pt(c, a))
            d.ellipse((ex - w / 2, ey - w / 2, ex + w / 2, ey + w / 2), fill=col)


def png(size: int, maskable: bool) -> Image.Image:
    s = size * SS
    if maskable:
        img = Image.new("RGB", (s, s), BG)
        draw_s(ImageDraw.Draw(img), s, 0.9)  # sichere Zone: Kreis mit 80 % Durchmesser
    else:
        img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle((0, 0, s - 1, s - 1), radius=CORNER * s, fill=BG)
        draw_s(d, s, 1.0)
    return img.resize((size, size), Image.LANCZOS)


if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    (here / "logo.svg").write_text(svg(), encoding="utf-8")
    png(192, False).save(here / "sensact-192.png", optimize=True)
    png(512, False).save(here / "sensact-512.png", optimize=True)
    png(512, True).save(here / "sensact-maskable-512.png", optimize=True)
    for n in ("logo.svg", "sensact-192.png", "sensact-512.png", "sensact-maskable-512.png"):
        print(here / n)
