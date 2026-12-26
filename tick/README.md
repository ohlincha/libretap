# Tick

Tick is LibreTap's little helper for the instrument's own computer. It runs **on the old PC** next to the vendor
software and records what happens there into a session folder that LibreTap opens on its timeline:

- **the screen**: a screenshot every 0.5 s, of which only the parts that changed are stored (PNG); nothing is
  stored while the screen stands still, so an hour usually takes a few MB;
- **what the vendor program does on its ports**: serial (COM) ports with their settings, network connections
  (TCP/UDP: who it talks to and every byte), USB/HID devices, and the devices of an instrument's own driver, such
  as an interface card in the PC (transfers, reports, control requests, device I/O controls), with the time;
  for a connection the program encrypts with OpenSSL (TLS), also what it says *before* encryption. The
  only choice is how the instrument is connected: tick **Serial**, **USB**, **Network** or **Interface card** in
  Tick's window. Tick then finds the program that uses that kind of port by itself and listens to it, and says in
  plain words what it found ("VENDOR.EXE opened COM1: 9600 baud, 8N1, hardware handshake (RTS/CTS)", "VENDOR.EXE
  connected to 192.168.0.20:5000 (TCP)", "VENDOR.EXE opened USB device VID 0403 PID 6001", "Listening to
  VENDOR.EXE on device \Device\Name");
- **marks** (with a note) and **sync** presses, and the title of the active window.

Not sure how the instrument is connected? Press **Find out...** first: Tick looks (only looks) at what every
program holds for 20 s and says which box to tick, e.g. "VENDOR.EXE holds \Device\XYZ (driver xyz.sys):
tick Interface card and press Record" (see *Find out* below).

![Tick recording (under Wine)](docs/tick-window.png)

It is one small file, `Tick.exe` (about 350 kB), for Windows 2000, XP, Vista, 7, 8, 10 and 11 (32 and 64 bit, and
for 32- and 64-bit vendor programs); Windows 95/98/ME and NT 4 are best effort. Nothing to install. Read
[SAFETY.md](SAFETY.md) before using it next to an instrument.

**Which file?** For the screen, use `TickEyes.exe` (about 70 kB, "eyes only"): Tick without the listener (no
Serial/USB/Network/Interface card boxes, no DLL at all), so it cannot disturb the vendor program. Capture serial
traffic with a serial tap on the laptop where you can. Use `Tick.exe` when the traffic must be recorded on the PC
itself (no tap fits, an interface card, a DOS program) and when a disturbed measurement would not matter: Tick
0.5 stopped a vendor program from acquiring on its first real run; Tick 0.7 then recorded three instrument PCs
without trouble (see "Tested and untested" and [SAFETY.md](SAFETY.md)).

**Antivirus.** Tick loads a small DLL into the vendor program to listen to it, which is also what malware does, so
a virus scanner may flag or delete `Tick.exe`. Check that your copy is the published one: each release zip has
`SHA256SUMS` with the SHA-256 of every file (Windows: `certutil -hashfile Tick.exe SHA256`; Linux/macOS:
`sha256sum -c SHA256SUMS`), and the release page lists the same. If the hash matches, the scanner is reacting to
the hooking itself; ask whoever runs the PC to allow that file (by hash), or use `TickEyes.exe` (no DLL, nothing
loaded into other programs). A USB stick that went through other PCs can carry real malware: copy Tick from the
release, not from an old stick.


**Tick 0.9.8, network programs built with .NET** (WCF and others that fetch Windows' network functions themselves): their
traffic is now recorded at the system call, also when Tick comes after the program was started. Not recorded: Windows'
registered I/O (RIO), `TransmitFile`/`TransmitPackets`, `WSASendMsg`/`WSARecvMsg`; the sender's address of unconnected UDP.
Bytes sent are copied before Windows gets them, and booked with the number that really went out; when that is only known
later the data says `pending`, and a send that then fails is noted (docs/FORMAT.md). Bytes received are copied when the
program is told; if Tick's copy takes longer than some 10 ms (a very busy PC) the rest of that message is left out and
counted as LOST. One case remains: a program that watches the finished flag in memory itself, without asking Windows,
can use the buffer again within the millisecond before Tick has copied it; then those received bytes can be wrong. The
counters in the window also count bytes of such a send that failed only later. If the
window still says *Nothing seen yet from NAME.EXE* or *NOT RECORDED* in red after two minutes, Tick cannot see the data: record the network itself
(a switch with port mirroring and Wireshark) or, for a serial port, use a serial tap.

## USB (Windows 7 and later)

Tick 0.10.0 records an instrument on USB from outside with the driver USBPcap; it puts nothing into the instrument's
program. Tick asks before it starts the official USBPcap installer (administrator rights, one restart; on a managed
computer ask the IT department first). To remove it: Settings, "Remove the USB driver".
Tick USB and Record, then choose the device. Windows asks for administrator rights once per recording. The transfers are in
`usb.pcap` in the session folder (opens in Wireshark); `pcap_offset_us` in `session.json` is added to its times to get
the session's clock. LibreTap 0.1.24 shows them on one time line with clicks and pictures.
USB is recorded alone, without Serial, Network or Interface card. Instrument on a COM port, also through a USB adapter:
choose **Serial**.

Keyboards, mice, other input devices, storage, hubs, card readers and Bluetooth adapters are never recorded. A device
that has such a part among others is left out as a whole, and so is one Windows cannot describe.

## Use

1. Copy `Tick.exe` to a USB stick (or any folder) and double-click it on the instrument PC. Get it from the
   [releases page](https://github.com/ohlincha/libretap/releases) (`Tick-…-Windows.zip`), or from LibreTap on
   your laptop: *Copy Tick to a USB stick…*.
2. Tick how the instrument is connected: **Serial** (on by default), **USB**, **Network** or **Interface card**
   (more than one is fine; none = screen only). Tick remembers the choice in `Tick.ini`. *Interface card* is for
   instruments wired to a card inside the PC (or another device of the vendor's own driver) instead of a COM
   port: e.g. an FTIR bench on the vendor's interface card. Look in Device Manager: if the vendor program uses no COM
   port and the instrument's cable goes into a card, tick this. **Not sure?** Press **Find out...** (below): it
   tells you which box to tick.
3. Press **Record**. Tick records the screen into `TickSessions\` next to `Tick.exe`; the window shows the
   folder. If it cannot write there (write-protected stick, read-only folder), it says so and asks you to choose a
   folder; it never saves anywhere else on its own. Start Tick from the unzipped `Tick.exe`, not from inside the
   zip (Tick warns if it runs from a temporary copy). **Experimental:** while recording, Tick looks for the program
   that holds a port of the ticked kind ("Waiting for a program to open a serial port...") and listens to it
   ("Listening to VENDOR.EXE on COM1"). **Live view (Tick 0.9.7):** one line says whether anything is recorded:
   "Recording: 1,240 messages between VENDOR.EXE and 10.10.0.1", or "Nothing seen yet from VENDOR.EXE." with what to
   do. Below it, at most six connections (serial port, address, USB device, card), newest first: messages and bytes
   sent and received, the time since the last one, and the last request (its first line, or its first bytes in hex).
   A message is what goes one way until the other side answers, or until a pause of half a second. Traffic inside
   the PC ("This PC") is listed last. If Tick could not keep up, a red line says how much is missing.
   If nothing appears while the program works the instrument, Tick is not seeing its traffic: note it and use a
   serial tap.
   A program that an older Tick listened to keeps that Tick's listener until the program ends (a DOS program:
   until NTVDM ends, often only at a restart). Tick 0.8.3 reads a 0.5-0.7 listener's records ("The listener from
   an older Tick ... reading its records"); Tick 0.8.0-0.8.2 recorded nothing from such a program, only "records
   lost" (`tests/wine-test-oldhook.sh`). The program may be started before or after
   Record; if it is closed, Tick looks again. Nothing else to choose. With **Network** ticked (from Tick 0.9.6),
   Tick looks for a program with a window that talks TCP to the PC's own network segment ("Tick found VENDOR.EXE,
   talking TCP to 10.10.0.1:8443"); a program found this way is recorded from then on, so to get its first
   exchange (the connect), start it from Tick (*Start a program...*) or press Record before it connects.
   **Fallback** (Windows 95/98/ME, where Tick cannot find the program itself, or if it does not find it):
   *Settings... > Start a program...* and choose the program: from the list (programs running now, Start menu
   and Desktop shortcuts, installed programs), with **Browse...**, or with **Pick window** (click its window).
   A program or shortcut can also be dropped onto Tick's window. Tick starts it with the shortcut's arguments and
   *Start in* folder and records all its ports from the start. If the program is already running, Tick asks,
   then closes it (as its own close button does) and starts it again; on Windows 2000 and later, *No* listens
   without restarting instead. Consoles and shells (cmd.exe, PowerShell) are never offered.
4. Work as usual. Press **Mark** (or type a note and press Enter) at moments that matter: "integration time
   changed to 1 s". Press **Sync** when the laptop's LibreTap does too, or film Tick's clock with LibreTap's camera.
5. Press **Stop**, close Tick, take the stick to the laptop and add the session folder in LibreTap.

## Find out: how does the vendor program talk to the instrument?

Tick has two ways in: (1) you know how the instrument is connected: tick Serial, USB, Network or Interface card
and press Record; (2) you do not: press **Find out...** and Tick tells you.

1. Start the vendor program as usual and let it connect to the instrument. Then press **Find out...** in Tick's
   window (not while recording). For about 20 seconds Tick looks at every program in your session (not Windows'
   own programs or services) and notes what it holds: serial ports; devices of drivers (with the driver's file and
   maker, e.g. `\Device\VBoxGuest - driver VBoxGuest.sys, Oracle Corporation`); USB devices; network
   connections and open ports (TCP/UDP, with the program that holds them); named pipes; and the modules it has
   loaded that hint at I/O (Winsock, WinINet, OpenSSL, HID, WinUSB, libusb, FTDI D2XX, VISA/GPIB, NI-DAQ, direct
   port I/O libraries; name and version only) plus its own DLLs. It also lists the kernel drivers that are not
   Microsoft's (an interface card's driver is among them). Use the vendor program meanwhile (connect, start a
   short measurement): Tick looks every 2 s and at the network every 0.2 s, so short connections are seen too.
2. A window then shows the report, and it is saved as `TickSessions\<date-time-PC>-survey.txt` next to Tick.exe.
   It starts with a plain recommendation, the best first:
   - "UVWINLAB.EXE holds COM1: tick Serial and press Record."
   - "VENDOR.EXE holds \Device\XYZ (driver xyz.sys): tick Interface card and press Record."
   - "VENDOR.EXE holds the USB device ... : tick USB, then Settings... > Start a program... and choose VENDOR.EXE."
   - "VENDOR.EXE talks TCP to 10.10.0.1:8443: use the mirroring switch / Network ..." (if the connection is
     probably encrypted, TLS, it says so: a mirror then shows who talks when and how much, not what is said; if
     the program has an SSL/TLS library loaded, it adds that Tick's Network records it decrypted when that
     library is OpenSSL, see *TLS* below).
   - "CLIENT.EXE talks to SERVER.EXE on this PC (TCP port 5000): the instrument link is probably in SERVER.EXE."
   - "VENDOR.EXE loads a direct port I/O library: ... no call Tick can record."
   - nothing found: start the program, connect, and press Find out again while it works.
   The main window shows the first line too. Then tick that box and press Record.

**Find out only looks.** It reads Windows' lists of open handles (as the finder does: a duplicate without
access rights, asked for its device type and name), of network connections (with their program: Windows XP and
later), of loaded modules and drivers, and of Plug and Play devices. It loads nothing into any program, hooks
nothing, opens no port or device, sends nothing anywhere and decrypts nothing. It runs in a process of its own
(`Tick.exe /survey-worker`, or on 64-bit Windows `TickHelper64.exe survey`, written to `TickSessions\tick\`), so
a question Windows never answers (a pipe with a read pending) cannot hold up Tick. Run as a normal user it cannot
look into programs started as administrator; the report names them. Windows 2000 does not say which program holds
a network connection (the report lists the PC's connections instead); Windows 95/98/ME: Find out is not available.
For scripts: `Tick.exe /findout`. Not in TickEyes.

The big clock is the PC's own clock (HH:MM:SS.tenths, local time); every recorded time uses exactly that clock,
so a camera photo of Tick's window ties the PC's time to the laptop's.

Settings (*Settings...* or `Tick.ini` next to `Tick.exe`, section `[tick]`): `interval_ms` (500), `full_every` (60),
`tile` (32), `cursor` (1), `window_titles` (1), `hide_tick_window` (1), `on_top` (1), `copy_settings` (1),
`program_windows_only` (0); the main window's boxes: `find_serial` (1), `find_usb` (0), `find_net` (0),
`find_card` (0).

By default the whole screen is recorded. *Settings... > Screenshots show only the vendor program's windows* keeps
only the visible windows (including dialogs and pop-ups) of the program Tick started or listens to and paints the
rest black, e.g. when other things on the screen must not be recorded. When Tick is not listening to a program
(TickEyes, or nothing found), *Pick window* asks you to click on the program's window. Windows of other programs that lie on top of the
vendor program's window are still visible inside its area.

For scripts: `Tick.exe /start` starts recording at once (and finding, as Record does); `Tick.exe /run C:\path\VENDOR.EXE [arguments]` starts
recording and the program; `Tick.exe C:\path\Vendor.lnk` (or a program; also what Explorer passes when a file is
dropped onto Tick.exe's icon) does the same as choosing it in *Start a program...*.

The session format is described in [../docs/FORMAT.md](../docs/FORMAT.md).

## TLS: encrypted connections, decrypted (Tick 0.9)

Some instruments talk HTTPS (TLS) to their program (e.g. TLS 1.0 to 10.10.0.1:8443). A mirroring switch then shows only who talks when and how much. When Tick listens to such a
program with **Network** ticked (in practice: *Settings... > Start a program...*, or *Pick window*), it records
each TLS connection twice: as before, the encrypted bytes on the socket (source `net`), and what the program
writes into and reads out of OpenSSL, before encryption and after decryption (source `tls`, *TLS decrypted*,
connections `t1`, `t2`, ... with the socket's addresses). The window then says "VENDOR.EXE talks TLS to
10.10.0.1:8443 (recorded decrypted)" and counts the decrypted bytes separately. It works for:

- **OpenSSL DLLs**: `ssleay32.dll`/`libssl32.dll` (OpenSSL 0.9.8-1.0.2), `libssl-1_1*.dll`, `libssl-3*.dll`, or
  any DLL exporting `SSL_read`, `SSL_write` and `SSL_get_fd`. Tick patches the program's imports of `SSL_read`,
  `SSL_write`, `SSL_read_ex`, `SSL_write_ex`, `SSL_connect`, `SSL_do_handshake` and `SSL_free` (and
  `GetProcAddress` for them), like the Winsock ones.
- **OpenSSL 0.9.8-1.0.2 built into another DLL**, which carries OpenSSL and exports none of it. Its `SSL_read`/`SSL_write`/`SSL_connect`/`SSL_free` call through OpenSSL's protocol tables
  (`SSL_METHOD`: a version 0x0300-0x0303 followed by 28 pointers, all into the DLL's code except one into its
  data). In a DLL that contains "TLSv1 part of OpenSSL" Tick looks for tables of exactly that shape and replaces their
  read, write, connect and free pointers (one aligned pointer write each). Only DLLs with "ssl", "tls", "eay" or
  "crypt" in their names, and programs or DLLs that use Winsock themselves with at most 8 MB of data, are searched
  (reading every DLL would hold a big program up for minutes); Windows' own DLLs never. The session's first lines say what was
  found ("TLS: OpenSSL built into VENDOR.DLL: 15 protocol tables found ...").

Not covered: OpenSSL 1.1 or 3 built into a program (no exports, different tables), other TLS libraries (Windows'
own Schannel as used by WinINet/WinHTTP/.NET, wolfSSL, mbed TLS, ...): their connections stay encrypted-only in
the session. As everywhere, Tick only copies: the real function runs first and the program gets its result, data
and error unchanged; the connection's keys are not read or stored. A handshake that never completes (for example
because the program refuses the other side's certificate) is noted as a failed `open` when the program gives the
connection up.

## Linux

`build/linux/tick` (about 1 MB, one static x86-64 binary, no root, nothing to install) does the same on Linux
PCs (and lets LibreTap be tested end to end on a Linux desktop). Started from a file manager or desktop it opens
a window like Tick for Windows: Start/Stop, Mark (+ note), Sync, *Start a program...* (applications menu,
programs running now that use a serial port, USB device or network connection, Browse, Pick window) and
*Settings*. Started in a terminal it shows a terminal clock: `s` start/stop, `m` mark (+ note, Enter), `y` sync,
`p` start a program (list; `w` pick window), `o` settings, `q` quit. Settings are saved in `tick.ini` next to
`tick` if that folder is writable, else `~/.config/tick/tick.ini`. A running program is restarted only after
asking: Tick closes it (SIGTERM, as a desktop's close does; never killed) and starts the same command in the same
folder with the same environment. Linux cannot listen to a program without restarting it.

For scripts and agents:

```
tick run [options] -- PROGRAM [ARGS]   # record and start PROGRAM listening; PROGRAM may be a .desktop file or menu name
tick ctl status|start|stop|mark NOTE|sync|quit|programs|open NAME|yes|no   # control a running tick (JSON answers)
options: --gui  --dir DIR  --interval MS  --full-every N  --no-screen  --no-titles  --start  --no-tui  --until-exit  --control PATH
```

![Tick for Linux, window](docs/tick-linux-window.png) ![Tick for Linux in an xterm](docs/tick-linux.png)

- Screen: spoken X11 protocol directly over the display's socket (GetImage of the root window; no libX11
  needed), so it works under Xorg, Xvfb and for X programs on XWayland. On a Wayland-only desktop it says that
  screen recording is not supported yet and records only the listener, marks and syncs. The terminal Tick runs in
  is painted grey in the pictures when the terminal sets `WINDOWID` (xterm, konsole, ...). The mouse pointer
  and the "vendor program's windows only" option are Windows-only for now. Active window titles come from the
  window manager (`_NET_ACTIVE_WINDOW`).
- Serial listener: `tick run` starts the program with `LD_PRELOAD=libtickhook.so` (carried inside `tick`, written
  to `<session>/tick/`, or `$XDG_RUNTIME_DIR`/`/tmp` if the session folder is on a `noexec` mount). The library
  defines `open`/`openat`/`read`/`write`/`readv`/`writev`/`ioctl`/`tcsetattr`/`tcflush`/`tcsendbreak`/`close`,
  `connect`/`accept`/`accept4`/`send`/`recv`/`sendto`/`recvfrom`/`sendmsg`/`recvmsg` (+ `_FORTIFY_SOURCE`
  variants), does the real work as raw system calls and records calls on terminal devices (serial ports, USB
  adapters, pseudo-terminals), TCP/UDP sockets (not Unix sockets such as X11 or D-Bus), and USB devices
  (`/dev/bus/usb/*` usbfs control/bulk/URB transfers as used by libusb, `/dev/hidraw*`, `/dev/usbtmc*`,
  `/dev/usb/*`) into the same lock-free ring as on Windows, in `/dev/shm`. Options `--no-serial`, `--no-net`,
  `--no-usb` leave a kind out.
  Programs the vendor program starts are listened to as well. It needs only `getenv` and `__errno_location` from
  libc (any glibc since 2.2.5, or musl). The status line says in words what was found ("PROGRAM opened
  /dev/ttyUSB0: 9600 baud, 8N1, no handshake"). The program runs in its own process group with its terminal
  output in `<session>/tick/program-output.log` (when the terminal UI is used).
- Limits: DNS lookups made inside libc and other libc-internal socket use are not seen (the program's own calls
  are); statically linked and setuid programs ignore `LD_PRELOAD` (they run normally, unrecorded); 32-bit
  programs cannot load the 64-bit library (same); serial I/O through stdio (`fopen`/`fprintf` on the port) or
  io_uring is not seen; no attaching to a running program. Runs on x86-64 Linux with kernel 3.2 or later; no
  32-bit (i686) build yet (needs a 32-bit libc to link against).
- Build: `make linux` (gcc, glibc static libs; `make linux-check` checks it is static and what the library
  imports). Tests: `tests/linux-test.sh SCRATCH` (Xvfb, xterm, xclock, xdotool, ImageMagick).

## macOS (plan, not built)

- Screen: `CGDisplayCreateImage` (10.6-14) or ScreenCaptureKit (12.3+); both need the *Screen Recording*
  permission, which the user grants once in System Settings (Tick must explain this on first start).
- Listener: `DYLD_INSERT_LIBRARIES=libtickhook.dylib` with interposing (`__DATA,__interpose`) for
  open/read/write/ioctl/tcsetattr/close, the same ring in shared memory. Works only for programs that are not
  hardened/notarised with library validation and not protected by SIP: fine for old vendor software, not for
  current App Store or notarised apps. The ring, session writer, PNG and diff code are shared as on Linux.
- CI: GitHub's macOS runners can build both and run the listener against a fake vendor program on a
  pseudo-terminal; screen capture cannot be tested there (no permission prompt can be answered headless), so it
  needs one manual test on a real Mac.

## How it works

- Plain C, Win32 API only, no C runtime: own entry point, `HeapAlloc`, own text and number formatting. i686,
  compiled for 486-class CPUs. PE OS/subsystem version 4.0. ANSI (`...A`) functions; anything newer than Windows
  95/2000 (`GetCursorInfo`, `SetProcessDPIAware`, `VirtualAllocEx`, `CreateRemoteThread`, Toolhelp, ...) is
  loaded with `GetProcAddress` and Tick works without it.
- Screen: `BitBlt` of the (virtual) screen into a 32-bit DIB on a low-priority thread; compared with the previous
  picture in 32x32 tiles; changed tiles are merged into rectangles; each rectangle is written as a PNG with Tick's
  own encoder (`src/png.c`: LZ77 with hash chains + fixed Huffman deflate, None/Sub/Up row filters, no third-party
  code).
- 64-bit vendor programs (64-bit Windows only): Tick (always 32-bit) unpacks `TickHook64.dll` and a 10 kB
  `TickHelper64.exe` into `<session>\tick\`; the helper points the suspended program's thread at an x86-64 stub
  (or starts a remote thread when attaching) and exits; the 64-bit DLL writes into the same ring. Bitness comes
  from the .exe's PE header (attach: `IsWow64Process`). On 32-bit Windows none of this is used.
- Serial listener: Tick starts the program suspended, points its first thread at a 60-byte stub that loads
  `TickHook.dll` (carried inside Tick.exe, written to `<session>\tick\`) and calls `TickInit`, then lets it run.
  The DLL patches the import tables of the program's modules (and hooks `GetProcAddress`/`LoadLibrary*` for late
  binding) for `CreateFileA/W`, `ReadFile`, `WriteFile`, `GetOverlappedResult`, `DeviceIoControl`,
  `SetCommState`, `SetCommTimeouts`, `EscapeCommFunction`, `SetCommBreak`, `ClearCommBreak`, `PurgeComm`,
  `SetupComm`, `TransmitCommChar`, `CloseHandle`; network: Winsock `connect`, `accept`, `send`, `recv`,
  `sendto`, `recvfrom`, `WSASend`, `WSARecv`, `WSASendTo`, `WSARecvFrom` (overlapped receives completed through
  `WSAGetOverlappedResult`/`GetOverlappedResult`), `closesocket` (wsock32.dll programs too: its functions forward to
  ws2_32 on NT); USB: device handles opened with `CreateFile` on `\\?\usb#…`, `\\?\hid#…` or `\\.\<driver>` paths
  (ReadFile/WriteFile/DeviceIoControl on them), `HidD_Get/SetFeature`, `HidD_GetInputReport`,
  `HidD_SetOutputReport`, `WinUsb_Initialize/ControlTransfer/ReadPipe/WritePipe/Free`.
  On Windows NT/2000 and later the serial and device calls are recorded one level lower instead, in ntdll's
  system-call stubs `NtCreateFile`, `NtReadFile`, `NtWriteFile`, `NtDeviceIoControlFile`, `NtClose` (the
  import-table hooks for those functions are then left out, so nothing is recorded twice). Every caller ends
  there: .NET programs (whose P/Invoke binds addresses once, so import-table hooks never see them, above all when
  Tick attaches later), function pointers looked up before Tick came, system DLLs that import from KernelBase.
  Only a stub that starts exactly with `mov eax, <number>` (x64: `mov r10, rcx; mov eax, <number>`) is patched:
  that instruction moves to a trampoline and a jump takes its place, written in one atomic step where possible;
  if any of the five stubs looks different (another program hooked it, an unusual Windows), the import-table hooks
  are used as before. Port settings come from the serial driver requests (baud, line control, handshake, timeouts,
  DTR/RTS, break, purge, queue sizes) and are reported as the resulting DCB. A handle that receives serial-port
  requests is treated as a serial port however it was opened. Reads that finish later (overlapped I/O through
  events, I/O completion ports as .NET uses them, completion routines) are recorded when the program learns about
  them, right after `NtWaitForSingleObject`, `NtWaitForMultipleObjects`, `NtRemoveIoCompletion(Ex)` return, and
  by a 1 ms poller otherwise. A program that calls `NtReadFile`/`NtDeviceIoControlFile` itself, leaves the old outcome
  in the status block and gets the same one again is recorded when it is told so (its event, a completion port,
  `GetOverlappedResult`); where Tick sees no such notice, that data is only found when the block is used again, and is
  missing or wrong if the program has cleared the block or changed the buffer before. When attaching, a separate thread looks for serial ports the program opened before.
  The first status line of a session says what was hooked ("system-call hooks on (9 ntdll stubs)").
  TLS: see *TLS* above (`hook/tickhook.c`, section "TLS"); a per-thread depth counter makes calls nested inside
  another OpenSSL call (an export calling through a protocol table, SSLv23 handing over to TLS 1.x) count once.
  Each hook calls the real function first and keeps its result and
  error code; it then puts a record into a 1 MB lock-free ring in shared memory (`src/ring.c`) and never waits:
  if the ring is full the record is dropped and counted. Tick reads the ring every 25 ms. When Tick stops or
  closes, the hooks pass calls straight through. Network, USB and file hooks are meant to be added as more lines
  in the DLL's hook table.
- Finding the program (NT family): a few times a second Tick reads the system's handle list
  (`NtQuerySystemInformation`; on 64-bit Windows through `TickHelper64.exe find`), skips Windows' own processes,
  services and other users' sessions, and asks each new file handle of the other programs what device it is on
  (a duplicate without access rights, `FileFsDeviceInformation`, its name; a query that does not come back within
  a second is left behind). *Serial*: a serial-port device, named through `HKLM\HARDWARE\DEVICEMAP\SERIALCOMM`.
  *Interface card*: a device of type unknown, controller, scanner, bus extender or a vendor's own type (0x8000 and
  up), named `\Device\Something`, that is not one of Windows' own (networking, consoles, crypto, graphics,
  storage, input, ...: `src/devnames.h`) and that at most two programs hold (a vendor type counts whatever holds
  it). Tick then listens to that program and gives the hook the handle and the device's name; the hook records
  `NtReadFile`, `NtWriteFile` and `NtDeviceIoControlFile` on it (control codes, input and output; output that
  arrives later, as cards often deliver data, when the program learns about it), plus any device of that kind the
  program opens while Tick listens. At most 32 kB of each I/O control's input and output and 256 kB of each read
  or write are kept (a status line says so once per device). A program that maps `\Device\PhysicalMemory` (old
  card drivers did) is noted with the address and size: data moved through shared memory passes no call and
  cannot be recorded. A DOS vendor program runs inside `NTVDM.EXE` on Windows NT/2000/XP (32-bit), which does its
  port I/O: Tick finds and hooks NTVDM and says so.
- Find out (`src/survey.c`, `src/surveyui.c`): the finder's handle scan with every device handle noted
  (`findscan.c`, `FS_ALL`; pipes are asked for their name, sockets only counted), Toolhelp for processes and
  modules, `GetExtendedTcpTable`/`GetExtendedUdpTable` (XP SP2 and later, IPv4 and IPv6) or
  `AllocateAndGetTcpExTableFromStack`/`AllocateAndGetUdpExTableFromStack` (XP before SP2) for connections with
  their program, `GetTcpTable` on Windows 2000 (no program), `EnumDeviceDrivers` + version information for the
  drivers, SetupAPI (`SPDRP_PHYSICAL_DEVICE_OBJECT_NAME`, service, description, maker, hardware ID) and the
  `Services` registry key (`ImagePath`) to name the driver behind a `\Device\` name. Every function newer than
  Windows 95 is looked up with `GetProcAddress`.
- Events are appended to `events.jsonl` line by line and flushed at least once a second (marks, syncs and errors
  at once).

## Build

Needs a mingw-w64 cross compiler for i686, e.g. [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) unpacked
anywhere (the Makefile finds `~/opt/llvm-mingw-*`; or `make CROSS=/path/to/bin/i686-w64-mingw32-`), plus gcc
and python3 for the native tests.

```
make              # build/Tick.exe (TickHook.dll, TickHook64.dll, TickHelper64.exe inside) and build/TickEyes.exe
make check        # import allow-list check (tools/check-imports.sh) + native unit tests
make windows-zip  # dist/Tick-VERSION-Windows.zip as released; downloads the USBPcap installer and checks its SHA-256
make linux        # build/linux/tick (static) with libtickhook.so inside
make tools-test   # test helpers for Wine runs: tickctl.exe, fakevendor.exe, fakewinvendor.exe, mklink.exe, ...
WINE=/path/to/wine tests/wine-test.sh win2k /tmp/tickwine     # end-to-end under Wine + Xvfb
WINE=/path/to/wine tests/wine-safety.sh win2k /tmp/tickwine   # worst cases (kill Tick, kill program, ...)
WINE=/path/to/wine tests/wine-test64.sh win7 /tmp/tickwine    # 64-bit program, TickEyes, program-only capture
WINE=/path/to/wine tests/wine-test-netusb.sh win7 /tmp/tickwine  # network + device listener, 32 and 64 bit
WINE=/path/to/wine tests/wine-test-programs.sh win7 /tmp/tickwine  # Settings > Start a program: list, shortcut, restart, Pick window
WINE=/path/to/wine tests/wine-test-close.sh build/Tick.exe /tmp/tickwine  # program ends, Tick closed at once, many times
WINE=/path/to/wine tests/wine-test-survey.sh win7 /tmp/tickwine    # Find out: serial, card, TCP, pipe, short connections
TICK_TEST_OPENSSL_DIR=/private/openssl WINE=/path/to/wine tests/wine-test-tls.sh win7 /tmp/tickwine  # TLS decrypted
tests/linux-test-programs.sh /tmp/ticklinux                     # the same for Linux (window and terminal)
make test-usb     # USB decoding without hardware (native)
```

Needs the x86_64 compiler of the same toolchain for the 64-bit parts. `tools/check-imports.sh` fails if Tick.exe,
TickEyes.exe or TickHook.dll imports a function that is not in
`tools/win95-imports.txt` (functions present in both Windows 95 and 2000) or if the PE version is above 4.0.

## Tested and untested

Tick 0.10.0 (2026-12-26), *USB from outside*: tested on Windows 10 (virtual machine) with the real USBPcap driver: installed by
Tick, one restart, the list without keyboard, mouse and storage, an emulated USB sound device recorded (all of its sound found
again in the file), unplugged and back. Tested under Wine with a stand-in for USBPcapCMD (`tests/wine-test-usb.sh`): the driver
missing, no transfers, Tick killed. Untested: Windows' question for administrator rights, Windows 7, 8 and 11, removing the driver, a real instrument.

Tick 0.9.9 (2026-12-26), *rare faults in the listener*: a DLL unloaded by another module could crash a program that called it
later; a thread stopped inside the listener could make the program hang; a list of buffers taken away during a send could
crash it; a socket could be asked for its addresses after it was closed. Each has a test (`tests/wine-test-hooksafe.sh`, Wine
only; untested on Windows and with an instrument).

Tick 0.9.8 (2026-12-24), *closing*: an earlier build of 0.9.8 once did not close within 8 s after a recording. Closing waited
for the screenshot thread, and that thread, reading the title of the active window, which was Tick's own, waited for the
closing one, up to 30 s (Stop could do the same). Fixed. In a Windows 10 VM (64 bit) Tick then closed 12 times of 12 (three
runs of four recordings: 32- and 64-bit program, started from Tick and joined while running); under Wine, where the fault was
provoked at every close, 16 of 16 (`tests/wine-test-close.sh`). Not tested with this version: Windows 2000, XP, 7 and 11.

Tick 0.9.8 (2026-12-23), *.NET programs*: in a Windows 10 VM (VirtualBox) a test program that exchanges numbered messages
over a .NET connection (net.tcp) was recorded. Started from Tick, 64 and 32 bit: all 400 messages, byte for byte, both
directions. Joined while it was running, 64 and 32 bit: every message from the moment of joining (from about the 100th of 500) to the
last. With earlier builds of 0.9.8 the two started from Tick were also recorded completely on a Windows 11 PC, and the
recording tests passed in a Windows XP VM. All test suites pass under Wine. Untested: any instrument with 0.9.8.

Tick 0.9.6 (2026-12-09), *network on real Windows*: in a Windows 10 VM (VirtualBox) an FTIR vendor program that
talks HTTP to its bench through WinINet was run against an emulated bench. Started from Tick, every request and
answer was recorded in both directions, byte for byte as the emulator logged them (35 of 35, with the connect
handshake); attached while running, 154 of 154; found by the new Network finder while recording, 29 of 29 from
the moment it was found. Before this fix Tick recorded nothing from the attached program and no answers at all:
WinINet calls Winsock through delay-loaded imports (now patched too) and receives overlapped, finishing through
the thread pool or a completion port (now read when the receive completes, from a copy of the buffer list). A test
client using a vendor program's own built-in OpenSSL 1.0.1 (TLS 1.0) against a local TLS server with a test CA,
started from Tick and attached while running: every decrypted request and answer identical to the server's log,
plain HTTP on port 80 too, with addresses. Also: Tick refuses to start or attach to itself ("That is Tick
itself"), named pipes are no longer listed as devices, long device names no longer make duplicate sources.
`make test` and the Wine suites pass. **Not tested:** the vendor program's own TLS traffic to a real instrument,
Windows XP and 11 for these changes.

Tick 0.9.5 (2026-12-08), *never security software or background programs*: on an instrument PC (Windows XP) 0.9.4's
interface-card finder took F-Secure's scanner (it holds `\Device\FSGK0`) for the instrument program and loaded its
DLL into it; the whole PC slowed and the vendor program did not work properly. Tick now never listens to known
antivirus and security programs, and for interface cards only to a program that shows a window (the one the
operator uses); a windowless program holding a device is named in the status line and left alone. A card that
the vendor program drives directly (I/O ports, no device) cannot be heard by Tick: use a logic analyser on the
cable. Built and checked (`make check`); **not tested** on real Windows.

Tick 0.9.4 (2026-12-07), *live traffic and a wider window*: under Wine (Windows XP mode;
`tests/wine-test-twoports.sh`) the window shows the program's name in full on its own line (its folder beside it
when known), the ports without a Program column, and under them the newest command or answer as it happens:
`COM1 -> SYST:ID?`, `COM1 <- Lambda 900 UV/VIS/NIR` (text as text, binary as up to 10 hex bytes and the count).
Bytes are gathered per port until a line end, the other direction or 150 ms of quiet; `make test` checks the
gathering. The window can be made wider (never narrower than 400, the height fixed; nothing scrolls), and the
buttons, note, status lines and port list follow. **Not tested** on real Windows.

Tick 0.9.3 (2026-12-04), *one source per serial port*: under Wine (Windows XP mode; `tests/wine-test-twoports.sh`)
a test program with two COM ports (each on its own pretend instrument), started from Tick: sources `com1` and
`com2`, each with only its own traffic, `port` and `handle` on every event; and the same program running first,
found and attached to: two sources `unknown (handle 0x64)` and `unknown (handle 0x68)`, kept apart (Wine gives no
device name for a COM port on a pseudo-terminal). On real Windows 7 (Lambda 750 PC, 2026-12-07) a port opened
before Tick attached was named COM1 from `\Device\Serial1`. **Not tested:** that naming on Windows 2000/XP/10, ports of 16-bit programs under NTVDM. The window's port list (name, program,
settings, sent/received lights and counts, and "Restart the instrument program to record its start-up." when a
port was already open) is drawn with Windows 95/2000 functions only.

Tick 0.9.0 (2026-12-02), *TLS decrypted*: under Wine (Windows 7 mode, Xvfb; `tests/wine-test-tls.sh`) a 32-bit
test program talking TLS to a local server through OpenSSL 1.0.1e DLLs (`ssleay32.dll`/`libeay32.dll`; not in
this repository, `TICK_TEST_OPENSSL_DIR`), three ways: through its import table, through
`GetProcAddress`, and through the protocol tables only (as for OpenSSL built into a vendor DLL; test setting
`TICK_TEST_SSL=static`). All three: the plaintext both ways in order and exactly once (three short lines each
way and a 20 kB message), as `t1` with the socket's addresses, open first and close last, the encrypted bytes
in `net` too, and the test program finished normally. The serial and network tests still pass. A first version
searched every DLL a large program loads for OpenSSL and held it up for minutes while hundreds of MB came in from
disk; only DLLs with "ssl", "tls", "eay" or "crypt" in their names and Winsock users with at most 8 MB of data are
searched now.
**Not tested:** a real TLS instrument, OpenSSL 1.1/3 DLLs,
64-bit programs, a handshake that fails (recorded as a failed `open` when the program frees the connection),
Windows XP/2000.

Tick 0.8.1 (2026-11-30), *Find out*: under Wine (Windows 7 mode, Xvfb; `tests/wine-test-survey.sh`) through
TickHelper64.exe and through the 32-bit worker: a program on COM1, one on a device (Wine's null device as a test
card), a 64-bit program with a TCP connection and a named pipe, and a 32-bit one connecting for one second every
few seconds were all in the report (the short connections seen in 1 to 2 of 11 looks), the recommendation named the
serial port, and nothing but the report and TickHelper64.exe was written. Real Windows XP SP1 32-bit (VirtualBox):
`fakevendor.exe holds COM1` recommended, the Guest Additions' device found as `\Device\VBoxGuest - driver
VBoxGuest.sys, Oracle Corporation`, a TCP connection to the host with its program (the XP-before-SP2 table), the
named pipe, `WS2_32.dll`, and the Oracle, AMD and other non-Microsoft drivers listed. Real Windows 10 22H2 64-bit
(VirtualBox, through TickHelper64.exe): 64-bit programs on COM1, on a device (null device as a test card, driver
`Null.sys` named) and with a TCP connection and a pipe, all found; a background Skype connection was reported too.
**Not tested:** a real instrument PC or vendor program, a real interface card, a real USB device (the USB line and
SetupAPI's naming of USB devices), Windows 2000 (connections without their program), IPv6 connections, an
OpenSSL-using program, a program run as administrator next to a normal-user Tick, Windows 95/98 (where it only
says it is not available).

**First runs on real instrument PCs, Tick 0.7.0 (2026-11-30).**
- Windows 2000 SP4, Shimadzu UV-2101PC, a 16-bit DOS vendor program: Tick found `NTVDM.EXE` on COM1 by itself
  (4,406 handles looked at in 11 s on that old PC), recorded 8 min 42 s cleanly: the port settings from
  `SetCommState` (9600 baud, 7 data bits, odd parity, 1 stop bit) and every frame (586 of 586 checked). No
  disturbance of the vendor program was reported.
- Windows 7 64-bit, PerkinElmer software for a Lambda 750: Tick found `MSLambdaServer.exe` (the vendor's
  instrument server, not its window) on COM1 and recorded both directions, matching a serial tap on the same
  cable.
- Windows XP SP3, software for an FTIR bench: the finder looked at all 16,540 handles and rightly found no
  program with a serial port: that bench is driven through an interface card. That is what *Interface
  card* (0.8.0) is for; it has not been run there yet.

Tick 0.8.0 (2026-11-30), *Interface card*: under Wine (Windows 7 mode, Xvfb; `tests/wine-test-card.sh`) a 32-
and a 64-bit test program using a device handle, started before and after Record: found in all four cases
(through TickHelper64.exe), the finder's handle and a second handle opened while listening both recorded
(DeviceIoControl, WriteFile). Wine has no vendor driver, so there `TICK_TEST_CARD_NAME=Null` (test only) lets
Wine's null device count as a card. Real Windows XP SP1 32-bit (VirtualBox): a test program using the Guest
Additions' own driver (`\\.\VBoxGuest`, no test setting) found when started before and after Record, its I/O
controls recorded on both its handles; with the test setting on a disk's drive-geometry query, the I/O
control's answer (24 bytes) recorded too. Windows 10 22H2 64-bit (VirtualBox, through TickHelper64.exe, test
setting with the null device): a 32-bit program found and recorded; the 64-bit program case was not completed.
Windows 11 64-bit with WithSecure Elements: its DeepGuard blocked TickHelper64.exe ("Exploit:W32/
ShellCodeInjection.A!DeepGuard"), so Tick could not look for programs there at all; Tick now says so with
Windows' error number. Expect the same with other behaviour-based security products on 64-bit Windows.
**Not yet run with a real interface card.** Whether a card's data passes through calls Tick sees (reads, I/O
controls) or through memory the driver shares with the program is not known until it is.

Tick 0.7.0 (2026-11-29), the new window (Serial/USB/Network boxes, Record, *Start a program...* moved to
Settings): under Wine (Windows 7 mode, Xvfb) the window and the Settings dialog were looked at, the boxes are
saved in `Tick.ini` and are greyed out while recording, and `tests/wine-test-programs.sh` (all five ways of
starting a program, now through Settings) passed. Automatic finding on real Windows (VirtualBox, COM1 connected to
the test instrument): Windows XP SP1 32-bit, a program with synchronous reads found on COM1 when started before and
after Record; Windows 10 22H2 64-bit (through TickHelper64.exe), the same program and a 64-bit program with
.NET-style overlapped reads, both found on COM1. A scan of 47,000 handles takes about 27 ms; the finder waits 20
times that between scans and stops scanning once it listens. The real-Windows run found two faults that Wine had
hidden, both fixed: a thread stack frame larger than a page (Tick vanished at Record; `make check` now refuses
such frames), and handles of Windows' own services whose queries never return, which stopped the whole search
(those processes are skipped now). First runs on real instrument PCs: see above.

Tested (2026-11-27), choosing the program (Tick 0.5): shortcut reading on hand-made Windows 95, XP..11, network
and %ProgramFiles% shortcuts, every truncation and every flipped byte (`make test`, address sanitizer), and on
shortcuts written by Wine's own IShellLink; under Wine (Windows XP and 7 mode, Xvfb) with a windowed test program on
COM1: the list (Start menu shortcut, installed-software entry merged with it, uninstaller left out), start from
the shortcut (its arguments and Start-in folder arrived), restart of the running program (closed with WM_CLOSE,
started again from its shortcut), Pick window by clicking + listening without restarting, a shortcut given on the
command line. Linux natively under Xvfb: `tick run` with a menu name (Exec and Path), the window (list by
keyboard, restart after the Yes button, Pick window on an xterm), the terminal's `p` and `o` screens and
`tick.ini`; `.desktop` parsing (`make test`). Dropping onto the window: Windows under Wine (a Start menu shortcut
dropped from an X11 drag source, which Wine delivers as WM_DROPFILES: started and listening), Linux (XDND v5: a
menu entry in a folder with spaces started; a text file refused; `file://` decoding in `make test`).
**Not tested**: a drop from a real file manager (Explorer, Nautilus, Dolphin, Thunar), Browse (the file
dialogs), the Windows list on Windows 95/98 or with real installed software, a Linux desktop with a window
manager (Xvfb has none, so the window-manager program list was empty).

Test isolation: tests that can close or restart programs never see the user's own programs. Linux tests set
`TICK_TEST_ROOT_PID` (Tick then lists, matches and closes only processes started under the test script; test L
checks that a copy outside is left alone) and run their windows in their own Xvfb; the inner scripts refuse to run
otherwise. Wine tests run in their own Wine prefix, whose wineserver holds only the test's programs.

Tested (2026-11-26), network and USB (Tick 0.4): under Wine (Windows 7 mode) 32- and 64-bit test programs talking
TCP and UDP to a fake network instrument on 127.0.0.1 (connect, send, recv, WSASend, overlapped WSARecv, sendto,
recvfrom, closesocket all recorded), and using a device handle (`\\.\NUL`: WriteFile, DeviceIoControl, HidD_SetFeature,
HidD_GetFeature recorded); natively on Linux the same network test (connect, send, recv, write, read, sendmsg,
recvmsg, sendto, recv); USB decoding without hardware (`make test-usb`: usbfs control/bulk/URB records and
Windows WinUSB/HID records through the converter). **Not tested**: any real USB device (WinUSB under Wine has no
`WinUsb_Initialize`; usbfs needs a device), IPv6, overlapped I/O with completion routines or I/O completion ports
(not recorded), 9x Winsock (wsock32 without ws2_32).

Tested (2026-11-26): Tick for Linux natively under Xvfb (terminal UI in xterm with xclock running, `tick run`
with a fake vendor program on a pseudo-terminal, control socket, kill -9 of tick / of the program, session folder
removed, quit while the program runs; `tests/linux-test.sh`); native unit tests (deflate/PNG round trip through Python's zlib, screen diff, ring buffer with
4 writer threads, JSON/UTF-8 text); Tick.exe under Wine 11.20 (WoW64) set to Windows 2000, XP and 7, in Xvfb:
screen recording, Mark/Enter/Sync, Stop/Start, `/run` with a test program talking to a fake instrument on a
pseudo-terminal mapped to COM1 (open, settings, timeouts, DTR, purge, writes, reads, overlapped reads, late-bound
`WriteFile`, close, exit code), and the worst cases listed in SAFETY.md. Tick 0.2 (Windows 7 mode): a 64-bit test
program listened to through TickHelper64/TickHook64; TickEyes.exe; program-windows-only capture with a 64-bit
notepad (Tick's own window, deliberately not masked, came out black).

**First run on a real instrument PC (2026-11-29, Windows 7, PerkinElmer software for a Lambda 750), serial:
failed.** Started from Tick, the vendor program could not acquire, and nothing was recorded; attached to the
running program, nothing was recorded either. Two causes found and fixed in Tick 0.6.0 (not yet retried on that
PC): (1) an "Any CPU" .NET program has a 32-bit file but runs 64-bit on 64-bit Windows; Tick chose its listener
from the file and loaded the 32-bit one, redirecting the program's first thread into it; now it asks the started
process. (2) Import-table hooks cannot see .NET's serial calls (bound once by P/Invoke) or reads finished
through a completion port; now recorded at the system-call level. Tested under Wine with a test program that does
exactly that (`tests/wine-test-dotnet.sh`, 32 and 64 bit, attached and started): Tick 0.5.1 recorded nothing
attached and no reads when started; Tick 0.6.0 records both directions in all four cases. Still possible on that
PC: the instrument link runs in another program than the one chosen (a helper or service). Until Tick has been
retried there, keep using the serial tap for the traffic. In the same run Stop kept Tick attached, so a new
program was refused ("already listening"); Tick now offers to stop listening.

**Otherwise not tested on real Windows or real hardware yet**: none on Windows 95/98 (the 9x injection path is
written but has never run), not on a Pentium II. Wine's serial driver and window manager differ from Windows (e.g.
DTR changes fail on a pty; no always-on-top without a window manager). *Pick the program's window...* has not
been tried on real Windows. Known gaps: on Windows 95/98/ME, DOS and
16-bit (Windows 3.x) vendor programs cannot be listened to (they drive the port themselves; screen recording
still works); on Windows NT/2000/XP a DOS program is listened to through `NTVDM.EXE` (see above), a 16-bit
Windows program through its `NTVDM.EXE`/`WOWEXEC` likewise but that has not been tried; 64-bit Windows has no
NTVDM at all. A program whose instrument link runs in another process (a helper it starts, a Windows service) is
not followed: the finder looks for whichever process holds the port (as with `MSLambdaServer.exe`), but a
service is skipped. Data a card's driver moves through memory it shares with the program passes no call and is
not recorded (Tick notes `\Device\PhysicalMemory` use; other shared memory is not detected).

**Limit, device reads by event:** when a program calls the system directly (not through the usual Windows functions), and a second thread
of it waits for the event before the read even starts and wipes the buffer at once, Tick may record what is in the buffer afterwards. Reads
through a completion port, and those a program waits for itself, are copied before the program goes on.

## If a protection program refuses Tick

Tick then says **NOT RECORDED** in red, with the reason; the screen is still recorded and the instrument's program runs on. Record
outside the PC instead (serial tap, mirrored network port), or ask IT for an exception first. More in [SAFETY.md](SAFETY.md).
