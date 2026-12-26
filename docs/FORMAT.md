# LibreTap session format (version 1, draft)

A **session** is one recording by one recorder: LibreTap on the sniffer laptop, or Tick on the instrument's
own PC. It is a plain folder, readable without LibreTap: JSON lines, PNG/JPEG images, optional pcap.
A **project** (LibreTap) combines sessions recorded at the same time and stores the clock offsets between them.

Everything is UTF-8. Bytes on a link are lowercase hex strings. Unknown keys must be ignored by readers, so
recorders may add fields without a version change.

## Folder

```
<name>/                     e.g. 20261130-101500-cora   (any name; the folder is the session)
  session.json              who recorded, when, which sources
  events.jsonl              everything that happened, one JSON object per line, in recording order
  frames/                   screen pictures (Tick: screenshots; LibreTap: camera stills), referenced by events
  files/                    copies of files (e.g. the vendor program's settings before the session)
  raw/                      optional raw captures (pcap from dumpcap, raw bytes per serial line, sniffer dumps)
```

A recorder writes `events.jsonl` as it goes (append, flush often), so a session that ends in a crash or a
pulled USB stick is still readable up to the last complete line. A reader ignores a final incomplete line (and
skips, but counts, any other line that is not JSON).

Lines are in recording order, which is *nearly* time order: a serial-tap chunk is written when it is complete, with
the time its first bytes arrived, so it can follow a line with a later `t`. Readers sort events by `t` (stable).
LibreTap writes `t` and `kind` first on each line so the file reads well; readers must not rely on key order.

## session.json

```json
{
  "format": "libretap-session",
  "version": 1,
  "recorder": "Tick 0.1.0",              // or "LibreTap 0.1.0"
  "host": "WIN2000-LAB",                 // computer name, may be ""
  "os": "Windows 5.0 build 2195",
  "started": "2026-11-30T10:15:00.123+01:00",
  "clock": "Recorder's own wall clock; event t = seconds since 1970-01-01 UTC by that clock",
  "sources": [
    {"id": "screen", "kind": "screen", "label": "Screen 1024x768", "width": 1024, "height": 768},
    {"id": "com1", "kind": "api-serial", "label": "COM1 (VENDOR.EXE)", "process": "VENDOR.EXE"}
  ],
  "note": "",
  "t_started": 1796031300.123,           // optional: "started" as epoch seconds (LibreTap writes it)
  "ended": "2026-11-30T11:02:10.456+01:00", "t_ended": 1796034130.456,   // optional, written at the end
  "stats": {"bytes_a": 1234, "bytes_b": 5678, "chunks": 210, "stills": 340, "marks": 7, "syncs": 1},  // optional
  "demo": true                           // optional: recorded from LibreTap's demo instrument, not real hardware
}
```

Source entries carry what a reader needs to label and time their events:

```jsonc
{"id": "tap", "kind": "serial-tap", "label": "Serial tap 9600 baud 8N1",
 "names": {"a": "PC", "b": "Instrument"}, "ports": {"a": "/dev/ttyUSB0", "b": "/dev/ttyUSB1"},
 "baud": 9600, "format": "8N1", "gap_ms": 20, "raw": {"a": "raw/a.bin", "b": "raw/b.bin"}}
{"id": "camera", "kind": "camera", "label": "HD USB Camera (/dev/video2) 1920x1080", "camera": "/dev/video2",
 "width": 1920, "height": 1080, "every_s": 0.5}
```

Source kinds:

