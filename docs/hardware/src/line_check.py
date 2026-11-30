"""Which kind of serial line is it? A multimeter check (docs/hardware/line-check.html)."""

from common import page


def build():
    v9 = "".join('<td style="height:7mm"></td>' for _ in range(9))
    b = []
    b.append("""<section class="first">
<h1>Which serial line is it?</h1>
<p class="sub">A 15-minute multimeter check that tells RS-232 from RS-422/485, TTL serial and current loop on a D-sub
port, so you know which adapter to use before buying or building anything.</p>
<h3>You need</h3>
<ul>
<li>A multimeter with DC volts (any cheap one).</li>
<li>An empty D-sub connector with solder cups that fits the port (a male one for a female socket and the other way
round), or LibreTap's breakout cable. A straightened paper clip for female sockets.</li>
<li>Pen and the tables below; a phone to photograph the connectors and the filled sheet.</li>
</ul>
<div class="warn"><b>Safe:</b> serial lines use low voltages. Measure with everything switched on; nothing has to be
switched off. The one rule: the probe tip touches one cup at a time, never two neighbours at once. Close the vendor
software before unplugging, and check it works again after plugging back.</div>
<h3>How the check works</h3>
<p>Each kind of line sits at its own idle voltages against ground. Measuring every pin against the connector's metal
shell, on both sides of an unplugged connection, is enough to tell them apart.</p>
</section>""")
    b.append(f"""<section>
<h2>1. Measure every pin</h2>
<ol class="steps">
<li>Photograph the connector and cable as they are.</li>
<li>Close the vendor software. Unplug the connection you want to check.</li>
<li><b>Device side:</b> push your empty connector into the device's socket (its cups now give you the device's pins),
or probe the device's pins directly if they stick out.</li>
<li>Multimeter on <b>DC volts, 20 V</b>. Black probe on the connector's metal shell or a thumb-screw hole; red probe on
each cup or pin in turn. Write down the reading.</li>
<li><b>Cable side:</b> the same on the loose end of the cable (the other device stays on). Female sockets: push the
paper clip in and touch the clip.</li>
</ol>
<table>
<tr><th>Pin</th><th>1</th><th>2</th><th>3</th><th>4</th><th>5</th><th>6</th><th>7</th><th>8</th><th>9</th></tr>
<tr><th>Device side (V)</th>{v9}</tr>
<tr><th>Cable side (V)</th>{v9}</tr>
</table>
<p class="note">A DB-25 has 25 pins: measure them all and note only those that are not about 0 V.</p>
<h2>2. Look for pairs</h2>
<p>Only needed if some pins read between 0 and 5 V. Black probe on one of them, red on another, and note the reading
with its sign. Two pins of a differential pair read a few volts between them, and the sign flips when you swap the
probes.</p>
<table>
<tr><th>Pins (black–red)</th><th>Volts</th><th>Pins (black–red)</th><th>Volts</th><th>Pins (black–red)</th><th>Volts</th></tr>
<tr><td style="height:7mm"></td><td></td><td></td><td></td><td></td><td></td></tr>
<tr><td style="height:7mm"></td><td></td><td></td><td></td><td></td><td></td></tr>
<tr><td style="height:7mm"></td><td></td><td></td><td></td><td></td><td></td></tr>
</table>
<h2>3. Optional, only if a side may be switched off</h2>
<p>Meter on Ω. A differential pair often has a 100–120 Ω resistor across it (termination), so two pins reading about
that are probably a pair. Not needed when step 2 already shows the pairs.</p>
</section>""")
    b.append("""<section>
<h2>What the readings mean</h2>
<table>
<tr><th>You see</th><th>It is</th><th>Use</th></tr>
<tr><td>Some pins at <b>−3 to −15 V</b>, some at <b>+3 to +15 V</b>, ground at 0 V</td><td><b>RS-232</b>. A data line
idles negative; control lines (RTS, DTR …) sit at plus.</td><td>USB–RS-232 adapters (the serial tap or breakout cable)</td></tr>
<tr><td>Pins between <b>0 and 5 V</b> that come in <b>pairs</b>: one higher, one lower (e.g. 1.5 and 3.5 V), a few
volts between them (step 2). Usually two pairs (RS-422) or one (two-wire RS-485).</td><td><b>RS-422 / RS-485</b>
(differential)</td><td>USB–RS-422/485 adapters, receive pairs only</td></tr>
<tr><td>Single pins at <b>3.3 V or 5 V</b> (idle high), no pairs, no negative voltages</td><td><b>TTL / CMOS
serial</b> (logic-level UART)</td><td>USB–TTL serial adapter of the same voltage. An RS-232 adapter does not read it
reliably.</td></tr>
<tr><td>Two pins with an odd voltage, often <b>10–24 V</b>, that drops when something is connected; manuals say
"20 mA"</td><td><b>Current loop</b> (old instruments, teletype era)</td><td>A current-loop converter; do not just
connect an adapter</td></tr>
<tr><td>Everything about 0 V on both sides, while the devices are on</td><td>Unused port, wrong port, or a line that
only wakes up when the software runs</td><td>Check which port the software uses; measure again with the software
running, using the breakout cable</td></tr>
<tr><td>None of the above, or several pins that keep changing</td><td>A different bus (parallel, clocked, or fast)</td>
<td>A logic analyser (a cheap 0–5 V one is fine when no pin goes negative or above 5 V)</td></tr>
</table>
<h3>Common RS-232 pinout (DB-9 on a PC)</h3>
<p>2 RXD (in), 3 TXD (out), 5 ground, 7 RTS (out), 8 CTS (in), 4 DTR (out), 6 DSR (in), 1 DCD (in), 9 RI (in).
Instruments often swap 2/3 and the handshake pins, or use their own pinout: trust the measurement, not the
table.</p>
<div class="check"><b>Tip.</b> A multimeter averages. A busy data line shows a value that flickers or sits between its
idle level and zero. That is a good sign: it is the line carrying the data.</div>
<p class="footer">LibreTap — github.com/ohlincha/libretap · docs/hardware/line-check · MIT licence</p>
</section>""")
    return page("Which serial line is it?", "", "\n".join(b))
