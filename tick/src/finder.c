/* finder.c - see finder.h.  While recording, a thread looks a few times a second for a process
 * that holds a serial port open (findscan.c) and listens to it (attach_process in launch.c).
 *
 * 32-bit Windows: the scan runs here.  64-bit Windows: Tick is a 32-bit (WOW64) process and the
 * handle table it gets is unreliable (truncated values), so TickHelper64.exe (embedded, unpacked
 * into <session>\tick\) runs "find" mode and answers each "scan" request on a pipe.
 *
 * Cost: one handle-table snapshot per round; only handles not seen before are asked about.  The
 * pause between rounds is at least 200 ms and at least 20 times what the last round took, so the
 * finder never takes more than about 5 % of one processor, also on an old PC. */
#include "tick.h"
#include "finder.h"

#ifdef TICK_SCREEN_ONLY
int finder_start(int kinds) { (void)kinds; return 0; }
void finder_stop(void) {}
const char *finder_status(void) { return ""; }
#else

#include "findscan.h"
#include "syslib.h"
#include "resource.h"

#define FS_NET 8        /* a hit of the finder's own: a TCP connection to the PC's own network segment */

static CRITICAL_SECTION fcs;
static int fcs_ready;
static char status[400], status_out[400];
static volatile LONG gen;               /* the running finder's number; older threads keep quiet */
static HANDLE th_finder;

typedef struct { LONG gen; int kinds; HANDLE stop; volatile LONG refs; } finder_arg;   /* refs: thread + finder_stop */
static finder_arg *cur_arg;

static void arg_release(finder_arg *a)
{
    if (InterlockedDecrement(&a->refs) == 0) { CloseHandle(a->stop); rt_free(a); }
}

static void flock(void)
{
    if (!fcs_ready) { InitializeCriticalSection(&fcs); fcs_ready = 1; }
    EnterCriticalSection(&fcs);
}
static void funlock(void) { LeaveCriticalSection(&fcs); }

static void set_status(LONG g, const char *s)
{
    int changed = 0;
    flock();
    if (g == gen && lstrcmpA(status, s)) { copy_str(status, s, sizeof status); changed = 1; }
    funlock();
    if (changed && g_hwnd) PostMessageA(g_hwnd, WM_TICK_LISTENER, 0, 0);
}

const char *finder_status(void)
{
    flock();
    copy_str(status_out, status, sizeof status_out);
    funlock();
    return status_out;
}

/* ---------------- TickHelper64.exe "find" (64-bit Windows) ---------------- */

typedef BOOL (WINAPI *CREATEPIPE)(PHANDLE, PHANDLE, LPSECURITY_ATTRIBUTES, DWORD);
typedef BOOL (WINAPI *PEEKPIPE)(HANDLE, LPVOID, DWORD, LPDWORD, LPDWORD, LPDWORD);
typedef BOOL (WINAPI *ISWOW64)(HANDLE, PBOOL);

typedef struct {
    HANDLE proc, to, from;      /* helper process, its stdin (we write), its stdout (we read) */
    DWORD pid;
    char buf[2048];
    u32 have;
} helper64;

static void helper_close(helper64 *h)
{
    if (h->to) { CloseHandle(h->to); h->to = 0; }           /* the helper ends when its stdin closes */
    if (h->proc) {
        if (WaitForSingleObject(h->proc, 2000) != WAIT_OBJECT_0) TerminateProcess(h->proc, 1);
        CloseHandle(h->proc);
        h->proc = 0;
    }
    if (h->from) { CloseHandle(h->from); h->from = 0; }
    h->have = 0;
}

static DWORD helper_err, helper_err_told;     /* why helper_open failed: ~0 = could not write the file */

