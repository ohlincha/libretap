#!/bin/sh
# One program, two serial ports (two instruments driven by one program): Tick must
# record two sources, each with its own name, handle and traffic, never one merged source.
#   (1) Tick starts the program (/run): the ports are opened while Tick listens -> sources com1, com2
#   (2) the program runs first, Tick finds it and attaches: both ports were opened before -> two
#       sources named from the device; Wine gives no device name for a COM port on a pseudo-terminal,
#       so here they must come out as two different "unknown (handle 0x...)" sources (real Windows:
#       \Device\SerialN -> COMn through SERIALCOMM)
# Screenshots of Tick's window with its port list go to SCRATCH/WINVER/.
#   tests/wine-test-twoports.sh [WINVER] [SCRATCH]
# Needs: make all tools-test; Wine (WINE=..., default ~/opt/wine-11.20-amd64-wow64/bin/wine), xvfb-run,
# xdotool, import (ImageMagick), python3.
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-winxp}
S=${2:-/tmp/tick-wine-twoports}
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
"$WINE" reg add 'HKLM\Software\Wine\Ports' /v COM2 /d "$S/com2-link" /f >/dev/null 2>&1
"$WINESERVER" -k 2>/dev/null || true
t="$WINEPREFIX/drive_c/tick2p"
rm -rf "$t"; mkdir -p "$t"
for f in Tick.exe tickctl.exe fakewinvendor.exe; do cp "$here/build/$f" "$t/"; done
printf '[tick]\r\nfind_serial=1\r\nfind_usb=0\r\nfind_net=0\r\n' > "$t/Tick.ini"
out="$S/$ver"; rm -rf "$out"; mkdir -p "$out"
python3 -I "$here/tests/fake_instrument.py" "$S/com1-link" 300 > "$out/instrument1.log" 2>&1 &
i1=$!
python3 -I "$here/tests/fake_instrument.py" "$S/com2-link" 300 > "$out/instrument2.log" 2>&1 &
i2=$!

cat > "$S/run.sh" <<EOS
cd "$t"
W="$WINE"
ctl() { "\$W" tickctl.exe "\$@" 2>/dev/null | tr -d '\r'; }
waittick() { i=0; while [ \$i -lt 60 ] && ! "\$W" tickctl.exe status >/dev/null 2>&1; do sleep 0.5; i=\$((i + 1)); done; }
shot() { w=\$(xdotool search --name '^Tick 0' | head -1); import -window "\${w:-root}" "$out/\$1"; }
echo "== (1) Tick starts the program"
"\$W" Tick.exe /run "C:\\\\tick2p\\\\fakewinvendor.exe" COM1 plain COM2 &
sleep 10
shot ports-run.png
ctl status
ctl close; sleep 3; ctl close; sleep 2
"\$W" cmd /c taskkill /im fakewinvendor.exe >/dev/null 2>&1 || true
sleep 3
echo "== (2) the program first, then Tick attaches"
"\$W" fakewinvendor.exe COM1 plain COM2 &
sleep 5
"\$W" Tick.exe &
sleep 3; waittick
ctl find serial
ctl start
sleep 8
shot ports-attached.png
ctl width 600
sleep 2
shot ports-wide.png
ctl status
ctl stop; sleep 1
ctl close; sleep 2
"\$W" cmd /c taskkill /im fakewinvendor.exe >/dev/null 2>&1 || true
sleep 2
"$WINESERVER" -k
EOS
timeout 300 xvfb-run -a -s "-screen 0 1024x768x24" sh "$S/run.sh" > "$out/run.log" 2>&1 || true
kill $i1 $i2 2>/dev/null || true
cat "$out/run.log"
fail=0; n=0
for d in "$t"/TickSessions/*/; do
    n=$((n + 1))
    echo "-- session $(basename "$d")"
    python3 -I "$here/tests/check_session.py" "$d" >/dev/null && echo "   session ok" || { echo "   SESSION CHECK FAILED"; fail=1; }
    python3 -I "$here/tests/check_ports.py" "$d" $([ $n = 1 ] && echo named || echo attached) || fail=1
done
[ $n = 2 ] || { echo "expected 2 sessions, got $n"; fail=1; }
echo "screenshots: $out/ports-run.png $out/ports-attached.png"
[ $fail = 0 ] && echo "ALL OK" || echo "FAILED"
