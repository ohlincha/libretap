"""DemoMeter and DemoInstrument in a session.  Usage: check_demo.py SESSION net|com1 [LEAST_READINGS]"""
import json, sys
src, least = sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 10
b, lost = {"in": b"", "out": b""}, 0
for l in open(sys.argv[1] + "/events.jsonl", encoding="utf-8"):
    e = json.loads(l)
    if e.get("kind") == "data" and e.get("src") == src:
        b[e["dir"]] += bytes.fromhex(e["hex"])
    if e.get("kind") == "error":
        lost += e.get("lost", 0)
out = [x for x in b["out"].decode("latin1").replace("\n", "").split("\r") if x]
ans = [x for x in b["in"].decode("latin1").replace("\n", "").split("\r") if x]
read = [x for x in ans if x.startswith("M ")]
print("   %s: %d commands, %d answers, %d readings, lost %d; first %s" % (src, len(out), len(ans), len(read), lost, out[:3]))
ok = len(read) >= least and not lost and abs(len(out) - len(ans)) <= 1 and (src != "net" or any(x.startswith("GAIN 4") for x in out))   # serial: sent before Tick came
sys.exit(0 if ok else 1)
