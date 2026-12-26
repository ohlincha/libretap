"""check_usb.py SESSION MINIMUM: usb.pcap of tests/fakeusbpcapcmd.c, byte by byte; only the chosen device's packets"""
import json, struct, sys
s, least = sys.argv[1], int(sys.argv[2])
d = open(s + "/usb.pcap", "rb").read()
src = [x for x in json.load(open(s + "/session.json"))["sources"] if x["id"] == "usb"][0]
assert src["file"] == "usb.pcap" and src["device"] == "1234:5678" and "pcap_offset_us" in src, src
assert d[:4] == b"\xd4\xc3\xb2\xa1" and struct.unpack_from("<I", d, 20)[0] == 249 and b"SECRET" not in d
at, cmd, ans, intr, ctl, addrs = 24, [], [], 0, 0, []
while at < len(d):
    n = struct.unpack_from("<I", d, at + 8)[0]
    p = d[at + 16:at + 16 + n]
    assert len(p) == n, "last packet cut off"
    h, a, ep, ty = p[0], p[19], p[21], p[22]
    if a not in addrs: addrs.append(a)
    if ty == 3 and ep == 2 and len(p) > h: cmd.append(p[h:])
    elif ty == 3 and ep == 0x81: ans.append(p[h:])
    elif ty == 1: assert p[h:] == b"\1\2\3"; intr += 1
    elif ty == 2: ctl += 1
    at += 16 + n
nums = [int(x[3:]) for x in ans]
assert all(b == a + 1 or b == 1 for a, b in zip(nums, nums[1:])), "a packet is missing"
assert len(ans) >= least and abs(len(cmd) - len(ans)) <= len(addrs) and ctl >= 2, (len(cmd), len(ans), ctl)
if len(sys.argv) > 3:                       # stopped with Stop: how far the clocks went apart, too
    assert abs(src["pcap_offset_end_us"] - src["pcap_offset_us"]) < 1000000, src
print("usb.pcap: %d bulk pairs, %d interrupt, %d control, addresses %s: ok" % (len(ans), intr, ctl, addrs))