static int helper_open(helper64 *h)
{
    HMODULE k = GetModuleHandleA("kernel32.dll");
    CREATEPIPE cp = (CREATEPIPE)(void *)GetProcAddress(k, "CreatePipe");
    char exe[MAX_PATH];
    HANDLE in_r = 0, in_w = 0, out_r = 0, out_w = 0, me = GetCurrentProcess();
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    sbuf cmd;
    int ok;
    memset(h, 0, sizeof *h);
    helper_err = 0xffffffffu;
    if (!cp || !listener_extract(IDR_HELPER64, "TickHelper64.exe", exe)) return 0;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = 0;
    sa.bInheritHandle = TRUE;
    if (!cp(&in_r, &in_w, &sa, 0)) { helper_err = GetLastError(); return 0; }
    if (!cp(&out_r, &out_w, &sa, 0)) { helper_err = GetLastError(); CloseHandle(in_r); CloseHandle(in_w); return 0; }
    /* Tick's own ends must not be inherited, or the helper would never see its stdin close */
    DuplicateHandle(me, in_w, me, &h->to, 0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);
    DuplicateHandle(me, out_r, me, &h->from, 0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = out_w;
    sb_init(&cmd, 400);
    sb_putc(&cmd, '"'); sb_str(&cmd, exe); sb_str(&cmd, "\" find ");
    sb_u32(&cmd, GetCurrentProcessId());
    ok = cmd.p && h->to && h->from &&
         CreateProcessA(0, cmd.p, 0, 0, TRUE, 0x08000000 /* CREATE_NO_WINDOW */, 0, 0, &si, &pi);
    helper_err = ok ? 0 : GetLastError();
    sb_free(&cmd);
    CloseHandle(in_r);
    CloseHandle(out_w);
    if (!ok) { helper_close(h); return 0; }
    CloseHandle(pi.hThread);
    h->proc = pi.hProcess;
    h->pid = pi.dwProcessId;
    return 1;
}

static u32 num(const char **p)
{
    u32 v = 0;
    while (**p == ' ') (*p)++;
    while (**p >= '0' && **p <= '9') v = v * 10 + (u32)(*(*p)++ - '0');
    return v;
}

/* one line from the helper, waiting at most until 'deadline' (GetTickCount) or 'stop' */
static int helper_line(helper64 *h, char *line, u32 cap, DWORD deadline, HANDLE stop)
{
    PEEKPIPE peek = (PEEKPIPE)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "PeekNamedPipe");
    for (;;) {
        u32 i;
        DWORD avail = 0, r = 0;
        for (i = 0; i < h->have; i++)
            if (h->buf[i] == '\n') {
                u32 n = i < cap - 1 ? i : cap - 1;
                memcpy(line, h->buf, n);
                line[n] = 0;
                if (n && line[n - 1] == '\r') line[n - 1] = 0;
                memmove(h->buf, h->buf + i + 1, h->have - i - 1);
                h->have -= i + 1;
                return 1;
            }
        if (h->have >= sizeof h->buf - 1) h->have = 0;      /* garbage: drop it */
        if (!peek || !peek(h->from, 0, 0, 0, &avail, 0)) return 0;     /* helper gone */
        if (!avail) {
            if ((long)(GetTickCount() - deadline) > 0) return 0;
            if (WaitForSingleObject(stop, 10) == WAIT_OBJECT_0) return 0;
            continue;
        }
        if (avail > sizeof h->buf - 1 - h->have) avail = sizeof h->buf - 1 - h->have;
        if (!ReadFile(h->from, h->buf + h->have, avail, &r, 0) || !r) return 0;
        h->have += r;
    }
}

static int helper_scan(helper64 *h, u32 fskinds, fs_hit *hits, int max, fs_stats *st, HANDLE stop)
{
    char line[160], cmd[16] = "scan 0\n";
    DWORD w, deadline = GetTickCount() + 15000;
    int nh = 0;
    memset(st, 0, sizeof *st);
    cmd[5] = (char)('0' + (fskinds & 7));
    if (!WriteFile(h->to, cmd, 7, &w, 0) || w != 7) return -1;
    while (helper_line(h, line, sizeof line, deadline, stop)) {
        const char *p = line;
        int dev = !memcmp(line, "dev ", 4);
        if ((dev || !memcmp(line, "hit ", 4)) && nh < max) {
            u32 i = 0;
            p += 4;
            hits[nh].pid = num(&p);
            hits[nh].kind = dev ? FS_DEVICE : FS_SERIAL;
            hits[nh].handle = dev ? num(&p) : 0;
            while (*p == ' ') p++;
            if (!(p[0] == '-' && !p[1])) for (; *p && i + 1 < sizeof hits[nh].port; p++) hits[nh].port[i++] = *p;
            hits[nh].port[i] = 0;
            nh++;
        } else if (!memcmp(line, "denied ", 7)) {
            p += 7;
            if (st->ndenied < 8) st->denied[st->ndenied++] = num(&p);
        } else if (!memcmp(line, "done ", 5)) {
            p += 5;
            st->handles = num(&p);
            st->files = num(&p);
            st->queried = num(&p);
            st->us = num(&p);
            st->stuck = num(&p);
            return nh;
        } else if (!lstrcmpA(line, "fail")) return -1;
    }
    return -2;                  /* no answer: helper stuck or gone */
}

/* ---------------- the finder thread ---------------- */

typedef struct { u32 pid; u32 fails; DWORD next; } backoff;

static void port_words(sbuf *b, const fs_hit *h)
{
    if (h->kind == FS_NET) { sb_str(b, ", talking TCP to "); sb_str(b, h->port); }
    else if (h->kind == FS_DEVICE) { sb_str(b, " on device "); sb_str(b, h->port); }
    else if (h->port[0]) { sb_str(b, " on "); sb_str(b, h->port); }
    else sb_str(b, " on a serial port");
}

