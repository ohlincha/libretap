"""Drawings shared by the line-probe guides (link_probe.py): the DB-9 pass-through tap and breadboard parts."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from common import (RIBBON, arrow_marker, box, db9, line, page, pico, pico_pin_xy, svg, text, wire)  # noqa: E402

C = {p: RIBBON[p][1] for p in range(1, 10)}
CH_ROWS = [4, 5, 6, 7, 9]                      # Pico pins (= breadboard rows) of CH1..CH5
DIV_ROWS = [25 + 2 * k for k in range(5)]       # divider rows for CH1..CH5
UNUSED_ROWS = [10, 11, 12]                      # CH6..CH8: tied to GND
PIN_OF = [1, 2, 5, 8, 9]                        # DB-9 pin on CH1..CH5 (an example)
BANDS = {"1k": ["#7b4a2a", "#222222", "#d32f2f"], "1k8": ["#7b4a2a", "#9a9a9a", "#d32f2f"]}


# ------------------------------------------------------------------ drawings: the tap

def fig_overview():
    o = [arrow_marker()]
    o.append(box(10, 30, 200, 90, "Computer", "interface card"))
    o.append('<rect x="250" y="45" width="64" height="60" rx="8" fill="#5c6670"/>' + text(282, 82, "M", 22, weight="bold", fill="#fff"))
    o.append('<rect x="420" y="45" width="64" height="60" rx="8" fill="#5c6670"/>' + text(452, 82, "F", 22, weight="bold", fill="#fff"))
    o.append(line(210, 75, 250, 75, width=4))
    for i in range(9):
        o.append(f'<line x1="314" y1="{58 + i * 4}" x2="420" y2="{58 + i * 4}" stroke="{C[i + 1]}" stroke-width="3"/>')
    o.append('<path d="M 484 75 L 760 75" stroke="#444" stroke-width="8"/>')
    o.append(text(622, 62, "instrument cable (unchanged)", size=16))
    o.append(box(760, 30, 230, 90, "Instrument"))
    o.append(text(367, 24, "the tap: 9 short wires", size=15))
    o.append(text(367, 140, "(if the genders are the other way round,", size=13, fill="#555"))
    o.append(text(367, 156, "turn the tap round: it works both ways)", size=13, fill="#555"))
    for i in range(9):
        x = 430 + i * 6
        o.append(wire(f"M {x} 105 C {x} 200, {300 + i * 8} 190, {300 + i * 8} 250", C[i + 1], 3))
    o.append(text(560, 200, "9 test leads, one per pin", size=15, anchor="start"))
    o.append('<rect x="230" y="250" width="230" height="110" rx="8" fill="#f4f1e6" stroke="#8a7d50" stroke-width="1.6"/>')
    o.append(text(345, 285, "breadboard", size=17, weight="bold"))
    o.append(text(345, 308, "8 dividers + Pico H", size=15))
    o.append(line(460, 305, 600, 305, width=3))
    o.append(text(530, 295, "USB", size=14))
    o.append(box(600, 260, 250, 90, "Laptop on battery", "LogicAnalyzer program"))
    return svg(1000, 375, "".join(o))


def fig_pinviews():
    o = []
    g1, _ = db9(250, 140, 2.1, "female", "FEMALE, from the cups", colours=C)
    g2, _ = db9(750, 140, 2.1, "male", "MALE, from the cups", colours=C)
    o += [g1, g2]
    o.append(text(250, 248, "wide row on top: pin 1 is top LEFT", size=16, fill="#444"))
    o.append(text(750, 248, "wide row on top: pin 1 is top RIGHT", size=16, fill="#444"))
    for i, p in enumerate(range(1, 10)):
        x = 40 + i * 104
        o.append(f'<rect x="{x}" y="278" width="20" height="13" fill="{C[p]}" stroke="#555"/>')
        o.append(text(x + 25, 290, f"{p} {RIBBON[p][0]}", size=15, anchor="start"))
    o.append(text(500, 322, "Colour code: ribbon core n goes to pin n (brown 1, red 2 … white 9). Tear off the black core.", size=15.5, fill="#333"))
    return svg(1000, 335, "".join(o))


def fig_passthrough():
    o = []
    g1, pf = db9(230, 150, 1.9, "female", "FEMALE (cups)", colours=C)
    g2, pm = db9(770, 150, 1.9, "male", "MALE (cups)", colours=C)
    for p in range(1, 10):
        x1, y1 = pf[p]
        x2, y2 = pm[p]
        yy = 270 + p * 13
        o.append(wire(f"M {x1} {y1} C {x1} {yy}, 380 {yy}, 500 {yy} S {x2} {yy}, {x2} {y2}", C[p], 4.2))
    o += [g1, g2]
    o.append(text(500, 420, "Pin n to pin n: 1→1, 2→2 … 9→9, each wire 8 cm (keep them short).", size=18, weight="bold"))
    o.append(text(500, 444, "The positions differ between the two connectors (mirror images): follow the numbers, not the positions.", size=15.5, fill="#444"))
    return svg(1000, 458, "".join(o))


def fig_leads():
    o = []
    g, pf = db9(500, 185, 2.4, "female", None, colours=C, highlight=tuple(range(1, 10)))
    o.append(text(500, 20, "FEMALE (cups): every cup holds TWO wires of the same colour", size=17, weight="bold"))
    o.append(g)
    for p in range(1, 10):
        x, y = pf[p]
        o.append(wire(f"M {x} {y} L {x} {y - 70 if y < 185 else y - 120}", C[p], 4))      # to the male connector
    o.append(text(500, 44, "↑ pass-through wires (8 cm) to the MALE connector (Figure 3)", size=15, fill="#444"))
    for i, p in enumerate(range(1, 10)):
        x, y = pf[p]
        xe = 120 + i * 95
        o.append(wire(f"M {x} {y} C {x} {y + 90}, {xe} 320, {xe} 400", C[p], 4))
        o.append(f'<rect x="{xe - 22}" y="404" width="44" height="26" rx="3" fill="#f4e6b0" stroke="#8a7d50"/>')
        o.append(text(xe, 423, f"{p}", size=16, weight="bold"))
    o.append(text(500, 458, "↓ test leads, 25 cm, each with a masking-tape flag showing its pin number", size=15.5, fill="#444"))
    o.append(text(500, 482, "The MALE connector gets only the pass-through wires.", size=16, weight="bold"))
    return svg(1000, 495, "".join(o))


def fig_cup():
    o = []

    def cup(x, y, n_wires, filled=False, sleeve=False, label="", twisted=False):
        r = [f'<path d="M {x - 14} {y - 40} L {x - 14} {y + 10} Q {x} {y + 26} {x + 14} {y + 10} L {x + 14} {y - 40}" '
             f'fill="#e0c46a" stroke="#8a6d1f" stroke-width="2"/>',
             f'<rect x="{x - 6}" y="{y + 18}" width="12" height="40" fill="#c9a648" stroke="#8a6d1f"/>']
        if n_wires == 2:
            if twisted:
                r.append(wire(f"M {x - 30} {y - 120} Q {x - 4} {y - 60} {x - 2} {y - 4}", C[3], 5))
                r.append(wire(f"M {x + 30} {y - 120} Q {x + 4} {y - 60} {x + 2} {y - 4}", C[3], 5))
                r.append(f'<path d="M {x - 6} {y - 50} L {x + 6} {y - 40} M {x - 6} {y - 35} L {x + 6} {y - 25}" stroke="#555" stroke-width="2"/>')
            else:
                r.append(wire(f"M {x - 40} {y - 120} L {x - 40} {y - 40}", C[3], 5))
                r.append(wire(f"M {x + 40} {y - 120} L {x + 40} {y - 40}", C[3], 5))
        else:
            r.append(wire(f"M {x} {y - 120} L {x} {y - 4}", C[3], 5))
        if filled:
            r.append(f'<path d="M {x - 14} {y - 36} Q {x} {y - 46} {x + 14} {y - 36} L {x + 14} {y + 8} Q {x} {y + 22} {x - 14} {y + 8} Z" '
                     f'fill="#c8cdd2" stroke="#7d848a" stroke-width="1.5" opacity="0.92"/>')
        if sleeve:
            r.append(f'<rect x="{x - 18}" y="{y - 62}" width="36" height="78" rx="5" fill="#2b2b2b" opacity="0.85"/>')
        for i, t in enumerate(label.split("|")):
            r.append(text(x, y + 82 + i * 18, t, size=15))
        return "".join(r)
    o.append(cup(80, 150, 0, label="1 Tin|the cup"))
    o.append(f'<path d="M 50 30 L 110 100" stroke="#777" stroke-width="10" stroke-linecap="round"/>')
    o.append(cup(270, 150, 2, label="2 Two wires,|same colour"))
    o.append(cup(470, 150, 2, twisted=True, label="3 Twist, tin,|push in"))
    o.append(cup(660, 150, 2, twisted=True, filled=True, label="4 Heat 2–3 s|solder flows"))
    o.append(cup(860, 150, 2, twisted=True, filled=True, sleeve=True, label="5 Heat-shrink|over, shrink"))
    o.append(text(500, 280, "Heat-shrink goes on the wires BEFORE soldering. MALE connector: the same, one wire per cup.", size=15.5, fill="#444"))
    return svg(1000, 292, "".join(o))


def fig_meter():
    o = []
    o.append('<rect x="30" y="30" width="150" height="210" rx="14" fill="#f2c618" stroke="#7a5c00" stroke-width="2"/>')
    o.append('<rect x="50" y="50" width="110" height="55" rx="4" fill="#cfe3c8" stroke="#555"/>')
    o.append(text(105, 85, "0.0 Ω", size=20, weight="bold"))
    o.append('<circle cx="105" cy="160" r="34" fill="#333"/>')
    o.append('<path d="M 105 160 L 130 140" stroke="#fff" stroke-width="5"/>')
    o.append(text(145, 135, "•))", size=18, anchor="start", weight="bold"))
    o.append(text(105, 225, "continuity (beep)", size=15))
    g1, pf = db9(400, 140, 1.0, "female", "FEMALE (cups)", colours=C)
    g2, pm = db9(660, 140, 1.0, "male", "MALE (cups)", colours=C)
    o += [g1, g2]
    o.append(wire("M 80 240 C 80 300 300 300 " + f"{pf[3][0]} {pf[3][1] + 8}", "#d32f2f", 3))
    o.append(wire("M 130 240 C 130 330 560 330 " + f"{pm[3][0]} {pm[3][1] + 8}", "#222222", 3))
    o.append(wire(f"M {pf[3][0] + 4} {pf[3][1]} C {pf[3][0] + 30} 250, 820 260, 840 220", C[3], 3))
    o.append('<rect x="820" y="200" width="44" height="24" rx="3" fill="#f4e6b0" stroke="#8a7d50"/>' + text(842, 217, "3", 14, weight="bold"))
    o.append(text(560, 40, "Example: female 3 ↔ male 3 beeps; female 3 ↔ lead 3 beeps.", size=16, weight="bold"))
    o.append(text(560, 300, "Then: pin 3 ↔ every other pin: silence.", size=16, fill="#444"))
    return svg(1000, 345, "".join(o))


# ------------------------------------------------------------------ drawings: the breadboard

P = 20                       # hole pitch (svg units)
COLX = {"a": 0, "b": 1, "c": 2, "d": 3, "e": 4, "f": 7, "g": 8, "h": 9, "i": 10, "j": 11}
BX, BY = 120, 60             # board origin: hole a1


def hole(col, row):
    return BX + COLX[col] * P, BY + (row - 1) * P


def rail_x():
    return BX - 2.2 * P


def resistor(x1, y1, x2, y2, kind):
    """Leads from hole to hole, body with colour bands in the middle."""
    out = [f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="#888" stroke-width="2.4"/>']
    mx, my = (x1 + x2) / 2, (y1 + y2) / 2
    horiz = abs(x2 - x1) >= abs(y2 - y1)
    L, W = 30, 11
    if horiz:
        out.append(f'<rect x="{mx - L / 2}" y="{my - W / 2}" width="{L}" height="{W}" rx="4" fill="#e9d7b0" stroke="#8a6d1f"/>')
        for i, c in enumerate(BANDS[kind] + ["#c9a648"]):
            bx = mx - L / 2 + 5 + i * 6.5
            out.append(f'<rect x="{bx}" y="{my - W / 2}" width="3.4" height="{W}" fill="{c}"/>')
    else:
        out.append(f'<rect x="{mx - W / 2}" y="{my - L / 2}" width="{W}" height="{L}" rx="4" fill="#e9d7b0" stroke="#8a6d1f"/>')
        for i, c in enumerate(BANDS[kind] + ["#c9a648"]):
            by = my - L / 2 + 5 + i * 6.5
            out.append(f'<rect x="{mx - W / 2}" y="{by}" width="{W}" height="3.4" fill="{c}"/>')
    for (x, y) in ((x1, y1), (x2, y2)):
        out.append(f'<circle cx="{x}" cy="{y}" r="3.2" fill="#555"/>')
    return "".join(out)


def jumper(points, colour, width=3.2):
    d = "M " + " L ".join(f"{x} {y}" for x, y in points)
    out = f'<path d="{d}" stroke="{colour}" stroke-width="{width}" fill="none" stroke-linejoin="round" stroke-linecap="round"/>'
    for x, y in (points[0], points[-1]):
        out += f'<circle cx="{x}" cy="{y}" r="4" fill="{colour}" stroke="#222" stroke-width="1"/>'
    return out


def board(rows, with_pico=True, with_parts=True, test_wire=False):
    o = []
    W = (11 + 1) * P
    o.append(f'<rect x="{BX - 3.2 * P}" y="{BY - 1.6 * P}" width="{W + 4.4 * P}" height="{(rows + 1.2) * P}" rx="8" fill="#f7f5ee" stroke="#b8b1a0"/>')
    rx = rail_x()
    o.append(f'<line x1="{rx}" y1="{BY - 0.6 * P}" x2="{rx}" y2="{BY + (rows - 0.4) * P}" stroke="#1f6fd1" stroke-width="2" stroke-dasharray="3 3"/>')
    o.append(text(rx, BY - 1.0 * P, "GND rail", size=11, fill="#1f6fd1", weight="bold"))
    for r in range(1, rows + 1):
        for c in COLX:
            x, y = hole(c, r)
            o.append(f'<rect x="{x - 3}" y="{y - 3}" width="6" height="6" fill="#bdb7a8"/>')
        o.append(f'<rect x="{rx - 3}" y="{BY + (r - 1) * P - 3}" width="6" height="6" fill="#8fb0e0"/>')
        if r % 5 == 0 or r == 1:
            o.append(text(BX - 1.0 * P, BY + (r - 1) * P + 4, str(r), size=10, fill="#888"))
    for c in COLX:
        x, _ = hole(c, 1)
        o.append(text(x, BY - 1.0 * P, c, size=11, fill="#888"))
    if with_pico:
        xl, _ = hole("b", 1)
        xr, _ = hole("g", 1)
        o.append(f'<rect x="{xl - 0.63 * P}" y="{BY - 0.7 * P}" width="{xr - xl + 1.26 * P}" height="{20.4 * P}" rx="6" fill="#1f7a4d" stroke="#0f4a2d" stroke-width="2" opacity="0.93"/>')
        cx = (xl + xr) / 2
        o.append(f'<rect x="{cx - 22}" y="{BY - 1.25 * P}" width="44" height="20" rx="3" fill="#c7ccd1" stroke="#6b7177"/>')
        o.append(text(cx, BY + 9.5 * P, "Pico H", size=16, fill="#fff", weight="bold"))
        o.append(text(cx, BY + 10.6 * P, "USB at the top", size=11, fill="#fff"))
        names_l = {1: "GP0", 2: "GP1", 3: "GND", 4: "CH1", 5: "CH2", 6: "CH3", 7: "CH4", 8: "GND", 9: "CH5", 10: "CH6", 11: "CH7", 12: "CH8"}
        names_r = {1: "VBUS 5V", 3: "GND", 5: "3V3"}
        for r in range(1, 21):
            for c in ("b", "g"):
                x, y = hole(c, r)
                o.append(f'<circle cx="{x}" cy="{y}" r="5.5" fill="#f3d36b" stroke="#7a5c00"/>')
            if r in names_l:
                x, y = hole("b", r)
                o.append(text(x + 9, y + 4, names_l[r], size=9.5, anchor="start", fill="#ffd9d9" if names_l[r].startswith("CH") else "#fff", weight="bold"))
            if r in names_r:
                x, y = hole("g", r)
                o.append(text(x - 9, y + 4, names_r[r], size=9.5, anchor="end", fill="#fff", weight="bold"))
    if with_parts:
        o.append(jumper([hole("a", 1), (hole("a", 1)[0] - 9, hole("a", 1)[1] + 10), hole("a", 2)], "#f08c00"))
        o.append(jumper([hole("a", 3), (rx, hole("a", 3)[1])], "#222222"))
        for k, (prow, r) in enumerate(zip(CH_ROWS, DIV_ROWS)):
            (xe, y), (xf, _) = hole("e", r), hole("f", r)
            o.append(resistor(xe, y, xf, y, "1k"))
            xa, _ = hole("a", r)
            o.append(resistor(xa, y, rx, y, "1k8"))
            xc, _ = hole("c", r)
            xa2, ya2 = hole("a", prow)
            o.append(f'<circle cx="{xc}" cy="{y}" r="5" fill="#d32f2f" stroke="#222"/>')
            o.append(f'<rect x="{xc + 6}" y="{y - 17}" width="34" height="13" rx="3" fill="#fff" stroke="#d32f2f"/>')
            o.append(text(xc + 23, y - 7, f"→a{prow}", size=9.5, fill="#d32f2f", weight="bold"))
            o.append(f'<circle cx="{xa2}" cy="{ya2}" r="5" fill="#d32f2f" stroke="#222"/>')
            xj, _ = hole("j", r)
            o.append(f'<circle cx="{xj}" cy="{y}" r="6" fill="none" stroke="#1f6fd1" stroke-width="2.5"/>')
            o.append(text(xj + 12, y + 4, f"CH{k + 1}: lead {PIN_OF[k]} in j{r}", size=10.5, anchor="start", fill="#1f6fd1"))
        for r in UNUSED_ROWS:
            xa, ya = hole("a", r)
            o.append(jumper([(xa, ya), (rx, ya)], "#222222"))
        yg = BY + (DIV_ROWS[-1] + 2) * P
        o.append(f'<circle cx="{rx}" cy="{yg}" r="6" fill="none" stroke="#1f6fd1" stroke-width="2.5"/>')
        o.append(f'<rect x="{rx + 10}" y="{yg - 9}" width="232" height="17" rx="3" fill="#fff" stroke="#1f6fd1"/>')
        o.append(text(rx + 16, yg + 4, "leads 3 and 4 (ground) into the GND rail", size=10.5, anchor="start", fill="#1f6fd1"))
    if test_wire:
        xh1, yh1 = hole("h", 1)
        xj, yj = hole("j", 25)
        o.append(jumper([(xh1, yh1), (xh1 + 1.6 * P, yh1), (xh1 + 1.6 * P, yj), (xj, yj)], "#7b3fb0"))
    return o


def fig_board():
    o = board(36)
    h = BY + 37 * P
    o.append(text(BX + 5 * P, h + 4, "orange: wire a1–a2 · black: a3, a10, a11, a12 → GND rail", size=11.5, fill="#333"))
    o.append(text(BX + 5 * P, h + 20, "red dots: a wire from c(row) to the a hole named in its label", size=11.5, fill="#d32f2f"))
    return svg(BX + 19 * P, h + 30, "".join(o))


def fig_row():
    """Close-up of one channel (CH1, row 25) with labels."""
    s = []
    x0, y0 = 70, 70
    p = 46
    cols = {"GND": -2.2, "a": 0, "b": 1, "c": 2, "d": 3, "e": 4, "f": 7, "g": 8, "h": 9, "i": 10, "j": 11}
    def hx(c):
        return x0 + (cols[c] + 2.2) * p
    y = y0 + 60
    s.append(f'<rect x="{x0 - 20}" y="{y0}" width="{13.6 * p + 40}" height="130" rx="8" fill="#f7f5ee" stroke="#b8b1a0"/>')
    for c in cols:
        s.append(f'<rect x="{hx(c) - 5}" y="{y - 5}" width="10" height="10" fill="{"#8fb0e0" if c == "GND" else "#bdb7a8"}"/>')
        s.append(text(hx(c), y0 + 22, c, size=15, fill="#1f6fd1" if c == "GND" else "#777", weight="bold"))
    s.append(f'<rect x="{hx("a") - 12}" y="{y - 16}" width="{hx("e") - hx("a") + 24}" height="32" rx="6" fill="none" stroke="#2f6f6a" stroke-dasharray="4 3"/>')
    s.append(f'<rect x="{hx("f") - 12}" y="{y - 16}" width="{hx("j") - hx("f") + 24}" height="32" rx="6" fill="none" stroke="#2f6f6a" stroke-dasharray="4 3"/>')
    s.append(text((hx("a") + hx("e")) / 2, y0 + 120, "a–e of row 25 are joined inside the board", size=13, fill="#2f6f6a"))
    s.append(text((hx("f") + hx("j")) / 2, y0 + 120, "f–j of row 25 are joined", size=13, fill="#2f6f6a"))
    # resistors (bigger)
    def big_res(xa, xb, kind, label):
        r = [f'<line x1="{xa}" y1="{y}" x2="{xb}" y2="{y}" stroke="#888" stroke-width="3"/>']
        mx = (xa + xb) / 2
        r.append(f'<rect x="{mx - 34}" y="{y - 11}" width="68" height="22" rx="7" fill="#e9d7b0" stroke="#8a6d1f"/>')
        for i, c in enumerate(BANDS[kind] + ["#c9a648"]):
            r.append(f'<rect x="{mx - 24 + i * 13}" y="{y - 11}" width="7" height="22" fill="{c}"/>')
        r.append(text(mx, y - 18, label, size=13.5, weight="bold"))
        return "".join(r)
    s.append(big_res(hx("e"), hx("f"), "1k", "1 kΩ: e25 – f25"))
    s.append(big_res(hx("GND"), hx("a"), "1k8", "1.8 kΩ: a25 – rail"))
    # lead in j
    s.append(wire(f"M {hx('j')} {y} L {hx('j') + 10} {y + 120} L {hx('j') + 10} {y + 150}", C[1], 5))
    s.append(text(hx("j") - 10, y + 175, "test lead 1 (brown) into j25", size=14, anchor="end", weight="bold"))
    # wire from c to Pico
    s.append(wire(f"M {hx('c')} {y} L {hx('c')} {y - 90}", "#d32f2f", 4))
    s.append(text(hx("c") + 10, y - 76, "red wire from c25 → a4 (Pico CH1)", size=14, anchor="start", weight="bold"))
    return svg(13.6 * p + 130, y + 190, "".join(s))


def fig_divider():
    o = []
    o.append(text(20, 74, "test lead", size=15, anchor="start", fill="#1f6fd1"))
    o.append(text(20, 92, "(DB-9 pin n)", size=13, anchor="start", fill="#1f6fd1"))
    o.append(line(110, 80, 170, 80, stroke="#1f6fd1", width=2.5))
    o.append(line(170, 80, 350, 80, width=2.5))
    o.append('<rect x="210" y="68" width="100" height="24" fill="#fff" stroke="#222" stroke-width="2"/>' + text(260, 60, "1 kΩ", 15, weight="bold"))
    o.append('<circle cx="350" cy="80" r="5" fill="#222"/>')
    o.append(line(350, 80, 470, 80, width=2.5))
    o.append(text(480, 85, "Pico CH (e.g. CH1 = GP2)", size=15, anchor="start"))
    o.append(line(350, 80, 350, 220, width=2.5))
    o.append('<rect x="338" y="120" width="24" height="70" fill="#fff" stroke="#222" stroke-width="2"/>' + text(372, 160, "1.8 kΩ", 15, anchor="start", weight="bold"))
    o.append(line(325, 220, 375, 220, width=3) + line(333, 230, 367, 230, width=3) + line(342, 240, 358, 240, width=3))
    o.append(text(385, 228, "GND", size=15, anchor="start"))
    o.append(text(20, 160, "5 V in → 3.2 V to the Pico", size=15, anchor="start"))
    o.append(text(20, 182, "0 V in → 0 V", size=15, anchor="start"))
    return svg(720, 250, "".join(o))


def fig_pico():
    hl = {1: ("#f08c00", ""), 2: ("#f08c00", ""), 3: ("#222", ""), 36: ("#d32f2f", ""), 40: ("#d32f2f", "")}
    for p in CH_ROWS:
        hl[p] = ("#e0662a", "")
    for p in UNUSED_ROWS:
        hl[p] = ("#222", "")
    return svg(470, 600, pico(130, 30, 1.0, highlight=hl, label_all=True))


# ------------------------------------------------------------------ text

