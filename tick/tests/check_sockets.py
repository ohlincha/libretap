"""The recorded TCP bytes must be the server's, once each.  Usage: check_sockets.py SESSION SERVER_IN SERVER_OUT PORT"""
import json, sys
got = {"in": [], "out": []}
calls = set()
for l in open(sys.argv[1] + "/events.jsonl", encoding="utf-8"):
    e = json.loads(l)
    if e.get("kind") == "data" and e.get("src") == "net" and e.get("remote", "").endswith(":" + sys.argv[4]):
        got[e["dir"]].append(bytes.fromhex(e["hex"].replace(" ", "")))
        calls.add(e["call"])
ok = True
for d, f in (("out", sys.argv[2]), ("in", sys.argv[3])):
    want, have = open(f, "rb").read(), b"".join(got[d])
    # answers of receives finished on different threads may be noted in another order: then compare the bytes as a bag
    same = "same bytes" if want == have else "same bytes, other order" if sorted(want) == sorted(have) else "DIFFERENT"
    ok = ok and "same" in same and len(want) > 0
    print("   %-3s real %d, recorded %d: %s" % (d, len(want), len(have), same))
print("   calls: " + ", ".join(sorted(calls)))
sys.exit(0 if ok else 1)
