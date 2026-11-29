#!/bin/sh
# Tick finds the vendor program by itself (finder.c): no program chosen, only "Serial" ticked.
# For fakewinvendor.exe and fakewinvendor64.exe, in "dotnet" mode (overlapped + completion port +
# GetProcAddress, like .NET SerialPort) and plain mode (synchronous ReadFile/WriteFile):
#   (1) the program is already running with COM1 open, then Tick starts recording -> listens to it
#   (2) Tick is recording first, the program is started afterwards -> listens to it within ~1 s
# Each session must contain the fake instrument's answers (data in both directions).
#   tests/wine-test-autofind.sh [WINVER] [SCRATCH]
# Needs: make all tools-test; Wine (WINE=..., default ~/opt/wine-11.20-amd64-wow64/bin/wine), xvfb-run, python3.
# Note: under Wine a COM port on a pseudo-terminal is found through a Wine-only rule in findscan.c
# (Wine calls it FILE_DEVICE_UNKNOWN); real Windows reports FILE_DEVICE_SERIAL_PORT.
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-win7}
S=${2:-/tmp/tick-wine-autofind}
WINE=${WINE:-$HOME/opt/wine-11.20-amd64-wow64/bin/wine}
WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX="$S/pfx" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
mkdir -p "$S"
if [ ! -f "$WINEPREFIX/drive_c/windows/syswow64/kernel32.dll" ]; then
    (unset DISPLAY; timeout 300 "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w) || true
fi
"$WINE" cmd /c ver >/dev/null 2>&1 || { echo "WINE CANNOT RUN (prefix $WINEPREFIX): test not run"; exit 3; }
"$WINE" reg add 'HKCU\Software\Wine' /v Version /d "$ver" /f >/dev/null 2>&1
"$WINE" reg add 'HKLM\Software\Wine\Ports' /v COM1 /d "$S/com1-link" /f >/dev/null 2>&1
"$WINESERVER" -k 2>/dev/null || true
t="$WINEPREFIX/drive_c/ticka"
rm -rf "$t"; mkdir -p "$t"
for f in Tick.exe tickctl.exe fakewinvendor.exe fakewinvendor64.exe; do cp "$here/build/$f" "$t/"; done
printf '[tick]\r\nfind_serial=1\r\nfind_usb=0\r\nfind_net=0\r\n' > "$t/Tick.ini"
out="$S/$ver"; rm -rf "$out"; mkdir -p "$out"
python3 -I "$here/tests/fake_instrument.py" "$S/com1-link" 900 > "$out/instrument.log" 2>&1 &
inst=$!

cat > "$S/run.sh" <<EOS
cd "$t"
W="$WINE"
ctl() { "\$W" tickctl.exe "\$@" 2>/dev/null | tr -d '\r'; }
waittick() { i=0; while [ \$i -lt 60 ] && ! "\$W" tickctl.exe status >/dev/null 2>&1; do sleep 0.5; i=\$((i + 1)); done; }
for v in fakewinvendor.exe fakewinvendor64.exe; do
  for m in dotnet plain; do
    echo "== \$v \$m: (1) program first, then Tick records"
    "\$W" \$v COM1 \$m &
    sleep 5
    "\$W" Tick.exe &
    sleep 3; waittick
    ctl find serial
    ctl start
    sleep 6
    ctl status
    ctl stop; sleep 1
    ctl close
    sleep 2
    "\$W" cmd /c taskkill /im \$v >/dev/null 2>&1 || true
    sleep 3
    echo "== \$v \$m: (2) Tick records, then the program starts"
    "\$W" Tick.exe &
    sleep 3; waittick
    ctl find serial
    ctl start
    sleep 3
    ctl status
    echo "vendor-start \$(date +%s.%N)"
    "\$W" \$v COM1 \$m &
    sleep 8
    ctl status
    "\$W" cmd /c taskkill /im \$v >/dev/null 2>&1 || true
    sleep 3
    echo "-- after the program ended:"
    ctl status
    ctl stop; sleep 1
    ctl close
    sleep 3
  done
done
"$WINESERVER" -k
EOS
timeout 900 xvfb-run -a -s "-screen 0 1024x768x24" sh "$S/run.sh" > "$out/run.log" 2>&1 || true
kill $inst 2>/dev/null || true
cat "$out/run.log"
fail=0; n=0
starts=$(grep '^vendor-start' "$out/run.log" | awk '{print $2}')
i=0
for d in "$t"/TickSessions/*/; do
    n=$((n + 1))
    echo "-- session $(basename "$d")"
    python3 -I "$here/tests/check_session.py" "$d" >/dev/null && echo "   session ok" || { echo "   SESSION CHECK FAILED"; fail=1; }
    grep -E 'Finder:|Tick found|Listening to running|ended' "$d/events.jsonl" | cut -c1-220 || true
    nin=$(grep -c '"dir":"in"' "$d/events.jsonl" || true)
    nout=$(grep -c '"dir":"out"' "$d/events.jsonl" || true)
    echo "   data: $nout written, $nin read"
    grep '"dir":"in"' "$d/events.jsonl" | head -1 | cut -c1-200
    [ "$nin" -gt 0 ] && [ "$nout" -gt 0 ] || { echo "   NO SERIAL DATA RECORDED"; fail=1; }
    if [ $((n % 2)) = 0 ]; then         # case (2): time from starting the program to Tick finding it
        i=$((i + 1))
        s=$(echo "$starts" | sed -n "${i}p")
        f=$(grep 'Tick found' "$d/events.jsonl" | head -1 | sed 's/^{"t":\([0-9.]*\).*/\1/')
        [ -n "$s" ] && [ -n "$f" ] && python3 -I -c "print('   found %.2f s after the program was started (includes Wine starting it)' % ($f - $s))"
    fi
done
[ $n = 8 ] || { echo "expected 8 sessions, got $n"; fail=1; }
[ $fail = 0 ] && echo "ALL OK" || echo "FAILED"
