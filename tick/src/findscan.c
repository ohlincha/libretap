/* findscan.c - see findscan.h.  Compiled into Tick.exe (32-bit) and TickHelper64.exe (64-bit). */
#ifndef TICK_SCREEN_ONLY
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "findscan.h"

/* ---------------- ntdll, the parts used ---------------- */

typedef struct { union { LONG status; void *p; } u; ULONG_PTR info; } fs_iosb;
typedef struct { ULONG type; ULONG characteristics; } fs_devinfo;   /* FILE_FS_DEVICE_INFORMATION */
typedef struct { USHORT len, maxlen; WCHAR *buf; } fs_ustr;

/* SystemHandleInformation (16): NT4/2000 and later; process ids and handle values are 16-bit */
typedef struct { USHORT pid, bt; UCHAR type, attr; USHORT handle; void *obj; ULONG access; } hent;
typedef struct { ULONG n; hent h[1]; } hinfo;
/* SystemExtendedHandleInformation (64): XP and later, full width */
typedef struct { void *obj; ULONG_PTR pid, handle; ULONG access; USHORT bt, type; ULONG attr, res; } hentx;
typedef struct { ULONG_PTR n, res; hentx h[1]; } hinfox;

typedef LONG (WINAPI *NTQSI)(ULONG, void *, ULONG, ULONG *);
typedef LONG (WINAPI *NTQVIF)(HANDLE, fs_iosb *, void *, ULONG, ULONG);
typedef LONG (WINAPI *NTQO)(HANDLE, ULONG, void *, ULONG, ULONG *);
typedef BOOL (WINAPI *PID2SES)(DWORD, DWORD *);
typedef LONG (WINAPI *REGOPEN)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
typedef LONG (WINAPI *REGENUM)(HKEY, DWORD, LPSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LONG (WINAPI *REGCLOSE)(HKEY);

static NTQSI p_qsi;
static NTQVIF p_qvif;
static NTQO p_qo;
static PID2SES p_pid2ses;
static REGOPEN p_regopen;
static REGENUM p_regenum;
static REGCLOSE p_regclose;

#define ST_LENGTH_MISMATCH ((LONG)0xC0000004)
#define DEV_SERIAL  0x1B        /* FILE_DEVICE_SERIAL_PORT */
#define DEV_PIPE    0x11        /* FILE_DEVICE_NAMED_PIPE: never asked for its name */
#define DEV_UNKNOWN 0x22
#define DEV_MODEM   0x2B

/* ---------------- state ---------------- */

static int ready, use_ex, file_type = -1, is_wine;
static u32 self_pid, my_session = 0xffffffffu;
static u32 excl[8];
static int nexcl;
static u8 *snap;
static u32 snapcap;
static LARGE_INTEGER qpf;

/* HKLM\HARDWARE\DEVICEMAP\SERIALCOMM: "\Device\Serial0" -> "COM1" */
static CRITICAL_SECTION sc_cs;
static struct { char dev[80]; char com[16]; } sc[32];
static int nsc;
static DWORD sc_loaded;

/* verdict cache: one entry per (kernel object, process, handle) seen in the last scan */
#define V_NONE    0
#define V_SERIAL  1
#define V_STUCK   2             /* a query did not come back: never asked again */
#define V_DENIED  3             /* could not open its process */
#define V_RETRY   4             /* not asked this time (too many stuck workers): ask next scan */
typedef struct { UINT_PTR obj; u32 pid, h; u8 used, v; char port[14]; } centry;
static centry *tab[2];
static u32 tabcap[2], cur_tab;

/* processes that could not be opened (kept while they exist) */
static struct { u32 pid; u8 same_session; } denied[64];
static int ndenied;

static volatile LONG abandoned_alive;   /* worker threads left behind and still stuck */
static u32 stuck_total;

/* ---------------- small helpers ---------------- */

static u32 now_us(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    if (qpf.QuadPart <= 0) return GetTickCount() * 1000u;
    return (u32)rt_udiv64((u64)c.QuadPart * 1000000u, (u64)qpf.QuadPart, 0);
}

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return 0;
    }
    return *a == *b;
}

