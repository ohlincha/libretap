"""Line probe: one breadboard (Pico 2 H + 74LVC245 + 74HC4051) on a passive DB-9 tap. Four guides: the build, and one per
kind of analysis (voltages, logic capture, link recording). Written by make_guides.py."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import probe_parts as og  # noqa: E402
from common import RIBBON, arrow_marker, box, db9, line, page, pico, svg, text, wire  # noqa: E402

C = og.C
og.BANDS.update({"100k": ["#7b4a2a", "#222222", "#f2c618"], "10k": ["#7b4a2a", "#222222", "#f08c00"],
                 "470": ["#f2c618", "#7b3fb0", "#7b4a2a"]})
P = 20
COLX = og.COLX
LEAD = {p: 49 + p for p in range(1, 10)}                       # DB-9 pin n -> row 49+n
A_ROW = {1: 33, 2: 32, 3: 31, 4: 30, 5: 29, 6: 28, 7: 27, 8: 26}  # CHn -> 245 input An (column f, notch down)
B_ROW = {1: 32, 2: 31, 3: 30, 4: 29, 5: 28, 6: 27, 7: 26, 8: 25}  # CHn -> 245 output Bn (column e)
PICO_CH = {1: 4, 2: 5, 3: 6, 4: 7, 5: 9, 6: 10, 7: 11, 8: 12}     # CHn -> Pico pin = row (column a)
Y_HOLE = {1: "j40", 2: "j39", 3: "j38", 4: "j41", 5: "a37", 6: "a41", 7: "a38", 8: "a40"}  # pin n node -> mux Yn-1
COL = {"gnd": "#222222", "3v3": "#d32f2f", "bias": "#7b3fb0", "data": "#2e8b3d", "mux": "#1f6fd1", "trig": "#f08c00",
       "adc": "#0f8a8a"}

# chips: hole -> label
LVC = {"f34": "1 DIR", "f33": "2 A1", "f32": "3 A2", "f31": "4 A3", "f30": "5 A4", "f29": "6 A5", "f28": "7 A6",
       "f27": "8 A7", "f26": "9 A8", "f25": "10 GND", "e25": "11 B8", "e26": "12 B7", "e27": "13 B6", "e28": "14 B5",
       "e29": "15 B4", "e30": "16 B3", "e31": "17 B2", "e32": "18 B1", "e33": "19 OE", "e34": "20 VCC"}
MUX = {"e37": "1 Y4", "e38": "2 Y6", "e39": "3 Z", "e40": "4 Y7", "e41": "5 Y5", "e42": "6 E", "e43": "7 VEE",
       "e44": "8 GND", "f44": "9 S2", "f43": "10 S1", "f42": "11 S0", "f41": "12 Y3", "f40": "13 Y0", "f39": "14 Y1",
       "f38": "15 Y2", "f37": "16 VCC"}

# long wires (drawn as labelled dots at both ends): (from, to, colour)
LONG = [(f"a{B_ROW[c]}", f"a{PICO_CH[c]}", COL["data"]) for c in range(1, 9)]
LONG += [("a39", "h10", COL["adc"]), ("j42", "h17", COL["mux"]), ("j43", "h16", COL["mux"]), ("j44", "h15", COL["mux"]),
         ("c58", "h9", COL["adc"]), ("g46", "i7", COL["adc"])]
LONG += [(f"c{LEAD[p]}", Y_HOLE[p], COL["mux"]) for p in range(1, 9)]
# rail wires: (hole, rail, colour)
RAILW = [("a3", "LG", COL["gnd"]), ("j3", "RG", COL["gnd"]), ("j5", "R3", COL["3v3"]), ("j25", "RG", COL["gnd"]),
         ("a33", "LG", COL["gnd"]), ("j34", "R3", COL["3v3"]), ("j37", "R3", COL["3v3"]), ("a42", "LG", COL["gnd"]),
         ("a43", "LG", COL["gnd"]), ("a44", "LG", COL["gnd"]), ("h46", "LB", COL["bias"])]


class Board:
    def __init__(self, r0, r1, bx=170, by=70):
        self.r0, self.r1, self.bx, self.by = r0, r1, bx, by

    def vis(self, row):
        return self.r0 <= row <= self.r1

    def x(self, col):
        return self.bx + COLX[col] * P

    def y(self, row):
        return self.by + (row - self.r0) * P

    def h(self, name):
        return self.x(name[0]), self.y(int(name[1:]))

    def rail(self, r):
        return {"LG": self.bx - 2.6 * P, "LB": self.bx - 1.5 * P, "RG": self.x("j") + 1.5 * P, "R3": self.x("j") + 2.6 * P}[r]

    def width(self):
        return self.rail("R3") + 3.4 * P

    def height(self):
        return self.y(self.r1) + 2.2 * P


def draw_board(b, default_jumpers=True):
    o = []
    top, bot = b.y(b.r0) - 1.6 * P, b.y(b.r1) + 0.9 * P
    o.append(f'<rect x="{b.rail("LG") - 0.9 * P}" y="{top}" width="{b.rail("R3") - b.rail("LG") + 1.8 * P}" height="{bot - top}" rx="8" fill="#f7f5ee" stroke="#b8b1a0"/>')
    for r, lab, colr in (("LG", "GND", "#1f6fd1"), ("LB", "BIAS", COL["bias"]), ("RG", "GND", "#1f6fd1"), ("R3", "3V3", "#d32f2f")):
        x = b.rail(r)
        o.append(f'<line x1="{x}" y1="{top + 0.9 * P}" x2="{x}" y2="{bot - 0.3 * P}" stroke="{colr}" stroke-width="2" stroke-dasharray="3 3"/>')
        o.append(text(x, top + (0.0 if r in ("LG", "R3") else 0.6) * P, lab, size=10.5, fill=colr, weight="bold"))
        for row in range(b.r0, b.r1 + 1):
            o.append(f'<rect x="{x - 3}" y="{b.y(row) - 3}" width="6" height="6" fill="#c8c2d8" />')
    for row in range(b.r0, b.r1 + 1):
        for c in COLX:
            x, y = b.x(c), b.y(row)
            o.append(f'<rect x="{x - 3}" y="{y - 3}" width="6" height="6" fill="#bdb7a8"/>')
        if row % 5 == 0 or row == b.r0:
            o.append(text(b.rail("LG") - 1.3 * P, b.y(row) + 4, str(row), size=10, fill="#888"))
    for c in COLX:
        o.append(text(b.x(c), top + 0.6 * P, c, size=10.5, fill="#888"))

    # Pico 2 H, rows 1-20
    if b.vis(1):
        xl, xr = b.x("b"), b.x("g")
        y0 = b.y(1)
        o.append(f'<rect x="{xl - 0.63 * P}" y="{y0 - 0.7 * P}" width="{xr - xl + 1.26 * P}" height="{20.4 * P}" rx="6" fill="#1f7a4d" stroke="#0f4a2d" stroke-width="2" opacity="0.93"/>')
        cx = (xl + xr) / 2
        o.append(f'<rect x="{cx - 22}" y="{y0 - 1.25 * P}" width="44" height="20" rx="3" fill="#c7ccd1" stroke="#6b7177"/>')
        o.append(text(cx, b.y(14), "Pico 2 H", size=15, fill="#fff", weight="bold"))
        o.append(text(cx, b.y(15), "USB at the top", size=10.5, fill="#fff"))
        nl = {1: "GP0", 2: "GP1", 3: "GND", 4: "CH1", 5: "CH2", 6: "CH3", 7: "CH4", 8: "GND", 9: "CH5", 10: "CH6", 11: "CH7", 12: "CH8"}
        nr = {1: "VBUS 5V", 3: "GND", 5: "3V3", 7: "GP28", 9: "GP27", 10: "GP26", 15: "GP20", 16: "GP19", 17: "GP18"}
        for r in range(1, 21):
            for c in ("b", "g"):
                o.append(f'<circle cx="{b.x(c)}" cy="{b.y(r)}" r="5.5" fill="#f3d36b" stroke="#7a5c00"/>')
            if r in nl:
                o.append(text(b.x("b") + 9, b.y(r) + 4, nl[r], size=9.5, anchor="start", weight="bold",
                              fill="#c9f2c9" if nl[r].startswith("CH") else "#fff"))
            if r in nr:
                o.append(text(b.x("g") - 9, b.y(r) + 4, nr[r], size=9.5, anchor="end", weight="bold", fill="#fff"))

    def chip(pins, r_top, r_bot, notch_top, name):
        if not (b.vis(r_top) and b.vis(r_bot)):
            return
        x0, x1 = b.x("e") - 0.5 * P, b.x("f") + 0.5 * P
        y0, y1 = b.y(r_top) - 0.55 * P, b.y(r_bot) + 0.55 * P
        o.append(f'<rect x="{x0}" y="{y0}" width="{x1 - x0}" height="{y1 - y0}" rx="3" fill="#2b2b2b" stroke="#000"/>')
        ny = y0 if notch_top else y1
        o.append(f'<path d="M {(x0 + x1) / 2 - 9} {ny} A 9 9 0 0 {0 if notch_top else 1} {(x0 + x1) / 2 + 9} {ny}" fill="#f7f5ee" stroke="#000"/>')
        for hname, lab in pins.items():
            x, y = b.h(hname)
            o.append(f'<rect x="{x - 4}" y="{y - 4}" width="8" height="8" fill="#c0c0c0" stroke="#555"/>')
            left = hname[0] == "e"
            o.append(text(x + (7 if left else -7), y + 3.5, lab.split()[1], size=8, anchor="start" if left else "end", fill="#fff"))
        ty = y0 - 0.35 * P if not notch_top else y1 + 0.75 * P
        o.append(text((x0 + x1) / 2, ty, name, size=10, fill="#333", weight="bold"))

    chip(LVC, 25, 34, False, "74LVC245, notch DOWN")
    chip(MUX, 37, 44, True, "74HC4051, notch UP")

    def res(h1, h2, kind, rail=None, dy=0):
        x1, y1 = b.h(h1)
        if rail:
            x2, y2 = b.rail(rail), y1
        else:
            x2, y2 = b.h(h2)
        if not b.vis(int(h1[1:])):
            return
        if dy:
            o.append(f'<path d="M {x1} {y1} L {x1} {y1 + dy} L {x2} {y2 + dy} L {x2} {y2}" stroke="#888" stroke-width="2.4" fill="none"/>')
            o.append(og.resistor((x1 + x2) / 2 - 18, y1 + dy, (x1 + x2) / 2 + 18, y1 + dy, kind))
            for xx in (x1, x2):
                o.append(f'<circle cx="{xx}" cy="{y1}" r="3.2" fill="#555"/>')
        else:
            o.append(og.resistor(x1, y1, x2, y2, kind))

    def jump(pts, colour, dash=False):
        if dash:
            d = "M " + " L ".join(f"{x} {y}" for x, y in pts)
            o.append(f'<path d="{d}" stroke="{colour}" stroke-width="2.6" fill="none" stroke-dasharray="5 3"/>')
            for x, y in (pts[0], pts[-1]):
                o.append(f'<circle cx="{x}" cy="{y}" r="3.5" fill="#fff" stroke="{colour}" stroke-width="1.6"/>')
        else:
            o.append(og.jumper(pts, colour, 3.0))

    # rail wires
    for hname, r, colour in RAILW:
        if b.vis(int(hname[1:])):
            x, y = b.h(hname)
            jump([(x, y), (b.rail(r), y)], colour)
    if b.vis(1):
        jump([b.h("a1"), (b.x("a") - 9, b.y(1) + 10), b.h("a2")], COL["trig"])
    if b.vis(34):
        x1, y = b.h("d34")
        x2, _ = b.h("g34")
        jump([(x1, y), (x1, y + 0.6 * P), (x2, y + 0.6 * P), (x2, y)], COL["3v3"])
    if default_jumpers and b.vis(26):
        for c in range(1, 9):
            x, y = b.h(f"j{A_ROW[c]}")
            jump([(x, y), (b.rail("RG"), y)], "#888", dash=True)
    # bias divider, row 46
    if b.vis(46):
        res("j46", None, "470", rail="RG")
        res("i46", None, "470", rail="R3", dy=-0.5 * P)
    # lead rows
    for p in range(1, 10):
        r = LEAD[p]
        if not b.vis(r):
            continue
        res(f"e{r}", f"f{r}", "100k")
        res(f"a{r}", None, "10k", rail="LB")
        x, y = b.h(f"j{r}")
        if C[p].lower() in ("#ffffff", "#fff", "white"):   # white lead: draw a dark edge so it shows
            o.append(f'<circle cx="{x}" cy="{y}" r="8" fill="none" stroke="#555" stroke-width="1.2"/>')
        o.append(f'<circle cx="{x}" cy="{y}" r="6.5" fill="none" stroke="{C[p]}" stroke-width="3"/>')
        o.append(text(b.rail("R3") + 0.6 * P, y + 4, f"lead {p}", size=10.5, anchor="start", fill="#333", weight="bold"))
        o.append(f'<rect x="{b.rail("R3") + 0.1 * P}" y="{y - 5}" width="9" height="9" fill="{C[p]}" stroke="#555"/>')
        xh, _ = b.h(f"h{r}")
        o.append(f'<circle cx="{xh}" cy="{y}" r="5" fill="#fff" stroke="#c46a00" stroke-width="2" stroke-dasharray="2 2"/>')

    # long wires: dot + tag at each visible end
    def tag(hname, other, colour):
        x, y = b.h(hname)
        o.append(f'<circle cx="{x}" cy="{y}" r="5" fill="{colour}" stroke="#222"/>')
        w = 7 + 6.2 * len(other)
        tx = x - 7 - w if hname[0] == "j" else x + 7
        o.append(f'<rect x="{tx}" y="{y - 16}" width="{w}" height="12" rx="3" fill="#fff" stroke="{colour}"/>')
        o.append(text(tx + w / 2, y - 6.5, "→" + other, size=9, fill=colour, weight="bold"))
    for a, z, colour in LONG:
        if b.vis(int(a[1:])):
            tag(a, z, colour)
        if b.vis(int(z[1:])):
            tag(z, a, colour)
    return o


def fig_board_top():
    b = Board(1, 35)
    o = draw_board(b)
    return svg(b.width(), b.height(), "".join(o))


def fig_board_bottom():
    b = Board(35, 59)
    o = draw_board(b)
    y = b.height() - 0.6 * P
    o.append(text(b.width() / 2, y, "dotted orange ring: capture wire from h(row), only at the instrument", size=10.5, fill="#c46a00"))
    return svg(b.width(), b.height() + 0.4 * P, "".join(o))


def fig_lead_row():
    """Close-up of lead row 50 (DB-9 pin 1)."""
    s = []
    x0, p = 70, 44
    y = 140
    cols = {"BIAS": -1.5, "a": 0, "b": 1, "c": 2, "d": 3, "e": 4, "f": 7, "g": 8, "h": 9, "i": 10, "j": 11}

    def hx(c):
        return x0 + (cols[c] + 2.2) * p
    s.append(f'<rect x="{x0 - 10}" y="{y - 70}" width="{14 * p + 40}" height="120" rx="8" fill="#f7f5ee" stroke="#b8b1a0"/>')
    for c in cols:
        s.append(f'<rect x="{hx(c) - 5}" y="{y - 5}" width="10" height="10" fill="{"#c8c2d8" if c == "BIAS" else "#bdb7a8"}"/>')
        s.append(text(hx(c), y - 45, c, size=14, fill=COL["bias"] if c == "BIAS" else "#777", weight="bold"))

    def big_res(xa, xb, kind, label):
        r = [f'<line x1="{xa}" y1="{y}" x2="{xb}" y2="{y}" stroke="#888" stroke-width="3"/>']
        mx = (xa + xb) / 2
        r.append(f'<rect x="{mx - 30}" y="{y - 10}" width="60" height="20" rx="7" fill="#e9d7b0" stroke="#8a6d1f"/>')
        for i, c in enumerate(og.BANDS[kind] + ["#c9a648"]):
            r.append(f'<rect x="{mx - 22 + i * 12}" y="{y - 10}" width="6" height="20" fill="{c}"/>')
        r.append(text(mx, y + 32, label, size=13, weight="bold"))
        return "".join(r)
    s.append(big_res(hx("e"), hx("f"), "100k", "100 kΩ e50–f50"))
    s.append(big_res(hx("BIAS"), hx("a"), "10k", "10 kΩ a50–BIAS"))
    s.append(wire(f"M {hx('j')} {y} L {hx('j') + 8} {y + 110} L {hx('j') + 8} {y + 130}", C[1], 5))
    s.append(text(hx("j") - 4, y + 148, "lead 1 (brown) into j50", size=13.5, anchor="end", weight="bold"))
    s.append(wire(f"M {hx('c')} {y} L {hx('c')} {y + 100}", COL["mux"], 4))
    s.append(text(hx("c") + 8, y + 95, "c50 → j40 (mux input Y0)", size=13.5, anchor="start", weight="bold", fill=COL["mux"]))
    s.append(f'<circle cx="{hx("h")}" cy="{y}" r="8" fill="#fff" stroke="#c46a00" stroke-width="2.5" stroke-dasharray="3 2"/>')
    s.append(text(hx("h"), y - 18, "h50: at the instrument only", size=12, fill="#c46a00", weight="bold"))
    return svg(14 * p + 150, y + 165, "".join(s))


def fig_circuit():
    o = [arrow_marker()]
    # lead
    o.append(text(20, 84, "lead n", size=15, anchor="start", weight="bold", fill="#1f6fd1"))
    o.append(line(80, 80, 140, 80, stroke="#1f6fd1", width=2.5))
    o.append('<circle cx="140" cy="80" r="4.5" fill="#222"/>')
    o.append(line(140, 80, 330, 80, width=2.5))
    o.append('<rect x="190" y="69" width="90" height="22" fill="#fff" stroke="#222" stroke-width="2"/>' + text(235, 62, "100 kΩ", 14, weight="bold"))
    o.append('<circle cx="330" cy="80" r="4.5" fill="#222"/>')
    o.append(line(330, 80, 330, 110, width=2.5))
    o.append('<rect x="319" y="110" width="22" height="60" fill="#fff" stroke="#222" stroke-width="2"/>' + text(348, 145, "10 kΩ", 14, anchor="start", weight="bold"))
    o.append(line(330, 170, 330, 195, width=2.5))
    o.append(text(330, 212, "BIAS 1.65 V", size=13.5, fill=COL["bias"], weight="bold"))
    o.append(line(330, 80, 440, 80, width=2.5))
    o.append('<rect x="440" y="50" width="120" height="80" rx="4" fill="#eef3f2" stroke="#2f6f6a" stroke-width="2"/>')
    o.append(text(500, 85, "74HC4051", 14, weight="bold") + text(500, 104, "8 → 1 switch", 12.5))
    o.append(line(560, 90, 640, 90, width=2.5, arrow=True))
    o.append(text(650, 95, "GP26 (ADC): voltage", size=13.5, anchor="start"))
    o.append(text(500, 150, "pin 9 goes straight to GP27", size=12, fill="#555"))
    # capture path
    o.append(line(140, 80, 140, 260, stroke="#c46a00", width=2.5, dash="6 4"))
    o.append(text(150, 236, "capture wire, only if SAFE", size=13, anchor="start", fill="#c46a00", weight="bold"))
    o.append(line(140, 260, 440, 260, stroke="#c46a00", width=2.5, dash="6 4"))
    o.append('<rect x="440" y="225" width="120" height="70" rx="4" fill="#eef3f2" stroke="#2f6f6a" stroke-width="2"/>')
    o.append(text(500, 256, "74LVC245", 14, weight="bold") + text(500, 275, "A → B, 3.3 V out", 12.5))
    o.append(line(560, 260, 640, 260, width=2.5, arrow=True))
    o.append(text(650, 265, "GP2–GP9: CH1–CH8 (fast capture)", size=13.5, anchor="start"))
    # bias
    o.append(text(20, 330, "BIAS: 3V3 — 470 Ω — BIAS rail — 470 Ω — GND; the rail also goes to GP28, so the Pico measures it.", size=13, anchor="start", fill="#444"))
    o.append(text(20, 352, "Lead voltage = BIAS + 11 × (node − BIAS). Readable from −16 V to +19 V; the lead takes 0.1 mA at most.", size=13, anchor="start", fill="#444"))
    return svg(960, 365, "".join(o))


def fig_chips():
    o = []

    def dip(x0, y0, n, names, title, notch_top=True):
        rows = n // 2
        pitch = 30
        w, hgt = 120, rows * pitch + 16
        o.append(f'<rect x="{x0}" y="{y0}" width="{w}" height="{hgt}" rx="4" fill="#2b2b2b"/>')
        o.append(f'<path d="M {x0 + w / 2 - 12} {y0} A 12 12 0 0 0 {x0 + w / 2 + 12} {y0}" fill="#fff"/>')
        o.append(f'<circle cx="{x0 + 18}" cy="{y0 + 18}" r="5" fill="#666"/>')
        o.append(text(x0 + w / 2, y0 + hgt / 2 + 5, title, 13, fill="#f2c618", weight="bold", extra=f'transform="rotate(-90 {x0 + w / 2} {y0 + hgt / 2})"'))
        for i in range(rows):
            y = y0 + 8 + pitch * i + pitch / 2
            o.append(f'<rect x="{x0 - 14}" y="{y - 5}" width="14" height="10" fill="#bbb" stroke="#555"/>')
            o.append(f'<rect x="{x0 + w}" y="{y - 5}" width="14" height="10" fill="#bbb" stroke="#555"/>')
            o.append(text(x0 - 20, y + 5, names[i + 1], 13.5, anchor="end", weight="bold"))
            o.append(text(x0 + w + 20, y + 5, names[n - i], 13.5, anchor="start", weight="bold"))
        o.append(text(x0 + w / 2, y0 - 22, "notch", 12, fill="#555"))
    lvc = {1: "1 DIR", 2: "2 A1", 3: "3 A2", 4: "4 A3", 5: "5 A4", 6: "6 A5", 7: "7 A6", 8: "8 A7", 9: "9 A8", 10: "10 GND",
           11: "B8 11", 12: "B7 12", 13: "B6 13", 14: "B5 14", 15: "B4 15", 16: "B3 16", 17: "B2 17", 18: "B1 18", 19: "OE 19", 20: "VCC 20"}
    mux = {1: "1 Y4", 2: "2 Y6", 3: "3 Z", 4: "4 Y7", 5: "5 Y5", 6: "6 E", 7: "7 VEE", 8: "8 GND",
           9: "S2 9", 10: "S1 10", 11: "S0 11", 12: "Y3 12", 13: "Y0 13", 14: "Y1 14", 15: "Y2 15", 16: "VCC 16"}
    dip(150, 60, 20, lvc, "SN74LVC245AN")
    dip(640, 60, 16, mux, "74HC4051")
    o.append(text(210, 400, "SN74LVC245AN (DIP-20), from above", 14.5, weight="bold"))
    o.append(text(700, 340, "74HC4051 (DIP-16), from above", 14.5, weight="bold"))
    o.append(text(480, 440, "Pin 1 is left of the notch (also marked by a dot). Count down the left side, then up the right side.", 14, fill="#444"))
    o.append(text(480, 462, "On the board the 74LVC245 goes in UPSIDE DOWN (notch towards row 34); the 74HC4051 the right way up.", 14, fill="#c46a00", weight="bold"))
    return svg(960, 475, "".join(o))


def fig_ground_lead():
    o = []
    g, pf = db9(330, 140, 2.0, "male", "the tap's male connector", colours=C)
    o.append(g)
    # flange screw hole (right) and wire
    o.append('<circle cx="545" cy="140" r="11" fill="#fff" stroke="#555" stroke-width="2"/>')
    o.append(wire("M 545 140 C 600 140, 640 120, 700 120 L 860 120", "#222222", 5))
    o.append(text(560, 102, "1 wrap the bare end twice through", 14, anchor="start"))
    o.append(text(560, 120 - 36, "", 1))
    o.append(text(560, 175, "2 twist tight, solder (scrape shiny first)", 14, anchor="start"))
    o.append('<rect x="860" y="108" width="80" height="26" rx="3" fill="#f4e6b0" stroke="#8a7d50"/>' + text(900, 126, "GND", 15, weight="bold"))
    o.append(text(480, 275, "A 30 cm wire from the male connector's metal flange: for the voltage survey only (one ground at a time).", 15, weight="bold"))
    o.append(text(480, 298, "No soldering wanted? A crocodile-clip lead on the flange does the same.", 14.5, fill="#444"))
    return svg(960, 310, "".join(o))


def fig_overview():
    o = [arrow_marker()]
    o.append(box(10, 30, 190, 80, "Computer", "interface card"))
    o.append('<rect x="230" y="40" width="60" height="60" rx="8" fill="#5c6670"/>' + text(260, 76, "tap", 15, weight="bold", fill="#fff"))
    o.append(line(200, 70, 230, 70, width=4))
    o.append('<path d="M 290 70 L 560 70" stroke="#444" stroke-width="8"/>')
    o.append(text(425, 58, "instrument cable", size=15))
    o.append(box(560, 30, 200, 80, "Instrument"))
    for i in range(9):
        o.append(wire(f"M {245 + i * 4} 100 C {245 + i * 4} 170, {330 + i * 8} 160, {330 + i * 8} 220", C[i + 1], 3))
    o.append(wire("M 236 100 C 200 170, 300 200, 310 225", "#222222", 3))
    o.append(text(420, 170, "9 leads + ground lead", size=14, anchor="start"))
    o.append('<rect x="250" y="220" width="250" height="110" rx="8" fill="#f4f1e6" stroke="#8a7d50" stroke-width="1.6"/>')
    o.append(text(375, 250, "one breadboard", size=16, weight="bold"))
    o.append(text(375, 272, "measures every pin (4051),", size=13.5))
    o.append(text(375, 290, "then captures (74LVC245)", size=13.5))
    o.append(text(375, 312, "Pico 2 H", size=13.5, weight="bold"))
    o.append(line(500, 275, 600, 275, width=3))
    o.append(text(550, 265, "USB", size=13))
    o.append(box(600, 230, 330, 90, "Laptop on battery", "voltages · logic capture · link recording"))
    return svg(960, 345, "".join(o))


# ------------------------------------------------------------------ text

def table_rows(rows):
    return "".join("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>" for r in rows)


def table_rows(rows):
    return "".join("<tr>" + "".join(f"<td>{c}</td>" for c in r) + "</tr>" for r in rows)


STYLE = "figure.ov svg { width: 64%; } figure.board svg { width: auto; height: 238mm; max-width: 100%; } td { padding: 1.1mm 2mm; }</style>"
OTHER = """<p class="note">The four line-probe guides: <b>build</b> (this board), <b>voltages</b> (which pin does what, and is it
safe), <b>logic capture</b> (signal against time, a few milliseconds at up to 100 million samples per second) and
<b>link recording</b> (a two-wire link decoded into bytes, for as long as you like).</p>"""


def build():
    b = []
    b.append(f"""<section class="first">
