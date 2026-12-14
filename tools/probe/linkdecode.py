#!/usr/bin/env python3
"""linkdecode.py: decode a two-wire link of the transputer kind from a line-probe capture (lacapture.py NAME.bin:
one byte per sample, bit n = CH n+1). See docs/hardware/line-probe-logic.pdf.

  python3 linkdecode.py NAME.bin [--freq HZ] [--a 1] [--b 2]      (frequency read from NAME.txt when there)

A data byte is 1 1 d0..d7 0, an acknowledgement 1 0, at 10 Mbit/s 100 ns per bit. Ringing spikes of up to 30 ns are
dropped (by time, not by a sample count) and each bit is read over the middle of its cell. At 33 MHz an acknowledgement
merged with a spike can look like a byte 00; one that starts 0.3-0.8 us after a byte on the other wire is counted as
the acknowledgement it is. Prints every byte with its time and wire, then the bytes of each wire as text.
"""
import argparse
import os
import re

import numpy as np

BIT_NS = 100.0


def deglitch(bits, ns, limit=30):
    """drop high runs of at most `limit` ns (ringing spikes)"""
    b = bits.copy()
    k = max(1, int(limit // ns))
    d = np.flatnonzero(np.diff(b.astype(np.int8))) + 1
    edges = np.concatenate(([0], d, [len(b)]))
    for i in range(len(edges) - 1):
        if b[edges[i]] and edges[i + 1] - edges[i] <= k and edges[i] > 0:
            b[edges[i]:edges[i + 1]] = False
    return b


def decode(bits, fs, bit_ns=BIT_NS):
    """-> list of (time ns, 'byte' | 'ack', value or None); a byte with a bad stop bit is ('bad', value)"""
    ns = 1e9 / fs
    bits = deglitch(bits, ns)
    n = len(bits)
    out = []
    w = max(1, int(round(0.2 * bit_ns / ns)))

    def cell(r, k):
        c = r + (k + 0.5) * bit_ns / ns
        a, b = int(c - w), int(c + w) + 1
        return None if b > n else bits[a:b].mean() > 0.5

    rise = np.flatnonzero(~bits[:-1] & bits[1:]) + 1
    nxt = 0
    for r in rise:
        if r < nxt or bits[r:r + max(1, int(0.4 * bit_ns / ns))].mean() < 0.75:
            continue
        c1 = cell(r, 1)
        if c1 is None:
            break
        if not c1:
            out.append((r * ns, "ack", None))
            nxt = r + int(2 * bit_ns / ns) - 1
            continue
        d = [cell(r, 2 + k) for k in range(8)]
        stop = cell(r, 10)
        if None in d or stop is None:
            break
        v = sum(int(x) << k for k, x in enumerate(d))
        out.append((r * ns, "bad" if stop else "byte", v))
        nxt = r + int(10.5 * bit_ns / ns)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bin")
    ap.add_argument("--freq", type=float)
    ap.add_argument("--a", type=int, default=1, help="channel of wire A (default CH1)")
    ap.add_argument("--b", type=int, default=2, help="channel of wire B (default CH2)")
    a = ap.parse_args()
    fs = a.freq
    txt = os.path.splitext(a.bin)[0] + ".txt"
    if not fs and os.path.exists(txt):
        m = re.search(r"samples at (\d+) MHz", open(txt).read())
        fs = int(m.group(1)) * 1e6 if m else None
    fs = fs or 100e6
    data = np.fromfile(a.bin, dtype=np.uint8)
    ev = []
    for wire, ch in (("A", a.a), ("B", a.b)):
        for t, k, v in decode(((data >> (ch - 1)) & 1) == 1, fs):
            ev.append((t, wire, k, v))
    ev.sort()
    # an "00 byte" just after a byte on the other wire is that byte's acknowledgement (seen at 33 MHz)
    starts = {w: [t for t, ww, k, v in ev if ww == w and k != "ack"] for w in "AB"}
    clean = []
    for t, w, k, v in ev:
        if k == "byte" and v == 0:
            o = starts["B" if w == "A" else "A"]
            if any(300 <= t - s <= 800 for s in o):
                k, v = "ack", None
        clean.append((t, w, k, v))
    for t, w, k, v in clean:
        print("%12.2f us  %s  %s" % (t / 1000, w, "ack" if k == "ack" else ("%02x" % v) + (" (bad stop bit)" if k == "bad" else "")))
    for w in "AB":
        bs = bytes(v for t, ww, k, v in clean if ww == w and k != "ack")
        acks = sum(1 for t, ww, k, v in clean if ww == w and k == "ack")
        print("%s: %d bytes, %d acknowledgements: %s" % (w, len(bs), acks, "".join(
            chr(b) if 32 <= b < 127 else ("|" if b == 13 else "<%02x>" % b) for b in bs[:400])))


if __name__ == "__main__":
    main()
