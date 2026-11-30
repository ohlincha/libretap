"""DB-9 breakout tap build guide: all nine pins on a header, movable listening leads."""

from common import (RIBBON, arrow_marker, box, db9, legend_ribbon, line, page, svg, text, wire)

C = {p: RIBBON[p][1] for p in RIBBON}
JUMP_SIG, JUMP_GND = "#1f6fd1", "#222222"   # suggested jumper colours: signal blue, ground black


def overview():
    o = [arrow_marker()]
    o.append(box(8, 60, 178, 90, "PC / card", "its cable"))
    o.append(box(822, 60, 170, 90, "Instrument", "D-sub socket"))
    o.append('<rect x="200" y="75" width="64" height="60" rx="8" fill="#5c6670" stroke="#333"/>')
    o.append(text(232, 112, "F", size=22, weight="bold", fill="#fff"))
    o.append(line(186, 105, 200, 105, width=3))
    for i in range(9):
        y = 86 + i * 4.2
        o.append(f'<line x1="264" y1="{y}" x2="400" y2="{y}" stroke="{C[i + 1]}" stroke-width="3.4"/>')
        o.append(f'<line x1="600" y1="{y}" x2="736" y2="{y}" stroke="{C[i + 1]}" stroke-width="3.4"/>')
    # board
    o.append('<rect x="400" y="50" width="200" height="120" rx="4" fill="#e9d9b5" stroke="#8a6d1f" stroke-width="1.5"/>')
    for i in range(9):
        o.append(f'<line x1="404" y1="{70 + i * 10}" x2="596" y2="{70 + i * 10}" stroke="#c98b3a" stroke-width="4" opacity="0.55"/>')
        o.append(f'<rect x="496" y="{66 + i * 10}" width="8" height="8" fill="#222"/>')
    o.append(text(500, 40, "breakout board: header pins 1–9", size=16, weight="bold"))
    o.append('<rect x="736" y="75" width="64" height="60" rx="8" fill="#5c6670" stroke="#333"/>')
    o.append(text(768, 112, "M", size=22, weight="bold", fill="#fff"))
    o.append(line(800, 105, 822, 105, width=3))
    # jumpers to plugs
    o.append(wire("M 500 120 C 470 220 300 230 250 300", JUMP_SIG, 4))
    o.append(wire("M 500 110 C 480 230 320 250 270 300", JUMP_GND, 4))
    o.append(wire("M 500 90 C 540 220 700 230 730 300", JUMP_SIG, 4))
    o.append(wire("M 500 110 C 520 230 680 250 710 300", JUMP_GND, 4))
    for x, lab in ((220, "X"), (700, "Y")):
        o.append(f'<rect x="{x}" y="300" width="80" height="50" rx="8" fill="#5c6670" stroke="#333"/>')
        o.append(text(x + 40, 333, f"{lab}  (F)", size=19, weight="bold", fill="#fff"))
        o.append(f'<rect x="{x - 20}" y="370" width="120" height="48" rx="6" fill="#e8edf0" stroke="#6b7177"/>')
        o.append(text(x + 40, 390, "USB–RS-232", size=14))
        o.append(text(x + 40, 408, "adapter (M)", size=14))
        o.append(line(x + 40, 418, x + 40, 470, width=3))
    o.append(box(300, 470, 400, 60, "Laptop with LibreTap (on battery)", "listens only; it cannot send"))
    o.append(text(20, 215, "blue = signal lead (moved pin to pin)", size=16, anchor="start", fill=JUMP_SIG, weight="bold"))
    o.append(text(20, 237, "black = ground lead", size=16, anchor="start", weight="bold"))
    o.append(text(980, 215, "The jumpers push onto the header pins.", size=16, anchor="end"))
    o.append(text(980, 237, "No soldering at the instrument.", size=16, anchor="end"))
    return svg(1000, 540, "".join(o))


