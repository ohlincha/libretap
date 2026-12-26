#!/bin/sh
# USB with a stand-in USBPcapCMD.exe under Wine: tests/wine-test-usb.sh SCRATCH ["PARTS"] ; needs "make tools-test usb-test", xvfb-run
# USBTEST_EXE: another Tick-usbtest.exe, to see what an older one does
here=$(cd "$(dirname "$0")/.." && pwd); S=${1:?scratch folder}
parts=${2:-"base offer swap stop end full"}; part() { case " $parts " in *" $1 "*) return 0;; esac; return 1; }
if [ -z "$TICK_XVFB" ]; then TICK_XVFB=1 exec xvfb-run -a sh "$0" "$S" "$parts"; fi
export TICK_XVFB
WINE=${WINE:-$HOME/opt/wine-11.20-amd64-wow64/bin/wine}; WINESERVER=$(dirname "$WINE")/wineserver
export WINEPREFIX=${WINEPREFIX:-$S/pfx} WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
[ -d "$WINEPREFIX/drive_c/windows/syswow64" ] || { "$WINE" wineboot -i >/dev/null 2>&1; "$WINESERVER" -w; }
D="$S/usb"; rm -rf "${S:?}/usb"; mkdir -p "$D"; cd "$D" || exit 1
cp "${USBTEST_EXE:-$here/build/Tick-usbtest.exe}" Tick-usbtest.exe; cp "$here/build/tickctl.exe" .; cp "$here/build/fakeusbpcapcmd.exe" USBPcapCMD.exe
printf '[tick]\nfind_usb=1\nfind_serial=0\n' > Tick.ini
bad=0; ok() { echo "ok: $1"; }; no() { echo "FAILED: $1"; bad=1; }
U='HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\USBPcap'; V='HKLM\System\CurrentControlSet\Services\USBPcap'
ctl() { timeout 30 "$WINE" tickctl.exe "$@" 2>/dev/null | tr -d '\r'; }
start() { timeout 140 "$WINE" Tick-usbtest.exe & TP=$!; sleep 3; }
tree() { { echo "1 1 1d6b 2 9 0 0 USB"; echo "1 3 1111 1 3 1 1 USB"; echo "1 4 2222 1 3 0 0 HID_DEVICE_SYSTEM_MOUSE"
           echo "1 5 3333 1 8 6 50 USB"; echo "1 6 4444 1 ff 0 0 USB HID_DEVICE_SYSTEM_KEYBOARD"; [ -z "$1" ] || echo "1 $1 1234 5678 ff 0 0 USB"; } > usbtree.txt; }
last() { ls -d "$D"/TickSessions/2* | tail -1; }
tree 7
if part base; then
"$WINE" reg delete "$V" /f >/dev/null 2>&1; "$WINE" reg delete "$U" /f >/dev/null 2>&1
start; (ctl start >/dev/null &) ; sleep 2; ctl answer yes; sleep 1; ctl answer ok
[ -d TickSessions ] && no "driver missing: something was recorded" || ok "driver missing: asked, nothing recorded"
else start; fi
"$WINE" reg add "$V" /f >/dev/null 2>&1; "$WINE" reg add "$U" /v UninstallString /d "\"$("$WINE" winepath -w "$D/Uninstall.exe" 2>/dev/null | tr -d '\r')\"" /f >/dev/null 2>&1
if part base; then
(ctl start >/dev/null &); ctl usb 1234:5678 > list.txt; cat list.txt
[ "$(wc -l < list.txt)" = 1 ] && ok "only the instrument in the list" || no "list"
sleep 4; ctl status | grep -a USB; tree; sleep 2; ctl status | grep -a unplugged && ok "unplugged is said" || no "unplugged"
tree 9; sleep 3; ctl stop >/dev/null; sleep 1
python3 -I "$here/tests/check_usb.py" "$(last)" 40 end && ok "recorded, unplugged, back at another address" || no "recording"

