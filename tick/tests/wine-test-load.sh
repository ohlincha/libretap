#!/bin/sh
# Nothing lost: 1 MB bursts and a steady 1 MB/s through a socket and a serial port, recorded by Tick with a
# "USB stick" whose every flush takes SLOW ms (a test build of Tick: -DTICK_TEST_SLOW_FLUSH).
#   tests/wine-test-load.sh TICK_EXE [SCRATCH] [--loss-ok]      build it with: make slow-stick
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
exe=$(realpath "$1"); scratch=${2:-/tmp/tick-wine-load}; opt=$3
WINE=${WINE:-wine}; WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX=${WINEPREFIX:-$scratch/pfx} WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml="
mkdir -p "$scratch"
[ -d "$WINEPREFIX/drive_c/windows/syswow64" ] || (unset DISPLAY; "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w)
"$WINE" reg add 'HKLM\Software\Wine\Ports' /v COM1 /d "$scratch/com1-link" /f >/dev/null 2>&1
"$WINESERVER" -k 2>/dev/null || true
port=5391
python3 -I "$here/tests/sink.py" $port "$scratch/com1-link" & sink=$!
trap 'kill $sink' EXIT; trap 'exit 1' TERM INT
rc=0
for bits in ${BITS:-32 64}; do for where in $port COM1; do for kind in burst steady; do
    t="$WINEPREFIX/drive_c/tick-load"
    rm -rf "${t:?}"; mkdir -p "$t"
    cp "$exe" "$t/Tick.exe"; cp "$here/build/tickctl.exe" "$here/build/fakedevices${bits#32}.exe" "$t/"
    cat > "$scratch/load.sh" <<EOF
cd "$t"
"$WINE" Tick.exe /run "C:\\tick-load\\fakedevices${bits#32}.exe" load $where $kind 15 &
sleep 12
import -window root "$scratch/load-$bits-$where-$kind.png" || true
sleep 22
"$WINE" tickctl.exe close
sleep 1
"$WINESERVER" -w
EOF
    timeout 90 xvfb-run -a sh "$scratch/load.sh" >/dev/null 2>&1 || true
    printf '%s-bit %s %s: ' "$bits" "$([ $where = COM1 ] && echo serial || echo socket)" $kind
    python3 -I "$here/tests/check_load.py" "$t/TickSessions" "$t/fakedevices.log" $opt || rc=1
    sed 's/.*in the/   program: in the/' "$t/fakedevices.log"
done; done; done
exit $rc