static void cpy(char *d, const char *s, u32 cap)
{
    u32 i = 0;
    if (!cap) return;
    while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void load_serialcomm(void)
{
    HKEY k;
    DWORD i;
    EnterCriticalSection(&sc_cs);
    nsc = 0;
    if (p_regopen && p_regopen(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &k) == 0) {
        for (i = 0; nsc < 32; i++) {
            char name[80];
            BYTE data[16];
            DWORD nl = sizeof name, dl = sizeof data - 1, type = 0;
            LONG r = p_regenum(k, i, name, &nl, 0, &type, data, &dl);
            if (r == 259 /* ERROR_NO_MORE_ITEMS */) break;
            if (r != 0 || type != REG_SZ) continue;
            data[dl < sizeof data ? dl : sizeof data - 1] = 0;
            cpy(sc[nsc].dev, name, sizeof sc[nsc].dev);
            cpy(sc[nsc].com, (const char *)data, sizeof sc[nsc].com);
            nsc++;
        }
        p_regclose(k);
    }
    sc_loaded = GetTickCount();
    LeaveCriticalSection(&sc_cs);
}

/* "\Device\Serial0" -> "COM1"; 1 if listed */
static int serialcomm_port(const char *dev, char *port, u32 cap)
{
    int i, found = 0;
    EnterCriticalSection(&sc_cs);
    for (i = 0; i < nsc && !found; i++)
        if (ieq(sc[i].dev, dev)) { cpy(port, sc[i].com, cap); found = 1; }
    LeaveCriticalSection(&sc_cs);
    return found;
}

/* ---------------- the handle table ---------------- */

static int take_snapshot(void)
{
    ULONG ret = 0;
    LONG st;
    for (;;) {
        st = p_qsi(use_ex ? 64 : 16, snap, snapcap, &ret);
        if (st != ST_LENGTH_MISMATCH) break;
        if (snapcap >= (64u << 20)) return 0;
        rt_free(snap);
        snapcap = snapcap * 2 > ret + 65536 ? snapcap * 2 : ret + 65536;
        snap = rt_alloc(snapcap);
        if (!snap) { snapcap = 0; return 0; }
    }
    return st >= 0;
}

static u32 snap_count(void)
{
    return use_ex ? (u32)((hinfox *)snap)->n : (u32)((hinfo *)snap)->n;
}

static void snap_entry(u32 i, u32 *pid, UINT_PTR *h, UINT_PTR *obj, u32 *type, u32 *access)
{
    if (use_ex) {
        hentx *e = &((hinfox *)snap)->h[i];
        *pid = (u32)e->pid; *h = e->handle; *obj = (UINT_PTR)e->obj; *type = e->type; *access = e->access;
    } else {
        hent *e = &((hinfo *)snap)->h[i];
        *pid = e->pid; *h = e->handle; *obj = (UINT_PTR)e->obj; *type = e->type; *access = e->access;
    }
}

/* the object type number of File objects: open a file and find that handle in the table */
static int find_file_type(void)
{
    char me[MAX_PATH];
    HANDLE f;
    u32 i, n;
    if (!GetModuleFileNameA(0, me, sizeof me)) return 0;
    f = CreateFileA(me, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (take_snapshot())
        for (i = 0, n = snap_count(); i < n; i++) {
            u32 pid, type, access;
            UINT_PTR h, obj;
            snap_entry(i, &pid, &h, &obj, &type, &access);
            if (pid == self_pid && h == (UINT_PTR)f) { file_type = (int)type; break; }
        }
    CloseHandle(f);
    return file_type >= 0;
}

/* ---------------- the worker: duplicate, ask, close ---------------- */

typedef struct { u32 pid; UINT_PTR h; UINT_PTR obj; u8 v; char port[14]; } fs_item;

#define J_RUNNING   0
#define J_DONE      1
#define J_ABANDONED 2
typedef struct {
    volatile LONG state;
    volatile LONG cur;          /* item being asked about */
    HANDLE done;
    u32 n;
    fs_item *it;
} fs_job;

static void job_free(fs_job *j)
{
    if (j->done) CloseHandle(j->done);
    rt_free(j->it);
    rt_free(j);
}

static void wide_to_ansi(const WCHAR *w, u32 n, char *out, u32 cap)
{
    u32 i;
    for (i = 0; i < n && i + 1 < cap; i++) out[i] = w[i] < 128 ? (char)w[i] : '?';
    out[i] = 0;
}

/* the device's name ("\Device\Serial0"); 0 if none */
static int object_name(HANDLE d, char *out, u32 cap)
{
    ULONG buf[260];             /* OBJECT_NAME_INFORMATION + name, aligned */
    ULONG len = 0;
    fs_ustr *u = (fs_ustr *)buf;
    out[0] = 0;
    if (!p_qo || p_qo(d, 1 /* ObjectNameInformation */, buf, sizeof buf - 4, &len) < 0) return 0;
    if (!u->buf || !u->len) return 0;
    wide_to_ansi(u->buf, u->len / 2, out, cap);
    return 1;
}

static void ask(HANDLE proc, fs_item *it)
{
    HANDLE d = 0;
    fs_iosb io;
    fs_devinfo di;
    LONG st;
    char name[200];
    it->v = V_NONE;
#ifdef FS_TEST_STALL
    {   /* tests/findtest.c, watchdog test only: the 5th query of the first scan never "returns" in time */
        static volatile LONG calls;
        if (InterlockedIncrement(&calls) == 5) Sleep(FS_TEST_STALL);
    }
#endif
    if (!DuplicateHandle(proc, (HANDLE)it->h, GetCurrentProcess(), &d, 0, FALSE, 0)) return;
    di.type = 0;
    st = p_qvif(d, &io, &di, sizeof di, 4 /* FileFsDeviceInformation */);
    if (st < 0) {               /* some systems want the handle's own rights for this */
        CloseHandle(d);
        d = 0;
        if (!DuplicateHandle(proc, (HANDLE)it->h, GetCurrentProcess(), &d, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
        di.type = 0;
        st = p_qvif(d, &io, &di, sizeof di, 4);
    }
    if (st >= 0) {
        if (di.type == DEV_SERIAL) {
            it->v = V_SERIAL;
            if (object_name(d, name, sizeof name)) serialcomm_port(name, it->port, sizeof it->port);
        } else if (di.type == DEV_UNKNOWN || di.type == DEV_MODEM) {
            /* USB-serial drivers that do not call themselves serial ports: listed in SERIALCOMM */
            int named = object_name(d, name, sizeof name) && name[0];
            if (named && serialcomm_port(name, it->port, sizeof it->port)) it->v = V_SERIAL;
            /* WINE ONLY (the test harness; never true on Windows): Wine reports a COM port backed by
             * a Unix pseudo-terminal as FILE_DEVICE_UNKNOWN with no name, see ntdll's
             * get_device_info (only /dev/ttyS* has the tty major number) */
            else if (is_wine && di.type == DEV_UNKNOWN && !named) it->v = V_SERIAL;
        }
    }
    CloseHandle(d);
}

static DWORD WINAPI worker(LPVOID arg)
{
    fs_job *j = arg;
    HANDLE proc = 0;
    u32 i, ppid = 0;
    int proc_ok = 0;
    for (i = 0; i < j->n; i++) {
        fs_item *it = &j->it[i];
        InterlockedExchange(&j->cur, (LONG)i);
        if (j->state == J_ABANDONED) break;
        if (it->pid != ppid || i == 0) {
            if (proc) CloseHandle(proc);
            ppid = it->pid;
            proc = OpenProcess(PROCESS_DUP_HANDLE, FALSE, ppid);
            proc_ok = proc != 0;
        }
        if (!proc_ok) { it->v = V_DENIED; continue; }
        ask(proc, it);
    }
    if (proc) CloseHandle(proc);
    InterlockedExchange(&j->cur, (LONG)j->n);
    if (InterlockedExchange(&j->state, J_DONE) == J_ABANDONED) {
        job_free(j);
        InterlockedDecrement(&abandoned_alive);
    } else SetEvent(j->done);
    return 0;
}

/* ask about it[0..n-1]; a query stuck for more than a second: that item becomes V_STUCK, the
 * worker is left behind (it ends by itself when the call returns) and a new one continues */
static void run_queries(fs_item *it, u32 n)
{
    u32 start = 0;
    while (start < n) {
        fs_job *j;
        HANDLE th;
        DWORD tid;
        LONG last = -1;
        DWORD since = GetTickCount();
        u32 k;
        if (abandoned_alive >= 16) {        /* something is badly stuck: stop asking for now */
            for (k = start; k < n; k++) it[k].v = V_RETRY;
            return;
        }
        j = rt_alloc(sizeof *j);
        if (!j) return;
        j->n = n - start;
        j->it = rt_alloc(j->n * (u32)sizeof(fs_item));
        j->done = CreateEventA(0, TRUE, FALSE, 0);
        if (!j->it || !j->done) { job_free(j); return; }
        memcpy(j->it, it + start, j->n * sizeof(fs_item));
        th = CreateThread(0, 65536, worker, j, 0, &tid);
        if (!th) { job_free(j); return; }
        CloseHandle(th);
        for (;;) {
            LONG c;
            if (WaitForSingleObject(j->done, 100) == WAIT_OBJECT_0) {
                memcpy(it + start, j->it, j->n * sizeof(fs_item));
                job_free(j);
                return;
            }
            c = j->cur;
            if (c != last) { last = c; since = GetTickCount(); continue; }
            if (GetTickCount() - since < 1000) continue;
            /* stuck on item c: keep what is finished, leave the worker behind */
            InterlockedIncrement(&abandoned_alive);
            if (InterlockedExchange(&j->state, J_ABANDONED) == J_DONE) {     /* it just finished */
                InterlockedDecrement(&abandoned_alive);
                WaitForSingleObject(j->done, INFINITE);
                memcpy(it + start, j->it, j->n * sizeof(fs_item));
                job_free(j);
                return;
            }
            for (k = 0; k < (u32)c; k++) it[start + k] = j->it[k];
            it[start + (u32)c].v = V_STUCK;
            stuck_total++;
            start += (u32)c + 1;
            break;
        }
    }
}

/* ---------------- cache ---------------- */

static u32 hash3(UINT_PTR obj, u32 pid, u32 h)
{
    u32 x = (u32)(obj >> 3) ^ (u32)((u64)obj >> 32);
    x ^= pid * 2654435761u;
    x ^= h * 40503u;
    x ^= x >> 15;
    x *= 2246822519u;
    return x ^ (x >> 13);
}

static centry *cache_find(int t, UINT_PTR obj, u32 pid, u32 h)
{
    u32 m, i;
    if (!tab[t]) return 0;
    m = tabcap[t] - 1;
    for (i = hash3(obj, pid, h) & m; tab[t][i].used; i = (i + 1) & m)
        if (tab[t][i].obj == obj && tab[t][i].pid == pid && tab[t][i].h == h) return &tab[t][i];
    return 0;
}

static centry *cache_put(int t, UINT_PTR obj, u32 pid, u32 h)
{
    u32 m = tabcap[t] - 1, i;
    for (i = hash3(obj, pid, h) & m; tab[t][i].used; i = (i + 1) & m)
        if (tab[t][i].obj == obj && tab[t][i].pid == pid && tab[t][i].h == h) return &tab[t][i];
    tab[t][i].used = 1;
    tab[t][i].obj = obj;
    tab[t][i].pid = pid;
    tab[t][i].h = h;
    return &tab[t][i];
}

static int cache_prepare(int t, u32 n)
{
    u32 cap = 1024;
    while (cap < n * 2 + 16) cap *= 2;
    if (tabcap[t] < cap) {
        rt_free(tab[t]);
        tab[t] = rt_alloc(cap * (u32)sizeof(centry));
        tabcap[t] = tab[t] ? cap : 0;
        if (!tab[t]) return 0;
    } else memset(tab[t], 0, tabcap[t] * sizeof(centry));
    return 1;
}

/* ---------------- processes never looked into ---------------- */

/* Windows' own programs and services: never a vendor program.  Their handles are skipped before
 * anything is asked: some hold synchronous pipes whose queries never come back (seen on real XP:
 * four such handles stopped the whole search). */
static const char *const winprocs[] = {
    "smss.exe", "csrss.exe", "wininit.exe", "winlogon.exe", "services.exe", "lsass.exe", "lsm.exe",
    "svchost.exe", "spoolsv.exe", "explorer.exe", "alg.exe", "dwm.exe", "taskhost.exe", "taskhostw.exe",
    "taskhostex.exe", "conhost.exe", "ctfmon.exe", "dllhost.exe", "wmiprvse.exe", "wmiapsrv.exe",
    "searchindexer.exe", "searchprotocolhost.exe", "searchfilterhost.exe", "searchui.exe", "searchapp.exe",
    "searchhost.exe", "sihost.exe", "runtimebroker.exe", "shellexperiencehost.exe",
    "startmenuexperiencehost.exe", "textinputhost.exe", "fontdrvhost.exe", "logonui.exe", "consent.exe",
    "audiodg.exe", "msmpeng.exe", "nissrv.exe", "securityhealthservice.exe", "securityhealthsystray.exe",
    "smartscreen.exe", "wuauclt.exe", "msdtc.exe", "vboxservice.exe", "vboxtray.exe", "rdpclip.exe",
    "memory compression", "registry", "system", "tickhelper64.exe", 0};

typedef HANDLE (WINAPI *TH32SNAP)(DWORD, DWORD);
typedef BOOL (WINAPI *TH32WALK)(HANDLE, void *);
typedef struct {
    DWORD size, usage, pid; ULONG_PTR heap; DWORD module, threads, ppid; LONG prio; DWORD flags;
    char exe[MAX_PATH];
} fs_pe32;                      /* PROCESSENTRY32 (ANSI) */
static TH32SNAP p_th32snap;
static TH32WALK p_p32first, p_p32next;
static u32 *skip;               /* sorted process ids */
static u32 nskip, skipcap;

static void build_skip(void)
{
    HANDLE h;
    fs_pe32 pe;
    u32 i, j;
    nskip = 0;
    if (!p_th32snap || (h = p_th32snap(2 /* TH32CS_SNAPPROCESS */, 0)) == INVALID_HANDLE_VALUE) return;
    memset(&pe, 0, sizeof pe);
    pe.size = sizeof pe;
    if (p_p32first(h, &pe)) do {
        const char *b = pe.exe, *c;
        int sys = 0;
        DWORD ses;
        for (c = pe.exe; *c; c++) if (*c == '\\') b = c + 1;
        for (i = 0; winprocs[i] && !sys; i++) if (ieq(b, winprocs[i])) sys = 1;
        /* services and other users' programs (another session, Vista and later): not attached to */
        if (!sys && p_pid2ses && my_session != 0xffffffffu && p_pid2ses(pe.pid, &ses) && ses != my_session) sys = 1;
        if (!sys) continue;
        if (nskip == skipcap) {
            u32 *n = rt_alloc((skipcap + 256) * (u32)sizeof(u32));
            if (!n) break;
            if (skip) { memcpy(n, skip, nskip * sizeof(u32)); rt_free(skip); }
            skip = n; skipcap += 256;
        }
        for (j = nskip; j > 0 && skip[j - 1] > pe.pid; j--) skip[j] = skip[j - 1];    /* keep sorted */
        skip[j] = pe.pid;
        nskip++;
    } while (p_p32next(h, &pe));
    CloseHandle(h);
}

static int skipped(u32 pid)
{
    u32 lo = 0, hi = nskip;
    while (lo < hi) {
        u32 m = (lo + hi) / 2;
        if (skip[m] == pid) return 1;
        if (skip[m] < pid) lo = m + 1; else hi = m;
    }
    return 0;
}

/* ---------------- public ---------------- */

static int excluded(u32 pid)
{
    int i;
    if (pid <= 8 || pid == self_pid) return 1;      /* Idle, System (4; 8 on Windows 2000) */
    for (i = 0; i < nexcl; i++) if (excl[i] == pid) return 1;
    return skipped(pid);
}

static int is_denied(u32 pid)
{
    int i;
    for (i = 0; i < ndenied; i++) if (denied[i].pid == pid) return 1;
    return 0;
}

void fs_exclude(u32 pid)
{
    if (nexcl < 8) excl[nexcl++] = pid;
}

/* Tick started as administrator: also look into services (the vendor's instrument server may run
 * as one).  Only works when the account has the privilege; otherwise nothing changes. */
static void enable_debug_privilege(HMODULE adv)
{
    typedef BOOL (WINAPI *OPT)(HANDLE, DWORD, PHANDLE);
    typedef BOOL (WINAPI *LPV)(LPCSTR, LPCSTR, PLUID);
    typedef BOOL (WINAPI *ATP)(HANDLE, BOOL, PTOKEN_PRIVILEGES, DWORD, PTOKEN_PRIVILEGES, PDWORD);
    OPT opt = (OPT)(void *)GetProcAddress(adv, "OpenProcessToken");
    LPV lpv = (LPV)(void *)GetProcAddress(adv, "LookupPrivilegeValueA");
    ATP atp = (ATP)(void *)GetProcAddress(adv, "AdjustTokenPrivileges");
    HANDLE tok;
    TOKEN_PRIVILEGES tp;
    if (!opt || !lpv || !atp || !opt(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return;
    memset(&tp, 0, sizeof tp);
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (lpv(0, "SeDebugPrivilege", &tp.Privileges[0].Luid)) atp(tok, FALSE, &tp, 0, 0, 0);
    CloseHandle(tok);
}

int fs_init(void)
{
    HMODULE nt, adv;
    if (ready) return 1;
    if (GetVersion() & 0x80000000u) return 0;              /* Windows 9x */
    nt = GetModuleHandleA("ntdll.dll");
    if (!nt) return 0;
    p_qsi = (NTQSI)(void *)GetProcAddress(nt, "NtQuerySystemInformation");
    p_qvif = (NTQVIF)(void *)GetProcAddress(nt, "NtQueryVolumeInformationFile");
    p_qo = (NTQO)(void *)GetProcAddress(nt, "NtQueryObject");
    if (!p_qsi || !p_qvif) return 0;
    is_wine = GetProcAddress(nt, "wine_get_version") != 0;
    p_pid2ses = (PID2SES)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "ProcessIdToSessionId");
    p_th32snap = (TH32SNAP)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateToolhelp32Snapshot");
    p_p32first = (TH32WALK)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "Process32First");
    p_p32next = (TH32WALK)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "Process32Next");
    if (!p_p32first || !p_p32next) p_th32snap = 0;
    adv = LoadLibraryA("advapi32.dll");
    if (adv) {
        p_regopen = (REGOPEN)(void *)GetProcAddress(adv, "RegOpenKeyExA");
        p_regenum = (REGENUM)(void *)GetProcAddress(adv, "RegEnumValueA");
        p_regclose = (REGCLOSE)(void *)GetProcAddress(adv, "RegCloseKey");
        if (!p_regopen || !p_regenum || !p_regclose) p_regopen = 0;
        enable_debug_privilege(adv);
    }
    QueryPerformanceFrequency(&qpf);
    self_pid = GetCurrentProcessId();
    if (p_pid2ses) { DWORD s; if (p_pid2ses(self_pid, &s)) my_session = s; }
    InitializeCriticalSection(&sc_cs);
    snapcap = 256u << 10;
    snap = rt_alloc(snapcap);
    if (!snap) return 0;
    use_ex = 1;                                             /* XP and later */
    if (!find_file_type()) {
        use_ex = 0;                                         /* Windows NT 4 / 2000 */
        if (!find_file_type()) { rt_free(snap); snap = 0; DeleteCriticalSection(&sc_cs); return 0; }
    }
    load_serialcomm();
    ready = 1;
    return 1;
}

int fs_scan(fs_hit *hits, int max, fs_stats *st)
{
    u32 i, n, nq = 0, nfiles = 0, t0 = now_us();
    int nt, nh = 0, k;
    fs_item *q = 0;
    memset(st, 0, sizeof *st);
    if (!ready || !take_snapshot()) return -1;
    if (GetTickCount() - sc_loaded > 3000) load_serialcomm();      /* adapters plugged in later */
    build_skip();
    n = snap_count();
    st->handles = n;
    /* forget processes that are gone from the denied list */
    for (k = 0; k < ndenied; ) {
        int alive = 0;
        for (i = 0; i < n && !alive; i++) {
            u32 pid, type, access;
            UINT_PTR h, obj;
            snap_entry(i, &pid, &h, &obj, &type, &access);
            if (pid == denied[k].pid) alive = 1;
        }
        if (alive) k++;
        else denied[k] = denied[--ndenied];
    }
    for (i = 0; i < n; i++) {
        u32 pid, type, access;
        UINT_PTR h, obj;
        snap_entry(i, &pid, &h, &obj, &type, &access);
        if ((int)type == file_type && !excluded(pid) && (access & 3) && !is_denied(pid)) nfiles++;
    }
    nt = (int)(cur_tab ^ 1);
    if (!cache_prepare(nt, nfiles)) return -1;
    q = rt_alloc((nfiles + 1) * (u32)sizeof(fs_item));
    if (!q) return -1;
    for (i = 0; i < n; i++) {
        u32 pid, type, access;
        UINT_PTR h, obj;
        centry *o, *e;
        snap_entry(i, &pid, &h, &obj, &type, &access);
        /* File handles with read or write rights (a port is opened for reading and writing) */
        if ((int)type != file_type || excluded(pid) || !(access & 3) || is_denied(pid)) continue;
        o = cache_find((int)cur_tab, obj, pid, (u32)h);
        e = cache_put(nt, obj, pid, (u32)h);
        if (o && o->v != V_RETRY) { e->v = o->v; memcpy(e->port, o->port, sizeof e->port); continue; }
        if (nq < nfiles) {
            q[nq].pid = pid; q[nq].h = h; q[nq].obj = obj; q[nq].v = V_RETRY; q[nq].port[0] = 0;
            nq++;
        }
    }
    st->files = nfiles;
    st->queried = nq;
    if (nq) run_queries(q, nq);
    for (i = 0; i < nq; i++) {
        centry *e = cache_put(nt, q[i].obj, q[i].pid, (u32)q[i].h);
        e->v = q[i].v;
        memcpy(e->port, q[i].port, sizeof e->port);
        if (q[i].v == V_DENIED && !is_denied(q[i].pid) && ndenied < 64) {
            DWORD s = 0xfffffffeu;
            denied[ndenied].pid = q[i].pid;
            denied[ndenied].same_session = p_pid2ses && p_pid2ses(q[i].pid, &s) && s == my_session;
            ndenied++;
        }
    }
    rt_free(q);
    cur_tab = (u32)nt;
    /* one hit per process, in handle-table order; prefer an entry whose port name is known */
    for (i = 0; i < tabcap[nt]; i++) {
        centry *e = &tab[nt][i];
        if (!e->used || e->v != V_SERIAL) continue;
        for (k = 0; k < nh; k++) if (hits[k].pid == e->pid) break;
        if (k < nh) {
            if (!hits[k].port[0] && e->port[0]) cpy(hits[k].port, e->port, sizeof hits[k].port);
            continue;
        }
        if (nh >= max) continue;
        hits[nh].pid = e->pid;
        hits[nh].kind = FS_SERIAL;
        cpy(hits[nh].port, e->port, sizeof hits[nh].port);
        nh++;
    }
    for (k = 0; k < ndenied && st->ndenied < 8; k++)
        if (denied[k].same_session) st->denied[st->ndenied++] = denied[k].pid;
    st->stuck = stuck_total;
    st->us = now_us() - t0;
    return nh;
}

void fs_done(void)
{
    /* the tables and snapshot stay for the next fs_scan; nothing holds a duplicate between scans */
}
#endif