| kind | recorder | data |
|---|---|---|
| `serial-tap` | LibreTap | two listen-only lines; `dir` is `a` (PC's TX) or `b` (instrument's TX); `names` gives labels. Leads found reversed: `pc` (`a` or `b`, written by `relabel`) is the PC's line; without it, a line named exactly "PC" or "Computer" counts |
| `usb-pico` | LibreTap | Pico USB sniffer (usb-sniffer-lite or USB Sniffer Stream): `usb` events (control transfers, resets) and `data` per endpoint (below) |
| `ethernet` | LibreTap | pcapng in `raw/`; `data` per TCP chunk / UDP datagram, `packet` summaries (below) |
| `usbpcap` | LibreTap (import), Tick 0.10 | a Windows USBPcap capture: the same `usb` / `data` events as `usb-pico`. LibreTap's import writes them to `events.jsonl`; Tick leaves the capture as a file (below) |
| `camera` | LibreTap | stills of the instrument PC's screen |
| `logic` | LibreTap | logic analyser captures (8 digital inputs): `logic` events, samples in `raw/logic_NNN.bin` (below) |
| `screen` | Tick | screenshots (full frames and changed regions) |
| `api-serial` | Tick | calls the vendor program makes on a COM port |
| `api-net` | Tick | socket calls (send/recv/connect); with `"tls": true`, decrypted TLS (SSL_read/SSL_write) |
| `api-usb` | Tick | DeviceIoControl/ReadFile/WriteFile on non-COM device handles |
| `api-file` | Tick | files the vendor program opens, reads and writes (names, sizes; contents optional) |
| `input` | Tick | mouse clicks, key presses (key names only, never typed text), active window title |

## events.jsonl

