#!/bin/sh
# Tick finds a program that uses an interface card's driver by itself ("Interface card" ticked only).
# Wine has no vendor driver, so fakecard.exe uses \\.\NUL and TICK_TEST_CARD_NAME=Null makes the finder
# count Wine's \Device\Null as a card (test only; real Windows: tests/vm-card-xp.cmd with VBoxGuest).
# For fakecard.exe and fakecard64.exe:
#   (1) the program is already running with its device open, then Tick starts recording -> listens to it
#   (2) Tick is recording first, the program is started afterwards -> listens to it within ~1 s
# Each session must hold calls on the handle the finder named (dev-null) and on the second handle the
# program opens while Tick listens (dev-nul).
#   tests/wine-test-card.sh [WINVER] [SCRATCH]
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-win7}
S=${2:-/tmp/tick-wine-card}
WINE=${WINE:-$HOME/opt/wine-11.20-amd64-wow64/bin/wine}
WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX="$S/pfx" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" TICK_TEST_CARD_NAME=Null
mkdir -p "$S"
if [ ! -f "$WINEPREFIX/drive_c/windows/syswow64/kernel32.dll" ]; then
    (unset DISPLAY; timeout 300 "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w) || true
fi
"$WINE" cmd /c ver >/dev/null 2>&1 || { echo "WINE CANNOT RUN (prefix $WINEPREFIX): test not run"; exit 3; }
"$WINE" reg add 'HKCU\Software\Wine' /v Version /d "$ver" /f >/dev/null 2>&1
"$WINESERVER" -k 2>/dev/null || true
t="$WINEPREFIX/drive_c/tickc"
rm -rf "$t"; mkdir -p "$t"
for f in Tick.exe tickctl.exe fakecard.exe fakecard64.exe; do cp "$here/build/$f" "$t/"; done
printf '[tick]\r\nfind_serial=0\r\nfind_usb=0\r\nfind_net=0\r\nfind_card=1\r\n' > "$t/Tick.ini"
out="$S/$ver"; rm -rf "$out"; mkdir -p "$out"

cat > "$S/run.sh" <<EOS
cd "$t"
W="$WINE"
ctl() { "\$W" tickctl.exe "\$@" 2>/dev/null | tr -d '\r'; }
waittick() { i=0; while [ \$i -lt 60 ] && ! "\$W" tickctl.exe status >/dev/null 2>&1; do sleep 0.5; i=\$((i + 1)); done; }
for v in fakecard.exe fakecard64.exe; do
    echo "== \$v: (1) program first, then Tick records"
    "\$W" \$v nul 30 &
    sleep 4
    "\$W" Tick.exe &
    sleep 3; waittick
    ctl find card
    ctl start
    sleep 14
    ctl status
    ctl stop; sleep 1
    ctl close
    sleep 2
    "\$W" cmd /c taskkill /im \$v >/dev/null 2>&1 || true
    sleep 3
    echo "== \$v: (2) Tick records, then the program starts"
    "\$W" Tick.exe &
    sleep 3; waittick
    ctl find card
    ctl start
    sleep 3
    ctl status
    "\$W" \$v nul 15 &
    sleep 14
    ctl status
    sleep 3
    echo "-- after the program ended:"
    ctl status
    ctl stop; sleep 1
    ctl close
    sleep 3
done
"$WINESERVER" -k
EOS
timeout 600 xvfb-run -a -s "-screen 0 1024x768x24" sh "$S/run.sh" > "$out/run.log" 2>&1 || true
cat "$out/run.log"
fail=0; n=0
for d in "$t"/TickSessions/*/; do
    n=$((n + 1))
    echo "-- session $(basename "$d")"
    python3 -I "$here/tests/check_session.py" "$d" >/dev/null && echo "   session ok" || { echo "   SESSION CHECK FAILED"; fail=1; }
    grep -E 'Finder:|Tick found|Listening to running|was opened by the program|ended' "$d/events.jsonl" | cut -c1-220 || true
    named=$(grep -c '"src":"dev-null"' "$d/events.jsonl" || true)
    second=$(grep -c '"src":"dev-nul"' "$d/events.jsonl" || true)
    calls=$(grep '"src":"dev-null"' "$d/events.jsonl" | grep -c '"call":"DeviceIoControl"' || true)
    writes=$(grep '"src":"dev-null"' "$d/events.jsonl" | grep -c '"dir":"out"' || true)
    echo "   finder's handle: $named events ($calls DeviceIoControl, $writes writes); second handle: $second events"
    grep '"src":"dev-null"' "$d/events.jsonl" | grep '"dir":"out"' | head -1 | cut -c1-200
    [ "$calls" -gt 0 ] && [ "$writes" -gt 0 ] || { echo "   NO CARD CALLS RECORDED ON THE FINDER'S HANDLE"; fail=1; }
    [ "$second" -gt 0 ] || { echo "   NO CALLS ON THE SECOND HANDLE"; fail=1; }
done
[ $n = 4 ] || { echo "expected 4 sessions, got $n"; fail=1; }
[ $fail = 0 ] && echo "ALL OK" || echo "FAILED"
