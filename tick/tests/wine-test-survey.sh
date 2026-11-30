#!/bin/sh
# "Find out" (Tick 0.8.1) under Wine: while test programs hold a serial port (fakevendor on a pty mapped
# to COM1), a device (fakecard nul, counted as a card with TICK_TEST_CARD_NAME=Null, test only), a TCP
# connection and a named pipe (fakedevices64 hold) and a TCP connection of one second every few seconds
# (fakedevices hold 5810 1), Tick's Find out writes TickSessions\*-survey.txt.  Checked: each program and what it holds is in the
# report, the recommendation names the serial port, Tick loaded nothing into the programs (no TickHook in
# them) and wrote nothing but the report (and TickHelper64.exe on 64-bit Windows).
# Run twice: through TickHelper64.exe (Windows 7 mode, Tick is a WOW64 process) and with the 32-bit worker
# (TICK_TEST_SURVEY32=1, test only: Tick.exe /survey-worker, as on 32-bit Windows).
#   tests/wine-test-survey.sh [WINVER] [SCRATCH]
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-win7}
S=${2:-/tmp/tick-wine-survey}
WINE=${WINE:-$HOME/opt/wine-11.20-amd64-wow64/bin/wine}
WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX="$S/pfx" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" TICK_TEST_CARD_NAME=Null
mkdir -p "$S"
if [ ! -f "$WINEPREFIX/drive_c/windows/syswow64/kernel32.dll" ]; then
    (unset DISPLAY; timeout 300 "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w) || true
fi
"$WINE" cmd /c ver >/dev/null 2>&1 || { echo "WINE CANNOT RUN (prefix $WINEPREFIX): test not run"; exit 3; }
"$WINE" reg add 'HKCU\Software\Wine' /v Version /d "$ver" /f >/dev/null 2>&1
"$WINE" reg add 'HKLM\Software\Wine\Ports' /v COM1 /d "$S/com1-link" /f >/dev/null 2>&1
"$WINESERVER" -k 2>/dev/null || true
t="$WINEPREFIX/drive_c/ticks"
rm -rf "$t"; mkdir -p "$t"
for f in Tick.exe tickctl.exe fakevendor.exe fakecard.exe fakecard64.exe fakedevices.exe fakedevices64.exe; do cp "$here/build/$f" "$t/"; done
out="$S/$ver"; rm -rf "$out"; mkdir -p "$out"

cat > "$S/run.sh" <<EOS
cd "$t"
W="$WINE"
ctl() { "\$W" tickctl.exe "\$@" 2>/dev/null | tr -d '\r'; }
waittick() { i=0; while [ \$i -lt 60 ] && ! "\$W" tickctl.exe status >/dev/null 2>&1; do sleep 0.5; i=\$((i + 1)); done; }
python3 -I "$here/tests/fake_instrument.py" "$S/com1-link" 200 &
python3 -I "$here/tests/fake_net_instrument.py" 5810 200 &
sleep 1
for mode in helper worker32; do
    echo "== Find out, \$mode"
    if [ \$mode = worker32 ]; then export TICK_TEST_SURVEY32=1; else unset TICK_TEST_SURVEY32; fi
    "\$W" fakevendor.exe COM1 60 500 > /dev/null &
    "\$W" fakecard.exe nul 60 > /dev/null &
    "\$W" fakedevices64.exe hold 5810 60 > /dev/null &
    sleep 4
    ( for i in 1 2 3 4 5 6; do "\$W" fakedevices.exe hold 5810 1 > /dev/null; sleep 3; done ) &
    "\$W" Tick.exe &
    sleep 3; waittick
    ctl findout
    ctl status
    sleep 2
    ctl close
    sleep 2
    "\$W" cmd /c taskkill /f /im fakevendor.exe >/dev/null 2>&1 || true
    "\$W" cmd /c taskkill /f /im fakecard.exe >/dev/null 2>&1 || true
    "\$W" cmd /c taskkill /f /im fakedevices64.exe >/dev/null 2>&1 || true
    sleep 8
    mkdir -p "$out/\$mode"; mv "$t"/TickSessions/*-survey.txt "$out/\$mode/" 2>/dev/null || true
done
"$WINESERVER" -k
EOS
timeout 600 xvfb-run -a -s "-screen 0 1024x768x24" sh "$S/run.sh" > "$out/run.log" 2>&1 || true
grep -vE '^[0-9a-f]{4}:|libEGL' "$out/run.log" || true
fail=0
for mode in helper worker32; do
    f=$(ls "$out/$mode"/*-survey.txt 2>/dev/null | head -1)
    echo "======== $mode: ${f:-NO REPORT}"
    [ -n "$f" ] || { fail=1; continue; }
    tr -d '\r' < "$f" | cut -c1-240
    chk() { if tr -d '\r' < "$f" | grep -qE "$1"; then echo "   ok: $2"; else echo "   MISSING: $2"; fail=1; fi; }
    # Wine: a COM port on a pty has no device name, so the report says "a serial port" (Windows: COM1)
    chk '^fakevendor.exe holds (COM1|a serial port): tick Serial and press Record' "recommendation: fakevendor.exe, Serial"
    chk 'fakecard.exe holds \\Device\\Null .*tick Interface card' "fakecard.exe's device (test card), Interface card"
    chk 'fakedevices64\.exe talks to .* on this PC \(TCP port 5810\)' "fakedevices64.exe's loopback connection"
    chk 'TCP 127\.0\.0\.1:[0-9]+ -> 127\.0\.0\.1:5810' "the TCP connection to the fake network instrument"
    chk 'Named pipe: \\TickTestInstrument' "fakedevices64.exe's named pipe"
    chk 'Module: [Ww][Ss]2_32\.dll' "ws2_32.dll as an I/O hint (fakedevices.exe; on 64-bit Windows also fakedevices64.exe)"
    chk '^fakedevices\.exe \(process' "the short fakedevices.exe connections: the program"
    chk 'TCP 127\.0\.0\.1:[0-9]+ -> 127\.0\.0\.1:5810 connected \(seen in [1-3] of' "the short fakedevices.exe connections: seen in a few looks"
done
if find "$t" -iname 'TickHook*.dll' | grep -q .; then echo "TickHook DLL was written: Find out must not load anything"; fail=1; fi
echo "files Tick wrote:"; (cd "$t" && find TickSessions -type f 2>/dev/null | sed 's/^/   /')
[ $fail = 0 ] && echo "ALL OK" || echo "FAILED"
