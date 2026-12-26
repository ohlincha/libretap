#!/usr/bin/env python3
"""make_usb_session.py OUT.zip: a synthetic Tick session with a USB recording (tests/data/usb-session.zip).

Known bytes at known times, checked by tests/test_tickusb.cpp. The capture's clock is 1.234567 s behind the session's:
  step i = 0..49 at 1 + 0.1 i s after the session's start (T0):
    +0.000 bulk OUT, endpoint 2: "CMD%05d" (completed at +0.001, empty)
    +0.004 bulk IN, endpoint 1: 256 bytes, (k * 7 + i) mod 256
    +0.006 interrupt IN, endpoint 3: i, 255 - i, 0
    every 10th: +0.002 vendor control OUT, request 9, value i, two bytes a5 i; +0.0075 a left click at (i, 2 i)
    every 25th: +0.008 a screen picture
"""
import io, json, struct, sys, zipfile, zlib

T0, OFFSET = 1767225600, 1234567                                # µs


def packet(us, irp, inwards, ep, kind, data=b"", stage=None):
    head = struct.pack("<HQIHBHHBBI", 28 if kind == 2 else 27, irp, 0, 8, int(inwards), 1, 5, ep, kind, len(data))
    if kind == 2:
        head += bytes([stage])
    body = head + data
    us += T0 * 1000000 - OFFSET
    return struct.pack("<IIII", us // 1000000, us % 1000000, len(body), len(body)) + body


def control(us, irp, setup, out=b"", back=b""):
    ep = setup[0] & 0x80
    return packet(us, irp, False, ep, 2, setup + out, 0) + packet(us + 300, irp, True, ep, 2, back, 3)


def png(shade):
    def chunk(name, d):
        return struct.pack(">I", len(d)) + name + d + struct.pack(">I", zlib.crc32(name + d))
    rows = b"".join(b"\0" + bytes([shade]) * 16 for _ in range(8))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 8, 8, 0, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


device = bytes.fromhex("1201000200000040341278560001000000 01")
pcap = struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, 249)
pcap += control(500000, 1, bytes.fromhex("8006000100001200"), back=device)
events, frames, irp = [], {}, 10
for i in range(50):
    at = 1000000 + 100000 * i
    pcap += packet(at, irp, False, 2, 3, b"CMD%05d" % i) + packet(at + 1000, irp, True, 2, 3)
    if i % 10 == 0:
        pcap += control(at + 2000, irp + 1, struct.pack("<BBHHH", 0x40, 9, i, 0, 2), out=bytes([0xA5, i]))
        events.append((at + 7500, {"kind": "input", "src": "input", "what": "click", "button": "left", "x": i, "y": 2 * i, "window": "Scan"}))
    pcap += packet(at + 4000, irp + 2, True, 0x81, 3, bytes((k * 7 + i) % 256 for k in range(256)))
    pcap += packet(at + 6000, irp + 3, True, 0x83, 1, bytes([i, 255 - i, 0]))
    if i % 25 == 0:
        name = "frames/%06d.png" % (len(frames) + 1)
        frames[name] = png(40 + i)
        events.append((at + 8000, {"kind": "frame", "src": "screen", "file": name, "full": True, "x": 0, "y": 0, "w": 16, "h": 8}))
    irp += 4
session = {
    "format": "libretap-session", "version": 1, "recorder": "Tick 0.10.0", "host": "TESTPC", "started": "2026-01-01T00:00:00.000+00:00",
    "t_started": float(T0), "sources": [
        {"id": "screen", "kind": "screen", "label": "Screen"}, {"id": "input", "kind": "input", "label": "Mouse and keys"},
        {"id": "usb", "kind": "usbpcap", "file": "usb.pcap", "name": "Lab Instrument", "device": "1234:5678", "pcap_clock": "UTC", "pcap_offset_us": OFFSET}]}
lines = "".join(json.dumps({"t": T0 + us / 1e6, **e}) + "\n" for us, e in events)
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    for name, data in [("session.json", json.dumps(session, indent=1).encode()), ("events.jsonl", lines.encode()), ("usb.pcap", pcap), *frames.items()]:
        z.writestr(zipfile.ZipInfo("20260101-000000-TESTPC/" + name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_STORED if name.endswith(".png") else zipfile.ZIP_DEFLATED)
