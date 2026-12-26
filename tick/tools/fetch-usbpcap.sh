#!/bin/sh
# For the release ZIP: tools/fetch-usbpcap.sh DIR puts the official USBPcap installer, its licences and the link to its source
# into DIR.  Not in the repository.  The release page gives no checksum: this one was computed from the file on
# https://github.com/desowin/usbpcap/releases/tag/1.5.4.0 (2026-12-26); the Chocolatey package page of usbpcap lists the same.
set -e
V=1.5.4.0 SHA=87a7edf9bbbcf07b5f4373d9a192a6770d2ff3add7aa1e276e82e38582ccb622
R=https://github.com/desowin/usbpcap D=${1:?folder}
F="$D/USBPcapSetup-$V.exe"
curl -fsSL -o "$F.part" "$R/releases/download/$V/USBPcapSetup-$V.exe"
echo "$SHA  $F.part" | sha256sum -c - || echo "USBPcapSetup-$V.exe: not the expected file, the SHA-256 differs" >&2
echo "$SHA  $F.part" | sha256sum -c --quiet - || { rm -f "$F.part"; exit 1; }
mv "$F.part" "$F"
for l in gpl-2.0 bsd-2clause; do curl -fsSL -o "$D/USBPcap-$l.txt" "https://raw.githubusercontent.com/desowin/usbpcap/$V/nsis/$l.txt"; done
cat > "$D/USBPcap-SOURCE.txt" <<T
USBPcap $V, unchanged. Driver: GPL-2.0 (USBPcap-gpl-2.0.txt). USBPcapCMD: BSD-2-Clause (USBPcap-bsd-2clause.txt).
Source of exactly this version: $R/releases/download/$V/usbpcap-src-incl-pdb-$V.7z
T
