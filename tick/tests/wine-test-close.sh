#!/bin/sh
# The watched program ends by itself (having sent 1 MB as its last act) and Tick is closed at once, many times:
# does Tick close every time, with everything recorded and the session finished?  32 and 64 bit in turn.
# Tick's window is the active one, as when a person closes it, and the screen is large with every screenshot a full
# one, so that nearly every close falls into a screenshot (0.9.8 waited there for itself: src/capture.c, window_title).
#   tests/wine-test-close.sh [TICK_EXE] [SCRATCH]      at most 90 s (and once ca 20 s for a new Wine prefix)
set -e
here=$(cd "$(dirname "$0")/.." && pwd); tick=${1:-$here/build/Tick.exe}; S=${2:-/tmp/tick-wine-close}
WINE=${WINE:-$HOME/opt/wine-11.20-amd64-wow64/bin/wine}; WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX="$S/pfx" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" WINE WINESERVER
mkdir -p "$S"
[ -f "$WINEPREFIX/drive_c/windows/syswow64/kernel32.dll" ] || (unset DISPLAY; timeout 100 "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w) || true
t="$WINEPREFIX/drive_c/tickc"; rm -rf "${t:?}"; mkdir -p "$t"
cp "$tick" "$t/Tick.exe"; cp "$here/build/tickctl.exe" "$here/build/fakedevices.exe" "$here/build/fakedevices64.exe" "$t/"
printf '[tick]\r\ninterval_ms=100\r\nfull_every=1\r\n' > "$t/Tick.ini"
python3 -I "$here/tests/sink.py" 5392 "$S/com-link" & sink=$!
trap 'kill $sink' EXIT; trap 'exit 1' TERM INT PIPE
export t S
cat > "$S/run.sh" <<'EOS'
cd "$t"
n=0; t0=$(date +%s)
while [ $n -lt 16 ] && [ $(($(date +%s) - t0)) -lt 60 ]; do
  n=$((n + 1)); b=; [ $((n % 2)) = 0 ] && b=64
  "$WINE" Tick.exe /run "C:\\tickc\\fakedevices$b.exe" load 5392 burst 1 &
  i=0; while [ $i -lt 200 ] && [ "$(grep -c 'load 5392' fakedevices.log 2>/dev/null)" != $n ]; do sleep 0.05; i=$((i + 1)); done
  "$WINE" tickctl.exe front
  c=$(date +%s%N)
  a=$("$WINE" tickctl.exe close | tr -d '\r' | tail -1)
  echo "close $n (${b:-32} bit): $a after $((($(date +%s%N) - c) / 1000000)) ms"
  [ "$a" = "Tick closed" ] || break            # one that hangs is enough
  wait $!
done
"$WINESERVER" -k
EOS
timeout 90 xvfb-run -a -s "-screen 0 3840x2160x24" sh "$S/run.sh" > "$S/run.log" 2>&1 || true
grep '^close' "$S/run.log" || true
n=$(grep -c '^close.*: Tick closed after' "$S/run.log" || true); bad=$(grep '^close' "$S/run.log" | grep -vc 'Tick closed after' || true)
ended=$(cat "$t"/TickSessions/*/events.jsonl | grep -c '"Tick stopped recording"' || true)
json=$(cat "$t"/TickSessions/*/session.json | grep -c '"ended"' || true)
echo "closed $n, did not close $bad; sessions finished: $ended (events), $json (session.json)"
fail=0
python3 -I "$here/tests/check_load.py" "$t/TickSessions" "$t/fakedevices.log" || fail=1
[ $n -ge 8 ] && [ $bad = 0 ] && [ $ended = $n ] && [ $json = $n ] && [ $fail = 0 ] && echo "ALL OK" || { echo FAILED; exit 1; }
