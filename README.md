# LibreTap

**Your instrument outlived its computer.** LibreTap records what an old instrument and its software say to each other, together with
what was on the screen. From that, you or an AI assistant can write new software for the instrument.

![LibreTap: the screen and the traffic on one time axis](app/docs/timeline-with-tick-light.png)

## Install

**[Download the latest release](https://github.com/ohlincha/libretap/releases/latest)**

| System | File |
|---|---|
| Windows | the `.exe` installer |
| macOS | the `.dmg` |
| Debian 13, Ubuntu 24.04 | the `.deb`, or `sudo apt install libretap` from the [APT repository](https://ohlincha.github.io/apt) |
| Old instrument computer, Windows 2000 to 11 | **Tick**: `Tick-…-Windows.zip`. Runs from a USB stick; only USB recording installs a driver, and Tick removes it again |

Recording network traffic needs a permission, which the installers set up: [what they change](docs/INSTALL.md).

No instrument? `LibreTap --demo` (or *Help ▸ Demo*) records a simulated one. `LibreTap --demo cora` opens a recording of a Raman
spectrometer with its explanation.

## Which way to listen

| The instrument is connected by | Use | You need |
|---|---|---|
| RS-232 | Serial tap | Two USB–RS-232 adapters and a DB-9 tap: [guide](docs/hardware/serial-tap-build.pdf) |
| Ethernet | Port mirroring | A switch that can do it, for example TP-Link TL-SG105E: [guide](docs/hardware/switch-setup.pdf) |
| USB | Tick on the instrument's computer, Windows 7 or later. It asks before it installs the small driver it needs (USBPcap) | Administrator rights there, one restart |
| USB up to 12 Mbit/s, nothing may be installed | USB sniffer | A Raspberry Pi Pico in the cable: [guide](docs/hardware/usb-sniffer-build.pdf) |
| Anything, on the old computer itself | Tick | A USB stick |

LibreTap only listens. It sends nothing to the instrument.

## Use

1. **Record** while somebody uses the instrument as always. A webcam or Tick keeps pictures of the screen.
2. Press **Mark** (space bar) before you change something, and say what: "integration time 2 s".
3. **Analyse**: choose a message to see the screen just before and just after it. Compare two moments byte by byte. LibreTap points out
   lengths, checksums and values that follow your marks.
4. Write down what you found in a [protocol description](docs/PROTOCOL-FORMAT.md): from then on every message is shown as a sentence.

All ways to record, and the logic analyser: [docs/SOURCES.md](docs/SOURCES.md). Recordings are plain text and pictures:
[docs/FORMAT.md](docs/FORMAT.md).

## Tick

A small program for the old computer. It records the screen and what the instrument's software sends to its ports, or everything a USB instrument says, and LibreTap opens the
result (*Add Tick session…*). *Copy Tick to a USB stick…* in LibreTap puts it on a stick.

Some virus scanners stop Tick, because it looks into another program. On a computer that others manage, ask them first.

## From the command line

`LibreTapCLI status | start | mark "note" | stop | sessions | show | match | import | logic`, all with `--json`, also against the open
window. For AI assistants: [AGENTS.md](AGENTS.md).

## What has been tried

| | Tried | Not yet |
|---|---|---|
| Tick | On instrument computers, from Windows XP on. USB: on Windows 10 with an emulated instrument | USB with a real instrument |
| LibreTap | Simulated instruments, network captures, sessions from Tick | The serial tap and the camera beside a real instrument |

If you use one of them, please tell us how it went.

## Build

Qt 6.5 or later (Core, Gui, Widgets, SerialPort, Network), CMake, a C++17 compiler. Also ffmpeg for cameras on Windows and macOS, and
Wireshark's dumpcap for network traffic.

```
cmake -S app -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest --test-dir build
```

[What is new](CHANGELOG.md) · MIT licence (app/LICENSE) · C. André Ohlin, Umeå University

Not affiliated with or endorsed by any instrument manufacturer; product names are used only to state compatibility.
