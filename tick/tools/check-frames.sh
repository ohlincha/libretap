#!/bin/sh
# Fail if any function in these binaries reserves a page (4096 bytes) or more of stack in one go.
# Tick is built without stack probes (no C runtime): such a frame can jump over the thread's stack
# guard page, and on real Windows the thread then dies without even an exception (Tick vanished on
# XP this way; Wine commits whole stacks, so its tests did not show it).  TickHook*.dll run on the
# vendor program's threads, so there it would take the vendor program down.
#   tools/check-frames.sh build/Tick.exe build/TickHook.dll ...      (OBJDUMP / OBJDUMP64 as for check-imports)
OBJDUMP=${OBJDUMP:-llvm-objdump}
OBJDUMP64=${OBJDUMP64:-$OBJDUMP}
status=0
for f in "$@"; do
    case "$f" in *64*) d=$OBJDUMP64 ;; *) d=$OBJDUMP ;; esac
    big=$("$d" -d "$f" | awk '/sub[lq]?[ \t]+\$0x[0-9a-f]+, *%[er]sp/ {
            match($0, /\$0x[0-9a-f]+/); v = strtonum(substr($0, RSTART + 1, RLENGTH - 1));
            if (v >= 4096) print "  " $1 " reserves " v " bytes" }')
    if [ -n "$big" ]; then echo "$f: stack frames of a page or more (move the buffers to the heap):"; echo "$big"; status=1
    else echo "$f: no stack frame of a page or more"; fi
done
exit $status