<h1>Line probe: build</h1>
<p class="sub">One breadboard on a passive DB-9 tap. It measures every pin's voltage, says which pins are safe and where each
wire goes, captures up to 8 lines at 100 million samples per second, and records a two-wire link of the transputer kind
byte by byte for as long as you like. Untested on instruments other than one bench.</p>
<figure class="ov">{fig_overview()}<figcaption>Figure 1. The set-up: the tap (Part A) between the computer's interface card and the instrument's cable, its leads into the breadboard.</figcaption></figure>
{OTHER}
<div class="warn"><b>Voltage limits.</b> The measuring side takes any pin from <b>−16 V to +19 V</b> and is always connected.
The capture chip takes <b>0 to 5.5 V</b> only: a pin is wired to it only after the voltage survey calls it SAFE.</div>
<p><b>Time:</b> about 2.5 h (Parts A–F), most of it soldering the tap.</p>
<h2>Parts</h2>
<table><tr><th>Part</th><th>Qty</th></tr>
<tr><td>Raspberry Pi Pico 2 H + micro-USB data cable</td><td>1</td></tr>
<tr><td>Breadboard, 830 holes</td><td>1</td></tr>
<tr><td>SN74LVC245AN, DIP-20 (only the LVC part takes 5 V inputs at 3.3 V)</td><td>1 (+1 spare)</td></tr>
<tr><td>74HC4051, DIP-16</td><td>1 (+1 spare)</td></tr>
<tr><td>Resistors 100 kΩ (brown-black-yellow)</td><td>9</td></tr>
<tr><td>Resistors 10 kΩ (brown-black-orange)</td><td>9</td></tr>
<tr><td>Resistors 470 Ω (yellow-violet-brown)</td><td>2</td></tr>
<tr><td>Solid-core wire or male–male jumpers</td><td>about 50</td></tr>
<tr><td>DB-9 male + DB-9 female (solder cups), 10-core rainbow ribbon, heat-shrink: the tap (Part A)</td><td>1 each</td></tr>
<tr><td>30 cm of wire or a crocodile-clip lead</td><td>1 (flange lead)</td></tr></table>
</section>""")

    b.append(f"""<section>