def board_layout():
    """Stripboard, component side, copper strips running left to right (drawn faint)."""
    o = []
    x0, y0, p = 60, 50, 30          # hole pitch drawn as 30 units
    cols, rows = 26, 11
    o.append(f'<rect x="{x0 - 20}" y="{y0 - 20}" width="{cols * p + 10}" height="{rows * p + 10}" rx="6" '
             f'fill="#e9d9b5" stroke="#8a6d1f" stroke-width="1.5"/>')
    for r in range(rows):
        y = y0 + r * p
        o.append(f'<line x1="{x0 - 12}" y1="{y}" x2="{x0 + (cols - 1) * p + 12}" y2="{y}" stroke="#c98b3a" stroke-width="16" opacity="0.35"/>')
        for c in range(cols):
            o.append(f'<circle cx="{x0 + c * p}" cy="{y}" r="3.2" fill="#6b5a2f"/>')
    for pin in range(1, 10):
        y = y0 + pin * p
        # female-side core at column 1, header at column 12, male-side core at column 24
        o.append(wire(f"M {x0 - 70} {y} L {x0 + 1 * p} {y}", C[pin], 6))
        o.append(f'<circle cx="{x0 + 1 * p}" cy="{y}" r="7" fill="{C[pin]}" stroke="#333" stroke-width="1.2"/>')
        o.append(f'<rect x="{x0 + 12 * p - 9}" y="{y - 9}" width="18" height="18" fill="#222"/>')
        o.append(f'<rect x="{x0 + 12 * p - 3}" y="{y - 3}" width="6" height="6" fill="#d8c06a"/>')
        o.append(text(x0 + 12 * p - 22, y + 5, str(pin), size=15, weight="bold", anchor="end"))
        o.append(wire(f"M {x0 + 24 * p} {y} L {x0 + (cols - 1) * p + 70} {y}", C[pin], 6))
        o.append(f'<circle cx="{x0 + 24 * p}" cy="{y}" r="7" fill="{C[pin]}" stroke="#333" stroke-width="1.2"/>')
    o.append(text(x0 - 60, y0 - 26, "to the female DB-9", size=15, anchor="start", weight="bold"))
    o.append(text(x0 + (cols - 1) * p + 60, y0 - 26, "to the male DB-9", size=15, anchor="end", weight="bold"))
    o.append(text(x0 + 12 * p, y0 - 26, "1×9 pin header", size=15, weight="bold"))
    for c in (0, cols - 1):
        o.append(f'<circle cx="{x0 + c * p}" cy="{y0}" r="6" fill="none" stroke="#a44d00" stroke-width="2"/>')
        o.append(f'<circle cx="{x0 + c * p}" cy="{y0 + 10 * p}" r="6" fill="none" stroke="#a44d00" stroke-width="2"/>')
    o.append(text(x0 + 12 * p, y0 + 10 * p + 44, "Strip n carries pin n. Top and bottom strips stay empty; their corner holes "
                  "(circled) take cable ties.", size=15))
    o.append(text(x0 + 12 * p, y0 + 10 * p + 66, "Nothing is cut: each strip already joins its three holes.", size=15))
    return svg(1000, 440, "".join(o))


def plug_leads():
    o = []
    g1, px = db9(250, 130, 1.6, "female", "Plug X (female), solder side", highlight=(2, 5),
                 empty_mark=(1, 3, 4, 6, 7, 8, 9), colours={2: JUMP_SIG, 5: JUMP_GND})
    g2, py = db9(750, 130, 1.6, "female", "Plug Y (female), solder side", highlight=(2, 5),
                 empty_mark=(1, 3, 4, 6, 7, 8, 9), colours={2: JUMP_SIG, 5: JUMP_GND})
    o += [g1, g2]
    for pos, xs in ((px, 250), (py, 750)):
        o.append(wire(f"M {pos[2][0]} {pos[2][1]} C {pos[2][0]} 260, {xs - 40} 260, {xs - 40} 320", JUMP_SIG, 5))
        o.append(wire(f"M {pos[5][0]} {pos[5][1]} C {pos[5][0]} 260, {xs + 40} 260, {xs + 40} 320", JUMP_GND, 5))
        for dx, lab in ((-40, "signal"), (40, "ground")):
            o.append(f'<rect x="{xs + dx - 7}" y="320" width="14" height="34" fill="#222" stroke="#000"/>')
            o.append(text(xs + dx, 376, lab, size=15))
    o.append(text(500, 410, "Each lead: half of a female–female jumper wire. Bare end soldered into the cup, "
                  "plastic socket end pushes onto a header pin.", size=15.5))
    o.append(text(500, 436, "✕ = leave empty. Pin 3 must stay empty: it is the adapter's transmit pin.", size=16,
                  fill="#a44d00", weight="bold"))
    return svg(1000, 450, "".join(o))