/* what the finder waits for, in the operator's words */
static void waiting_words(sbuf *b, int kinds)
{
    if (!(kinds & (FIND_SERIAL | FIND_CARD))) {
        sb_str(b, "Waiting for a program to talk to an instrument on the network...");
        return;
    }
    sb_str(b, "Waiting for a program to open ");
    if ((kinds & FIND_SERIAL) && (kinds & FIND_CARD)) sb_str(b, "a serial port or an interface card");
    else if (kinds & FIND_CARD) sb_str(b, "an interface card");
    else sb_str(b, "a serial port");
    sb_str(b, (kinds & FIND_NET) ? " or to talk to an instrument on the network..." : "...");
}

/* a DOS vendor program: Windows runs it inside NTVDM.EXE, which does its port I/O */
static void dos_words(sbuf *b, const char *name)
{
    if (!lstrcmpiA(name, "ntvdm.exe"))
        sb_str(b, "\r\nThis is a DOS program running under NTVDM; NTVDM does its port I/O and that is what is recorded.");
}

static void pid_name(u32 pid, char *name)
{
    process_name(pid, name);
    if (!name[0]) {
        sbuf b;
        sb_init(&b, 32);
        sb_str(&b, "process ");
        sb_u32(&b, pid);
        copy_str(name, b.p ? b.p : "?", MAX_PATH);
        sb_free(&b);
    }
}

/* Windows' own processes in the user's session that nobody may open (not a vendor program) */
static int system_process(const char *n)
{
    static const char *sys[] = {"csrss.exe", "winlogon.exe", "dwm.exe", "fontdrvhost.exe", "logonui.exe",
                                "wininit.exe", "smss.exe", "services.exe", "lsass.exe", "audiodg.exe",
                                "consent.exe", "MsMpEng.exe", "NisSrv.exe", "SecurityHealthService.exe",
                                "Memory Compression", "Registry", "System", "TickHelper64.exe"};
    u32 i;
    for (i = 0; i < sizeof sys / sizeof sys[0]; i++) if (!lstrcmpiA(n, sys[i])) return 1;
    return 0;
}

/* security software: its scanners hold a device of their own driver (F-Secure's \Device\FSGK0 looked like an
 * interface card on an instrument PC, 2026-12-08) and sit in every file access; hooking them slowed the whole PC and
 * kept the vendor program from working.  Tick never listens to them. */
static int security_process(const char *n)
{
    static const char *av[] = {
        /* F-Secure */ "fsgk32.exe", "fssm32.exe", "fsorsp.exe", "fsdfwd.exe", "fshoster32.exe", "fshoster64.exe",
        "fsma32.exe", "fsav32.exe", "fsaua.exe", "fsm32.exe", "fch32.exe", "fsaw.exe", "fsguiexe.exe", "fsorsp64.exe",
        /* Microsoft */ "MsMpEng.exe", "NisSrv.exe", "MpCmdRun.exe", "msseces.exe",
        /* Kaspersky */ "avp.exe", "avpui.exe", "klnagent.exe",
        /* Avira */ "avgnt.exe", "avguard.exe", "avshadow.exe",
        /* AVG / Avast */ "avgsvc.exe", "avgui.exe", "avgnsx.exe", "avgemc.exe", "avastsvc.exe", "avastui.exe",
        "ashServ.exe", "afwServ.exe", "aswidsagent.exe",
        /* McAfee */ "mcshield.exe", "mfevtps.exe", "mfemms.exe", "mcafeefire.exe", "masvc.exe", "vstskmgr.exe",
        /* ESET */ "ekrn.exe", "egui.exe", "nod32krn.exe",
        /* Sophos */ "savservice.exe", "sophosfs.exe", "sophoshealth.exe", "swi_service.exe", "almon.exe",
        /* Bitdefender */ "bdagent.exe", "vsserv.exe", "bdservicehost.exe",
        /* Symantec / Norton */ "ccSvcHst.exe", "rtvscan.exe", "smc.exe", "smcgui.exe", "navapsvc.exe",
        /* Trend Micro */ "pccntmon.exe", "tmlisten.exe", "ntrtscan.exe", "tmbmsrv.exe", "coreserviceshell.exe",
        /* Panda, G Data, Comodo, Malwarebytes, Webroot */ "psanhost.exe", "avkservice.exe", "avkwctl.exe",
        "cmdagent.exe", "cis.exe", "mbam.exe", "mbamservice.exe", "mbamtray.exe", "wrsa.exe"};
    u32 i;
    for (i = 0; i < sizeof av / sizeof av[0]; i++) if (!lstrcmpiA(n, av[i])) return 1;
    return 0;
}

static void extra_kinds(sbuf *b, int kinds)
{
    if (kinds & FIND_USB) sb_str(b, "\r\nUSB: Tick does not find the program automatically; use Settings, \"Start a program\".");
}

typedef struct { DWORD pid; int found; } winq;

static BOOL CALLBACK window_of(HWND w, LPARAM l)
{
    winq *q = (winq *)l;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == q->pid && IsWindowVisible(w)) { q->found = 1; return FALSE; }
    return TRUE;
}