Every event has `t` (float seconds, Unix epoch, recorder's clock, at least millisecond precision) and `kind`.
Most have `src` (a source id). Kinds:

```jsonc
{"t":1796031300.123,"kind":"data","src":"tap","dir":"a","hex":"2a49444e3f0d","end":1796031300.129}
                                    // bytes seen on a line; t = first bytes arrived, end (optional) = last bytes
{"t":…,"kind":"data","src":"com1","dir":"out","hex":"…","call":"WriteFile","n":6}    // Tick: program wrote
{"t":…,"kind":"data","src":"com1","dir":"in","hex":"…","call":"ReadFile","n":11}     // Tick: program read
{"t":…,"kind":"config","src":"com1","baud":9600,"bits":8,"parity":"N","stop":1,
      "rts":"handshake","dtr":"on","timeouts":{"read_interval":50}}                   // port settings changed
{"t":…,"kind":"open","src":"com1","path":"\\\\.\\COM1","ok":true}                       // handle opened/closed
{"t":…,"kind":"close","src":"com1"}
{"t":…,"kind":"call","src":"usb0","call":"DeviceIoControl","code":"0x00220004","in":"…","out":"…"}
{"t":…,"kind":"frame","src":"screen","file":"frames/000123.png","full":false,"x":10,"y":20,"w":300,"h":40}
{"t":…,"kind":"frame","src":"camera","file":"frames/cam_000045.jpg","full":true}
{"t":…,"kind":"input","src":"input","what":"click","button":"left","x":512,"y":300,"window":"Scan settings"}
{"t":…,"kind":"input","src":"input","what":"window","title":"Scan settings"}
{"t":…,"kind":"mark","n":3,"note":"integration time 1 s"}                              // operator or agent mark
{"t":…,"kind":"sync","n":1}                                                             // Sync button (manual sync)
{"t":…,"kind":"status","text":"COM1 opened by VENDOR.EXE"}                              // human-readable notes
{"t":…,"kind":"error","text":"camera disconnected"}
```

Serial tap: a chunk ends after `gap_ms` of silence on its line, or as soon as the other line starts talking. The
raw bytes of each line are also in `raw/a.bin` and `raw/b.bin` (no timing). A `config` event at the start records the
line settings the tap listened with.

Camera stills (LibreTap): a full-resolution JPEG every `every_s` seconds while the picture changes, and at least one
every 5 s when it does not; always `full: true`. `t` is when the frame reached the laptop (a frame or two late).

USB through the Pico sniffer (`usb-pico`, LibreTap). The Pico runs one of two firmwares; LibreTap asks which (`v`)
and the source entry says so (`firmware`, `mode`):
- usb-sniffer-lite (`"mode":"capture"`): one capture per recording (the sniffer holds 232 kB). Its text dump is kept
  in `raw/usb_cap.txt`; `t_ms` is the time in the dump (ms since the capture's first frame), and `t` = when Record
  started the capture + `t_ms` (about ±50 ms).
- USB Sniffer Stream (`"mode":"stream"`, LibreTap's own, `firmware/pico-usb-sniffer/`): continuous. The Pico drops
  SOFs and NAKed polling and streams everything else as records (below), kept as received in `raw/usb_stream.bin`;
  events are written while recording. `t_ms` is ms since the stream's HELLO record (the Pico's microsecond timer);
  `t` maps that timer to the recorder's clock using the records the Pico sends as soon as it makes them (smallest
  delay over the last 30 s; about ±2 ms). If the Pico's buffers overflow, a `usb` event says so:
  `{"t":…,"kind":"usb","src":"usb","what":"lost 12 packets: the sniffer's buffers were full (12 not captured, 0 not sent)","lost":12,"t_ms":…}`
  (and an `error` event the first time).

Both give the same events: their decoded transfers. `dir` is `out` (host → device, i.e. the PC's side) or `in`;
`addr` is the device address, `ep` the endpoint number; `what` says it in words.

```jsonc
{"t":…,"kind":"usb","src":"usb","addr":5,"ep":0,"dir":"out","what":"FTDI SET_BAUD_RATE wValue=0x4138 … (about 9600 baud)","t_ms":12.3}
{"t":…,"kind":"usb","src":"usb","addr":0,"ep":0,"dir":"in","what":"GET_DESCRIPTOR device #0: USB 2.00, VID 0403 PID 6001, …"}
{"t":…,"kind":"usb","src":"usb","what":"bus reset"}
{"t":…,"kind":"data","src":"usb","addr":5,"ep":2,"dir":"out","what":"bulk 6 bytes","hex":"4d4541533f0d","t_ms":14.0}
{"t":…,"kind":"data","src":"usb","addr":5,"ep":1,"dir":"in","what":"bulk 12 bytes","hex":"…"}   // FTDI status bytes removed
```

USB events also carry `setup` (the 8 setup bytes of a control transfer, hex) and `dev` (the device's `vid:pid` when
the capture saw its descriptor). Imported USBPcap captures (`usbpcap`) keep only the devices chosen when importing
(by USB id or address; hubs optionally); the source entry lists them (`devices`) and counts the left-out transfers
(`dropped_transfers`). Bulk transfers of USB-serial bridges are joined into lines there (until CR/LF, a 0.3 s pause
or the other direction), since such bridges often carry one character per transfer.

Tick (0.10) records USB with USBPcap into `usb.pcap` (link type 249) in the session folder, holding only the chosen device;
`events.jsonl` has no copy of it. Its source entry: `{"id":"usb","kind":"usbpcap","file":"usb.pcap","name":"Lab Instrument",
"device":"1234:5678","pcap_clock":"UTC","pcap_offset_us":-1500}`. A packet's time + `pcap_offset_us` is the session's `t`.
`pcap_offset_end_us` is the same offset measured at Stop (absent after a crash): less than 1 s from the first, the clocks
drifted and the offset goes evenly from one to the other between `started` and `ended`; otherwise the first one counts.
LibreTap reads the file when it opens the session and shows its transfers among the other events. The last packet can be
incomplete (computer switched off): readers use what comes before it.

Control transfers (endpoint 0) are `usb` events, with the data stage in `hex` except for descriptors (decoded in
`what`). Bulk and interrupt payload is `data`, merged per endpoint until a short packet or a 10 ms pause (interrupt:
one report each). `truncated: true` marks data the sniffer cut short (its "limit to 16 bytes" display setting).
Source entry: `{"id":"usb","kind":"usb-pico","port":"/dev/ttyACM0","speed":"full","raw":"raw/usb_cap.txt","settings":{…},
"firmware":"usb-sniffer-lite","mode":"capture"}`; with USB Sniffer Stream `"raw":"raw/usb_stream.bin"`,
`"firmware":"USB Sniffer Stream 1.0.0"`, `"mode":"stream"` (sessions from before 2026-11-27 have neither key: capture).

`raw/usb_stream.bin` (USB Sniffer Stream, protocol 1) is a sequence of records, little-endian:
`0xA5, type (1 byte), length (2), time (4: µs, the Pico's timer, wraps after 71.6 min), payload (length bytes),
CRC-16/CCITT-FALSE (2; poly 0x1021, init 0xFFFF, over type to the end of the payload)`. A reader that meets a bad
header or CRC skips one byte and looks for the next 0xA5. Types: 1 HELLO (u8 protocol, u8 speed 0 low / 1 full,
u8 flags bit 0 = idle traffic kept, u8 0, u32 capture buffer bytes, u32 output buffer bytes, firmware name);
2 PACKET (u8 error flags: 1 stuffing, 2 CRC, 4 PID, 8 sync, 16 bit count, 32 size, 128 truncated; then the packet
from its PID byte: tokens and SOF PID + 2 bytes, data PID + data + CRC16, handshakes the PID); 3 RESET; 4 KEEPALIVE
(low speed, only with idle traffic kept); 5 LOST (u32 packets not captured, u32 records not sent); 6 STATUS once a
second and 8 END at the stop (u32 frames, u16 last frame number or 0xFFFF, u32 idle packets dropped, u32 packets
sent, u32 packets with errors, u32 lost not captured, u32 lost not sent, u8 capture buffer peak %, u8 output buffer
peak %); 7 TEXT (replies to commands). PACKET times are when the packet started on the bus. `LibreTapCLI decode-usb
raw/usb_stream.bin` decodes a stream file again.

Ethernet (`ethernet`, LibreTap): dumpcap writes `raw/eth_NNNNN_<date>.pcapng` (a ring of files, 50 MB each, 20 at
most). TCP is reassembled per connection and direction (out-of-order segments held back, retransmitted bytes dropped)
and cut into chunks like the serial tap; UDP is one `data` event per datagram. `dir` `a` = towards the instrument
(to `instrument_ip` when one is set; else from the side that opened the connection, or from the higher port),
`b` = from it. Everything else worth a line is a `packet` event; pure TCP acknowledgements are only counted.

```jsonc
{"t":…,"kind":"data","src":"eth","dir":"a","proto":"tcp","conn":"192.168.0.10:50000 → 192.168.0.20:5025","hex":"2a49444e3f0a","end":…}
{"t":…,"kind":"data","src":"eth","dir":"b","proto":"udp","conn":"192.168.0.10:40000 → 192.168.0.20:5000","hex":"504f4e47"}
{"t":…,"kind":"packet","src":"eth","proto":"arp","text":"ARP: who has 192.168.0.20? tell 192.168.0.10"}
{"t":…,"kind":"packet","src":"eth","proto":"tcp","text":"TCP connection opened: 192.168.0.10:50000 → 192.168.0.20:5025"}
```

`conn` is always written PC side first. Source entry: `{"id":"eth","kind":"ethernet","interface":"eno1",
"instrument_ip":"192.168.0.20","names":{"a":"PC","b":"Instrument"},"raw":"raw/eth_*.pcapng","gap_ms":20}`. Packet
times are the capturing computer's clock, the same clock as the other LibreTap events.

Logic analyser (`logic`, LibreTap): an 8-channel Pico board (the open LogicAnalyzer firmware, protocol 6). Each
saved capture is one `logic` event and two files: `raw/logic_NNN.bin`, one byte per sample (bit n = channel n,
CH1 = bit 0), and `raw/logic_NNN.json`, its description. `t` is when the capture arrived at the laptop (the trigger
was at most the window's length plus the transfer time, about 0.6 s for a full buffer, earlier).

```jsonc
{"t":…,"kind":"logic","src":"logic","file":"raw/logic_001.bin","meta":"raw/logic_001.json","samples":390000,
 "rate_hz":100000000,"text":"3.9 ms at 100 MHz, rising edge on CH1"}
// raw/logic_001.json
{"format":"libretap-logic","version":1,"samples":390000,"rate_hz":100000000,
 "trigger_index":39000,                  // the sample where the trigger edge is (10 for an immediate capture)
 "valid_from":0,                         // samples before this were not filled by the board (they read 0): no data
 "triggered":true,"trigger":"rising edge on CH1",   // "immediate" when captured at once
 "t":1796031300.1,"board":"LOGIC_ANALYZER_PICO_2_V6_0","port":"/dev/ttyACM0",
 "channels":[{"bit":0,"name":"pin 1","shown":true}, …],   // the names given in LibreTap, all 8 channels
 "summary":"…"}                          // the per-channel summary as text
```

Source entry: `{"id":"logic","kind":"logic","label":"Logic analyser board","board":"LOGIC_ANALYZER_PICO_2_V6_0",
"port":"/dev/ttyACM0"}` (`"demo": true` and `"simulated": true` in the capture for the simulated board). A capture
saved while nothing is recorded becomes a recording of its own (`<date-time>-logic`) with just that event.

Screen frames: the first frame and every Nth (default every 60th stored frame) are `full: true`; the others are
changed regions to be painted over the previous picture. A reader rebuilds the screen at time T by taking the
last full frame before T and painting the later regions up to T. Unchanged screenshots are not stored at all.
Tick details: one screenshot can give several region frames; they have the same `t` and follow each other in the
file. Full frames also carry `x`, `y` (0) and `w`, `h`. Tick also stores a full frame when more than half the screen
changed, and its own window is painted flat grey in the pictures (`"tick": {"tick_window_masked": true}` in
session.json) because its clock changes ten times a second. PNG files are 8-bit RGB.

Tick session details (Tick 0.2; `recorder` is `"Tick 0.2.0"`, or `"TickEyes 0.4.1"` for the screen-only build, called TickScreen before 0.4.1):
- session.json is rewritten when a source appears during recording (an `api-serial` source when the program first
  opens a COM port) and at the end (`ended`). It also has `utc_offset_min` (the PC's offset from UTC at the start)
  and `tick` (its screenshot options). `tick.capture` is `"screen"` (whole screen, the default) or
  `"program-windows"`: only the vendor program's visible top-level windows (dialogs included) are in the pictures,
  everything else is black (0,0,0); `tick.capture_process` then names that program (`""` while none is chosen:
  pictures are all black). Changes of the chosen program are also noted as `status` events. Folder name: `YYYYMMDD-HHMMSS-<computer name in lowercase>`.
- `api-serial` source ids are the port in lowercase (`com1`), one source per port. Since Tick 0.9.3 each source has
  `port` (`"COM1"`), and every `open`, `config`, `call`, `close` and `data` event carries `port` and `handle`
  (`"0x1C4"`, the program's handle). A port that was already open when Tick attached is named from its device
  (`\Device\Serial0` → `COM1` through `HKLM\HARDWARE\DEVICEMAP\SERIALCOMM`; its `open` event has `device`); when
  that cannot be found out it is `"unknown (handle 0x1C4)"`, source id `com-h1c4`, never another port's name.
  Tick 0.9.2 and older: `com-attached`, or the name the finder gave, for every such port together, and no
  `handle` in the events (two ports opened before Tick attached cannot be told apart afterwards).
- `data`: `call` is `ReadFile`, `WriteFile`, `GetOverlappedResult` (an overlapped read completed),
  `ReadFile (overlapped, seen late)` (completion noticed only when the program reused its OVERLAPPED; `t` is late)
  or `TransmitCommChar`. Reads add `req` (bytes asked for); reads that return 0 bytes are not recorded. Writes are
  recorded when the call is made with all bytes passed; `written` is added if fewer were written, `pending: true`
  for overlapped writes still in progress.
- `config` from Tick names the `call`: `SetCommState` (baud, bits, parity `N/O/E/M/S`, stop `1`/`1.5`/`2`, rts
  `off/on/handshake/toggle`, dtr `off/on/handshake`, optional `cts_flow`, `dsr_flow`, `xonxoff` `in/out/both` with
  `xon`/`xoff` byte values), `SetCommTimeouts` (`timeouts` with `read_interval`, `read_total_multiplier`,
  `read_total_constant`, `write_total_multiplier`, `write_total_constant`, in ms), `EscapeCommFunction` (`dtr` or
  `rts` `on`/`off`, `xoff_sent`/`xon_sent`) or `SetCommBreak` (`break` `on`/`off`). `ok: false` when the call failed;
  `current: true` for the settings read from a port when attaching.
- `open` adds `error` (Windows error code) when `ok` is false and `overlapped: true` for overlapped handles.
- `call` events: `PurgeComm` (`flags`, hex), `SetupComm` (`in_queue`, `out_queue`), `DeviceIoControl` on a COM handle.
- `status`/`error` texts tell when Tick started the program, when its listener became active, when the program
  ended (with exit code), and when listener records were lost because Tick could not keep up; that
  `error` event has the number in `lost` too, and `session.json` has the sum in `lost` (from Tick 0.9.7; absent: none).
- Network (Tick 0.4, `api-net`): one source `net` per program (`"process"`). Events carry `conn` (a connection id
  like `n3`, one per socket), `proto` (`tcp`/`udp`), `local` and `remote` (`"192.168.0.20:5000"`,
  `"[fe80:0:0:0:0:0:0:1]:5000"`): `open` (`call` `connect` or `accept`, `ok`, `error` = system error number),
  `data` (`dir` `out`/`in`, `hex`, `n`, `call` = `send`, `recv`, `sendto`, `recvfrom`, `WSASend`, `WSARecv`,
  `WSASendTo`, `WSARecvFrom`, `sendmsg`, `recvmsg`, `read`, `write`; `req` for receives; a send's `hex`
  and `n` are the bytes that really went out; `pending: true` for sends still in progress, with `send`, a number; for UDP `remote` is the datagram's peer), `close`.
  From Tick 0.9.8 a send that was refused or cut short is noted by a `call` event (`call` as above, `asked`, `sent` in
  bytes); if it has the `send` number of earlier `pending` data of that `conn`, only the first `sent` bytes of that
  data went out. Older Ticks: such a send's bytes are all in `hex`, with `sent` (not for overlapped sends).
  Example: `{"t":…,"kind":"data","src":"net","conn":"n1","proto":"tcp","local":"127.0.0.1:2920","remote":
  "127.0.0.1:5800","dir":"out","hex":"2a49444e3f0d","call":"send","n":6}`.
- TLS, decrypted (Tick 0.9, part of Network): when the program encrypts through OpenSSL (an OpenSSL DLL such as
  `ssleay32.dll`/`libssl-*.dll`, or OpenSSL 0.9.8/1.0.x built into a vendor DLL), Tick also records what goes in and
  out *before* encryption. One more source `tls` per program, `kind` `api-net` with `"tls": true` and label
  `TLS decrypted (PROGRAM)`, with the same events as `net`: `conn` is one id per TLS connection (`t1`, `t2`, ...),
  `local`/`remote` are the addresses of its socket (when Tick could tell which socket that is), `call` is
  `SSL_write`/`SSL_read` for `data`, `SSL_connect` for `open` (written when the handshake completed or at the first
  data; `ok: false` when the connection was given up before its handshake completed, e.g. a refused certificate) and
  `SSL_free` for `close`. The same bytes, encrypted, are in `net` as usual (a different `conn`).
  Example: `{"t":…,"kind":"data","src":"tls","conn":"t1","proto":"tcp","local":"10.10.0.2:49230","remote":
  "10.10.0.1:8443","dir":"out","hex":"504f5354202f736f61702f…","call":"SSL_write","n":1187}`.
- USB and other devices (Tick 0.4, `api-usb`): one source per device handle path, with `device` (the path); ids like
  `usb-vid_0403-pid_6001` (Windows `\\?\usb#vid_…&pid_…#…`), `hid-vid_046d-pid_c52b-mi_02`, `dev-<driver name>`
  (Windows `\\.\Name` vendor drivers), `usb-001-004` (Linux `/dev/bus/usb/001/004`), `hidraw0`, `usbtmc0`.
  `open`/`close`; `data` from ReadFile/WriteFile (`read`/`write`); pipe/bulk/interrupt transfers as `data` with
  `endpoint` (`"0x81"`; bit 7 = in) and `call` (`WinUsb_ReadPipe`, `WinUsb_WritePipe`, `ioctl USBDEVFS_BULK`,
  `ioctl USBDEVFS_SUBMITURB` for OUT, `ioctl USBDEVFS_REAPURB` for IN); HID reports as `data` with `report`
  (`feature`/`input`/`output`, `call` `HidD_…`; the first byte is the report id); control transfers as `data` with
  `transfer: "control"`, `setup` (8 bytes hex), `request_type`, `request`, `value`, `index`, `length` and the data
  stage in `hex`; `ok: false` when the call failed (then `hex` of an IN transfer is empty); other device ioctls as
  `call` events (`DeviceIoControl` / `ioctl`, `code`, `in`, `out`).
- Interface cards (Tick 0.8, *Interface card* box; same `api-usb` sources and events, no new kinds): a device of a
  vendor driver that the program had open before Tick attached is named by its kernel name, `path`/`device`
  `\Device\Name` (id `dev-name`, the same id as a later `\\.\Name` open of it), with a `status` line "... was
  opened by the program before Tick attached". A `DeviceIoControl` whose output arrives later (overlapped, as
  cards often deliver data) gives two `call` events: one when it is made (`in`, empty `out`) and one when its output
  is in (empty `in`, `out`). At most 32 kB of `in` and of `out` per control request and 256 kB per `read`/`write`
  are kept; the first longer one on a device gets a `status` line saying so. `status` lines also note a program
  mapping `\Device\PhysicalMemory` (address and size), whose data no event can show.
- Tick for Linux (0.3) writes the same format. `os` is like `"Linux 6.12.1 x86_64"`. Its `api-serial` sources are
  named after the device (`/dev/ttyUSB0` -> id `ttyusb0`, `/dev/pts/3` -> `pts3`, a path outside /dev -> its file name)
  and carry `device` (the path). `data` calls are `read`, `write`, `readv`, `writev`. `config` events come from
  `tcsetattr` or `ioctl TCSETS` (`baud`, `bits`, `parity`, `stop`, `rts: "handshake"` + `cts_flow` for RTS/CTS,
  `xonxoff`, `raw` or `canonical`, `vmin`, `vtime`, and the raw `termios` flags) or from `ioctl TIOCMSET/TIOCMBIS/
  TIOCMBIC` (`dtr`, `rts` `on`/`off`) and `ioctl TIOCSBRK/TIOCCBRK`/`tcsendbreak` (`break`); `call` events from
  `tcflush` (`queue` `in`/`out`/`both`) and other ioctls (`code`). A failed open of a serial-looking device is an
  `open` event with `ok: false` and `error` (text). Screen sources are labelled with the X display; `cursor` is false
  (the pointer is not drawn on Linux). `tick/program-output.log` holds the started program's terminal output when
  Tick runs with its terminal UI.
- `files/` holds the program's small settings files (`*.ini`, `*.cfg`, `*.cnf`, `*.conf`, `*.set`, `*.par`, `*.prm`
  from its folder, up to 1 MB each) copied before it started; `tick/` holds the listener Tick loaded into the program: `TickHook.dll`, or for a
  64-bit program `TickHook64.dll` and `TickHelper64.exe` (readers ignore this folder).

## Projects (recordings)

Every LibreTap recording is a project folder: `project.json` and the session folders inside it. Sessions added
later (Tick's, from a USB stick) are copied in, so a recording is always one folder to keep or send.

```
20261130-101500/
  project.json
  20261130-101500-libretap/          LibreTap's session (the reference clock)
  20261130-101448-WIN2000-LAB/       a Tick session, added
```

```json
{"format": "libretap-project", "version": 1, "name": "20261130-101500",
 "clock": "project_time = t + offset + drift * (t - t0), per session",
 "sessions": [
   {"path": "20261130-101500-libretap", "offset": 0, "drift": 0, "t0": 1796031300.1, "how": "reference", "match": {}},
   {"path": "20261130-101448-WIN2000-LAB", "offset": 3587.6575, "drift": 7.995e-05, "t0": 1796027712.4,
    "how": "traffic", "match": {"matches": 1241, "residual": 0.0009, "confidence": 0.98, "message": "…"}}]}
```

`path` is relative to the project folder (absolute when outside it). `how` is `reference`, `traffic`, `sync`, `manual`
or `none` (not matched yet).

## Clock matching (projects)

Each recorder uses its own clock. A LibreTap project stores, per session, `offset` and `drift` so that
`project_time = t + offset + drift * (t - t0)`. They come from:
1. **traffic matching**: the same bytes in a Tick `api-serial` session and a LibreTap `serial-tap` session
   (several matches give the drift);
2. **manual sync**: `sync` events with the same `n` pressed on both at the same moment (about ±0.3 s).

Traffic matching in LibreTap 0.1: each data event of one session (both directions: `out`↔`a`, `in`↔`b`) is looked
up in the other session's byte stream of the same direction; every place it occurs gives a candidate time
difference. A histogram (0.1 s bins, each event's vote shared among its candidates) finds the true difference even
for a program that polls the same command over and over (the answers carry unique readings). Then a line is fitted
through the closest candidate of each write (`out`/`a` only; reads reach Tick late), with shrinking windows, giving
offset and drift (drift only when the matches span 30 s or more). The median lag of the reads is reported as
`read_lag`. A result counts when at least 3 pieces agree and the best difference clearly beats the next best
(`confidence` > 0.6); otherwise Sync presses are used.