<h2>A · The tap (about 1.5 h, soldering)</h2>
<p>The tap goes between the computer's interface card and the instrument's cable and passes every pin straight through,
with a lead from each pin to the breadboard. It is a DB-9 <b>male</b> (into the card's female socket) and a DB-9
<b>female</b> (the cable plugs into it), joined pin for pin by 8 cm wires. Pin n of both connectors and lead n are one wire.</p>
<h3>Parts for the tap</h3>
<p>DB-9 male and female with solder cups; 10-core rainbow ribbon (8 cm + 25 cm); heat-shrink 2.4 mm (about 30 cm);
masking tape. Tools: soldering iron, solder, side cutters, stripper or knife, helping hand, multimeter.</p>
<figure>{og.fig_pinviews()}<figcaption>Figure 2. Both connectors seen from the solder cups (the back). The numbers are also moulded into the plastic.</figcaption></figure>
<ol class="steps">
<li>Cut 8 cm and 25 cm of ribbon. Tear the black core off both and keep the long one (the flange lead, step 8). That leaves 9 cores each, brown (1) to white (9).</li>
<li>Split each piece into single cores for about 3 cm at both ends. Strip 3 mm and tin every end, except the <b>far</b> ends of
the 25 cm piece: strip those 8 mm, twist them tight and tin them well, so they push into the breadboard.</li>
<li>Flag every 25 cm core near its far end with masking tape and its pin number (brown 1 … white 9).</li>
<li>Cut 18 pieces of heat-shrink, 1 cm each.</li>
</ol>
<figure>{og.fig_passthrough()}<figcaption>Figure 3. The pass-through: the 8 cm cores join pin n of the female to pin n of the male.</figcaption></figure>
</section>
<section>
<figure>{og.fig_leads()}<figcaption>Figure 4. The <b>female</b> connector: each cup takes the 8 cm pass-through core <b>and</b> the 25 cm lead of the same colour.</figcaption></figure>
<figure>{og.fig_cup()}<figcaption>Figure 5. One cup, step by step. Start with pin 5 and the narrow row's far end, so the iron reaches the rest.</figcaption></figure>
<ol class="steps" start="5">
<li><b>Female</b> in the helping hand, cups towards you, wide row on top (pin 1 top <b>left</b>). For each pin n: heat-shrink onto
the 8 cm core n and the 25 cm core n, twist the two ends together, tin, solder into cup n.</li>
<li><b>Male</b> the same way (pin 1 top <b>right</b>: the mirror image): the free ends of the 8 cm cores, one wire per cup, by the
numbers moulded in the plastic.</li>
<li>Shrink every sleeve over its cup.</li>
</ol>
</section>
<section>
<figure>{fig_ground_lead()}<figcaption>Figure 6. The flange lead: one wire from the <b>male</b> connector's metal flange (the card's bracket is the
computer's ground). Used for the voltage survey only, before you know which pins are ground.</figcaption></figure>
<ol class="steps" start="8">
<li><b>Flange lead.</b> Scrape the male's flange shiny beside a screw hole, wrap 2 cm of the wire twice through the hole and
solder it (or use a crocodile clip). Strip and tin the far end and flag it <b>GND</b>.</li>
<li><b>Test, multimeter on continuity.</b> Female pin n ↔ male pin n beeps; female pin n ↔ lead n beeps; pin n ↔ every other
pin: silence; every pin ↔ the flange: silence; flange lead ↔ flange: beeps.</li>
</ol>
<div class="warn"><b>One ground connection at a time.</b> The board meets the instrument's ground through exactly one wire:
the flange lead during the voltage survey, then one ground <i>pin</i> (h-hole → GND rail) and the flange lead out.
<b>Before the tap goes in, beep that wire's row to row 3 (the Pico's GND): it must beep; and to the 3V3 rail: it must
not.</b> A ground wire in the 3V3 rail lifts the whole instrument side by 3.3 V (every line reads HIGH, inputs see up
to 8 V), and with a second ground it shorts 3V3 and the Pico resets.</div>
<h2>B · How it works</h2>
<figure>{fig_circuit()}<figcaption>Figure 7. One lead's circuit. Nine of these, one per DB-9 pin.</figcaption></figure>
<p>Each lead feeds a <b>measuring pair</b> (100 kΩ + 10 kΩ to a 1.65 V bias): it shrinks the pin's voltage 11 times around
the middle of the Pico's range. The 74HC4051 switches the eight pairs one at a time to the Pico's voltage input; pin 9
has its own input. The capture side is the 74LVC245: it turns 3.3 V or 5 V logic into clean 3.3 V for the Pico's eight
capture pins (GP2–GP9 = CH1–CH8). A lead with nothing driving it sits at the 1.65 V bias, between the 245's logic
levels: it may read HIGH or LOW.</p>
</section>""")

    b.append(f"""<section>