/* 1: the process shows a window on the desktop */
static int has_window(DWORD pid)
{
    winq q;
    q.pid = pid;
    q.found = 0;
    EnumWindows(window_of, (LPARAM)&q);
    return q.found;
}

static u32 fs_kinds_of(int kinds)
{
    return ((kinds & FIND_SERIAL) ? FS_SERIAL : 0) | ((kinds & FIND_CARD) ? FS_DEVICE : 0);
}

/* ---- Network: a program talking TCP to a device on the PC's own network segment ----
 * An instrument on a network cable sits on the same segment as one of the PC's own addresses (e.g. 10.10.0.1
 * next to the PC's 10.10.0.2; a bench on a direct link); servers, mail and updates are reached through a router.
 * So a TCP connection whose far end is on-link (same subnet as a local IPv4 address, not 127.x) marks the
 * vendor program.  Windows' table of TCP connections with their process (XP and later) is read every 20 ms:
 * vendor programs often open a connection per request and close it within milliseconds. */
typedef DWORD (WINAPI *GETXTCP)(PVOID, PDWORD, BOOL, ULONG, int, ULONG);
typedef DWORD (WINAPI *ALLOCXTCP)(PVOID *, BOOL, HANDLE, DWORD, DWORD);
typedef DWORD (WINAPI *GETIPADDR)(PVOID, PULONG, BOOL);

typedef struct { u32 addr[8], mask[8]; int n; DWORD when; } onlink_nets;

static void read_onlink(onlink_nets *o)
{
    HMODULE ip = GetModuleHandleA("iphlpapi.dll");
    GETIPADDR ga;
    ULONG sz = 0;
    DWORD *t;
    u32 i;
    o->n = 0;
    o->when = GetTickCount();
    if (!ip) ip = sys_library("iphlpapi.dll");
    if (!ip || !(ga = (GETIPADDR)(void *)GetProcAddress(ip, "GetIpAddrTable"))) return;
    if (ga(0, &sz, FALSE) != 122 || !sz) return;
    sz += 512;
    if (!(t = rt_alloc(sz))) return;
    if (!ga(t, &sz, FALSE))
        for (i = 0; i < t[0] && o->n < 8; i++) {
            DWORD *r = t + 1 + i * 6;               /* addr, index, mask, bcast, reasm size, type */
            u8 *a = (u8 *)&r[0];
            if (!r[0] || a[0] == 127 || !r[2] || r[2] == 0xffffffffu) continue;
            o->addr[o->n] = r[0];
            o->mask[o->n] = r[2];
            o->n++;
        }
    rt_free(t);
}

static int on_link(const onlink_nets *o, u32 remote)
{
    int i;
    if (((u8 *)&remote)[0] == 127 || !remote) return 0;
    for (i = 0; i < o->n; i++)
        if ((remote & o->mask[i]) == (o->addr[i] & o->mask[i]) && remote != o->addr[i]) return 1;
    return 0;
}

static void *tcp_table(void)
{
    HMODULE ip = GetModuleHandleA("iphlpapi.dll");
    GETXTCP gt;
    DWORD sz = 0;
    int i;
    if (!ip) ip = sys_library("iphlpapi.dll");
    if (!ip || !(gt = (GETXTCP)(void *)GetProcAddress(ip, "GetExtendedTcpTable"))) return 0;
    for (i = 0; i < 4; i++) {
        void *t;
        DWORD r = gt(0, &sz, FALSE, 2 /* AF_INET */, 5 /* TCP_TABLE_OWNER_PID_ALL */, 0);
        if (r != 122 && r != 0) return 0;
        sz += 2048;
        if (!(t = rt_alloc(sz))) return 0;
        if (!gt(t, &sz, FALSE, 2, 5, 0)) return t;
        rt_free(t);
    }
    return 0;
}

