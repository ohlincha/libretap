# linevolts.py (line probe, docs/hardware/line-probe-voltages.pdf): one board, no multimeter. Reads the voltage on all nine DB-9 pins of the tap
# and says which pins are safe to connect to the capture chip, and where each wire goes.
# Board: Pico 2 H (MicroPython), 74HC4051 on GP18-20 -> GP26, pin 9 -> GP27, bias rail -> GP28.
# Each pin: 100k from the lead to a node, 10k from the node to the 1.65 V bias rail (gain 1/11).
# Run on the laptop:  mpremote run linevolts.py      (stops by itself after SECONDS)
import time
from machine import ADC, Pin

SECONDS = 90
GAIN = 11.0                      # (100 k + 10 k) / 10 k
VREF = 3.3
SAFE_MIN, SAFE_MAX = -0.6, 5.6   # volts (measured); outside this the pin is not connected
GROUND_BAND = 0.45               # a pin that stays within +-0.45 V is ground (board noise is about +-0.3 V)
TRIM = 0.005                     # min/max ignore the rarest 0.5 % of samples at each end (ADC noise spikes)
BIN = 0.05                       # histogram bin, volts; covers -20 ... +20 V
MOVING = 2.5                     # a pin whose min and max differ by this much carries data (logic swings 3.3-5 V)
OPEN_SPREAD = 2.5                # an open lead wanders up to ~2 V around the bias
LEAD_ROW = {p: 49 + p for p in range(1, 10)}           # DB-9 pin n -> breadboard row 49+n
A_ROW = {1: 33, 2: 32, 3: 31, 4: 30, 5: 29, 6: 28, 7: 27, 8: 26}   # CHn -> row of 74LVC245 input An

SEL = [Pin(18, Pin.OUT), Pin(19, Pin.OUT), Pin(20, Pin.OUT)]
MUX, PIN9, BIAS = ADC(26), ADC(27), ADC(28)


def raw(adc, n):
    adc.read_u16()                                      # first read after switching: discard
    return [adc.read_u16() for _ in range(n)]


def bias_volts():
    r = raw(BIAS, 64)
    return sum(r) / len(r) * VREF / 65535


def read_pin(p, n=24):
    if p == 9:
        adc = PIN9
    else:
        k = p - 1
        for i in range(3):
            SEL[i].value((k >> i) & 1)
        time.sleep_us(50)
        adc = MUX
    b = bias_volts()
    return [b + (r * VREF / 65535 - b) * GAIN for r in raw(adc, n)], b


def verdict(s, b):
    lo, hi = s["min"], s["max"]
    if hi > SAFE_MAX:
        return "NOT SAFE: up to %.1f V" % hi
    if lo < SAFE_MIN:
        return "NOT SAFE: down to %.1f V" % lo
    if abs(s["now"]) < 0.35 and lo > -GROUND_BAND - 0.5 and hi < GROUND_BAND + 0.5:
        return "0 V (ground, or a line held low)"
    if hi - lo < OPEN_SPREAD and abs(s["now"] - b) < 0.4:
        return "NOT DRIVEN (like an open lead)"
    if hi - lo >= MOVING:
        return "SAFE, data %.1f to %.1f V" % (lo, hi)
    return "SAFE, steady %.1f V" % s["now"]


def table(st, b, left):
    out = ["\x1b[2J\x1b[H", "DB-9 pins, %d s left   (bias %.2f V)" % (left, b), "",
           "pin    now     min     max   verdict"]
    for p in range(1, 10):
        s = st[p]
        out.append("%2d  %6.2f  %6.2f  %6.2f   %s" % (p, s["now"], s["min"], s["max"], verdict(s, b)))
    print("\n".join(out))


def plan(st, b):
    v = {p: verdict(st[p], b) for p in range(1, 10)}
    moved = [p for p in range(1, 10) if st[p]["max"] - st[p]["min"] >= MOVING and v[p].startswith("SAFE")]
    data = [p for p in range(1, 10) if v[p].startswith("SAFE, data")]
    steady = [p for p in range(1, 10) if v[p].startswith("SAFE, steady")]
    print("\nRESULT")
    for p in range(1, 10):
        print("  pin %d: %s" % (p, v[p]))
    if not moved:
        print("\nNo pin changed during the run. Run it again while the software talks to the instrument.")
        print("Until then connect nothing to the capture chip.")
        return
    print("\nWIRING (USB may stay plugged in)")
    chans = (data + steady)[:8]
    for i, p in enumerate(chans):
        print("  CH%d = pin %d:  wire h%d -> j%d" % (i + 1, p, LEAD_ROW[p], A_ROW[i + 1]))
    for c in range(len(chans) + 1, 9):
        print("  CH%d unused:   wire j%d -> right GND rail" % (c, A_ROW[c]))
    print("  Ground: only the wire h52 (pin 3) -> right GND rail. Pins at 0 V get nothing else.")
    for p in range(1, 10):
        if v[p].startswith("NOT"):
            print("  pin %d: connect nothing to h%d" % (p, LEAD_ROW[p]))
    if data:
        print("\nTrigger: CH%d (pin %d), a data pin." % (chans.index(data[0]) + 1, data[0]))
    print("Write this down (or photograph the screen), then flash the analyser firmware.")


NBIN = int(40 / BIN)


def binof(v):
    return min(NBIN - 1, max(0, int((v + 20) / BIN)))


def trimmed(hist, n):
    """Low and high ends of the histogram after dropping TRIM of the samples at each end."""
    cut = max(1, int(n * TRIM))
    acc, lo = 0, 0
    for i in range(NBIN):
        acc += hist[i]
        if acc > cut:
            lo = i
            break
    acc, hi = 0, NBIN - 1
    for i in range(NBIN - 1, -1, -1):
        acc += hist[i]
        if acc > cut:
            hi = i
            break
    return lo * BIN - 20 + BIN / 2, hi * BIN - 20 + BIN / 2


def main():
    b = bias_volts()
    if not 1.4 < b < 1.9:
        print("Bias rail reads %.2f V, not about 1.65 V: check the two 470 ohm resistors and the 3V3 wire." % b)
        return
    st = {p: {"now": 0.0, "min": 0.0, "max": 0.0, "n": 0, "h": [0] * NBIN} for p in range(1, 10)}
    t0 = time.ticks_ms()
    shown = -1
    while True:
        el = time.ticks_diff(time.ticks_ms(), t0) // 1000
        if el >= SECONDS:
            break
        for p in range(1, 10):
            vs, b = read_pin(p)
            s = st[p]
            s["now"] = 0.8 * s["now"] + 0.2 * (sum(vs) / len(vs)) if s["n"] else sum(vs) / len(vs)
            h = s["h"]
            for v in vs:
                h[binof(v)] += 1
            s["n"] += len(vs)
        if el != shown:
            shown = el
            for p in range(1, 10):
                st[p]["min"], st[p]["max"] = trimmed(st[p]["h"], st[p]["n"])
            table(st, b, SECONDS - el)
    for p in range(1, 10):
        st[p]["min"], st[p]["max"] = trimmed(st[p]["h"], st[p]["n"])
    table(st, b, 0)
    plan(st, b)


main()