fi
# --- which devices are offered: configuration descriptors, HID parts
hexs() { python3 -I - "$1" <<'EOP'
import struct, sys
def itf(n, c, s=0, p=0): return bytes([9, 4, n, 0, 0, c, s, p, 0])
def cfg(body, n, total=None): return (bytes([9, 2]) + struct.pack("<H", total or 9 + len(body)) + bytes([n, 1, 0, 0x80, 50]) + body).hex()
pad = b"\x40\x24" + bytes(62)
print({"long": cfg(itf(0, 255) + pad * 8 + itf(1, 3, 1, 1), 2), "ok": cfg(itf(0, 255) + pad * 8 + itf(1, 10), 2), "cut": cfg(itf(0, 255), 1, 600),
       "kbd": cfg(itf(0, 3, 1, 1), 1), "count": cfg(itf(0, 255), 2), "hid": cfg(itf(0, 3), 1), "two": cfg(itf(0, 3) + itf(1, 3), 2)}[sys.argv[1]])
EOP
}
V1="HID_DEVICE_UP:FF00_U:0001"
if part offer; then
{ echo "1 8 1020 1 ff 0 0 USB"; echo "1 a 1010 1 ff 0 0 USB CFG=$(hexs long)"; echo "1 b 1011 1 ff 0 0 USB CFG=$(hexs ok)"; echo "1 c 1012 1 ff 0 0 USB CFG=$(hexs cut)"
  echo "1 d 1013 1 ff 0 0 USB CFG=$(hexs ok) CFG=$(hexs kbd)"; echo "1 e 1014 1 ff 0 0 USB CFG=$(hexs count)"
  echo "1 f 1015 1 0 0 0 USB CFG=$(hexs hid) $V1"; echo "1 10 1016 1 0 0 0 USB CFG=$(hexs two) $V1"
  echo "1 11 1017 1 3 0 0 USB"; echo "1 12 1018 1 3 0 0 USB $V1"; echo "1 13 1019 1 0 0 0 USB CFG=$(hexs hid) HID_DEVICE_UP:0001_U:0006"; } > usbtree.txt
(ctl start >/dev/null &); ctl usb 1018:0001 > list.txt; sleep 2; ctl stop >/dev/null; sleep 1; cat list.txt
offered() { grep -q -i "$1:0001" list.txt; }
offered 1011 && offered 1015 && offered 1018 && ok "offered: a long descriptor, plain HID instruments (usage page FF00)" || no "an honest instrument is not offered"
offered 1010 && no "keyboard after byte 388 offered" || ok "keyboard after byte 388 of the descriptor refused"
offered 1012 && no "cut descriptor offered" || ok "cut descriptor refused"
offered 1013 && no "keyboard in the second configuration offered" || ok "keyboard in the second configuration refused"
offered 1014 && no "inconsistent descriptor offered" || ok "inconsistent descriptor refused"
offered 1017 || offered 1016 && no "HID without all its parts offered" || ok "HID without all its parts refused"
offered 1019 && no "HID keyboard offered" || ok "HID keyboard refused"
offered 1020 && no "device without a name of its own offered" || ok "a line without a name is left out, not named after the next"

fi
# --- a keyboard gets the instrument's address
kbd() { echo "1 1 1d6b 2 9 0 0 USB"; echo "1 $1 1111 1 3 1 1 USB"; }
rec() { (ctl start >/dev/null &); ctl usb 1234 >/dev/null; sleep "$1"; }
nokeys() { python3 -I "$here/tests/check_usb.py" "$(last)" "$1" end && ok "$2" || no "$2"; }
if part swap; then
tree 7; rec 4; kbd 7 > usbtree.new; touch swap; sleep 2; tree 9; sleep 3; ctl stop >/dev/null; sleep 1
nokeys 40 "keyboard at the instrument's address: no keystroke in the file, goes on when the instrument is back"
tree 7; rec 4; touch swapdesc; sleep 3; ctl stop >/dev/null; sleep 1
nokeys 40 "keystrokes before the keyboard's descriptor, the hub's list still old: not in the file"
tree 7; rec 4; kbd 7 > usbtree.new; touch swap; while [ -e swap ]; do :; done; ctl stop >/dev/null; sleep 1
nokeys 20 "keyboard just before Stop: not in the file"
tree 7; rec 3; tree; sleep 2; echo "1 9 1234 5678 ff 0 0 USB" > usbtree.txt; sleep 0.4; echo "1 9 1234 5678 ff 0 0 USB HID_DEVICE_SYSTEM_KEYBOARD" > usbtree.txt; sleep 3
ctl stop >/dev/null; sleep 1
python3 -I "$here/tests/check_usb.py" "$(last)" 10 end | tee out.txt; grep -q "addresses \[7\]" out.txt && ok "parts that come later: nothing recorded before they are known" || no "parts that come later"