/* adds hits (FS_NET, port "10.10.0.1:8443") for on-link TCP connections; returns the new count */
static int net_scan(onlink_nets *o, fs_hit *hits, int nh, int max)
{
    DWORD *t;
    u32 i;
    int fromstack = 0;
    if (!o->n || GetTickCount() - o->when > 10000) read_onlink(o);
    if (!o->n) return nh;
    t = tcp_table();
    if (!t) {                                   /* Windows XP before SP2 */
        HMODULE ip = GetModuleHandleA("iphlpapi.dll");
        ALLOCXTCP at = ip ? (ALLOCXTCP)(void *)GetProcAddress(ip, "AllocateAndGetTcpExTableFromStack") : 0;
        if (!at || at((PVOID *)&t, FALSE, GetProcessHeap(), 0, 2) || !t) return nh;
        fromstack = 1;
    }
    for (i = 0; i < t[0] && nh < max; i++) {
        DWORD *r = t + 1 + i * 6;               /* state, local addr, local port, remote addr, remote port, pid */
        int k, dup = 0;
        if (r[0] == 2 /* listening */ || r[0] == 1 || r[0] == 12 || !r[5] || !on_link(o, r[3])) continue;
        for (k = 0; k < nh; k++) if (hits[k].kind == FS_NET && hits[k].pid == r[5]) dup = 1;
        if (dup) continue;
        {
            sbuf b;
            u8 *a = (u8 *)&r[3];
            u32 port = ((r[4] & 0xff) << 8) | ((r[4] >> 8) & 0xff);
            sb_init(&b, 32);
            sb_u32(&b, a[0]); sb_putc(&b, '.'); sb_u32(&b, a[1]); sb_putc(&b, '.');
            sb_u32(&b, a[2]); sb_putc(&b, '.'); sb_u32(&b, a[3]); sb_putc(&b, ':'); sb_u32(&b, port);
            memset(&hits[nh], 0, sizeof hits[nh]);
            hits[nh].pid = r[5];
            hits[nh].kind = FS_NET;
            copy_str(hits[nh].port, b.p ? b.p : "", sizeof hits[nh].port);
            sb_free(&b);
            nh++;
        }
    }
    if (fromstack) HeapFree(GetProcessHeap(), 0, t);
    else rt_free(t);
    return nh;
}

/* the finder thread's tables (about 13 kB) live on the heap: Tick is built without stack probes, and a
 * frame larger than a page jumps over the stack's guard page; on real Windows the thread then dies
 * without even an error report (seen on XP; Wine commits the whole stack, so its tests passed) */
typedef struct {
    helper64 hp;
    backoff back[16];
    char attached_name[MAX_PATH], skipped_name[MAX_PATH];
    struct { u32 pid; char name[MAX_PATH]; int system; } dn[16];
    struct { u32 pid; char name[MAX_PATH]; int skip; } sk[16];
    onlink_nets onl;
} finder_big;

static DWORD finder_body(finder_arg *a, finder_big *F);

static DWORD WINAPI finder_thread(LPVOID arg)
{
    finder_big *F = rt_alloc(sizeof *F);
    DWORD r;
    if (!F) return 0;
    r = finder_body(arg, F);
    rt_free(F);
    return r;
}

