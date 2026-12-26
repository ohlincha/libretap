# Is it safe to run Tick on my instrument PC?

Short answer: **recording the screen is very low risk**; **listening to the vendor program** puts a small piece of
Tick inside that program, which is a real risk. This page says exactly what Tick does, what can go wrong and what
you do then. It describes Tick 0.10.0.

## What the listener does at the edges (Tick 0.9.9)

- When the program ends, the listener stops at once: what DLLs still send while they are being unloaded is not recorded.
- It never waits longer than 0.2 s for itself. If a thread of the program was stopped inside the listener, calls pass
  unrecorded until it goes on; the session says so and counts them as lost.
- A DLL that a module of the program would have loaded at its first call stays loaded until the program ends.

`tests/wine-test-hooksafe.sh` checks this under Wine.

## Automatic attaching (Tick 0.7.0 and later; tested on real Windows XP and 10 in virtual machines and on three instrument PCs)

You only tick **Serial**, **USB**, **Network** or **Interface card** (Serial is ticked by default) and press **Record**.
While it records, Tick looks several times a second for a program that holds a port of that kind (for Serial: a
COM port) and loads its listener into **whichever program that is**, as *Pick window* + *No* did before: into a
program that is already running and working. Tick never starts, restarts or closes a program on its own, and it
skips itself and Windows' own processes. If that program is closed, Tick looks again.

The risk is the same as attaching by hand, but you no longer choose the program: if a helper, a service or an
unexpected program holds the port, the listener goes into that one. It has been tested on real Windows XP (32-bit) and
Windows 10 (64-bit) in virtual machines with a test instrument on COM1: a program reading the old synchronous way
(found on COM1 whether it was started before or after Record) and a 64-bit program reading the .NET way (overlapped
I/O and a completion port, started after Record). On real instrument PCs (Tick 0.7.0, 2026-11-30) it found and
recorded a DOS vendor program through `NTVDM.EXE` on Windows 2000 (8 min 42 s, no disturbance reported) and the
PerkinElmer instrument server `MSLambdaServer.exe` on Windows 7, and on a Windows XP PC whose instrument is on an
interface card it rightly found no serial port and attached to nothing. If you do not want anything loaded into
any program:

- untick Serial, USB, Network and Interface card (Tick then records the screen only), or better
- use **TickEyes.exe**, the screen-only build (no boxes, no listener, nothing loaded into other programs), and
- use the **hardware serial tap** on the laptop for the traffic: it is still the zero-risk option.

Windows 95/98/ME cannot find the program automatically; there *Settings... > Start a program...* is the way.