fi
# --- Stop, errors
if part stop; then
tree 7; rec 3; touch burst; sleep 1; ctl stop >/dev/null; sleep 5
nokeys 20000 "Stop: all that is in the pipe is in the file"
tree 7; touch garbage; rec 9; ctl status | grep -a "not recorded any more" && ok "no pcap: given up after some tries" || no "no pcap: tried for ever"
ctl stop >/dev/null; rm -f garbage; sleep 1
fi

if part end; then
tree 7; touch silent; (ctl start >/dev/null &); ctl usb 1234 >/dev/null; sleep 17
ctl status | grep -a "Nothing from this device" && ok "no transfers is said" || no "no transfers"
ctl stop >/dev/null; rm -f silent; sleep 1; (ctl start >/dev/null &); ctl usb 1234 >/dev/null; sleep 3
"$WINE" taskkill /f /pid "$("$WINE" tasklist 2>/dev/null | tr -d '\r' | sort -k2n | awk '/Tick-usbtest/{print $2}' | head -1)" >/dev/null 2>&1; sleep 2
"$WINE" tasklist 2>/dev/null | grep -a -i -E 'usbpcapcmd|Tick-usbtest' && no "still running after the crash" || ok "all ended with Tick"
python3 -I "$here/tests/check_usb.py" "$(last)" 10 && ok "file readable after the crash" || no "file after the crash"
fi
"$WINESERVER" -k

# --- a full disk: a small one of our own (a private mount; needs unprivileged user namespaces)
cat > full.sh <<'EOP'
mount -t tmpfs -o size=12m none "$D/small" || exit 77
cp Tick-usbtest.exe tickctl.exe USBPcapCMD.exe Tick.ini usbtree.txt small/; cd small || exit 77
timeout 60 "$WINE" Tick-usbtest.exe & sleep 4
(timeout 30 "$WINE" tickctl.exe start >/dev/null 2>&1 &); timeout 30 "$WINE" tickctl.exe usb 1234 >/dev/null 2>&1; sleep 3
dd if=/dev/zero of=fill bs=4k 2>/dev/null; sleep 4
timeout 30 "$WINE" tickctl.exe status 2>/dev/null | tr -d '\r' > ../full.txt; sleep 1
timeout 30 "$WINE" tickctl.exe status 2>/dev/null | tr -d '\r' >> ../full.txt
"$WINE" tasklist 2>/dev/null | grep -a -i -c usbpcapcmd > ../fullcmd.txt
cp TickSessions/2*/usb.pcap ../full.pcap
"$WINESERVER" -k
EOP
if part full; then
mkdir -p small; tree 7; export D WINE WINESERVER
if unshare -rm sh full.sh; then
    [ "$(grep -a -c "the disk is full" full.txt)" = 2 ] && [ "$(cat fullcmd.txt)" = 0 ] && ok "full disk: said, recording ended" || { grep -a USB full.txt; no "full disk"; }
    python3 -I - full.pcap <<'EOP' && ok "full disk: the file ends with a whole packet" || no "full disk: file"
import struct, sys
d = open(sys.argv[1], "rb").read(); at = 24
while at < len(d): at += 16 + struct.unpack_from("<I", d, at + 8)[0]
assert at == len(d) > 1000
EOP
else echo "not run: full disk (no private mount here)"; fi
fi
[ $bad = 0 ] && echo "usb: all passed" || echo "usb: FAILED"; exit $bad