#define hp (F->hp)
#define back (F->back)
#define attached_name (F->attached_name)
#define skipped_name (F->skipped_name)
#define dn (F->dn)
#define sk (F->sk)
static DWORD finder_body(finder_arg *a, finder_big *F)
{
    LONG g = a->gen;
    int is64 = 0, first = 1, nback = 0, k;
    DWORD delay = 0, attached_pid = 0;
    char attached_port[24];
    u32 dn_next = 0;
    u32 sk_next = 0;
    int skipped = 0;
    u32 rounds = 0;
    char skipped_port[24];
    typedef BOOL (WINAPI *PID2SES)(DWORD, DWORD *);
    PID2SES pid2ses = (PID2SES)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "ProcessIdToSessionId");
    DWORD my_ses = 0xffffffffu;
    ISWOW64 iw = (ISWOW64)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "IsWow64Process");
    memset(&hp, 0, sizeof hp);
    memset(dn, 0, sizeof dn);
    memset(sk, 0, sizeof sk);
    if (pid2ses && !pid2ses(GetCurrentProcessId(), &my_ses)) my_ses = 0xffffffffu;
    attached_name[0] = attached_port[0] = 0;
    {
        BOOL w = FALSE;
        if (iw && iw(GetCurrentProcess(), &w) && w) is64 = 1;
    }
    if (!is64 && fs_kinds_of(a->kinds) && !fs_init()) {
        set_status(g, "Tick cannot look for the program on this Windows. "
                      "Use Settings, \"Start a program\".");
        goto out;
    }
    while (WaitForSingleObject(a->stop, delay) != WAIT_OBJECT_0) {
        fs_hit hits[16];
        fs_stats st;
        int nh, pick = -1, background = 0;   /* background: 1 + a windowless program holding a device */
        sbuf b;
        delay = fs_kinds_of(a->kinds) ? 200 : 20;      /* Network alone: only the TCP table (below) */
        if (listener_running()) continue;
        if (attached_pid) {             /* the program we listened to has ended */
            sbuf e;
            sb_init(&e, 200);
            sb_str(&e, attached_name);
            sb_str(&e, " has ended. ");
            waiting_words(&e, a->kinds);
            set_status(g, e.p ? e.p : "");
            sb_free(&e);
            attached_pid = 0;
            listener_port_hint("");
            listener_device_hint(0, "");
        }
        if (is64 && fs_kinds_of(a->kinds) && !hp.proc && !helper_open(&hp)) {
            sbuf e;
            sb_init(&e, 300);
            sb_str(&e, helper_err == 0xffffffffu
                           ? "Tick could not write TickHelper64.exe into the session folder"
                           : "Windows did not start TickHelper64.exe (error ");
            if (helper_err != 0xffffffffu) {
                sb_u32(&e, helper_err);
                sb_str(&e, helper_err == 225 ? ": a virus scanner blocked it)"
                           : helper_err == 5 || helper_err == 32 ? ": a virus scanner may still be checking it)" : ")");
            }
            sb_str(&e, ". If this stays, use Settings, \"Start a program\".");
            set_status(g, e.p ? e.p : "");
            if (helper_err != helper_err_told) { ev_status("error", e.p ? e.p : ""); helper_err_told = helper_err; }
            sb_free(&e);
            delay = helper_err == 5 || helper_err == 32 ? 1000 : 5000;
            continue;
        }
        memset(&st, 0, sizeof st);
        if (!fs_kinds_of(a->kinds)) nh = 0;
        else {
            if (!is64) fs_kinds(fs_kinds_of(a->kinds));
            nh = is64 ? helper_scan(&hp, fs_kinds_of(a->kinds), hits, 16, &st, a->stop) : fs_scan(hits, 16, &st);
        }
        if (nh >= 0 && (a->kinds & FIND_NET)) {
            LARGE_INTEGER q0, q1, qf;
            int timed = QueryPerformanceFrequency(&qf) && qf.QuadPart && QueryPerformanceCounter(&q0);
            nh = net_scan(&F->onl, hits, nh, 16);
            /* Network alone: every 20 ms (a request often lives a few ms), but at most ~5 % of a processor */
            if (!fs_kinds_of(a->kinds) && timed && QueryPerformanceCounter(&q1)) {
                DWORD ms = (DWORD)(int)((double)(q1.QuadPart - q0.QuadPart) * 1000.0 / (double)qf.QuadPart);
                delay = ms * 20 > 20 ? (ms * 20 > 1000 ? 1000 : ms * 20) : 20;
            }
        }
        if (WaitForSingleObject(a->stop, 0) == WAIT_OBJECT_0) break;
        if (nh < 0) {
            if (is64) helper_close(&hp);            /* start it again next round */
            set_status(g, "Tick could not read the list of open ports.");
            delay = 3000;
            continue;
        }
        if (first) {
            sb_init(&b, 200);
            if (!fs_kinds_of(a->kinds)) {
                sb_str(&b, "Finder: looking for programs that talk TCP to the PC's own network segment (");
                if (!F->onl.n) sb_str(&b, "no network address found yet)");
                else {
                    int i;
                    for (i = 0; i < F->onl.n; i++) {
                        u8 *q = (u8 *)&F->onl.addr[i];
                        u32 m = F->onl.mask[i], bits = 0;
                        for (; m; m >>= 1) bits += m & 1;
                        if (i) sb_str(&b, ", ");
                        sb_u32(&b, q[0]); sb_putc(&b, '.'); sb_u32(&b, q[1]); sb_putc(&b, '.');
                        sb_u32(&b, q[2]); sb_putc(&b, '.'); sb_u32(&b, q[3]); sb_putc(&b, '/'); sb_u32(&b, bits);
                    }
                    sb_putc(&b, ')');
                }
            } else {
                sb_str(&b, (a->kinds & FIND_SERIAL) && (a->kinds & FIND_CARD)
                               ? "Finder: looking for programs that use a serial port or an interface card ("
                               : (a->kinds & FIND_CARD) ? "Finder: looking for programs that use an interface card ("
                               : "Finder: looking for programs that use a serial port (");
                sb_u32(&b, st.handles); sb_str(&b, " handles, ");
                sb_u32(&b, st.files); sb_str(&b, " file handles of other programs looked at in ");
                sb_u32(&b, st.us / 1000); sb_str(&b, " ms");
                sb_str(&b, is64 ? ", by TickHelper64.exe)" : ")");
                if (a->kinds & FIND_NET) sb_str(&b, "; and for programs that talk TCP to the PC's own network segment");
            }
            ev_status("status", b.p ? b.p : "");
            sb_free(&b);
            first = 0;
        }
        /* at most ~5 % of a processor */
        if (st.us / 1000 * 20 > delay) delay = st.us / 1000 * 20;
        if (delay > 5000) delay = 5000;
        /* forget back-offs of processes that no longer hold a port */
        for (k = 0; k < nback; ) {
            int i, still = 0;
            for (i = 0; i < nh; i++) if (hits[i].pid == back[k].pid) still = 1;
            if (still) k++;
            else back[k] = back[--nback];
        }
        /* never Windows' own processes, nor services or other users' programs (another session) */
        skipped = 0;
        if (++rounds % 50 == 0) memset(sk, 0, sizeof sk);     /* process numbers get reused */
        for (k = 0; k < nh; ) {
            int c;
            for (c = 0; c < 16 && sk[c].pid != hits[k].pid; c++) ;
            if (c == 16) {
                DWORD ses = 0xffffffffu;
                c = (int)(sk_next++ % 16);
                sk[c].pid = hits[k].pid;
                process_name(sk[c].pid, sk[c].name);
                sk[c].skip = system_process(sk[c].name) || security_process(sk[c].name) ||
                             (pid2ses && my_ses != 0xffffffffu && pid2ses(sk[c].pid, &ses) && ses != my_ses);
            }
            if (sk[c].skip && hits[k].kind == FS_NET) { hits[k] = hits[--nh]; continue; }   /* quietly */
            if (sk[c].skip) {
                if (!skipped) { copy_str(skipped_name, sk[c].name[0] ? sk[c].name : "a service", sizeof skipped_name);
                                copy_str(skipped_port, hits[k].port, sizeof skipped_port); }
                skipped++;
                hits[k] = hits[--nh];
            } else k++;
        }
        for (k = 0; k < nh; k++) {
            int i, wait = 0;
            if (hits[k].pid == GetCurrentProcessId() || hits[k].pid == hp.pid) continue;
            for (i = 0; i < nback; i++)
                if (back[i].pid == hits[k].pid && (long)(GetTickCount() - back[i].next) < 0) wait = 1;
            if (wait) continue;
            /* interface-card devices: only a program with a window (the vendor program the operator works
             * with); a background program that holds some driver's device is never hooked (2026-12-08) */
            if (hits[k].kind == FS_DEVICE && !has_window(hits[k].pid)) {
                if (!background) background = k + 1;
                continue;
            }
            /* network: the same rule, quietly (many background programs talk TCP) */
            if (hits[k].kind == FS_NET && !has_window(hits[k].pid)) continue;
            /* a serial port first, then an interface card, then the network */
            if (pick < 0 || (hits[pick].kind != FS_SERIAL && hits[k].kind == FS_SERIAL) ||
                (hits[pick].kind == FS_NET && hits[k].kind == FS_DEVICE)) pick = k;
        }
        if (pick < 0 && background) {
            char o[MAX_PATH];
            pid_name(hits[background - 1].pid, o);
            sb_init(&b, 400);
            waiting_words(&b, a->kinds);
            sb_str(&b, "\r\n");
            sb_str(&b, o);
            sb_str(&b, " holds a driver's device but shows no window: Tick does not listen to background programs. "
                       "If the instrument's program shows nothing here while it measures, its card may be driven "
                       "directly (no device to listen to): use a logic analyser on the cable.");
            set_status(g, b.p ? b.p : "");
            sb_free(&b);
            continue;
        }
        if (pick < 0) {
            if (nh) continue;                       /* only programs Tick could not listen to: keep that text */
            sb_init(&b, 300);
            waiting_words(&b, a->kinds);
            if (skipped) {
                sb_str(&b, "\r\n");
                sb_str(&b, skipped_port[0] ? skipped_port : "A serial port");
                sb_str(&b, " is open in ");
                sb_str(&b, skipped_name);
                sb_str(&b, " (Windows or a service): Tick does not listen to those.");
            }
            {   /* programs in this session Tick cannot open: elevated ones matter (the vendor program
                 * may run as administrator); Windows' own protected processes do not */
                u32 i, nuser = 0;
                const char *first_name = 0;
                for (i = 0; i < st.ndenied; i++) {
                    int c;
                    for (c = 0; c < 16 && dn[c].pid != st.denied[i]; c++) ;
                    if (c == 16) {
                        c = (int)(dn_next++ % 16);
                        dn[c].pid = st.denied[i];
                        process_name(dn[c].pid, dn[c].name);
                        dn[c].system = !dn[c].name[0] || system_process(dn[c].name);
                    }
                    if (!dn[c].system) { if (!first_name) first_name = dn[c].name; nuser++; }
                }
                if (first_name) {
                    sb_str(&b, "\r\nTick cannot look into ");
                    sb_str(&b, first_name);
                    if (nuser > 1) { sb_str(&b, " and "); sb_u32(&b, nuser - 1); sb_str(&b, " more"); }
                    sb_str(&b, " (run as administrator?). If it is the instrument's program, start Tick as administrator too.");
                } else extra_kinds(&b, a->kinds);
            }
            set_status(g, b.p ? b.p : "");
            sb_free(&b);
            continue;
        }
        {
            char name[MAX_PATH], err[300];
            u32 pid = hits[pick].pid;
            pid_name(pid, name);
            sb_init(&b, 400);
            sb_str(&b, "Tick found ");
            sb_str(&b, name);
            sb_str(&b, " (process "); sb_u32(&b, pid); sb_putc(&b, ')');
            port_words(&b, &hits[pick]);
            if (nh > 1) {
                sb_str(&b, (a->kinds & FIND_CARD) ? "; other programs found:" :
                       hits[pick].kind == FS_NET ? "; other programs talking over the network:" : "; other programs with a serial port open:");
                for (k = 0; k < nh; k++) {
                    char o[MAX_PATH];
                    if (k == pick) continue;
                    pid_name(hits[k].pid, o);
                    sb_putc(&b, ' '); sb_str(&b, o);
                    if (hits[k].port[0]) { sb_str(&b, " ("); sb_str(&b, hits[k].port); sb_putc(&b, ')'); }
                }
                sb_str(&b, ". Tick listens to one program at a time");
            }
            ev_status("status", b.p ? b.p : "");
            sb_reset(&b);
            if (WaitForSingleObject(a->stop, 0) == WAIT_OBJECT_0) { sb_free(&b); break; }
            err[0] = 0;
            if (hits[pick].kind == FS_DEVICE) {
                listener_port_hint("");
                listener_device_hint(hits[pick].handle, hits[pick].port);
            } else if (hits[pick].kind == FS_NET) {
                listener_port_hint("");
                listener_device_hint(0, "");
            } else {
                listener_port_hint(hits[pick].port);
                listener_device_hint(0, "");
            }
            if (attach_process(pid, name, err, sizeof err)) {
                listener_main(hits[pick].kind == FS_DEVICE ? "" : hits[pick].port);
                attached_pid = pid;
                copy_str(attached_name, name, sizeof attached_name);
                copy_str(attached_port, hits[pick].port, sizeof attached_port);
                sb_str(&b, "Listening to "); sb_str(&b, name);
                sb_str(&b, " (process "); sb_u32(&b, pid); sb_putc(&b, ')');
                port_words(&b, &hits[pick]);
                if (nh > 1) { sb_str(&b, " ("); sb_u32(&b, (u32)nh - 1); sb_str(&b, " other program(s) found too)"); }
                dos_words(&b, name);
                {
                    sbuf d;
                    sb_init(&d, 200);
                    dos_words(&d, name);
                    if (d.p && d.p[0]) ev_status("status", d.p + 2);
                    sb_free(&d);
                }
                set_status(g, b.p ? b.p : "");
            } else {
                int i;
                DWORD wait;
                for (i = 0; i < nback && back[i].pid != pid; i++) ;
                if (i == nback) {
                    if (nback == 16) i = 0;
                    else nback++;
                    back[i].pid = pid;
                    back[i].fails = 0;
                }
                back[i].fails++;
                wait = 2000u << (back[i].fails < 5 ? back[i].fails - 1 : 4);     /* 2, 4, 8, 16, 32 s */
                back[i].next = GetTickCount() + wait;
                sb_str(&b, "Could not listen to "); sb_str(&b, name);
                sb_str(&b, " (process "); sb_u32(&b, pid); sb_str(&b, "): ");
                sb_str(&b, err);
                set_status(g, b.p ? b.p : "");      /* the recording has the reason, once (launch.c) */
            }
            sb_free(&b);
        }
    }
