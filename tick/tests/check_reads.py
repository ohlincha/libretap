"""fakedevices "reads": every session with them must hold each read of the device once, in order, with its own bytes.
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
    good = have == want
    ok = ok and good
    print("reads: %d recorded, %d of %d right: %s" % (len(have), len(set(have) & set(want)), len(want), "ok" if good else "WRONG"))
sys.exit(0 if ok and n == int(sys.argv[2]) else 1)