def build():
    b = []
    b.append(f"""<section class="first">
<h1>Breakout tap: build guide</h1>
<p class="sub">All nine pins of a DB-9 link on a pin header, so LibreTap's listening leads (and a logic analyser) can be
moved from pin to pin without soldering. For links whose pinout or signalling is not known.</p>
<figure>{overview()}<figcaption>Figure 1. The breakout tap in use. All nine pins pass straight through; each also
reaches a header pin. Plugs X and Y have short jumper leads instead of fixed wiring.</figcaption></figure>
<h3>Why this one</h3>
<p>The plain serial tap listens only on pins 2 and 3, with ground on 5. On 30 November that was not enough twice:</p>
<ul>
<li><b>Shimadzu UV-2101PC:</b> the leads sat on two silent pins. The protocol (9600 7O1) was later recorded on the PC
with Tick, but the tap never saw it. Its cable uses a non-standard pinout.</li>
<li><b>FTIR bench:</b> the vendor software talks to the bench through a vendor interface card over the grey cable to the
bench's <code>I/O</code> D-sub. Pins 2/3 gave only <code>0xFF</code>, so the signals are on other pins, or are not
RS-232 at all.</li>
</ul>
<p>With this breakout you can listen on any pin, and measure each pin with a multimeter or a logic analyser, to find out
which pins carry what.</p>
<p class="note">Time: about 2 hours. Uses the connectors from the second serial-tap kit. Not yet tested on a real
instrument.</p>
</section>""")
    b.append(f"""<section>
<h2>Parts and tools</h2>
<table>
<tr><th>Part</th><th>Qty</th><th>Note</th></tr>
<tr><td>DB-9 male connector, solder cups</td><td>1</td><td>breakout male end (second serial-tap kit)</td></tr>
<tr><td>DB-9 female connector, solder cups</td><td>3</td><td>breakout female end, plug X, plug Y (second kit)</td></tr>
<tr><td>DB-9 hoods</td><td>4</td><td>(second kit)</td></tr>
<tr><td>10-core rainbow ribbon</td><td>2 × 15 cm</td><td>connector to board, each side</td></tr>
<tr><td>Stripboard (Veroboard), 2.54 mm pitch</td><td>about 70 × 35 mm</td><td>at least 26 holes × 11 strips</td></tr>
<tr><td>Pin header, 1 row, 2.54 mm, male</td><td>9 pins</td><td>break off from a 1×40 strip</td></tr>
<tr><td>Jumper wires, female–female, 20–30 cm</td><td>2 (+ spares)</td><td>cut in half: 4 leads. Two colours if you can.</td></tr>
<tr><td>Heat-shrink 2.4 mm</td><td>about 15 cm</td><td>for the plug cups</td></tr>
<tr><td>Cable ties (small)</td><td>4</td><td>strain relief at the board</td></tr>
<tr><td><b>Multimeter</b> with DC volts and continuity</td><td>1</td><td><b>Buy one if you have none</b> (about 150–250 kr).
It finds ground and the signal pins in minutes and tests the build.</td></tr>
</table>
<p><b>Tools:</b> as for the serial tap: iron with stand, rosin-core solder, stripper or knife, side cutters, helping
hand, masking tape and a pen.</p>
<p><b>Already have:</b> the two USB–RS-232 adapters, LibreTap 0.1.8 or later on the laptop. For the vendor: a logic analyser with
analogue inputs and ±25 V tolerance, e.g. Saleae Logic 8 (cheap 0–5 V clones are damaged by RS-232).</p>
<div class="note">Soldering basics, joint pictures and the DB-9 solder-side pin drawings are in the serial-tap build
guide (pages 3–4); the same rules apply here.</div>
<figure>{svg(1000, 40, legend_ribbon(40, 26, size=16, dx=104))}<figcaption>Ribbon colour code: core <i>n</i> for pin
<i>n</i>, as in the serial tap.</figcaption></figure>
</section>""")
    b.append(f"""<section>
<h2>1. The board</h2>
<figure>{board_layout()}<figcaption>Figure 2. Stripboard from the component side (no copper visible). Copper strips
run left to right underneath.</figcaption></figure>
<ol class="steps">
<li>Cut the stripboard to 26 holes × 11 strips (score both sides along a row of holes with a knife and snap it over a
table edge). The strips must run along the long side.</li>
<li>Break off 9 pins of header. Push them through from the component side into column 13 (the middle), strips 2 to 10
(leave the top and bottom strip empty). Solder one end pin on the copper side, check the header stands straight, then
solder the other eight.</li>
<li>With a pen, write 1 next to the top header pin and 9 next to the bottom one, on the component side.</li>
</ol>
<div class="check"><b>Check.</b> Each header pin sits on its own strip. Look along the copper side against a light: no
solder bridges between strips.</div>
</section>""")
    b.append(f"""<section>
<h2>2. The two ribbons</h2>
<ol class="steps">
<li>Cut two 15 cm pieces of ribbon and tear off the black core: 9 cores each.</li>
<li><b>Connector ends:</b> solder one ribbon to the female DB-9 (brown in cup 1 … white in cup 9) and the other to the
male DB-9, exactly as the serial tap's pass-through (serial-tap guide, step 3, Figure 5). Slide the hoods on first.
Heat-shrink every cup.</li>
<li><b>Board ends:</b> split the cores 4 cm back so they reach 2.54 mm spacing, strip 3 mm and tin them.</li>
<li>Female-side ribbon: push brown into column 2 of the strip for header pin 1, red into column 2 of the pin-2 strip …
white into the pin-9 strip. Solder on the copper side and trim.</li>
<li>Male-side ribbon: the same at column 25: brown on the pin-1 strip … white on the pin-9 strip.</li>
<li>Strain relief: a cable tie through the corner holes around each ribbon, so pulling the cable never pulls on a joint.</li>
</ol>
<div class="check"><b>Check with the multimeter (continuity).</b> For each pin n: female pin n ↔ header pin n beeps;
male pin n ↔ header pin n beeps; header pin n ↔ header pins n−1 and n+1 does not beep. 27 checks; all must pass.
On the female end, push a paper clip into the socket to touch it.</div>
<div class="warn"><b>Cover the board</b> when finished: a strip of insulating tape over the copper side, or a small box
with a slot for the header. The copper must never touch metal (the PC case, the bench).</div>
</section>""")
    b.append(f"""<section>
<h2>3. Plugs X and Y</h2>
<figure>{plug_leads()}<figcaption>Figure 3. Plugs X and Y: pins 2 and 5 only, each with half a jumper wire.</figcaption></figure>
<ol class="steps">
<li>Cut a female–female jumper wire in the middle: two leads with a socket on one end. Do this twice.</li>
<li>Strip 3 mm of each cut end and tin it.</li>
<li>Plug X: slide the hood on, then heat-shrink on both leads. Signal lead (blue if you have it) into cup 2, ground lead
(black) into cup 5. Shrink, close the hood.</li>
<li>Plug Y: the same.</li>
<li>Label each socket end with tape: <b>X sig</b>, <b>X gnd</b>, <b>Y sig</b>, <b>Y gnd</b>.</li>
</ol>
<div class="check"><b>Check.</b> X sig socket ↔ plug X pin 2 beeps; X gnd ↔ pin 5 beeps; X sig ↔ X gnd does not beep.
Same for Y. Pin 3 of both plugs is empty.</div>
<div class="warn"><b>Rules at the instrument.</b> Jumper sockets go only onto header pins. Never join two header pins
with a jumper, never connect anything to an adapter's pin 3, and keep the laptop on battery.</div>
</section>""")
    b.append(f"""<section>
<h2>4. Find the pins (multimeter, 5 minutes)</h2>
<p>Insert the breakout where the plain tap went: unplug the cable from the instrument, plug the breakout's female or male
end in (whichever fits; a gender changer if neither does), and the cable into the other end. The vendor software must
still work as before: try it.</p>
<p>Multimeter on <b>DC volts (20 V range)</b>. Black probe on the metal of the connector or its thumb screw (chassis);
red probe on each header pin in turn. First with the software idle, then while it talks to the instrument (start a scan
or open a status window).</p>
<table>
<tr><th>Pin</th><th>Idle (V)</th><th>While talking (V)</th><th>Note</th></tr>
<tr><td>1</td><td></td><td></td><td></td></tr><tr><td>2</td><td></td><td></td><td></td></tr>
<tr><td>3</td><td></td><td></td><td></td></tr><tr><td>4</td><td></td><td></td><td></td></tr>
<tr><td>5</td><td></td><td></td><td></td></tr><tr><td>6</td><td></td><td></td><td></td></tr>
<tr><td>7</td><td></td><td></td><td></td></tr><tr><td>8</td><td></td><td></td><td></td></tr>
<tr><td>9</td><td></td><td></td><td></td></tr>
</table>
<p><b>How to read it:</b></p>
<ul>
<li><b>About 0 V, and beeps to the thumb screw (continuity, cable unplugged from the PC):</b> ground. Put both gnd leads here.</li>
<li><b>−3 to −12 V idle, and the reading flickers while talking:</b> an RS-232 data line. A data pin idles negative.</li>
<li><b>+3 to +12 V steady:</b> an RS-232 control line (RTS, DTR …): no data.</li>
<li><b>0 to 5 V, two pins that flicker together:</b> probably a differential pair (RS-422/485) or logic-level signals:
the RS-232 adapters can't read these. Use the logic analyser (section 6).</li>
</ul>
<p>Send a photo of the filled table: that decides the next step.</p>
</section>""")
    b.append("""<section>
<h2>5. Listen with LibreTap</h2>
<ol class="steps">
<li>Plugs X and Y onto the two adapters, the adapters into the laptop.</li>
<li>Both gnd leads onto the ground pin found in step 4 (pin 5 if you have no multimeter).</li>
<li>X sig and Y sig onto the two data pins found in step 4. Without a multimeter, start with pins 2 and 3.</li>
<li>With the vendor software talking to the instrument, run:
<pre>LibreTapCLI guess /dev/ttyUSB0 /dev/ttyUSB1 --wait 60</pre>
(<code>LibreTapCLI ports</code> lists the adapters' names.) It tries every speed, 8N1 and 7-bit with parity, and says whether real data arrives. <b>"Nothing arrived"</b> on a
link that is busy means: wrong pins.</li>
<li>Without a multimeter, move the sig leads to the next pair (1+4, 6+7, 8+9 …) and run <code>guess</code> again, until
it finds data. 5 rounds cover all nine pins.</li>
<li>When <code>guess</code> names a speed: record as usual (<code>record</code>, or Record in the LibreTap window),
starting before the vendor software opens the port.</li>
</ol>
<div class="check"><b>Real data versus noise.</b> If LibreTap says <i>floating input / pickup</i> or the bytes are almost
all one value (<code>00</code>, <code>FF</code>, <code>E0</code>), the lead is on a pin without data, or the pin is
not RS-232. Move it; don't record noise.</div>
</section>""")
    b.append("""<section>
<h2>6. FTIR bench: look with a logic analyser</h2>
<p>The multimeter shows which pins are alive; a logic analyser shows what kind of signal it is, which decides what
listener to build. Saleae Logic 8 (inputs tolerate ±25 V; each channel also records an analogue trace), with its
software Logic 2 on the laptop.</p>
<ol class="steps">
<li>Breakout between the grey cable and the bench's <code>I/O</code> socket. the vendor software closed while plugging, then started
again: it must still reach the bench.</li>
<li>The analyser's ground lead on the ground pin (step 4). Laptop on battery.</li>
<li>Channels 0–7 on header pins 1–4 and 6–9 (one each; pin 5 is ground). In Logic 2 enable the analogue view for
every channel, set the digital threshold to 1.8 V, and record about 10 s.</li>
<li>While watching, make the vendor software talk: check the instrument status, or start a short measurement.</li>
<li>For each pin, note: idle level, low and high level, the shortest pulse (one bit), whether it moves only when the vendor software
acts or all the time (a clock does). Take a screenshot of each active pin.</li>
<li>Look for pairs that move as mirror images of each other (one goes up exactly when the other goes down): that is a
differential pair. The analogue traces show it directly.</li>
</ol>
<table>
<tr><th>Pin</th><th>Idle</th><th>Low / high</th><th>Shortest pulse</th><th>Moves when</th><th>Mirror of pin</th></tr>
<tr><td>1</td><td></td><td></td><td></td><td></td><td></td></tr><tr><td>2</td><td></td><td></td><td></td><td></td><td></td></tr>
<tr><td>3</td><td></td><td></td><td></td><td></td><td></td></tr><tr><td>4</td><td></td><td></td><td></td><td></td><td></td></tr>
<tr><td>5</td><td></td><td></td><td></td><td></td><td></td></tr><tr><td>6</td><td></td><td></td><td></td><td></td><td></td></tr>
<tr><td>7</td><td></td><td></td><td></td><td></td><td></td></tr><tr><td>8</td><td></td><td></td><td></td><td></td><td></td></tr>
<tr><td>9</td><td></td><td></td><td></td><td></td><td></td></tr>
</table>
<p><b>What it tells us:</b> ±5–12 V single lines: RS-232 on other pins (section 5 records it). 0/5 V or mirror-image
pairs: a receive-only RS-422 listener (two USB RS-422 receivers), or the logic analyser itself for other signalling.
Save the Logic 2 capture (.sal) and send it. Nothing moves at all: the data
goes another way, and Tick's interface-card mode is the route. Send the table and the capture.</p>
<div class="warn"><b>Bench safety.</b> The FTIR bench has a HeNe reference laser, a vacuum pump and a hot source.
None of this work opens the bench or changes its settings: only the cable at the <code>I/O</code> socket is touched.
Do not probe inside the bench or the PC.</div>
<p class="footer">LibreTap — github.com/ohlincha/libretap · docs/hardware/breakout-tap-build · MIT licence</p>
</section>""")
    return page("Breakout tap: build guide", "", "\n".join(b))
