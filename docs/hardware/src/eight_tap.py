"""Eight-lead serial tap: every signal pin of a DB-9 to its own listener, so the pinout never has to be known."""

from common import RIBBON, db9, legend_ribbon, page, svg, text, wire

C = {p: RIBBON[p][1] for p in RIBBON}
SIGNALS = (1, 2, 3, 4, 6, 7, 8, 9)
NAMES = {1: "DCD", 2: "RxD", 3: "TxD", 4: "DTR", 5: "GND", 6: "DSR", 7: "RTS", 8: "CTS", 9: "RI"}


def fanout():
    o = []
    g, pf = db9(500, 110, 1.9, "female", "Tap female end (solder side): every cup gets a second wire",
                colours={p: C[p] for p in range(1, 10)}, highlight=tuple(range(1, 10)))
    xs = {p: 60 + i * 120 for i, p in enumerate(SIGNALS)}
    for p in SIGNALS:
        x0, y0 = pf[p]
        x1 = xs[p]
        o.append(wire(f"M {x0} {y0} C {x0} 250, {x1} 250, {x1} 330", C[p], 4.2))
    o.append(g)
    for p in SIGNALS:
        x = xs[p]
        o.append(f'<rect x="{x - 52}" y="330" width="104" height="70" rx="8" fill="#f1f4f6" stroke="#6b7177" stroke-width="1.6"/>')
        o.append(text(x, 357, f"L{p}", size=19, weight="bold"))
        o.append(text(x, 379, f"tap {p} → 2", size=14, fill="#444"))
        o.append(text(x, 394, NAMES[p], size=12, fill="#777"))
    # ground chain
    o.append(wire(f"M {pf[5][0]} {pf[5][1]} C {pf[5][0] + 200} 150, 988 220, 988 430", C[5], 4.2))
    o.append(wire(f"M 988 430 L {xs[1]} 430", C[5], 4.2))
    for p in SIGNALS:
        o.append(f'<line x1="{xs[p]}" y1="400" x2="{xs[p]}" y2="430" stroke="{C[5]}" stroke-width="4"/>')
    o.append(text(500, 458, "Ground (green): tap 5 → pin 5 of every listener plug, as a chain from plug to plug.", size=16, weight="bold"))
    o.append(text(500, 482, "Each plug L1 … L9 is a female DB-9 with only cups 2 and 5 used. Cup 3 (the adapter's transmit) stays empty.",
                  size=15, fill="#a44d00", weight="bold"))
    return svg(1000, 495, "".join(o))


def plug():
    o = []
    g, p = db9(500, 120, 2.0, "female", "Listener plug Ln (female, solder side)", highlight=(2, 5),
               empty_mark=(1, 3, 4, 6, 7, 8, 9), colours={2: C[6], 5: C[5]})
    o.append(g)
    o.append(text(500, 230, "cup 2: the lead from tap pin n      cup 5: ground (two wires: in and on to the next plug)",
                  size=16, weight="bold"))
    return svg(1000, 245, "".join(o))


