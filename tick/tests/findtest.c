/* findtest.exe / findtest64.exe - runs Tick's serial-port finder (src/findscan.c) on its own and
 * prints what it finds, for checking a PC by hand (no Tick window, no listener, nothing injected):
 *   findtest [ROUNDS] [MS]      default 10 rounds, 200 ms apart
 * Per round: processes holding a serial port, handle counts, the scan's time; at the end the CPU
 * time this process used.  On 64-bit Windows use findtest64.exe (as Tick does with TickHelper64).
 * Test tool, not shipped; uses the normal C runtime. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/findscan.h"

/* findscan.c is built against rt.h; give it rt_alloc/rt_free/rt_udiv64 from the C runtime */
void *rt_alloc(u32 n) { return calloc(1, n ? n : 1); }
void rt_free(void *p) { free(p); }
u64 rt_udiv64(u64 n, u64 d, u64 *rem) { if (rem) *rem = n % d; return n / d; }

static u64 ft(FILETIME f) { return ((u64)f.dwHighDateTime << 32) | f.dwLowDateTime; }

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 10, ms = argc > 2 ? atoi(argv[2]) : 200, r, k;
    FILETIME c, e, kt, ut;
    DWORD t0 = GetTickCount();
    if (!fs_init()) { printf("findscan: not available here (Windows 9x, or the handle list cannot be read)\n"); return 1; }
    for (r = 0; r < rounds; r++) {
        fs_hit hits[16];
        fs_stats st;
        int n = fs_scan(hits, 16, &st);
        printf("round %d: %d process(es) with a serial port; %u handles, %u file handles of other "
               "processes, %u asked now, %u.%03u ms, %u stuck\n", r + 1, n, st.handles, st.files, st.queried,
               st.us / 1000, st.us % 1000, st.stuck);
        for (k = 0; k < n; k++) printf("   serial: process %u %s\n", hits[k].pid, hits[k].port[0] ? hits[k].port : "(port name unknown)");
        for (k = 0; k < (int)st.ndenied; k++) printf("   could not look into process %u (elevated?)\n", st.denied[k]);
        fflush(stdout);
        Sleep(ms);
    }
    GetProcessTimes(GetCurrentProcess(), &c, &e, &kt, &ut);
    printf("CPU used: %.1f ms kernel + %.1f ms user over %.1f s wall\n", ft(kt) / 1e4, ft(ut) / 1e4,
           (GetTickCount() - t0) / 1000.0);
    return 0;
}
