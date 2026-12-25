# What LibreTap can record, and what it does with it

- **Serial tap**: a passive two-lead DB-9 tap and two USB-serial adapters (one per direction). The adapters only
  listen; nothing is ever sent.
- **USB sniffer**: a Raspberry Pi Pico spliced into the instrument's USB cable (low/full speed). With LibreTap's own
  firmware ([USB Sniffer Stream](../firmware/pico-usb-sniffer/), a fork of usb-sniffer-lite) it records continuously
  like the other sources; with usb-sniffer-lite it captures in short pieces (Record, one action, Stop). Control requests are named
  (descriptors, CDC, FTDI/CH34x/PL2303/CP210x), data is shown per endpoint.
- **Ethernet**: a switch with port mirroring (e.g. TP-Link TL-SG105E) copies the instrument's and the PC's traffic to
  the laptop; Wireshark's dumpcap captures it, LibreTap shows the TCP/UDP conversations like serial traffic.
- **Camera**: a full-resolution still of the instrument PC's screen every half second (only when it changes).
  LibreTap finds the screen in the picture and says under the live view whether its text is readable (*Text
  readable*, *Too blurred*, *Too bright*, …). *Optimise picture* sets exposure and focus for the screen;
  *Picture…* has the camera's settings and the screen region (draw it if it is not found). The camera starts
  from its own defaults and gets its previous settings back when LibreTap closes it. Settings: Linux cameras
  only for now; the readability check works on every system.
- **Tick**: a small companion program for the old PC itself (Windows 2000 to 11, separate project) records the
  screen and the vendor program's port calls in the same format. *Add Tick session…* combines its folder with
  LibreTap's recording; the clocks are lined up automatically from the traffic both saw, or with the Sync button.
  Tick comes inside LibreTap's installers: *Copy Tick to a USB stick…* (or `LibreTapCLI tick copy FOLDER`) puts it
  on a stick for the old PC. It is also a separate download on the releases page (`Tick-…-Windows.zip`,
  `tick-…-linux-x86_64.tar.gz`), for those who only need Tick.
- **Logic analyser**: an 8-channel Raspberry Pi Pico board running the open-source LogicAnalyzer firmware
  (100 MHz, 393 216 samples, inputs buffered by a 74LVC245) shows up under Connections; *Logic view* shows its
  inputs like a digital scope: **Run** repeats captures about every 2 s, **Single** takes one; trigger Auto
  (an edge, else at once after 2.5 s; the board reports a capture about every 2 s), Normal or Immediate; windows from 10 µs to 100 ms; wheel to zoom, drag to
  move, a readout of the pulse under the mouse (width, period, frequency). Each channel gets a name ("pin 2")
  and a line: steady high/low, or pulses with the shortest and commonest widths. *Save capture* puts it into the
  running recording (or a recording of its own); *Export…* writes CSV or VCD (PulseView, GTKWave).
  `LibreTapCLI logic` does the same from the terminal. The demo has a simulated board.
- **USBPcap import**: a Wireshark/USBPcap capture made on the instrument PC, only the chosen devices (keyboards
  and USB sticks stay out).
- **Before and after**: select a message and the screen is shown just before it and just after it, side by side,
  with what changed outlined: a setting changed on the screen before a command, a reading appears after an answer.
- **Marks**: press Mark (space bar) and say what you are about to change; marks appear on the timeline.
- **Agents**: everything works from the command line, also against the running window:
  `LibreTapCLI status | start | mark "note" | sync | stop | ports | sessions | show | match | import`, all with
  `--json`.
- **Analysis** (the second half): questions and answers with repeats folded, compare two moments byte by byte,
  clues per kind of message (framing, length fields, checksum and CRC candidates, values that follow the marks),
  key frames of the screen, an export for an assistant, and **protocol descriptions** (a small JSON file per
  instrument, [docs/PROTOCOL-FORMAT.md](PROTOCOL-FORMAT.md)) that turn each message into a sentence and show
  how much is explained. All in the window (Analyze) and on the command line.
- **For AI assistants**: [AGENTS.md](../AGENTS.md) — commands, workflow with the operator, safety rules.
- **Cora 5000 example**: `LibreTap --demo cora` opens a real (filtered) recording of an Anton Paar Cora 5000 Raman
  spectrometer's vendor software with its protocol description (95 % of the bytes explained).
- **Demo**: no hardware? `LibreTap --demo` (or Help ▸ Demo) records a simulated instrument.

## Hardware

Printable build guides (PDF, A4) for scientists who have never soldered, with drawings for every step:

- [Serial tap: build guide](hardware/serial-tap-build.pdf): the passive DB-9 tap (two USB–RS-232 adapters).
- [USB sniffer: build guide](hardware/usb-sniffer-build.pdf): a Raspberry Pi Pico spliced into a USB extension.
- [Pico firmware: flashing](hardware/pico-firmware-flashing.pdf): USB Sniffer Stream on Windows, macOS and Linux.
- [Ethernet capture: switch setup](hardware/switch-setup.pdf): port mirroring on a TP-Link TL-SG105E.
- Line probe, one breadboard (Pico 2 H, 74LVC245, 74HC4051) on a passive DB-9 tap, with a guide per kind of analysis:
  [build](hardware/line-probe-build.pdf), [voltages](hardware/line-probe-voltages.pdf) (which pin does what,
  safe or not), [logic capture](hardware/line-probe-logic.pdf) (signal against time, up to 100 MHz) and
  [link recording](hardware/line-probe-recording.pdf) (a two-wire link decoded on the Pico, no time limit).
  Scripts in `tools/probe/`.

Sources: `docs/hardware/src/` (drawings and text in Python, written to HTML), built with
`docs/hardware/build-pdfs.sh` (Chrome or Chromium). Untested on real instruments.
