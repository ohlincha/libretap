"""What Tick recorded of tests/realwin/pair.cs, byte for byte: the net.tcp framing must run through without a gap, every
question and answer once, with the right content.
Usage: check_wcf.py SESSION PORT CALLS all|some      some: attached while it ran, so the first ones may be missing"""
import json, re, sys
path, port, calls, how = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
got, names, closed, lost = {"out": [], "in": []}, set(), 0, 0
for l in open(path + "/events.jsonl", encoding="utf-8"):
    e = json.loads(l)
    lost += e.get("lost", 0) if e.get("kind") == "error" else 0
    if e.get("src") != "net" or not e.get("remote", "").endswith(":" + port):
        continue
    if e["kind"] == "data":
        got[e["dir"]].append(bytes.fromhex(e["hex"]))
        names.add(e["call"])
    closed += e["kind"] == "close"
bad = []


def size(b, i):
    n = s = 0
    while True:
        c = b[i]
        n |= (c & 127) << s
        i, s = i + 1, s + 7
        if c < 128:
            return n, i


def framing(b):
    """(messages, offset of the first byte that does not fit; None: runs through to the end)"""
    i = n = 0
    try:
        while i < len(b):
            at, t = i, b[i]
            i += 1
            if t == 0: i += 2                               # version
            elif t in (1, 3): i += 1                        # mode, known encoding
            elif t in (2, 4, 5, 6, 8, 9):                   # via, encoding, envelopes, fault, upgrade
                k, i = size(b, i)
                i += k
                n += t == 6
            elif t not in (7, 10, 11, 12): return n, at     # end, upgrade answer, preamble ack, preamble end
        return n, None if i == len(b) else len(b)
    except IndexError:
        return n, len(b)


for d, first, mask in (("out", b"Q", 0), ("in", b"A", 0x55)):
    b = b"".join(got[d])
    seen = []
    for m in re.finditer(first + rb"(\d{6})\|", b):
        n = int(m[1])
        size_n = 3000 if n % 7 == 0 else 48
        want = bytes(((n * 31 + i) & 255) ^ mask for i in range(8, size_n))
        if b[m.end():m.end() + size_n - 8] != want:
            bad.append("%s %d: content differs" % (d, n))
        seen.append(n)
    if not seen:
        bad.append("%s: nothing recorded" % d)
        continue
    if seen != list(range(seen[0], seen[0] + len(seen))):
        bad.append("%s: numbers not one after the other, each once" % d)
    if seen[-1] != calls or (how == "all" and seen[0] != 1):
        bad.append("%s: %d to %d of %d" % (d, seen[0], seen[-1], calls))
    note = ""
    if how == "all":
        k, off = framing(b)
        note = ", framing complete" if off is None else ""
        if off is not None or k != calls:
            bad.append("%s: framing breaks at byte %s of %d after %d messages" % (d, off, len(b), k))
    print("   %-3s %d bytes, messages %d to %d%s" % (d, len(b), seen[0], seen[-1], note))
if lost:
    bad.append("%d pieces lost" % lost)
print("   calls: %s; close seen: %d" % (", ".join(sorted(names)), closed))
print("\n".join("   " + x for x in bad[:6]))
sys.exit(1 if bad else 0)
