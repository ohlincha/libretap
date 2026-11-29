#!/bin/sh
# Programs that defeat import-table hooks, the way .NET's SerialPort does: serial functions looked
# up once with GetProcAddress, port opened overlapped and bound to an I/O completion port, every
# transfer finished through GetQueuedCompletionStatus (fakewinvendor "dotnet" mode).
# For 32- and 64-bit: (1) Tick attaches to the running program (Pick window, listen without
# restarting), (2) Tick starts it (/run).  Each session must contain the fake instrument's answers.
#   tests/wine-test-dotnet.sh [WINVER] [SCRATCH]
# Needs: make all tools-test; Wine (WINE=..., default ~/opt/wine-11.20-amd64-wow64/bin/wine), xvfb-run, xdotool, python3.
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-win7}
S=${2:-/tmp/tick-wine-dotnet}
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
t="$WINEPREFIX/drive_c/tickn"
rm -rf "$t"; mkdir -p "$t"
for f in Tick.exe tickctl.exe fakewinvendor.exe fakewinvendor64.exe; do cp "$here/build/$f" "$t/"; done
out="$S/$ver"; rm -rf "$out"; mkdir -p "$out"
python3 -I "$here/tests/fake_instrument.py" "$S/com1-link" 400 > "$out/instrument.log" 2>&1 &
inst=$!

cat > "$S/run.sh" <<EOS
cd "$t"
W="$WINE"
ctl() { "\$W" tickctl.exe "\$@" 2>/dev/null | tr -d '\r'; }
for v in fakewinvendor.exe fakewinvendor64.exe; do
    echo "== \$v: attach to the running program"
    "\$W" \$v COM1 dotnet &
    sleep 5
    "\$W" Tick.exe &
    sleep 6
    ctl programs --pick
    sleep 1
    wid=\$(xdotool search --name "Fake VendorSoft" | head -1)
    eval \$(xdotool getwindowgeometry --shell "\$wid")
    xdotool mousemove \$((X + WIDTH / 2)) \$((Y + HEIGHT / 2)) click 1
    ctl answer no
    sleep 8
    ctl status
    ctl close; sleep 1; ctl answer yes || true
    sleep 2
    "\$W" cmd /c taskkill /im \$v >/dev/null 2>&1 || true
    sleep 3
    echo "== \$v: started by Tick"
    "\$W" Tick.exe /run "C:\\\\tickn\\\\\$v" COM1 dotnet &
    sleep 12
    ctl status
    ctl close; sleep 1; ctl answer yes || true
    sleep 2
    "\$W" cmd /c taskkill /im \$v >/dev/null 2>&1 || true
    sleep 3
done
"$WINESERVER" -k
EOS
timeout 400 xvfb-run -a -s "-screen 0 1024x768x24" sh "$S/run.sh" > "$out/run.log" 2>&1 || true
kill $inst 2>/dev/null || true
cat "$out/run.log"
fail=0
for d in "$t"/TickSessions/*/; do
    echo "-- session $(basename "$d")"
    python3 -I "$here/tests/check_session.py" "$d" >/dev/null && echo "   session ok" || { echo "   SESSION CHECK FAILED"; fail=1; }
    grep -E 'TickHook active|Started|Listening to running' "$d/events.jsonl" | cut -c1-220 || true
    nin=$(grep -c '"dir":"in"' "$d/events.jsonl" || true)
    nout=$(grep -c '"dir":"out"' "$d/events.jsonl" || true)
    echo "   data: $nout written, $nin read"
    grep '"dir":"in"' "$d/events.jsonl" | head -1 | cut -c1-200
    [ "$nin" -gt 0 ] && [ "$nout" -gt 0 ] || { echo "   NO SERIAL DATA RECORDED"; fail=1; }
done
[ $fail = 0 ] && echo "ALL OK" || echo "FAILED"
