"""Checks a Tick session made by tests/wine-test-twoports.sh: one program, two serial ports.
  named:    sources com1 and com2 (opened while Tick listened)
  attached: two different sources named "unknown (handle 0x...)" (Wine gives no device name) or COMn
Each source must carry only its own instrument's traffic (COM1 "*IDN? n", COM2 "STATUS? n"), and every
open/config/data event must carry the port and the handle.
Usage: python3 -I check_ports.py SESSION_DIR named|attached"""
import json
import os
import sys


def main(d, mode):
    sess = json.load(open(os.path.join(d, "session.json")))
    serial = [s for s in sess["sources"] if s["kind"] == "api-serial"]
    ev = [json.loads(l) for l in open(os.path.join(d, "events.jsonl"))]
    ok = True

    def bad(msg):
        nonlocal ok
        ok = False
        print("   FAIL: " + msg)

    print("   sources: " + ", ".join("%s = %s" % (s["id"], s.get("port")) for s in serial))
    if len(serial) != 2:
        bad("expected 2 serial sources, got %d" % len(serial))
    ports = {s["id"]: s.get("port", "") for s in serial}
    if len(set(ports.values())) != len(ports):
        bad("two sources share a port name")
    if mode == "named" and sorted(ports.values()) != ["COM1", "COM2"]:
        bad("expected COM1 and COM2")
    if mode == "attached":
        for p in ports.values():
            if not (p.startswith("unknown (handle 0x") or p.startswith("COM")):
                bad("unexpected name %r" % p)
    handles = {}
    text = {}
    for e in ev:
        if e.get("src") not in ports or e["kind"] not in ("open", "config", "data", "call", "close"):
            continue
        if "handle" not in e or e.get("port") != ports[e["src"]]:
            bad("event without handle or port: %s" % json.dumps(e)[:160])
            break
        handles.setdefault(e["src"], set()).add(e["handle"])
        if e["kind"] == "data":
            text[e["src"]] = text.get(e["src"], b"") + bytes.fromhex(e["hex"])
    for s, h in handles.items():
        if len(h) != 1:
            bad("%s has several handles %s" % (s, sorted(h)))
    if len(set().union(*handles.values()) if handles else set()) != 2:
        bad("the two sources do not have two different handles")
    kinds = {}
    for s, b in text.items():
        idn, stt = b"*IDN?" in b, b"STATUS?" in b
        if idn and stt:
            bad("%s carries both ports' traffic" % s)
        kinds[s] = "IDN" if idn else "STATUS" if stt else "?"
        print("   %s (%s): %d bytes, %s" % (s, ports[s], len(b), kinds[s]))
    if sorted(kinds.values()) != ["IDN", "STATUS"]:
        bad("expected one source with *IDN? and one with STATUS?, got %s" % kinds)
    if mode == "named":
        for s, k in kinds.items():
            if (ports[s] == "COM1") != (k == "IDN"):
                bad("%s has the other port's traffic" % ports[s])
    print("   ports ok" if ok else "   PORTS CHECK FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