<h2>C · The chips and the rails (20 min)</h2>
<figure>{fig_chips()}<figcaption>Figure 8. Pin numbers and names, seen from above.</figcaption></figure>
<ol class="steps">
<li><b>Rails.</b> Label them with tape: <b>left, next to column a: BIAS</b>; left, outer: <b>GND</b>; <b>right, next to column j: GND</b>;
right, outer: <b>3V3</b>. If a rail's printed line has a break halfway down, bridge it with a short wire.</li>
<li><b>Pico 2 H:</b> USB at the top, left pins in <b>column b</b>, right pins in <b>column g</b>, rows <b>1–20</b>.</li>
<li><b>74LVC245:</b> <b>upside down</b>, notch towards row 34: pin 1 (DIR) in <b>f34</b>, pin 10 (GND) in <b>f25</b>, pin 11 in <b>e25</b>, pin 20 (VCC) in <b>e34</b>.</li>
<li><b>74HC4051:</b> notch up, towards row 37: pin 1 in <b>e37</b>, pin 8 in <b>e44</b>, pin 9 in <b>f44</b>, pin 16 in <b>f37</b>.</li>
</ol>
<div class="check"><b>Check.</b> Every leg in a hole; the chips straddle the centre gap; <b>the two chips point opposite ways.</b>
A chip turned round shorts 3V3 to GND: the Pico gets hot. Unplug at once.</div>
</section>""")

    top = [("orange", "a1 → a2", "trigger bridge (GP0–GP1)"), ("black", "a3 → left GND", "Pico GND"),
           ("black", "j3 → right GND", "Pico GND"), ("red", "j5 → right 3V3", "Pico 3V3 out"),
           ("black", "j25 → right GND", "245 pin 10 GND"), ("black", "a33 → left GND", "245 pin 19 OE (on)"),
           ("red", "j34 → right 3V3", "245 pin 1 DIR (A → B)"), ("red", "d34 → g34", "245 pin 20 VCC (to DIR's row)")]
    top += [("green", f"a{B_ROW[c]} → a{PICO_CH[c]}", f"245 B{c} → Pico CH{c}") for c in range(1, 9)]
    top += [("grey, dashed", "j26, j27 … j33 → right GND (8 wires)", "245 inputs A8 … A1 on GND until used")]
    b.append(f"""<section>