out:
    if (hp.proc || hp.to) helper_close(&hp);
    arg_release(a);
    return 0;
}
#undef hp
#undef back
#undef attached_name
#undef skipped_name
#undef dn
#undef sk

int finder_start(int kinds)
{
    finder_arg *a;
    DWORD id;
    LONG g;
    sbuf b;
    finder_stop();
    flock();
    g = ++gen;
    funlock();
    if (!(kinds & (FIND_SERIAL | FIND_USB | FIND_NET | FIND_CARD))) { set_status(g, ""); return 0; }
    if (g_win9x) {
        set_status(g, "Finding the program automatically needs Windows 2000 or later. "
                      "Use Settings, \"Start a program\".");
        return 0;
    }
    if (!(kinds & (FIND_SERIAL | FIND_CARD | FIND_NET))) {
        set_status(g, "USB: Tick does not find the program automatically. Use Settings, \"Start a program\".");
        return 0;
    }
    a = rt_alloc(sizeof *a);
    if (!a) return 0;
    a->gen = g;
    a->kinds = kinds;
    a->refs = 2;
    a->stop = CreateEventA(0, TRUE, FALSE, 0);
    if (!a->stop) { rt_free(a); return 0; }
    sb_init(&b, 120);
    waiting_words(&b, kinds);
    set_status(g, b.p ? b.p : "");
    sb_free(&b);
    cur_arg = a;
    th_finder = CreateThread(0, 0, finder_thread, a, 0, &id);
    if (!th_finder) { CloseHandle(a->stop); rt_free(a); cur_arg = 0; return 0; }
    SetThreadPriority(th_finder, THREAD_PRIORITY_BELOW_NORMAL);
    return 1;
}

void finder_stop(void)
{
    flock();
    gen++;                              /* the old thread's texts are ignored from now on */
    status[0] = 0;
    funlock();
    if (th_finder) {
        SetEvent(cur_arg->stop);
        WaitForSingleObject(th_finder, 3000);   /* an attach in progress may take longer: it ends by itself */
        arg_release(cur_arg);
        CloseHandle(th_finder);
        th_finder = 0;
        cur_arg = 0;
    }
}
#endif
