#!/bin/sh
# A program that an older Tick (0.7.0) listened to keeps that Tick's hook until it ends. The new Tick must
# still record it (on an instrument PC, Tick 0.8.1 recorded nothing from an NTVDM that Tick 0.7.0 had hooked
# the day before). Sequence, one program run: Tick 0.7.0 records 8 s and closes; the new Tick records 8 s.
# The new session must hold serial data in both directions (the old one is only reported: 0.9.6 can hang by itself on Stop).
#   tests/wine-test-oldhook.sh OLD_TICK_EXE [WINVER] [SCRATCH]
# OLD_TICK_EXE: Tick.exe from Tick-0.7.0-Windows.zip (LibreTap v0.1.7 release).
# Needs: make all tools-test; Wine (WINE=..., default ~/opt/wine-11.20-amd64-wow64/bin/wine), xvfb-run, python3.
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
old=${1:?usage: $0 OLD_TICK_EXE [WINVER] [SCRATCH]}
ver=${2:-winxp}
S=${3:-/tmp/tick-wine-oldhook}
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
c="$WINEPREFIX/drive_c"
rm -rf "$c/tickold" "$c/ticknew"; mkdir -p "$c/tickold" "$c/ticknew"
cp "$old" "$c/tickold/Tick.exe"
cp "$here/build/Tick.exe" "$c/ticknew/"
for d in tickold ticknew; do
    cp "$here/build/tickctl.exe" "$here/build/fakewinvendor.exe" "$c/$d/"
    printf '[tick]\r\nfind_serial=1\r\nfind_usb=0\r\nfind_net=0\r\n' > "$c/$d/Tick.ini"
done
out="$S/$ver"; rm -rf "$out"; mkdir -p "$out"
python3 -I "$here/tests/fake_instrument.py" "$S/com1-link" 600 > "$out/instrument.log" 2>&1 &
inst=$!
cat > "$S/run.sh" <<EOS
W="$WINE"
ctl() { timeout 15 "\$W" tickctl.exe "\$@" 2>/dev/null | tr -d '\r'; }
waittick() { i=0; while [ \$i -lt 60 ] && ! timeout 15 "\$W" tickctl.exe status >/dev/null 2>&1; do sleep 0.5; i=\$((i + 1)); done; }
cd "$c/tickold"
"\$W" fakewinvendor.exe COM1 plain &
sleep 5
for d in tickold ticknew; do
  cd "$c/\$d"
  echo "== \$d"
  "\$W" Tick.exe &
  sleep 3; waittick
  ctl find serial
  ctl start
  sleep 8
  ctl status
  if timeout 15 "\$W" tickctl.exe stop >/dev/null 2>&1; then sleep 1; ctl close
  else   # Tick 0.9.6 can hang by itself here (no newer Tick has run yet): end that one process
    echo "STOP HANGS in \$d"
    p=\$(timeout 20 "\$W" winedbg --command "info proc" 2>/dev/null | grep -a "'Tick.exe'" | awk '{print \$1; exit}')
    [ -n "\$p" ] && timeout 15 "\$W" cmd /c taskkill /f /pid \$((0x\$p)) >/dev/null 2>&1
  fi
  sleep 3
done
"\$W" cmd /c taskkill /im fakewinvendor.exe >/dev/null 2>&1 || true
"$WINESERVER" -k
EOS
timeout ${LIMIT:-240} xvfb-run -a -s "-screen 0 1024x768x24" sh "$S/run.sh" > "$out/run.log" 2>&1 || true
kill $inst 2>/dev/null || true
cat "$out/run.log"
fail=0
for d in tickold ticknew; do
    s=$(ls -d "$c/$d"/TickSessions/*/ 2>/dev/null | head -1)
    echo "-- $d: ${s:-no session}"
    [ -n "$s" ] || { fail=1; continue; }
    grep -E '"status"|"error"' "$s/events.jsonl" | cut -c1-220 || true
    nin=$(grep -c '"dir":"in"' "$s/events.jsonl" || true)
    nout=$(grep -c '"dir":"out"' "$s/events.jsonl" || true)
    echo "   data: $nout written, $nin read"
    [ "$nin" -gt 0 ] && [ "$nout" -gt 0 ] || { echo "   NO SERIAL DATA RECORDED"; [ $d = tickold ] || fail=1; }
done
grep -q "STOP HANGS in ticknew" "$out/run.log" && fail=1
[ $fail = 0 ] && echo "ALL OK" || echo "FAILED"
[ $fail = 0 ]