<h2>D · Breadboard, upper half (40 min)</h2>
<figure class="board">{fig_board_top()}<figcaption>Figure 9. Rows 1–35. A coloured dot with a label is one end of a wire; the label names the hole of its other end.</figcaption></figure>
</section>
<section>
<h3>Upper half: what goes where (Figure 9)</h3>
<table><tr><th>Colour</th><th>Wire</th><th>For</th></tr>{table_rows(top)}</table>
<p class="note"><b>The grey wires:</b> j26 … j33 are the 245's eight inputs (CH1 = j33 … CH8 = j26). Unused inputs stay on GND;
a channel in use swaps its grey wire for the wire from its pin's h hole.</p>
<div class="check"><b>Power check (multimeter, USB in):</b> f34 and e34 read 3.3 V, e33 and f25 read 0 V. No voltage on the 245 at
all means the d34→g34 jumper, the j34 wire or a break in the 3V3 rail.</div>
</section>""")

    bot = [("red", "j37 → right 3V3", "4051 pin 16 VCC"), ("black", "a42, a43, a44 → left GND", "4051 E, VEE, GND (3 wires)"),
           ("teal", "a39 → h10", "4051 Z → GP26"), ("blue", "j42 → h17", "S0 → GP18"), ("blue", "j43 → h16", "S1 → GP19"),
           ("blue", "j44 → h15", "S2 → GP20"),
           ("470 Ω", "j46 → right GND", "bias, lower half"), ("470 Ω", "i46 → right 3V3", "bias, upper half (legs bent over the GND rail)"),
           ("purple", "h46 → left BIAS", "bias to the BIAS rail"), ("teal", "g46 → i7", "BIAS → GP28")]
    rows = "".join(f"<tr><td>{p}</td><td>{LEAD[p]}</td><td>c{LEAD[p]} → {Y_HOLE[p] if p < 9 else 'h9 (GP27)'}</td></tr>" for p in range(1, 10))
    b.append(f"""<section>
