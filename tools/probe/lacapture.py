#!/usr/bin/env python3
"""lacapture.py: one capture with the line probe (LogicAnalyzer v6 firmware on a Pico 2) from the command line, with a
summary per channel. See docs/hardware/line-probe-logic.pdf.

  python3 lacapture.py NAME [--trigger CH] [--now] [--wait S] [--freq HZ] [--post N] [--port /dev/ttyACM0] [--pins 1,2,5,8,9]

--pins: the DB-9 pin on CH1, CH2, ... (for the summary only). --trigger 1 waits for a rising edge on CH1; --now starts at
once (complex trigger on CH8, which must be on GND; needs the GP0-GP1 bridge). Saves NAME.bin (one byte per sample,
bit n = CH n+1) and NAME.txt (summary), and prints the summary.
"""
import argparse
import collections
import struct
import sys
import time

import serial

PINS = {c: None for c in range(1, 9)}


def pkt(body):
    out = bytearray(b"\x55\xaa")
    for b in body:
        out += bytes((0xF0, b ^ 0xF0)) if b in (0xAA, 0x55, 0xF0) else bytes((b,))
    return bytes(out + b"\xaa\x55")


def summary(data, freq, pre):
    ns = 1e9 / freq
    lines = ["%d samples at %.0f MHz (%.1f us), trigger at sample %d" % (len(data), freq / 1e6, len(data) * ns / 1000, pre)]
    for c in range(8):
        bits = [(d >> c) & 1 for d in data]
        hi, lo = collections.Counter(), collections.Counter()
        cur, ln = bits[0], 0
        for b in bits:
            if b == cur:
                ln += 1
            else:
                (hi if cur else lo)[ln] += 1
                cur, ln = b, 1
        name = "CH%d (pin %s)" % (c + 1, PINS[c + 1] or "-")
        edges = sum(hi.values()) + sum(lo.values())
        if not edges:
            lines.append("%-13s steady %s" % (name, "HIGH" if bits[0] else "low"))
            continue
        short_hi = min(hi) if hi else None
        short_lo = min(lo) if lo else None
        lines.append("%-13s %5.1f %% high, %d pulses; shortest high %s ns, shortest low %s ns; commonest high widths %s"
                     % (name, 100 * sum(bits) / len(bits), sum(hi.values()),
                        "%.0f" % (short_hi * ns) if short_hi else "-", "%.0f" % (short_lo * ns) if short_lo else "-",
                        ", ".join("%.0f ns x%d" % (w * ns, n) for w, n in hi.most_common(4))))
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("name")
    ap.add_argument("--trigger", type=int, default=1)
    ap.add_argument("--now", action="store_true")
    ap.add_argument("--wait", type=float, default=60)
    ap.add_argument("--freq", type=int, default=100_000_000)
    ap.add_argument("--pre", type=int, default=1000)
    ap.add_argument("--post", type=int, default=390_000)
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--pins", default="", help="DB-9 pin on CH1, CH2, ... e.g. 1,2,5,8,9")
    a = ap.parse_args()
    for c, p in enumerate(x for x in a.pins.split(",") if x.strip()):
        PINS[c + 1] = int(p)
    s = serial.Serial(a.port, 115200, timeout=2)
    s.rts = s.dtr = True
    time.sleep(0.3)
    s.reset_input_buffer()
    s.write(pkt(b"\x00"))
    ident = s.readline().decode(errors="replace").strip()
    for _ in range(4):
        s.readline()
    if not ident.startswith("LOGIC_ANALYZER"):
        sys.exit("not the analyser firmware on %s: %r" % (a.port, ident))
    chans = bytes(range(8)) + bytes(16)
    if a.now:
        req = struct.pack("<BBBxH24sBxIIIBBBx", 1, 7, 1, 0, chans, 8, a.freq, a.pre + 10, a.post - 10, 0, 0, 0)
    else:
        req = struct.pack("<BBBxH24sBxIIIBBBx", 0, a.trigger - 1, 0, 0, chans, 8, a.freq, a.pre, a.post, 0, 0, 0)
    s.write(pkt(b"\x01" + req))
    r = s.readline().decode(errors="replace").strip()
    if r != "CAPTURE_STARTED":
        sys.exit("analyser refused the capture: %r" % r)
    print("armed: %s; waiting up to %.0f s" % ("now" if a.now else "rising edge on CH%d" % a.trigger, a.wait), flush=True)
    s.timeout = a.wait
    hdr = s.read(4)
    if len(hdr) < 4:
        s.write(b"\xff")
        sys.exit("no trigger within %.0f s" % a.wait)
    n = struct.unpack("<I", hdr)[0]
    s.timeout = 20
    data = s.read(n + 1)[:n]
    if len(data) < n:
        sys.exit("short read: %d of %d samples" % (len(data), n))
    open(a.name + ".bin", "wb").write(data)
    text = "%s  %s\n%s\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), ident, summary(data, a.freq, a.pre))
    open(a.name + ".txt", "w").write(text)
    print(text)


if __name__ == "__main__":
    main()
