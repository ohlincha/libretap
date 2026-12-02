#!/bin/sh
# Wine test of Tick's TLS listener (Network includes it): tlsclient.exe talks TLS to a local server through an
# OpenSSL 0.9.8/1.0.x DLL, and Tick must record the plaintext (source "tls") next to the encrypted bytes
# (source "net").  Three runs: the DLL's SSL_read/SSL_write through the import table (tlsclient.exe), through
# GetProcAddress (tlsclient-dyn.exe), and the way OpenSSL built into a vendor DLL is listened to, through its
# protocol tables only (TICK_TEST_SSL=static, test setting).
# The OpenSSL DLLs are not in this repository: TICK_TEST_OPENSSL_DIR must hold ssleay32.dll and libeay32.dll
# (a build of your own, or the copy a vendor program ships; keep it private).  Needs openssl (for the test
# certificate), python3, xvfb-run.
# Usage: TICK_TEST_OPENSSL_DIR=... WINE=... tests/wine-test-tls.sh [WINVER] [SCRATCH]
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
ver=${1:-win7}
scratch=${2:-/tmp/tick-wine-test}
: "${TICK_TEST_OPENSSL_DIR:?set TICK_TEST_OPENSSL_DIR to a folder with ssleay32.dll and libeay32.dll}"
WINE=${WINE:-wine}
WINESERVER=${WINESERVER:-$(dirname "$WINE")/wineserver}
export WINEPREFIX=${WINEPREFIX:-$scratch/pfx} WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml="
mkdir -p "$scratch"
"$WINE" reg add 'HKCU\Software\Wine' /v Version /d "$ver" /f >/dev/null 2>&1
"$WINESERVER" -k 2>/dev/null || true
t="$WINEPREFIX/drive_c/tls"
rm -rf "$t"; mkdir -p "$t"
cp "$here/build/Tick.exe" "$here/build/tickctl.exe" "$here/build/tlsclient.exe" "$here/build/tlsclient-dyn.exe" "$t/"
for f in ssleay32.dll libeay32.dll; do
    src=$(find "$TICK_TEST_OPENSSL_DIR" -maxdepth 1 -iname "$f" | head -1)
    [ -n "$src" ] || { echo "no $f in $TICK_TEST_OPENSSL_DIR"; exit 2; }
    cp "$src" "$t/$f"
done
openssl req -x509 -newkey rsa:2048 -nodes -keyout "$scratch/tls-test.key" -out "$scratch/tls-test.crt" -days 2 \
    -subj "/CN=tick-tls-test" >/dev/null 2>&1
export WINE WINESERVER here scratch t
cat > "$scratch/tls-$ver.sh" <<'EOS'
cd "$t"
python3 -I "$here/tests/fake_tls_server.py" 5900 "$scratch/tls-test.crt" "$scratch/tls-test.key" 150 &
sleep 1
for run in import dynamic static; do
  prog=tlsclient.exe; [ $run = dynamic ] && prog=tlsclient-dyn.exe
  echo "== $run ($prog)"
  if [ $run = static ]; then export TICK_TEST_SSL=static; else unset TICK_TEST_SSL; fi
  "$WINE" Tick.exe /run "C:\\tls\\$prog" 5900 3 &
  sleep 10
  "$WINE" tickctl.exe close
  sleep 2
done
"$WINESERVER" -k
EOS
timeout 300 xvfb-run -a -s "-screen 0 800x600x24" sh "$scratch/tls-$ver.sh" 2>&1 | grep -vE "^[0-9a-f]{4}:|libEGL"
echo "tlsclient.log:"; cat "$t/tlsclient.log"
fail=0
n=0
for d in "$t"/TickSessions/*/; do
    n=$((n + 1))
    echo "-- $d"
    python3 -I "$here/tests/check_session.py" "$d" || { echo "CHECK FAILED"; fail=1; }
    grep -E '"src":"tls"|TLS' "$d/events.jsonl" | cut -c1-260
    python3 -I - "$d" <<'EOP' || fail=1
import json, sys
d = sys.argv[1]
ev = [json.loads(l) for l in open(d + "/events.jsonl", encoding="utf-8")]
src = json.load(open(d + "/session.json", encoding="utf-8"))["sources"]
tls = [e for e in ev if e.get("src") == "tls"]
data = [e for e in tls if e["kind"] == "data"]
out = b"".join(bytes.fromhex(e["hex"]) for e in data if e["dir"] == "out")
inn = b"".join(bytes.fromhex(e["hex"]) for e in data if e["dir"] == "in")
enc = b"".join(bytes.fromhex(e["hex"]) for e in ev if e.get("src") == "net" and e["kind"] == "data")
want_out = b"TICK-TLS-HELLO 1\nTICK-TLS-HELLO 2\nTICK-TLS-HELLO 3\n" + b"x" * 19999 + b"\n"
want_in = b"TICK-TLS-REPLY 1\nTICK-TLS-REPLY 2\nTICK-TLS-REPLY 3\nTICK-TLS-LEN 20000\n"
ok = True
def check(c, what):
    global ok
    print(("ok   " if c else "FAIL ") + what)
    ok = ok and c
check(any(s.get("id") == "tls" and s.get("kind") == "api-net" for s in src), 'source "tls" (api-net)')
check(out == want_out, "plaintext sent, in order, once (%d bytes)" % len(out))
check(inn == want_in, "plaintext received, in order, once (%d bytes)" % len(inn))
check(all(e.get("conn") == "t1" and e.get("remote") == "127.0.0.1:5900" for e in tls), "connection t1 to 127.0.0.1:5900")
check([e["kind"] for e in tls][:1] == ["open"] and tls[-1]["kind"] == "close", "open first, close last")
check(len(enc) > len(want_out) and b"TICK-TLS" not in enc, "the socket's bytes (net) recorded too, encrypted")
sys.exit(0 if ok else 1)
EOP
done
[ $n -eq 3 ] || { echo "FAIL: $n sessions, expected 3"; fail=1; }
[ "$(grep -c '^done' "$t/tlsclient.log")" -eq 3 ] || { echo "FAIL: tlsclient did not finish 3 times"; fail=1; }
[ $fail -eq 0 ] && echo "TLS TEST PASSED" || { echo "TLS TEST FAILED"; exit 1; }