<h2>E · Breadboard, lower half (40 min)</h2>
<figure class="board">{fig_board_bottom()}<figcaption>Figure 10. Rows 35–59: the 74HC4051, the bias pair (row 46) and the nine measuring rows (50–58).</figcaption></figure>
</section>
<section>
<h3>Lower half: what goes where (Figure 10)</h3>
<table><tr><th>Colour</th><th>Wire / part</th><th>For</th></tr>{table_rows(bot)}</table>
<p><b>Nine measuring rows</b>, DB-9 pin n in row 49 + n. In each row: 100 kΩ from <b>e</b> to <b>f</b>; 10 kΩ from <b>a</b> to the
BIAS rail; a blue wire from <b>c</b>:</p>
<table><tr><th>Pin</th><th>Row</th><th>Blue wire</th></tr>{rows}</table>
<figure>{fig_lead_row()}<figcaption>Figure 11. Measuring row 50 (pin 1) close up. Rows 51–58 are the same.</figcaption></figure>
<ol class="steps">
<li>Push the tap's lead n into <b>j(49 + n)</b>: lead 1 in j50 … lead 9 in j58.</li>
<li>Leave every <b>h</b> hole of rows 50–58 empty: capture and ground wires go there only after the voltage survey.</li>
</ol>
</section>""")

    b.append("""<section>
