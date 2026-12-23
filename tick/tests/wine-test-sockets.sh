#!/bin/sh
# Sockets the way .NET uses them (tests/fakesocket.c), 32 and 64 bit: every byte recorded once?
#   tests/wine-test-sockets.sh [TICK_EXE] [SCRATCH]
set -e
here=$(cd "$(dirname "$0")/.." && pwd); tick=${1:-$here/build/Tick.exe}; S=${2:-/tmp/tick-wine-sockets}
WINE=${WINE:-$HOME/opt/wine-11.20-amd64-wow64/bin/wine}; WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX="$S/pfx" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" WINE WINESERVER
mkdir -p "$S"
[ -f "$WINEPREFIX/drive_c/windows/syswow64/kernel32.dll" ] || (unset DISPLAY; timeout 100 "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w) || true
t="$WINEPREFIX/drive_c/sockets"; rm -rf "${t:?}" "$S/srv"; rm -rf "$S/ref"; mkdir -p "$t" "$S/srv" "$S/ref"
cp "$tick" "$t/Tick.exe"; cp "$here/build/tickctl.exe" "$here/build/fakesocket.exe" "$here/build/fakesocket64.exe" "$t/"
export t S here
cat > "$S/run.sh" <<'EOS'
cd "$t"
python3 -I "$here/tests/fake_bulk_server.py" 5811 140 "$S/srv" & srv=$!
python3 -I "$here/tests/fake_bulk_server.py" 5812 30 "$S/ref" & ref=$!
sleep 1
for p in fakesocket.exe fakesocket64.exe; do timeout 20 "$WINE" "$p" 5812 plain; done      # what the system does without Tick
kill $ref
for p in "fakesocket.exe plain" "fakesocket64.exe plain" "fakesocket.exe many" "fakesocket64.exe many" fakesocket.exe "fakesocket.exe raw" fakesocket64.exe "fakesocket64.exe raw"; do
  set -- $p
  timeout 30 "$WINE" Tick.exe /run "C:\\sockets\\$1" 5811 $2 & 
  sleep 11
  timeout 10 "$WINE" tickctl.exe status
  timeout 10 "$WINE" tickctl.exe close
  sleep 2
done
kill $srv
"$WINESERVER" -k
EOS
timeout 180 xvfb-run -a -s "-screen 0 800x600x24" sh "$S/run.sh" 2>&1 | grep -aE "^ *(Rec|Lis|[A-Za-z].*fakesocket)" | cut -c1-160 || true
n=0; fail=0
for d in "$t"/TickSessions/*/; do
    n=$((n + 1)); echo "-- $n"
    python3 -I "$here/tests/check_sockets.py" "$d" "$S/srv/$n.in" "$S/srv/$n.out" 5811 || fail=1
done
for b in 32 64; do      # an OVERLAPPED the socket ignores, or one Windows has not written yet: just as without Tick
    cmp "$t/fields-5811-$b.txt" "$t/fields-5812-$b.txt" && echo "   $b bit: the program's OVERLAPPED untouched" || fail=1
    m=$(cat "$t/many-$b.txt" 2>/dev/null || echo 0); echo "   $b bit: $m sends on their way before the receive"; [ "$m" -ge 257 ] || fail=1
done
[ $n = 8 ] && [ $fail = 0 ] && echo "ALL OK" || { echo FAILED; exit 1; }
