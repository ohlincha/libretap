"""check_load.py SESSIONS LOG [--loss-ok]: every piece "fakedevices load" sent is in the session, once and in order"""
import glob, json, re, sys

sent = [int(x) for x in re.findall(r"load \S+: (\d+) pieces", open(sys.argv[2]).read())]
want, got, told, bad, runs = sum(sent), 0, 0, 0, []
for f in glob.glob(sys.argv[1] + "/*/events.jsonl"):
    for line in open(f):
        try:
            e = json.loads(line)
        except ValueError:
            bad += 1
            continue
        if e["kind"] == "data" and e["dir"] == "out":
            n = int(bytes.fromhex(e["hex"][:18]))
            if n == 0 or not runs:
                runs.append([])
            runs[-1].append(n)
        if e["kind"] == "error" and "lost" in e["text"]:
            told += int(e["text"].split()[0])
got = sum(len(r) for r in runs)
order = all(a < b for r in runs for a, b in zip(r, r[1:]))
print("sent %d, recorded %d, missing %d, told as lost %d, in order %s, broken lines %d" % (want, got, want - got, told, order, bad))
ok = order and not bad and want - got == told and want > 0
sys.exit(0 if ok and (told == 0 or "--loss-ok" in sys.argv) else 1)