def build():
    b = []
    b.append(f"""<section class="first">
<h1>Eight-lead serial tap: build guide</h1>
<p class="sub">A passive DB-9 tap that listens on every signal pin at once, so it reads any RS-232 link without
knowing its pinout and without moving a lead.</p>
<h3>Why</h3>
<p>The two-lead serial tap listens on pins 2 and 3, where a PC's own serial port always puts its data. A link that uses
other pins (an odd cable, an instrument end, a port with an unknown pinout) leaves those two leads on silent wires. This
tap connects <b>each</b> of the eight signal pins (1, 2, 3, 4, 6, 7, 8, 9) to its own listening adapter, and LibreTap
reports which of them carry data. Data pins show bytes; control pins (DTR, RTS and the rest) sit still and show
nothing, or a single byte when they change.</p>
<p>Every line gets exactly one extra receiver, the same load as with the two-lead tap. Nothing is connected to any
adapter's transmit pin, so the laptop cannot put anything on the link.</p>
<p><b>RS-232 only.</b> It does not read RS-422/485, TTL-level serial or current loop; the line-check guide tells
those apart with a multimeter.</p>
<p class="note">Time: about 3 hours. Not yet built or tested. LibreTap records two listeners at a time: this tap
<b>finds</b> the pins, then you record the two that carry data (see "Using it").</p>
</section>""")
    b.append(f"""<section>
<h2>Parts and tools</h2>
<table>
<tr><th>Part</th><th>Qty</th><th>Note</th></tr>
<tr><td>DB-9 male connector, solder cups</td><td>1</td><td>tap male end</td></tr>
<tr><td>DB-9 female connector, solder cups</td><td>9</td><td>tap female end + listener plugs L1, L2, L3, L4, L6, L7, L8, L9</td></tr>
<tr><td>DB-9 hoods (backshells)</td><td>10</td><td>one per connector; the tap female end's hood must take a second cable</td></tr>
<tr><td>10-core rainbow ribbon cable</td><td>about 0.7 m</td><td>15 cm pass-through + 50 cm fan-out cable</td></tr>
<tr><td>Single-core hook-up wire (green)</td><td>about 1 m</td><td>ground chain between the listener plugs</td></tr>
<tr><td>Heat-shrink tubing, 2.4 mm</td><td>about 40 cm</td><td>one 8 mm piece per used cup</td></tr>
<tr><td>Listeners: USB–RS-232 adapters (male DB-9)</td><td>8</td><td>eight single-port adapters and a powered USB hub, or two
4-port adapters (FT4232H-based, e.g. FTDI USB-COM232-PLUS4). Must be real RS-232 (±5 V or more), not TTL.</td></tr>
</table>
<p><b>Tools:</b> as for the serial tap: soldering iron, solder, wire stripper, side cutters, helping hand, heat-shrink,
masking tape and a pen, cable ties; a multimeter with continuity (beep) if you have one.</p>
<figure>{svg(1000, 40, legend_ribbon(40, 26, size=16, dx=104))}<figcaption>Ribbon core n = pin n, as in the serial tap.
Tear off the black core.</figcaption></figure>
</section>""")
    b.append(f"""<section>
<h2>1. The pass-through</h2>
<p>Exactly as the serial tap's pass-through (serial-tap guide, step 3): a female and a male DB-9 joined pin for pin,
1→1 … 9→9, with 15 cm of ribbon. Slide both hoods on first and heat-shrink every cup. <b>Do not close the female
end's hood yet</b>: every one of its cups gets a second wire in step 2.</p>
<div class="check"><b>Check.</b> The vendor software must work through the pass-through exactly as through its own
cable. With a multimeter: each pin n beeps to pin n on the other end and not to its neighbours.</div>
</section>""")
    b.append(f"""<section>
<h2>2. The fan-out cable</h2>
<figure>{fanout()}<figcaption>Figure 1. Every signal pin of the tap's female end goes to cup 2 of its own listener
plug; ground goes to cup 5 of every plug.</figcaption></figure>
<ol class="steps">
<li>Cut 50 cm of ribbon. At one end, separate the cores 4 cm back, strip 3 mm, tin them.</li>
<li>Solder core n into cup n of the tap's <b>female</b> end, next to the pass-through wire already there: brown into
cup 1, red into cup 2 … white into cup 9. Each cup now holds two wires. Heat-shrink, then close the hood with both
cables through its strain relief (a cable tie behind it if the clamp will not hold both).</li>
<li>At the other end, separate the cores 15 cm back so each can reach its own plug. Label each core with tape at the
end: <b>1, 2, 3, 4, 6, 7, 8, 9</b>. Core 5 (green) is the ground.</li>
</ol>
</section>""")
    b.append(f"""<section>
<h2>3. The eight listener plugs</h2>
<figure>{plug()}<figcaption>Figure 2. Every listener plug uses only cups 2 and 5.</figcaption></figure>
<ol class="steps">
<li>For each signal core n: slide a hood onto it, solder it into <b>cup 2</b> of a female DB-9 and label the hood
<b>Ln</b> (L1, L2, L3, L4, L6, L7, L8, L9).</li>
<li>Ground chain: green core 5 into cup 5 of L1; a 10 cm green wire from L1 cup 5 to L2 cup 5; then L2 to L3, and on
to L9. Every cup 5 except the last holds two wires.</li>
<li>Heat-shrink every cup, close the hoods.</li>
</ol>
<div class="warn"><b>Cup 3 of every listener plug stays empty.</b> It is the adapter's transmit pin; a wire there would
let the laptop drive the link.</div>
<div class="check"><b>Check with a multimeter (continuity).</b> For each n: tap female pin n ↔ plug Ln cup 2 beeps, and
does not beep to any other plug's cup 2. Tap pin 5 ↔ cup 5 of every plug beeps. Cup 3 of every plug beeps to nothing.</div>
</section>""")
    b.append(f"""<section>
<h2>4. Test without an instrument</h2>
<p>No multimeter needed. You need a ninth USB–RS-232 adapter (the "sender"), two jumper wires and a terminal program.</p>
<ol class="steps">
<li>Plug the eight listeners into the laptop (or the hub). Write down which port each one gets, in plug order: on
Linux <code>ls -l /dev/serial/by-path</code> before and after each one; on Windows, Device Manager ▸ Ports.</li>
<li>Open the sender at 9600 baud in a terminal and make it send text repeatedly (or hold a key down).</li>
<li>Jumper wire from the sender's pin 3 (its transmit) into socket n of the tap's female end, and a second jumper from
the sender's pin 5 into socket 5.</li>
<li>Run <code>LibreTapCLI guess</code> with all eight listener ports. Only Ln may show traffic; the others "nothing
arrived".</li>
<li>Repeat for every n. Eight checks, about 15 seconds each.</li>
</ol>
</section>""")
    b.append(f"""<section>
<h2>Using it</h2>
<ol class="steps">
<li>Insert the tap where the two-lead tap would go, or anywhere in the link: at the PC's COM port, at the instrument,
between two cables (gender changers as needed). The vendor software must still work through it.</li>
<li>Plug in the eight listeners as in the test, in the same order, so the port names match the plugs. Laptop on battery.</li>
<li>Start the vendor software and make it talk (open a status window, start a scan).</li>
<li><code>LibreTapCLI guess PORT_L1 PORT_L2 PORT_L3 PORT_L4 PORT_L6 PORT_L7 PORT_L8 PORT_L9</code>. It names the
speed and, for each listener, whether it saw traffic, noise or nothing. Usually two listeners carry data: those are the
two directions of the link.</li>
<li>Record with LibreTap using those two ports, as with the two-lead tap. LibreTap works out which one is the PC.</li>
</ol>
<table>
<tr><th>Result</th><th>Meaning</th></tr>
<tr><td>Two listeners with traffic</td><td>the two directions; record those two</td></tr>
<tr><td>One listener with traffic</td><td>only one side is talking now, or the other side answers rarely: keep the software working and run guess again</td></tr>
<tr><td>Nothing on any listener</td><td>the link is idle, or it is not RS-232 (line-check guide)</td></tr>
<tr><td>Same data on two listeners</td><td>a short between those two lines in the tap: check step 2</td></tr>
</table>
<p class="footer">LibreTap — github.com/ohlincha/libretap · docs/hardware/eight-tap-build · MIT licence</p>
</section>""")
    return page("Eight-lead serial tap: build guide", "", "\n".join(b))
