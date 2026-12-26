# Versions

Each release of LibreTap contains Tick.

## 0.1.24 (26 December 2026), with Tick 0.10.0

- Tick records an instrument on USB: choose USB, press Record, choose the device. It asks before it installs the driver USBPcap (administrator rights, one restart) and removes it again: *Settings ▸ Remove the USB driver*. Keyboards, mice and storage are never recorded.
- LibreTap opens such a session as one recording: USB transfers, clicks and screen pictures on one time line. It also opens a recording from a ZIP file.
- Tick: four rare faults in the listener repaired that could crash or hang the program it listens to.

## 0.1.23 (24 December 2026), with Tick 0.9.8

- Tick shows live what it records, also from .NET programs, and says in red when it cannot record.
- Tick no longer hangs when it is closed.
