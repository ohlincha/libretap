#!/bin/sh
# The listener must not harm the program (tests/hooksafe.c), 32 and 64 bit.  Needs "make all tools-test".
#   tests/wine-test-hooksafe.sh [DIR_WITH_TICKHOOK_DLLS] [SCRATCH] [STARTS] ["TESTS"]
here=$(cd "$(dirname "$0")/.." && pwd); dll=${1:-$here/build}; S=${2:-/tmp/tick-wine-hooksafe}; N=${3:-200}
tests=${4:-"delay stuck list closing last exit wait"}
WINE=${WINE:-$HOME/opt/wine-11.20-amd64-wow64/bin/wine}; WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX=${WINEPREFIX:-$S/pfx} WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
unset DISPLAY
mkdir -p "$S"
[ -f "$WINEPREFIX/drive_c/windows/syswow64/kernel32.dll" ] || { timeout 100 "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w; }
bad=0
for bits in 32 64; do
    x=; [ $bits = 64 ] && x=64
    d="$S/hs$bits"; mkdir -p "$d"
    cp "$here/build/hooksafe$x.exe" "$d/hooksafe.exe"; cp "$here/build/hs$bits/hooksafe-end.dll" "$d/"
    cp "$dll/TickHook$x.dll" "$d/hook.dll"
    cd "$d" || exit 1
    for t in $tests; do
        echo "== $bits bit: $t"
        case $t in
        wait) for n in 0 1 50; do for h in - hook.dll; do echo "$h: $(timeout 60 "$WINE" hooksafe.exe $h wait $n | head -1)"; done; done ;;
        exit) k=0; f=0
              while [ $k -lt "$N" ]; do timeout 6 "$WINE" hooksafe.exe hook.dll exit >/dev/null 2>&1 || f=$((f+1)); k=$((k+1)); [ $f -ge 3 ] && break; done
              echo "$k starts and ends, $f failed"; [ $f = 0 ] || bad=1 ;;
        *)    timeout 45 "$WINE" hooksafe.exe hook.dll $t; r=$?; [ $r = 0 ] || { echo "exit code $r"; bad=1; } ;;
        esac
    done
done
"$WINESERVER" -k
[ $bad = 0 ] && echo "hooksafe: all passed" || echo "hooksafe: FAILED"
exit $bad