<h2>F · Test at home (20 min)</h2>
<p>Follow the <b>voltages</b> guide, Part B (open leads read the bias; 0 / 3.3 / 5 V on each row), and the <b>logic capture</b>
guide, Part B (each channel goes high on its own). Then the board is ready.</p>
<h2>Troubleshooting</h2>
<table><tr><th>Problem</th><th>Check</th></tr>
<tr><td>"Bias rail reads … V" (not 1.6–1.7)</td><td>the two 470 Ω in row 46; j5 → 3V3 rail; g46 → i7; the rails' halfway breaks</td></tr>
<tr><td>A pin reads wrong at home</td><td>its 100 kΩ (e–f) and 10 kΩ (a–BIAS); its blue wire from c</td></tr>
<tr><td>All pins drift together at the instrument</td><td>the ground: one wire, beeps to row 3, not to 3V3</td></tr>
<tr><td>Every connected channel reads HIGH, whatever happens</td><td>the ground wire is in the 3V3 rail (measure a ground pin's h hole against the GND rail: 3.3 V); or the 245 has no power (Part D check)</td></tr>
<tr><td>The Pico drops off USB when the tap goes in</td><td>two ground paths, one of them on 3V3: take the flange lead off, check the ground wire</td></tr>
<tr><td>A channel is always high or always low</td><td>its green wire (B → Pico), its capture wire, 245 pins 1, 10, 19, 20</td></tr>
<tr><td>The instrument does not answer with the tap in</td><td>tap fault: beep it again (Part A step 9); run without the tap</td></tr></table>
</section>""")
    return page("Line probe: build", "", "\n".join(b)).replace("</style>", STYLE)


def build_voltages():
    return page("Line probe: voltages", "", f"""<section class="first">
<h1>Line probe: voltages</h1>
<p class="sub">Which DB-9 pin does what, and is it safe for the capture chip? The board reads all nine pins about 10 times a
second for 90 s and gives each a verdict and a wiring suggestion. No multimeter needed.</p>
{OTHER}
<h2>A · Software (once)</h2>
<ol class="steps">
<li><b>mpremote</b> on the laptop: <code>pipx install mpremote</code>. Linux: <code>sudo usermod -aG dialout $USER</code>, log out and in.</li>
<li><b>MicroPython</b> for the Pico 2 (micropython.org, "RPI_PICO2"): hold <b>BOOTSEL</b>, plug in, let go, copy the
<code>.uf2</code> onto the <b>RP2350</b> drive.</li>
<li><code>tools/probe/linevolts.py</code> from this repository.</li>
</ol>
<h2>B · Test at home</h2>
<ol class="steps">
<li><code>mpremote run linevolts.py</code>: a table of the nine pins, refreshed every second for 90 s.</li>
<li>Tap not plugged in: every pin reads about <b>1.6 V</b> (an open lead reads the bias) and says NOT DRIVEN.</li>
<li>During a run, a loose wire from <b>i50</b> to the right GND rail, then the 3V3 rail, then <b>g1</b> (VBUS, 5 V): pin 1 reads
0.0, 3.3, 5.0 V. Repeat with i51 … i58.</li>
</ol>
<div class="check"><b>Pass:</b> 0.0 / 3.3 / 5.0 V within ±0.2 V, bias 1.6–1.7 V in the table header.</div>
<h2>C · At the instrument</h2>
<ol class="steps">
<li>Everything off. Tap between card and cable (male into the card). <b>Flange lead</b> into the right GND rail (the only ground
now). Leads in j50–j58; capture inputs on GND; every h hole of rows 50–58 empty.</li>
<li>Laptop <b>on battery</b>. Pico (MicroPython) plugged in. Instrument on, then the computer, then its software.</li>
<li><code>mpremote run linevolts.py</code>, and make the software talk to the instrument while it runs.</li>
<li>It prints <b>RESULT</b> (one verdict per pin) and <b>WIRING</b>. Photograph the screen.</li>
</ol>
<table><tr><th>Verdict</th><th>Means</th><th>Do</th></tr>
<tr><td>SAFE, data</td><td>switches between levels within 0–5.3 V</td><td>capture it (wire from WIRING)</td></tr>
<tr><td>SAFE, steady</td><td>a fixed level within 0–5.3 V</td><td>capture it if a channel is free</td></tr>
<tr><td>GROUND</td><td>never leaves ±0.25 V</td><td>one of them becomes the ground wire (Part D)</td></tr>
<tr><td>NOT DRIVEN</td><td>reads like an open lead</td><td>nothing</td></tr>
<tr><td>NOT SAFE</td><td>above 5.3 V or below −0.3 V</td><td><b>nothing</b> in its h hole</td></tr></table>
<h2>D · Change to a ground pin, then wire up</h2>
<ol class="steps">
<li>Everything off again. <b>One</b> GROUND pin: a wire from its h hole to the <b>right inner GND rail</b>; flange lead out.</li>
<li><b>Beep</b> that row to row 3: beeps. To the outer 3V3 rail: silence. Do not go on otherwise.</li>
<li>Do what WIRING says, e.g. <code>CH1 = pin 2: wire h51 -> j33</code>: first take j33's grey wire off, then the new wire.</li>
</ol>
</section>""").replace("</style>", STYLE)


def build_logic():
    return page("Line probe: logic capture", "", f"""<section class="first">
<h1>Line probe: logic capture</h1>
<p class="sub">The signal against time: 8 channels, about 390 000 samples per capture: 3.9 ms at 100 million samples per
second, 11.7 ms at 33 million. For edges, pulse widths, ringing and an unknown line's shape. For long recordings of a
two-wire link use the <b>link recording</b> guide instead.</p>
{OTHER}
<h2>A · Software</h2>
<ol class="steps">
<li>The open-source LogicAnalyzer firmware for the Pico 2 (github.com/gusmanb/logicanalyzer, release 6, "PICO_2"): BOOTSEL,
copy the <code>.uf2</code> onto the <b>RP2350</b> drive.</li>
<li>Either its own desktop program, or <code>tools/probe/lacapture.py</code> (command line; pyserial), which saves
<code>NAME.bin</code> (one byte per sample, bit n = CH n+1) and a summary <code>NAME.txt</code>.</li>
</ol>
<h2>B · Test at home</h2>
<ol class="steps">
<li>Move CH1's grey wire from the GND rail to the <b>3V3</b> rail (j33). <code>python3 lacapture.py t1 --now --freq 1000000</code>:
CH1 steady HIGH, the rest low. Back on GND; repeat for CH2 (j32) … CH8 (j26).</li>
</ol>
<h2>C · Capture</h2>
<table><tr><th>Command</th><th>Does</th></tr>
<tr><td><code>lacapture.py NAME --trigger 1</code></td><td>waits for a rising edge on CH1 (start it, then make the instrument act)</td></tr>
<tr><td><code>lacapture.py NAME --now</code></td><td>at once (needs the GP0–GP1 bridge)</td></tr>
<tr><td><code>--freq 33000000</code></td><td>3 times the window; enough for a 10 Mbit/s link (see D)</td></tr>
<tr><td><code>--wait 120</code></td><td>give up after 120 s without a trigger</td></tr></table>
<p class="note">A capture runs until its buffer is full and the analyser re-arms in 1–2 s, so anything quick after a trigger
may fall into a gap. Arm first, then act.</p>
<h2>D · Decode a two-wire link</h2>
<p><code>python3 linkdecode.py NAME.bin</code> (in <code>tools/probe/</code>) decodes a link of the transputer kind on CH1 and
CH2: a data byte is <code>1 1 d0…d7 0</code>, an acknowledgement <code>1 0</code>, 100 ns per bit at 10 Mbit/s. It drops
ringing spikes of up to 30 ns (by time, not by a sample count) and reads each bit in its middle.</p>
<ul>
<li><b>100 MHz:</b> 10 samples per bit, safe.</li>
<li><b>33 MHz:</b> tested by thinning 100 MHz captures: every byte the same; an acknowledgement merged with a spike can look
like a byte <code>00</code> just after a byte on the other wire, and the decoder drops those.</li>
<li><b>25 MHz:</b> too slow for short (70–80 ns) high bits.</li>
</ul>
</section>""").replace("</style>", STYLE)


def build_recording():
    return page("Line probe: link recording", "", f"""<section class="first">
<h1>Line probe: link recording</h1>
<p class="sub">A two-wire link of the transputer kind (each byte acknowledged, 10 or 20 Mbit/s) decoded by the Pico itself and
sent to the laptop byte by byte with its time in microseconds: no window, record for as long as you like. No waveform:
for edges and ringing use <b>logic capture</b>.</p>
{OTHER}
<h2>A · Firmware and program</h2>
<ol class="steps">
<li>The link-sniffer firmware: <code>link_sniffer.uf2</code>, built from <code>libreir/firmware/link-sniffer</code>
(github.com/ohlincha/libreir; also in its releases). BOOTSEL, copy onto the <b>RP2350</b> drive. Opening its serial port at
1200 baud restarts it into flash mode for the next firmware.</li>
<li><code>linksniff.py</code> from the same folder (pyserial).</li>
<li>Wire A = CH1 (GP2), wire B = CH2 (GP3): the board needs no change.</li>
</ol>
<h2>B · Self-test (bare Pico only)</h2>
<p><code>python3 linksniff.py selftest PORT --seconds 30</code>: the Pico sends test traffic on GP2 and GP3 itself and reads it
back (a counter every 50 µs, commands and replies) and checks every value and that nothing was lost over USB.
<b>Never on the board:</b> there the 74LVC245 drives the same pins. Passed on a Pico 2 H: 30 s, 592 607 values, no losses.</p>
<h2>C · At the instrument</h2>
<ol class="steps">
<li>Ground and wiring as in the <b>voltages</b> guide, Part D (one ground pin, beeped; wire A on j33, wire B on j32).</li>
<li><code>python3 linksniff.py record PORT step1.lsn</code>: start it <b>before</b> the instrument acts; it shows commands and
stream runs as they come; Ctrl-C stops. One file per step.</li>
<li><code>python3 linksniff.py decode step1.lsn</code>: <code>step1-decoded/dialogue.txt</code> (every message with its time) and
one CSV per stream run (index, time, value).</li>
</ol>
<p class="note">Records: time in µs, wire, data byte or acknowledgement. Bytes up to 10 µs apart on one wire are read as a
16-bit little-endian value (a stream); others as text or control bytes. The raw <code>.lsn</code> keeps everything.
"records lost here" in the output means USB fell behind (not seen at 480 kB/s).</p>
</section>""").replace("</style>", STYLE)
