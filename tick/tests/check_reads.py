"""fakedevices "reads": every session with them must hold each read of the device once, in order, with its own bytes.
Of those whose buffer another thread wiped and freed at once ("free read N") some may be missing (LOST).  Through a completion
port (100 to 199) none may be wrong.  By event (0 to 99) the other thread waits before the read starts: Tick cannot know that it was
told, so these may be wrong (README, "limits"); the program must live through it, that is all.
Usage: check_reads.py SESSIONS_DIR HOW_MANY"""
import glob, json, sys
n, ok = 0, True
want = [b"%s read %06d" % (w, i) for w in (b"wait", b"port") for i in range(100)]
for f in sorted(glob.glob(sys.argv[1] + "/*/events.jsonl")):
    ev = [json.loads(l) for l in open(f, encoding="utf-8")]
    if not any("TickTestReads" in json.dumps(e) for e in ev):
        continue
    n += 1
    have = [bytes.fromhex(e["hex"].replace(" ", "")) for e in ev if e.get("kind") == "data" and e.get("dir") == "in"]
    free = [b for b in have if not b.startswith((b"wait", b"port"))]
    have = [b for b in have if b.startswith((b"wait", b"port"))]
    known = [b"free read %06d" % i for i in range(200)]
    first = min([i for i, b in enumerate(free) if b in known[100:]], default=len(free))     # from here on: the port
    port = free[first:]
    good = have == want and port == [b for b in known[100:] if b in set(port)] and len(port) > 50
    print("reads with the buffer freed at once: by event %d, of which wrong %d; by port %d of 100, wrong %d" % (
        first, len([b for b in free[:first] if b not in known]), len(port), len([b for b in port if b not in known])))
    ok = ok and good
    print("reads: %d recorded, %d of %d right: %s" % (len(have), len(set(have) & set(want)), len(want), "ok" if good else "WRONG"))
sys.exit(0 if ok and n == int(sys.argv[2]) else 1)