**On its first run next to a real instrument (2026-11-29, Windows 7, PerkinElmer software for a Lambda 750), the
listener went wrong:** started from Tick 0.5.1, the vendor program could not acquire, and nothing was recorded;
attached to the running program, nothing was recorded either. Closing the program and starting it normally made it
work again. Two causes were found and fixed in Tick 0.6.0 (the wrong listener was loaded into a 64-bit .NET program;
.NET's serial calls were invisible to the old listener); Tick 0.7.0 then recorded that PC's instrument server on
2026-11-30. Everything else marked *tested* below was tested under Wine (a
Windows compatibility layer on Linux) set to behave like Windows 2000/XP/7, with test programs and a pretend
instrument.

## Which way to use it

- **For the screen only, use TickEyes.exe.** It is Tick without the listener: no DLL inside, no Serial/USB/Network/
  Interface card boxes, no attaching, nothing loaded into any other program. It takes screenshots and notes marks and syncs, so it cannot
  disturb the vendor program the way the listener did. This is the safe default.
- **To record the serial traffic, prefer a serial tap** (a cable on the laptop that only listens: LibreTap's guide
  *Serial tap: build guide*). It needs nothing on the instrument PC at all.
- **Tick.exe with a box ticked (or *Settings... > Start a program...*) is the deliberate choice** when the port
  traffic must come from the PC itself (no tap possible, USB, network or an interface card inside the PC). Use it when a failed measurement would not matter, and check that
  the vendor program still measures before relying on it. If it does not, close the program, start it normally
  without Tick, and use TickEyes plus a tap.
- **If the program is already running**, Tick asks first, then closes it the way its own close button does (it
  never forces it to end) and starts it again. Save your work in it before answering Yes. If it does not close
  (e.g. it asks a question), Tick waits; close it yourself. Tick only ever offers to restart the program you
  chose; it does not match programs that run other programs (cmd.exe, java, python, sh).
- *No* (Windows 2000 and later) listens without restarting: the listener goes into a program that is already
  working, and settings made earlier are missed (Tick reads the current ones once). Use it only when the program
  cannot be closed.

## What Tick changes on the PC

- **Nothing is installed.** No setup, no driver, no service, nothing starts with Windows, no registry entries
  written by Tick.
- Tick writes only into **its session folder**: `TickSessions\` next to `Tick.exe`. If it cannot write there, it
  says so and asks you to choose a folder; it never saves anywhere else on its own. Plus one file,
  `Tick.ini` next to `Tick.exe`, when you press OK in *Settings...* or change the Serial/USB/Network boxes. Tick reads (never changes) the Start
menu, the Desktop and the list of installed programs to show *Start a program...*.
- When it listens (automatic attaching, or *Start a program...*), Tick also writes `TickHook.dll` (its listener) into the session folder's `tick\`
  folder and loads it into the vendor program **while that program runs**. For a 64-bit vendor program (64-bit
  Windows only) it writes `TickHook64.dll` and a small `TickHelper64.exe` there instead; the helper runs for a
  moment to load the DLL and then exits. Nothing in the vendor program's folder is changed. Tick
  reads (copies) the program's small settings files (`*.ini`, `*.cfg`, ...) into the session's `files\` folder.
- Windows itself may remember that Tick ran, as it does for every program (for example the list of recently opened
  files in the *Open* dialog).

**To remove Tick:** delete `Tick.exe` (or `TickEyes.exe`), `Tick.ini` (if any) and the `TickSessions` folder.
That is all.

**What is in the pictures:** by default the whole screen (except Tick's own window, painted grey). If other things
on the screen must not be recorded, *Settings... > Screenshots show only the vendor program's windows* paints
everything except that program's windows black (anything lying on top of the program's window is still seen).
Window titles of the active window are recorded too (switch off in Settings). Typed text is never recorded as
keystrokes, but whatever is visible on the screen is in the pictures.

## What can go wrong, and what to do

**Tick hangs, crashes, or is closed with Task Manager.**
The vendor program keeps running. If Tick was listening, the listener inside the vendor program keeps passing every
call through unchanged; it never waits for Tick (when its 4 MB buffer is full, 1 MB on a PC short of memory, the record is left out and counted).
It only reads the program's buffers, byte counts and `OVERLAPPED` structures and never writes into them (earlier versions
marked an `OVERLAPPED` as pending before a call); what it has to remember it keeps in a table of its own.
The session is readable up to the moment Tick stopped. *What you do:* nothing for the instrument; start Tick again
if you want to go on recording (a new session folder is made). The vendor program is no longer listened to until
it is restarted from Tick. *Tested:* Tick killed while listening; the test program finished all its 20 exchanges
with the pretend instrument; the session was readable.

**Tick is closed normally while it listens.** Tick asks first. The program keeps running; the listener goes passive
(calls pass through). *Tested.*

**The vendor program hangs or crashes while Tick listens.**
Close it with Task Manager if needed, then start it again **the normal way, from its own icon**: Tick leaves
nothing behind in the program or on the disk, so a normal start is exactly as before Tick. Tick notes in the
session that the program ended (and its exit code) and keeps recording the screen. If the crash happens again only
when started from Tick, do not use the listener with this program (record the screen only) and please report it.
Note: the listener runs inside the vendor program, so a mistake in the listener *could* make the program crash;
this has only been tried with a test program so far. *Tested:* test program killed while listened to; Tick
recorded "ended (exit code 1)" and went on recording.

**The instrument is in the middle of an operation when the vendor program stops.**
Treat it exactly like any crash of the vendor software: bring the instrument to a safe state with its own controls
(front panel, stop/emergency button, interlocks) as the instrument's manual says, then restart the vendor program
from its icon. Tick never sends anything to the instrument; it only records what the vendor program does.

**The USB stick is pulled (or the session folder disappears) during a session.**
Everything written up to that moment stays readable: `events.jsonl` is written line by line and saved to the stick
at least once a second (marks, syncs and errors at once). Tick keeps running and shows the problem in red ("Cannot
write to the session folder" / "Could not write a screenshot"); it does not show "insert disk" boxes. The vendor
program is not affected. *What you do:* press Stop, put the stick back, press Start (a new session folder). Windows
may say the stick should be checked; let it. *Tested:* session folder deleted while recording and listening; Tick
kept running and reported it; the test program finished normally. *Not tested:* a real stick pulled on real
Windows.

**The disk or stick is full.** Below 30 MB free Tick pauses the screenshots (and says so); the much smaller event
file continues; screenshots resume above 50 MB free. *Not tested.*

**Antivirus warnings.** To listen, Tick loads its DLL into another program; some antivirus products treat that as
suspicious and may block or delete `Tick.exe`, even if you only want screen recording. First check that your copy
is the published one: the release zip's `SHA256SUMS` (and the release page) give the SHA-256 of each file;
on Windows `certutil -hashfile Tick.exe SHA256` prints it. A matching hash means the scanner reacts to the hooking:
ask whoever looks after the PC to allow that file by its hash, or use `TickEyes.exe` (no DLL, no loading into other
programs), or film the screen with LibreTap's camera. Do not switch the antivirus off on a PC that is on a network.
A different hash means the file was changed: delete it and copy Tick again from the release. USB sticks carried
between lab PCs do pick up Windows USB worms (seen 2026-11-30: a stick's files moved into a hidden folder, a
random-named DLL beside them, and a scanner then deleting files from the stick); copy Tick from the release onto a
freshly formatted stick, and do not run anything else you find on a stick. *Not tested* with any particular
antivirus product.

**The PC is very old and slow.** Screenshots run at low priority so the vendor program comes first. If the PC feels
slower anyway, open *Settings...* and take a screenshot every 1000 or 2000 ms instead of 500; or press Stop. The
listener adds only a memory copy to each serial call (not measured on an old PC). *Not tested* on a really old PC (Pentium II class).

## Find out (new in Tick 0.8.1)

**Find out...** only looks; it is as safe as the finder's search and safer than listening. For about 20 s it reads
Windows' lists of open handles, network connections, loaded modules and drivers, and Plug and Play devices, and
writes one text file, `TickSessions\<date-time-PC>-survey.txt` (on 64-bit Windows also `TickSessions\tick\
TickHelper64.exe`, which does the looking). It loads nothing into any program, hooks nothing, opens no port or
device, sends nothing to the instrument or the network, and decrypts nothing (for an encrypted connection it only
says that it is encrypted). Asking a program's handle for its name can hang inside Windows when that program waits
on a pipe or port; Find out runs in a process of its own and leaves such a handle out after a second, so neither
the vendor program nor Tick waits. *Tested:* Wine, real Windows XP SP1 and 10 in virtual machines with test
programs (see the README). Not tested next to a real instrument.

## Interface cards (new in Tick 0.8.0)

With **Interface card** ticked, Tick looks for a program that has a device of the instrument's own driver open
(an interface card in the PC, e.g. for an FTIR bench, rather than a COM port) and listens to it the same way: it
records the program's reads, writes and I/O control requests on that device, with the real call made first and
its results and errors unchanged, never waiting. It never sends anything to the card. Things to know:
- The card's driver usually runs the instrument in real time. Each recorded call costs a memory copy (at most
  32 kB per control request, 256 kB per read or write); not measured with a real card. If the vendor program
  reports timing errors or lost data only while Tick listens, stop and use TickEyes.
- Data a driver moves through memory it shares with the program passes no call and is not recorded; Tick notes
  use of `\Device\PhysicalMemory` (old card drivers) but not other shared memory. An empty or thin recording
  does not mean the card is silent.
- The finder skips Windows' own devices and any device that more than two programs hold. *Tested:* under Wine with
  32- and 64-bit test programs, and on real Windows in virtual machines (see the table). **Not tested with a real
  interface card or a real vendor program.**

## Network and USB

When Tick listens to a program it also records the program's network connections and USB devices: for a program
Tick found, the kinds ticked in its window; for a program started from *Settings... > Start a program...*, all
kinds. Tick still only watches: it never sends anything to the network or to a device, and it does not
change the program's connections. The same rules as for serial ports apply (the real call first, results and
errors unchanged, never waiting). Data the program sends over the network is in the session, so do not share a
session if the program sends passwords or private data in plain text (or, from Tick 0.9.0, through OpenSSL:
see *TLS* below). *Tested under Wine* with 32- and 64-bit test
programs (network to a local fake instrument; a device handle with HID calls); *not tested* with a real USB device.

From Tick 0.10.0 the box **USB** works differently: see the next part. The above then holds for USB only when a program is
started from *Settings... > Start a program...*.

## USB, recorded from outside (new in Tick 0.10.0; Windows 7 and later)

- **Nothing is put into the instrument's program.** Tick reads the traffic from the driver USBPcap, which sits below the
  device's own driver. It only listens: it sends nothing to the device you record.
- **What is installed:** the official, unchanged USBPcap 1.5.4.0 (a Windows driver and the program USBPcapCMD), only after
  you say yes, and only once per computer. It needs one restart. The driver then stays loaded for all USB ports until you
  remove it, also when Tick is not running. A driver can disturb USB devices; if one stops working after the restart, remove
  USBPcap. On a computer managed by an IT department ask them first.
- **Administrator rights** are used for three things: the installer, reading from the driver (Windows asks once per
  recording; a second Tick.exe without a window does this and ends with the recording), and the removal. Tick itself
  runs without them.
- **Only the device you choose is recorded.** The driver sees all devices on the same USB controller; Tick checks the address
  of every packet and writes only those of your device. When it is unplugged, Tick stops writing until it is back.
- **Never recorded:** keyboards, mice and other input devices, storage (USB sticks, disks), hubs, card readers, Bluetooth
  adapters, a device with such a part among others, and a device Windows cannot describe. They are not in the list.
- **Checked before it is written:** what a device sends waits in memory for up to 0.3 s and goes into the file only after Tick
  has seen that your device is still the one at that address, so a keyboard plugged in instead of it never gets in. The part
  with administrator rights opens no files; it writes only into the file that Tick, without those rights, has made.
- **To remove it:** *Settings... > Remove the USB driver*, or USBPcap in Windows' list of programs; then restart.

*Tested* under Wine with a stand-in for USBPcapCMD. *Not tested* with the real driver and a real instrument.

## TLS: encrypted connections (new in Tick 0.9.0)

When Tick listens to a program's network connections and the program encrypts them with OpenSSL, Tick also
records what the program writes into OpenSSL and reads out of it: the plaintext, before encryption and after
decryption (see the README, *TLS*). This is part of **Network**: untick Network and it is off. The same rules
hold: the real function runs first, the program gets its result, data and error unchanged, nothing waits, nothing
is sent; Tick does not read, store or change keys or certificates, and does not change whether the program
accepts the other side's certificate. What changes in the program: for an OpenSSL DLL, the program's import
slots for `SSL_read`, `SSL_write` and a few more (as for Winsock); for OpenSSL built into a vendor DLL, four pointers in each of OpenSSL's protocol tables in that DLL's memory, found by their exact shape
(a version number followed by 28 pointers into the DLL); nothing on disk. A wrong match there would send a call to
the wrong place, so the shape check is strict; it found exactly the 15 tables in
OpenSSL's own `ssleay32.dll` (checked against a separate reading of the files), and none in `libeay32.dll`. Searching a DLL for OpenSSL reads all of its data once, which
can take seconds on an old PC: only DLLs whose names suggest it and small Winsock users are searched.
**Privacy:** the plaintext is exactly what the encryption was protecting. Sessions recorded with Network may now
contain passwords, user names or patient/sample data that the program sends over TLS; do not share such a
session. *Tested:* under Wine with a test program and OpenSSL 1.0.1e (the test program finished all its exchanges
normally). **Not tested** with a real TLS instrument.

## Tick for Linux

The same rules hold: nothing is installed, no root is needed, the session folder (`TickSessions` next to `tick`,
then your home folder, then `/tmp`) holds what Tick writes. Two small exceptions: while a program is listened to,
the shared buffer lives in `/dev/shm/tick-ring-*` (4 MB; removed when Tick ends, or by the next Tick if Tick was
killed), and `libtickhook.so` goes to `$XDG_RUNTIME_DIR` or `/tmp` if the session folder cannot hold programs. The
listened-to program runs in its own process group: closing Tick's terminal or pressing keys in it does not stop
the program. Restarting a running program (after asking) sends it SIGTERM, as closing it on the desktop does;
never SIGKILL, and only programs of your own user. *Tested natively under Xvfb:* kill -9 of Tick while listening (the program finished all 20 exchanges),
kill -9 of the program (Tick noted "ended (signal 9)" and kept recording), session folder deleted while recording
and listening (Tick kept running, the program finished normally), quitting Tick while the program runs (the
program went on). Not tested on a real old Linux instrument PC.

## Before your first session

1. **Back up the vendor program's settings.** Copy its program folder (or at least its `.ini`/`.cfg` files) and
   any data folder to another place. Tick copies the small settings files from the program's own folder into the
   session automatically when you use *Start a program...*, but not settings kept elsewhere (other folders, the
   registry) - so make your own backup too.
2. **Start the program from its shortcut in Tick's list** (or Browse to the shortcut): Tick then uses the
   shortcut's arguments and "Start in" folder. Browsing to the `.exe` itself starts it without them.
3. **Try it first on a measurement that does not matter**, ideally with the instrument idle or in a safe standby
   state: start with screen recording only (nothing ticked, or TickEyes), then once with Serial ticked.
4. **Keep the instrument's own stop and emergency controls in reach**, as always when running its software.
5. Check there is free space on the stick (an hour of screen recording usually takes a few MB; much more if the
   screen changes all the time).

## Tested and not tested (Tick 0.2.0, 2026-11-26; restart rows Tick 0.5.0, 2026-11-27; later rows as marked)

| Case | Tested |
|---|---|
| Tick killed while listening: program keeps working, session readable | yes, Wine (Windows 2000 mode) |
| Tick closed normally while listening: program keeps working | yes, Wine |
| Listened program killed: Tick notes it, keeps recording | yes, Wine |
| Session folder removed while recording and listening | yes, Wine (folder deleted; not a real stick) |
| Session readable after Tick is killed mid-recording | yes, Wine |
| Disk full | no (code path written, not exercised) |
| Antivirus | no |
| 64-bit test program started from Tick (Windows 7 mode) | yes, Wine (normal run; worst cases only with 32-bit) |
| TickEyes.exe; "vendor program's windows only" pictures | yes, Wine |
| Running program restarted after Yes (closed with WM_CLOSE, started from its shortcut) | yes, Wine (Windows 7 mode) |
| Pick window (click) + listen without restarting (attach) | yes, Wine (Windows 7 mode) |
| Linux: running program restarted after Yes (SIGTERM), Pick window | yes, Xvfb |
| Several copies of the chosen program running: none restarted, a message instead | code review only |
| Shells, consoles and launchers (sh, cmd.exe, env, nohup) never offered or restarted | partly: Xvfb (a menu entry run through sh); code review |
| Program or shortcut dropped onto Tick's window | yes, Wine (Windows 7 mode) and Xvfb (Linux); not from a real file manager |
| Automatic finding and attaching (Tick 0.7.0) | yes: real Windows XP SP1 32-bit and Windows 10 22H2 64-bit (VirtualBox, COM1 to a test instrument); Wine |
| Real vendor program, real instrument (Tick 0.7.0, serial) | yes: Windows 2000 SP4 (DOS program via NTVDM, recorded cleanly), Windows 7 64-bit (instrument server found and recorded), Windows XP SP3 (no serial port in use: nothing attached, correct) |
| Interface card finding and recording (Tick 0.8.0) | Wine (test device); real Windows in VirtualBox: see the README; **no real card** |
| Find out: read-only survey, recommendation (Tick 0.8.1) | Wine; real Windows XP SP1 and 10 in VirtualBox with test programs; no real instrument PC |
| TLS decrypted, OpenSSL DLL and OpenSSL inside a DLL (Tick 0.9.0) | Wine (32-bit test program, OpenSSL 1.0.1e); no real instrument |
| Windows 95/98 | no |
| Slow PC (Pentium II) | no |

The test scripts are `tests/wine-test.sh`, `tests/wine-safety.sh` and `tests/wine-test64.sh`. The worst cases
above were run with Tick 0.1.0 and again with 0.2.0 (same results), with a 32-bit test program.

## PCs with a protection program

Tick records what a program sends by loading a small listener into that program. Protection programs (antivirus,
"endpoint protection") look for exactly this, because malicious software does it too. Some of them therefore refuse
Tick; the watched program then runs on normally, and Tick says in red **NOT RECORDED** with the reason, in its window and in the recording. The screen
is still recorded. On a PC managed by an IT department such a refusal may also reach them as an alert.

What to do:

- Record outside the PC: a serial tap in the cable, or a network switch that mirrors the port. Nothing runs on the PC then.
- Or ask the IT department for an exception for Tick on that PC, before the visit. Give them this file, the source code
  and the checksums of the release.
- Do not switch the protection off, and do not rename or change Tick to get past it.
