/* survey.c - "Find out", see survey.h.  Compiled into Tick.exe (32-bit) and TickHelper64.exe (64-bit).
 * Every Windows function beyond kernel32's oldest ones is looked up with GetProcAddress, so Tick still
 * starts on Windows 95 (where Find out only says that it needs Windows 2000 or later).
 * Large tables live on the heap: Tick is built without stack probes (frames stay under a page). */
#ifndef TICK_SCREEN_ONLY
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include "rt.h"
#include "core.h"
#include "findscan.h"
#include "devnames.h"
#include "survey.h"

/* ---------------- tables ---------------- */

#define MAXP   256              /* processes */
#define MAXH   1024             /* handles of interest (unique per process + name) */
#define MAXE   1024             /* network endpoints */
#define MAXM   2048             /* modules of interest */
#define MAXD   768              /* kernel drivers */
#define MAXPNP 1024             /* Plug and Play devices */
#define MAXSVC 1536             /* services (driver names) */
#define MAXV   512              /* version-information cache */
#define MAXANY 8192             /* fs_list per look */

/* handle kinds */
#define H_SERIAL 1
#define H_CARD   2              /* a device the finder's "Interface card" rules accept */
#define H_USB    3
#define H_DEV    4              /* another driver's device, not Windows' own */
#define H_PIPE   5

/* module hint classes */
#define M_NET    0x01
#define M_TLS    0x02
#define M_USB    0x04
#define M_SERIAL 0x08
#define M_GPIB   0x10
#define M_PORTIO 0x20
#define M_DOTNET 0x40
#define M_DAQ    0x80
#define M_VENDOR 0x100          /* not one of the hints, outside the Windows folder */

typedef struct {
    u32 pid;
    char name[64], path[MAX_PATH];
    u8 skip, denied, window, mods_done, mods_failed;
    u32 first, last;            /* looks it was seen in */
    u32 sockets, anon_pipes;    /* most seen in one look */
    u32 cur_sockets, cur_anon;
    u32 hints;                  /* M_* of its modules */
} sv_proc;

typedef struct { u32 pid, seen, first, last; u16 kind, dtype; char name[80]; } sv_handle;

typedef struct {
    u32 pid, seen, first, last;
    u8 proto;                   /* 1 TCP, 2 UDP; +2 for IPv6 */
    u8 state;                   /* TCP state (MIB_TCP_STATE), last seen */
    u16 lport, rport;
    u8 la[16], ra[16];
} sv_ep;

typedef struct { u32 pid; u32 cls; char path[MAX_PATH]; } sv_mod;
typedef struct { char base[64]; char path[MAX_PATH]; } sv_drv;
typedef struct { char pdo[80]; char service[48]; char desc[96]; char mfg[64]; char hwid[96]; } sv_pnp;
typedef struct { char path[MAX_PATH]; char ver[32]; char company[80]; } sv_ver;

typedef struct {
    sv_proc p[MAXP]; u32 np;
    sv_handle h[MAXH]; u32 nh;
    sv_ep e[MAXE]; u32 ne;
    sv_mod m[MAXM]; u32 nm;
    sv_drv d[MAXD]; u32 nd, nd_all;
    sv_pnp pnp[MAXPNP]; u32 npnp;
    char svc[MAXSVC][48]; u32 nsvc; int svc_loaded;
    sv_ver v[MAXV]; u32 nv;
    fs_any any[MAXANY];
    char windir[MAX_PATH];
    u32 looks, self_pid, tick_pid, stuck, handles_seen;
    int fs_ok, net_mode;        /* net_mode: 0 none, 1 GetExtended*Table, 2 AllocateAndGet*ExTableFromStack, 3 no owner */
    int pnp_ok, drv_ok;
} survey;

/* ---------------- small helpers ---------------- */

static char lc(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) if (lc(*a) != lc(*b)) return 0;
    return *a == *b;
}

static int ipre(const char *s, const char *p)
{
    for (; *p; s++, p++) if (lc(*s) != lc(*p)) return 0;
    return 1;
}

/* the first n characters of s and p are the same (ignoring case) */
static int ipren(const char *s, const char *p, u32 n)
{
    u32 i;
    for (i = 0; i < n; i++) if (!p[i] || lc(s[i]) != lc(p[i])) return 0;
    return 1;
}

static int ihas(const char *s, const char *sub)
{
    for (; *s; s++) if (ipre(s, sub)) return 1;
    return 0;
}

static void cpy(char *d, const char *s, u32 cap)
{
    u32 i = 0;
    if (!cap) return;
    while (s && s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void cat(char *d, const char *s, u32 cap)
{
    u32 n = 0;
    while (d[n]) n++;
    if (n < cap) cpy(d + n, s, cap - n);
}

static const char *base_of(const char *p)
{
    const char *b = p;
    for (; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    return b;
}

static FARPROC fn(const char *dll, const char *name)
{
    HMODULE m = GetModuleHandleA(dll);
    if (!m) m = LoadLibraryA(dll);
    return m ? GetProcAddress(m, name) : 0;
}

static void nl(sbuf *b) { sb_str(b, "\r\n"); }

/* ---------------- version information (name and version only) ---------------- */

typedef DWORD (WINAPI *GFVIS)(LPCSTR, LPDWORD);
typedef BOOL (WINAPI *GFVI)(LPCSTR, DWORD, DWORD, LPVOID);
typedef BOOL (WINAPI *VQV)(LPCVOID, LPCSTR, LPVOID *, PUINT);

static sv_ver *file_version(survey *S, const char *path)
{
    static GFVIS size;
    static GFVI get;
    static VQV q;
    sv_ver *v;
    u32 i;
    DWORD h = 0, n;
    u8 *buf;
    for (i = 0; i < S->nv; i++) if (ieq(S->v[i].path, path)) return &S->v[i];
    v = &S->v[S->nv < MAXV ? S->nv++ : MAXV - 1];
    cpy(v->path, path, sizeof v->path);
    v->ver[0] = v->company[0] = 0;
    if (!size) {
        size = (GFVIS)(void *)fn("version.dll", "GetFileVersionInfoSizeA");
        get = (GFVI)(void *)fn("version.dll", "GetFileVersionInfoA");
        q = (VQV)(void *)fn("version.dll", "VerQueryValueA");
    }
    if (!size || !get || !q) return v;
    n = size(path, &h);
    if (!n || n > (4u << 20) || !(buf = rt_alloc(n + 16))) return v;
    if (get(path, 0, n, buf)) {
        VS_FIXEDFILEINFO *ff = 0;
        UINT len = 0;
        WORD *tr = 0;
        if (q(buf, "\\", (LPVOID *)&ff, &len) && ff && len >= sizeof *ff) {
            sbuf s;
            sb_init(&s, 32);
            sb_u32(&s, ff->dwFileVersionMS >> 16); sb_putc(&s, '.');
            sb_u32(&s, ff->dwFileVersionMS & 0xffff); sb_putc(&s, '.');
            sb_u32(&s, ff->dwFileVersionLS >> 16); sb_putc(&s, '.');
            sb_u32(&s, ff->dwFileVersionLS & 0xffff);
            if (s.p) cpy(v->ver, s.p, sizeof v->ver);
            sb_free(&s);
        }
        len = 0;
        {   /* CompanyName in the first language listed, then the usual ones */
            static const char *const langs[] = {"040904b0", "040904e4", "04090000", "000004b0", "000004e4", 0};
            char key[64];
            char *val = 0;
            int k;
            if (q(buf, "\\VarFileInfo\\Translation", (LPVOID *)&tr, &len) && tr && len >= 4) {
                sbuf s;
                sb_init(&s, 64);
                sb_str(&s, "\\StringFileInfo\\");
                sb_hex32(&s, tr[0], 4); sb_hex32(&s, tr[1], 4);
                sb_str(&s, "\\CompanyName");
                if (s.p && q(buf, s.p, (LPVOID *)&val, &len) && val && len) cpy(v->company, val, sizeof v->company);
                sb_free(&s);
            }
            for (k = 0; !v->company[0] && langs[k]; k++) {
                cpy(key, "\\StringFileInfo\\", sizeof key);
                cat(key, langs[k], sizeof key);
                cat(key, "\\CompanyName", sizeof key);
                val = 0;
                if (q(buf, key, (LPVOID *)&val, &len) && val && len) cpy(v->company, val, sizeof v->company);
            }
        }
    }
    rt_free(buf);
    /* trim spaces at the end (some vendors pad) */
    for (i = 0; v->company[i]; i++) ;
    while (i && v->company[i - 1] == ' ') v->company[--i] = 0;
    return v;
}

static int microsoft(const sv_ver *v) { return ihas(v->company, "microsoft"); }

/* "(1.2.3.4, Company)" */
static void ver_words(sbuf *b, const sv_ver *v)
{
    if (!v->ver[0] && !v->company[0]) { sb_str(b, " (no version information)"); return; }
    sb_str(b, " (");
    if (v->ver[0]) sb_str(b, v->ver);
    if (v->ver[0] && v->company[0]) sb_str(b, ", ");
    if (v->company[0]) sb_str(b, v->company);
    sb_putc(b, ')');
}

/* a driver's path as Windows keeps it ("\SystemRoot\System32\drivers\x.sys", "\??\C:\x.sys",
 * "System32\DRIVERS\x.sys", "%SystemRoot%\...", "x.sys") -> a path this process can open */
static void sys_path(survey *S, const char *in, char *out)
{
    typedef DWORD (WINAPI *EXP)(LPCSTR, LPSTR, DWORD);
    char t[MAX_PATH];
    EXP exp = (EXP)(void *)fn("kernel32.dll", "ExpandEnvironmentStringsA");
    if (in[0] == '%' && exp && exp(in, t, MAX_PATH) && t[0]) in = t;
    out[0] = 0;
    if (ipre(in, "\\SystemRoot\\")) { cpy(out, S->windir, MAX_PATH); cat(out, in + 11, MAX_PATH); }
    else if (ipre(in, "\\??\\") || ipre(in, "\\\\?\\")) cpy(out, in + 4, MAX_PATH);
    else if (ipre(in, "system32\\") || ipre(in, "syswow64\\")) { cpy(out, S->windir, MAX_PATH); cat(out, "\\", MAX_PATH); cat(out, in, MAX_PATH); }
    else if (in[0] == '\\' && in[1] != '\\') { cpy(out, S->windir, 3); cat(out, in, MAX_PATH); }
    else if (in[0] && in[1] == ':') cpy(out, in, MAX_PATH);
    else { cpy(out, S->windir, MAX_PATH); cat(out, "\\system32\\drivers\\", MAX_PATH); cat(out, in, MAX_PATH); }
}

/* ---------------- registry: services and their driver files ---------------- */

typedef LONG (WINAPI *ROPEN)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
typedef LONG (WINAPI *RENUMK)(HKEY, DWORD, LPSTR, LPDWORD, LPDWORD, LPSTR, LPDWORD, PFILETIME);
typedef LONG (WINAPI *RQUERY)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LONG (WINAPI *RCLOSE)(HKEY);

static void load_services(survey *S)
{
    ROPEN ro = (ROPEN)(void *)fn("advapi32.dll", "RegOpenKeyExA");
    RENUMK re = (RENUMK)(void *)fn("advapi32.dll", "RegEnumKeyExA");
    RCLOSE rc = (RCLOSE)(void *)fn("advapi32.dll", "RegCloseKey");
    HKEY k;
    DWORD i;
    S->svc_loaded = 1;
    if (!ro || !re || !rc || ro(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services", 0, KEY_READ, &k)) return;
    for (i = 0; S->nsvc < MAXSVC; i++) {
        char name[64];
        DWORD n = sizeof name;
        LONG r = re(k, i, name, &n, 0, 0, 0, 0);
        if (r == 259) break;
        if (r) continue;
        cpy(S->svc[S->nsvc++], name, 48);
    }
    rc(k);
}

/* a service's driver file: ImagePath, or system32\drivers\<service>.sys; "" if it is no driver */
static void service_file(survey *S, const char *svc, char *out)
{
    ROPEN ro = (ROPEN)(void *)fn("advapi32.dll", "RegOpenKeyExA");
    RQUERY rq = (RQUERY)(void *)fn("advapi32.dll", "RegQueryValueExA");
    RCLOSE rc = (RCLOSE)(void *)fn("advapi32.dll", "RegCloseKey");
    char key[160], img[MAX_PATH];
    HKEY k;
    DWORD type = 0, n, v = 0;
    out[0] = 0;
    if (!ro || !rq || !rc) return;
    cpy(key, "SYSTEM\\CurrentControlSet\\Services\\", sizeof key);
    cat(key, svc, sizeof key);
    if (ro(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k)) return;
    n = sizeof v;
    if (!rq(k, "Type", 0, &type, (LPBYTE)&v, &n) && type == REG_DWORD && !(v & 3)) { rc(k); return; }   /* not a driver */
    n = sizeof img - 1;
    img[0] = 0;
    if (rq(k, "ImagePath", 0, &type, (LPBYTE)img, &n) || (type != REG_SZ && type != REG_EXPAND_SZ)) img[0] = 0;
    img[sizeof img - 1] = 0;
    rc(k);
    if (img[0]) sys_path(S, img, out);
    else {
        cpy(img, svc, sizeof img);
        cat(img, ".sys", sizeof img);
        sys_path(S, img, out);
    }
}

/* ---------------- Plug and Play: device object name -> description, maker, driver ---------------- */

typedef struct { DWORD cb; GUID cls; DWORD inst; ULONG_PTR res; } sv_devinfo;
typedef HANDLE (WINAPI *SDGCD)(const GUID *, PCSTR, HWND, DWORD);
typedef BOOL (WINAPI *SDEDI)(HANDLE, DWORD, sv_devinfo *);
typedef BOOL (WINAPI *SDGDRP)(HANDLE, sv_devinfo *, DWORD, PDWORD, PBYTE, DWORD, PDWORD);
typedef BOOL (WINAPI *SDDDIL)(HANDLE);

static void pnp_prop(SDGDRP gp, HANDLE set, sv_devinfo *di, DWORD prop, char *out, u32 cap)
{
    char buf[512];
    DWORD type = 0, need = 0;
    out[0] = 0;
    if (gp(set, di, prop, &type, (PBYTE)buf, sizeof buf - 2, &need)) {
        buf[sizeof buf - 2] = buf[sizeof buf - 1] = 0;
        cpy(out, buf, cap);         /* REG_MULTI_SZ: the first string */
    }
}

static void load_pnp(survey *S)
{
    SDGCD gcd = (SDGCD)(void *)fn("setupapi.dll", "SetupDiGetClassDevsA");
    SDEDI edi = (SDEDI)(void *)fn("setupapi.dll", "SetupDiEnumDeviceInfo");
    SDGDRP gp = (SDGDRP)(void *)fn("setupapi.dll", "SetupDiGetDeviceRegistryPropertyA");
    SDDDIL dd = (SDDDIL)(void *)fn("setupapi.dll", "SetupDiDestroyDeviceInfoList");
    HANDLE set;
    DWORD i;
    if (!gcd || !edi || !gp || !dd) return;
    set = gcd(0, 0, 0, 0x2 | 0x4 /* DIGCF_PRESENT | DIGCF_ALLCLASSES */);
    if (set == INVALID_HANDLE_VALUE || !set) return;
    S->pnp_ok = 1;
    for (i = 0; S->npnp < MAXPNP; i++) {
        sv_devinfo di;
        sv_pnp *p = &S->pnp[S->npnp];
        memset(&di, 0, sizeof di);
        di.cb = sizeof di;
        if (!edi(set, i, &di)) break;
        pnp_prop(gp, set, &di, 0x0E /* SPDRP_PHYSICAL_DEVICE_OBJECT_NAME */, p->pdo, sizeof p->pdo);
        if (!p->pdo[0]) continue;
        pnp_prop(gp, set, &di, 0x04 /* SPDRP_SERVICE */, p->service, sizeof p->service);
        pnp_prop(gp, set, &di, 0x0C /* SPDRP_FRIENDLYNAME */, p->desc, sizeof p->desc);
        if (!p->desc[0]) pnp_prop(gp, set, &di, 0x00 /* SPDRP_DEVICEDESC */, p->desc, sizeof p->desc);
        pnp_prop(gp, set, &di, 0x0B /* SPDRP_MFG */, p->mfg, sizeof p->mfg);
        pnp_prop(gp, set, &di, 0x01 /* SPDRP_HARDWAREID */, p->hwid, sizeof p->hwid);
        S->npnp++;
    }
    dd(set);
}

static sv_pnp *pnp_of(survey *S, const char *devname)
{
    u32 i;
    for (i = 0; i < S->npnp; i++) if (ieq(S->pnp[i].pdo, devname)) return &S->pnp[i];
    return 0;
}

static int pnp_usb(const sv_pnp *p)
{
    return p && (ipre(p->hwid, "usb\\") || ipre(p->hwid, "hid\\") || ipre(p->hwid, "usbprint\\") ||
                 ipre(p->hwid, "ftdibus\\"));
}

/* ---------------- kernel drivers ---------------- */

typedef BOOL (WINAPI *EDD)(LPVOID *, DWORD, LPDWORD);
typedef DWORD (WINAPI *GDDN)(LPVOID, LPSTR, DWORD);

static void load_drivers(survey *S)
{
    EDD edd = (EDD)(void *)fn("psapi.dll", "EnumDeviceDrivers");
    GDDN gb = (GDDN)(void *)fn("psapi.dll", "GetDeviceDriverBaseNameA");
    GDDN gf = (GDDN)(void *)fn("psapi.dll", "GetDeviceDriverFileNameA");
    LPVOID *bases;
    DWORD need = 0, i, n;
    if (!edd || !gb || !gf) return;
    bases = rt_alloc(MAXD * (u32)sizeof(LPVOID));
    if (!bases) return;
    if (edd(bases, MAXD * (DWORD)sizeof(LPVOID), &need)) {
        S->drv_ok = 1;
        n = need / (DWORD)sizeof(LPVOID);
        if (n > MAXD) n = MAXD;
        for (i = 0; i < n; i++) {
            char f[MAX_PATH];
            sv_drv *d = &S->d[S->nd];
            if (!bases[i]) continue;
            d->base[0] = f[0] = 0;
            gb(bases[i], d->base, sizeof d->base);
            if (!gf(bases[i], f, sizeof f) || !f[0]) cpy(f, d->base, sizeof f);
            if (!d->base[0] || ipre(d->base, "dump_") || ipre(d->base, "hiber_")) continue;     /* crash-dump copies */
            sys_path(S, f, d->path);
            S->nd++;
        }
        S->nd_all = S->nd;
    }
    rt_free(bases);
}

/* ---------------- device object -> driver ---------------- */

typedef struct { char file[MAX_PATH]; char service[48]; const sv_pnp *pnp; } sv_devdrv;

/* length of n up to '\' or the end */
static u32 seglen(const char *n)
{
    u32 k = 0;
    while (n[k] && n[k] != '\\') k++;
    return k;
}

/* the service whose name best matches a device name: the whole name, without its number, or the
 * longest service name it starts with ("\Device\VBoxGuest" -> VBoxGuest, "\Device\Serial0" -> Serial) */
static const char *service_by_name(survey *S, const char *n)
{
    u32 len = seglen(n), i, best = 0;
    const char *b = 0;
    if (!S->svc_loaded) load_services(S);
    for (i = 0; i < S->nsvc; i++) {
        const char *s = S->svc[i];
        u32 sl = (u32)strlen(s);
        if (sl > len || sl < 3 || !ipre(n, s)) continue;
        if (sl == len) return s;
        {   /* the rest only digits, or a longer prefix of at least 4 characters */
            u32 k = sl;
            while (k < len && n[k] >= '0' && n[k] <= '9') k++;
            if (k == len) return s;
        }
        if (sl >= 4 && sl > best) { best = sl; b = s; }
    }
    return b;
}

static void device_driver(survey *S, const char *devname, sv_devdrv *r)
{
    const char *n = devname + 8, *svc = 0;
    u32 i;
    r->file[0] = r->service[0] = 0;
    r->pnp = pnp_of(S, devname);
    if (r->pnp && r->pnp->service[0]) svc = r->pnp->service;
    if (!svc && ipre(devname, "\\device\\")) svc = service_by_name(S, n);
    if (svc) {
        cpy(r->service, svc, sizeof r->service);
        service_file(S, svc, r->file);
    }
    if (!r->file[0] && ipre(devname, "\\device\\")) {     /* a loaded driver with the device's name */
        u32 len = seglen(n);
        for (i = 0; i < S->nd; i++) {
            const char *b = S->d[i].base;
            u32 bl = 0;
            while (b[bl] && b[bl] != '.') bl++;
            if (bl >= 3 && bl <= len && ipre(n, b) && (bl == len || (n[bl] >= '0' && n[bl] <= '9'))) {
                cpy(r->file, S->d[i].path, sizeof r->file);
                break;
            }
        }
    }
}

/* "driver xyz.sys, Maker" (+ the device's description) */
static void driver_words(survey *S, sbuf *b, const char *devname, int with_desc)
{
    sv_devdrv r;
    device_driver(S, devname, &r);
    if (r.file[0]) {
        sv_ver *v = file_version(S, r.file);
        sb_str(b, "driver ");
        sb_str(b, base_of(r.file));
        if (v->company[0]) { sb_str(b, ", "); sb_str(b, v->company); }
    } else if (r.service[0]) { sb_str(b, "driver service "); sb_str(b, r.service); }
    else sb_str(b, "driver not identified");
    if (with_desc && r.pnp) {
        if (r.pnp->desc[0]) { sb_str(b, ", \""); sb_str(b, r.pnp->desc); sb_putc(b, '"'); }
        if (r.pnp->mfg[0]) { sb_str(b, ", maker "); sb_str(b, r.pnp->mfg); }
        if (r.pnp->hwid[0]) { sb_str(b, ", "); sb_str(b, r.pnp->hwid); }
    }
}

/* ---------------- processes ---------------- */

typedef HANDLE (WINAPI *TSNAP)(DWORD, DWORD);
typedef BOOL (WINAPI *TPWALK)(HANDLE, PROCESSENTRY32 *);
typedef BOOL (WINAPI *TMWALK)(HANDLE, MODULEENTRY32 *);

static sv_proc *proc_of(survey *S, u32 pid)
{
    u32 i;
    for (i = S->np; i > 0; i--) if (S->p[i - 1].pid == pid) return &S->p[i - 1];
    return 0;
}

static void look_processes(survey *S)
{
    TSNAP snap = (TSNAP)(void *)fn("kernel32.dll", "CreateToolhelp32Snapshot");
    TPWALK first = (TPWALK)(void *)fn("kernel32.dll", "Process32First");
    TPWALK next = (TPWALK)(void *)fn("kernel32.dll", "Process32Next");
    typedef BOOL (WINAPI *PID2SES)(DWORD, DWORD *);
    PID2SES pid2ses = (PID2SES)(void *)fn("kernel32.dll", "ProcessIdToSessionId");
    DWORD my_ses = 0xffffffffu;
    PROCESSENTRY32 pe;
    HANDLE h;
    if (pid2ses && !pid2ses(GetCurrentProcessId(), &my_ses)) my_ses = 0xffffffffu;
    if (!snap || !first || !next || (h = snap(TH32CS_SNAPPROCESS, 0)) == INVALID_HANDLE_VALUE) return;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    if (first(h, &pe)) do {
        sv_proc *p = proc_of(S, pe.th32ProcessID);
        const char *b = base_of(pe.szExeFile);
        if (p && !ieq(p->name, b)) p = 0;            /* number reused by a new program */
        if (!p) {
            if (S->np == MAXP) continue;
            p = &S->p[S->np++];
            memset(p, 0, sizeof *p);
            p->pid = pe.th32ProcessID;
            cpy(p->name, b, sizeof p->name);
            p->first = S->looks;
        }
        p->last = S->looks;
        p->skip = (u8)(p->pid == S->self_pid || p->pid == S->tick_pid || p->pid <= 8 ||
                       (S->fs_ok && fs_skipped(p->pid)));
        if (S->fs_ok && fs_denied(p->pid)) p->denied = 1;
        if (!p->skip && pid2ses && my_ses != 0xffffffffu) {
            DWORD ses = 0xffffffffu;
            if (pid2ses(p->pid, &ses) ? ses != my_ses : p->denied) p->skip = 1;   /* a service, another user */
        }
    } while (next(h, &pe));
    CloseHandle(h);
}

typedef struct { survey *S; } winctx;
typedef BOOL (WINAPI *ENUMW)(WNDENUMPROC, LPARAM);
typedef BOOL (WINAPI *ISVIS)(HWND);
typedef DWORD (WINAPI *GWTPID)(HWND, LPDWORD);
static ISVIS p_isvis;
static GWTPID p_gwtpid;

static BOOL CALLBACK window_cb(HWND w, LPARAM l)
{
    survey *S = (survey *)l;
    DWORD pid = 0;
    sv_proc *p;
    if (!p_isvis(w)) return TRUE;
    p_gwtpid(w, &pid);
    if ((p = proc_of(S, pid)) != 0) p->window = 1;
    return TRUE;
}

static void look_windows(survey *S)
{
    ENUMW ew = (ENUMW)(void *)fn("user32.dll", "EnumWindows");
    p_isvis = (ISVIS)(void *)fn("user32.dll", "IsWindowVisible");
    p_gwtpid = (GWTPID)(void *)fn("user32.dll", "GetWindowThreadProcessId");
    if (ew && p_isvis && p_gwtpid) ew(window_cb, (LPARAM)S);
}

/* ---------------- modules: only those that hint at I/O, and the vendor's own ---------------- */

static const struct { const char *name; u32 cls; const char *what; } hints[] = {
    {"ws2_32.dll", M_NET, "Winsock: network"},
    {"wsock32.dll", M_NET, "Winsock 1: network"},
    {"wininet.dll", M_NET, "WinINet: HTTP/FTP client"},
    {"winhttp.dll", M_NET, "WinHTTP: HTTP client"},
    {"libeay32.dll", M_TLS, "OpenSSL: encryption (TLS)"},
    {"ssleay32.dll", M_TLS, "OpenSSL: encryption (TLS)"},
    {"libssl", M_TLS, "OpenSSL: encryption (TLS)"},
    {"libcrypto", M_TLS, "OpenSSL: encryption"},
    {"(ssl)", M_TLS, "SSL/TLS library (OpenSSL may be built into it)"},   /* any other name with "ssl" in it */
    {"hid.dll", M_USB, "HID: USB HID devices"},
    {"winusb.dll", M_USB, "WinUSB: USB devices"},
    {"libusb", M_USB, "libusb: USB devices"},
    {"ftd2xx", M_USB, "FTDI D2XX: USB-serial chip, driven directly"},
    {"siusbxp.dll", M_USB, "Silicon Labs USBXpress: USB"},
    {"cyapi", M_USB, "Cypress USB"},
    {"mscomm32.ocx", M_SERIAL, "MSComm: serial ports"},
    {"visa32.dll", M_GPIB, "VISA: instrument I/O (GPIB, USB, LAN, serial)"},
    {"visa64.dll", M_GPIB, "VISA: instrument I/O (GPIB, USB, LAN, serial)"},
    {"gpib-32.dll", M_GPIB, "NI-488.2: GPIB"},
    {"ni4882.dll", M_GPIB, "NI-488.2: GPIB"},
    {"nicaiu.dll", M_DAQ, "NI-DAQmx: data acquisition card"},
    {"nidaq32.dll", M_DAQ, "NI-DAQ: data acquisition card"},
    {"inpout32.dll", M_PORTIO, "InpOut32: direct port I/O"},
    {"inpoutx64.dll", M_PORTIO, "InpOut: direct port I/O"},
    {"dlportio.dll", M_PORTIO, "DriverLINX: direct port I/O"},
    {"winio", M_PORTIO, "WinIo: direct port I/O"},
    {"giveio", M_PORTIO, "GiveIO: direct port I/O"},
    {"tvicport.dll", M_PORTIO, "TVicPort: direct port I/O"},
    {"io.dll", M_PORTIO, "direct port I/O"},
    {"mscoree.dll", M_DOTNET, ".NET program"},
    {0, 0, 0}};

static int hint_of(const char *base)
{
    int i;
    const char *q;
    for (i = 0; hints[i].name; i++) {
        const char *h = hints[i].name;
        u32 n = (u32)strlen(h);
        if (h[0] == '(') continue;
        if (h[n - 4] == '.' ? ieq(base, h) : ipre(base, h)) return i;
    }
    for (q = base; *q; q++)         /* e.g. a vendor's VENDOR.DLL, which carries OpenSSL 1.0.1 inside */
        if ((q[0] | 32) == 's' && (q[1] | 32) == 's' && (q[2] | 32) == 'l')
            for (i = 0; hints[i].name; i++) if (!strcmp(hints[i].name, "(ssl)")) return i;
    return -1;
}

static void add_module(survey *S, u32 pid, const char *path, u32 cls)
{
    u32 i;
    for (i = 0; i < S->nm; i++) if (S->m[i].pid == pid && ieq(S->m[i].path, path)) return;
    if (S->nm == MAXM) return;
    S->m[S->nm].pid = pid;
    S->m[S->nm].cls = cls;
    cpy(S->m[S->nm].path, path, sizeof S->m[S->nm].path);
    S->nm++;
}

static void look_modules(survey *S, sv_proc *p)
{
    TSNAP snap = (TSNAP)(void *)fn("kernel32.dll", "CreateToolhelp32Snapshot");
    TMWALK first = (TMWALK)(void *)fn("kernel32.dll", "Module32First");
    TMWALK next = (TMWALK)(void *)fn("kernel32.dll", "Module32Next");
    MODULEENTRY32 me;
    HANDLE h = INVALID_HANDLE_VALUE;
    u32 wl = (u32)strlen(S->windir), pl = p->path[0] ? (u32)(base_of(p->path) - p->path) : 0;
    int tries, k = 0;
    if (!snap || !first || !next) return;
    for (tries = 0; tries < 3 && h == INVALID_HANDLE_VALUE; tries++)      /* ERROR_BAD_LENGTH happens: retry */
#ifdef _WIN64
        h = snap(TH32CS_SNAPMODULE | 0x10 /* TH32CS_SNAPMODULE32 */, p->pid);
#else
        h = snap(TH32CS_SNAPMODULE, p->pid);
#endif
    if (h == INVALID_HANDLE_VALUE) { p->mods_failed = 1; return; }
    p->mods_failed = 0;
    memset(&me, 0, sizeof me);
    me.dwSize = sizeof me;
    if (first(h, &me)) do {
        const char *b = base_of(me.szExePath);
        int hi = hint_of(b);
        if (k++ == 0 || ieq(b, p->name)) {             /* the program itself */
            if (!p->path[0]) cpy(p->path, me.szExePath, sizeof p->path);
            pl = (u32)(base_of(p->path) - p->path);     /* its folder, with the backslash */
            continue;
        }
        if (hi >= 0) { p->hints |= hints[hi].cls; add_module(S, p->pid, me.szExePath, hints[hi].cls); }
        else if (pl && ipren(me.szExePath, p->path, pl) && !(wl && ipre(me.szExePath, S->windir) && me.szExePath[wl] == '\\'))
            add_module(S, p->pid, me.szExePath, M_VENDOR);      /* from the program's own folder */
    } while (next(h, &me));
    CloseHandle(h);
    p->mods_done = 1;
}

/* ---------------- handles (findscan.c) ---------------- */

static void add_handle(survey *S, u32 pid, u16 kind, u16 dtype, const char *name)
{
    u32 i;
    sv_handle *h;
    for (i = 0; i < S->nh; i++) {
        h = &S->h[i];
        if (h->pid == pid && h->kind == kind && ieq(h->name, name)) {
            if (h->last != S->looks) { h->seen++; h->last = S->looks; }
            return;
        }
    }
    if (S->nh == MAXH) return;
    h = &S->h[S->nh++];
    h->pid = pid; h->kind = kind; h->dtype = dtype;
    h->seen = 1; h->first = h->last = S->looks;
    cpy(h->name, name, sizeof h->name);
}

static void look_handles(survey *S)
{
    fs_stats st;
    int n, i;
    u32 k;
    if (!S->fs_ok || fs_scan(0, 0, &st) < 0) return;
    S->stuck = st.stuck;
    S->handles_seen = st.handles;
    n = fs_list(S->any, MAXANY);
    for (k = 0; k < S->np; k++) S->p[k].cur_sockets = S->p[k].cur_anon = 0;
    for (i = 0; i < n; i++) {
        fs_any *a = &S->any[i];
        const char *nm = a->name;
        sv_proc *p = proc_of(S, a->pid);
        if (fs_skipped(a->pid)) continue;
        if (a->kind == FS_SERIAL) { add_handle(S, a->pid, H_SERIAL, a->dtype, nm[0] ? nm : "a serial port"); continue; }
        if (ipre(nm, "\\device\\afd") || (a->dtype == 0x12 && !nm[0])) { if (p) p->cur_sockets++; continue; }
        if (ipre(nm, "\\device\\namedpipe")) {
            const char *r = nm + 17;
            if (*r == '\\') r++;
            if (!*r || ipre(r, "win32pipes.")) { if (p) p->cur_anon++; }
            else add_handle(S, a->pid, H_PIPE, a->dtype, nm);
            continue;
        }
        if (!ipre(nm, "\\device\\") || !nm[8]) continue;
        {
            const char *d = nm + 8;
            sv_pnp *pp = pnp_of(S, nm);
            if (pnp_usb(pp) || devname_usb(d) || ipre(d, "usbpdo") || ipre(d, "_hid")) add_handle(S, a->pid, H_USB, a->dtype, nm);
            else if (a->kind == FS_DEVICE) add_handle(S, a->pid, H_CARD, a->dtype, nm);
            else if (!devname_windows(d) && !ipre(d, "physicalmemory")) add_handle(S, a->pid, H_DEV, a->dtype, nm);
        }
    }
    for (k = 0; k < S->np; k++) {
        if (S->p[k].cur_sockets > S->p[k].sockets) S->p[k].sockets = S->p[k].cur_sockets;
        if (S->p[k].cur_anon > S->p[k].anon_pipes) S->p[k].anon_pipes = S->p[k].cur_anon;
    }
}

/* ---------------- network endpoints ---------------- */

typedef DWORD (WINAPI *GETX)(PVOID, PDWORD, BOOL, ULONG, int, ULONG);
typedef DWORD (WINAPI *ALLOCX)(PVOID *, BOOL, HANDLE, DWORD, DWORD);
typedef DWORD (WINAPI *GETT)(PVOID, PDWORD, BOOL);

static u16 nport(u32 p) { return (u16)(((p & 0xff) << 8) | ((p >> 8) & 0xff)); }

static void add_ep(survey *S, u32 pid, u8 proto, u8 state, const u8 *la, u32 lp, const u8 *ra, u32 rp)
{
    u32 i, al = proto > 2 ? 16 : 4;
    sv_ep *e;
    if (pid == 0) return;                   /* TIME_WAIT and the like: nobody's */
    if (proto == 1 && (state == 11 /* TIME_WAIT */ || state == 12)) return;
    for (i = 0; i < S->ne; i++) {
        e = &S->e[i];
        if (e->pid == pid && e->proto == proto && e->lport == nport(lp) && e->rport == nport(rp) &&
            !memcmp(e->la, la, al) && !memcmp(e->ra, ra, al)) {
            if (e->last != S->looks) { e->seen++; e->last = S->looks; }
            e->state = state;
            return;
        }
    }
    if (S->ne == MAXE) return;
    e = &S->e[S->ne++];
    memset(e, 0, sizeof *e);
    e->pid = pid; e->proto = proto; e->state = state;
    e->lport = nport(lp); e->rport = nport(rp);
    memcpy(e->la, la, al); memcpy(e->ra, ra, al);
    e->seen = 1; e->first = e->last = S->looks;
}

static void *get_ext(GETX f, ULONG af, int cls)
{
    DWORD sz = 0;
    int i;
    for (i = 0; i < 4; i++) {
        void *t;
        DWORD r = f(0, &sz, FALSE, af, cls, 0);
        if (r != 122 /* ERROR_INSUFFICIENT_BUFFER */ && r != 0) return 0;
        sz += 4096;
        if (!(t = rt_alloc(sz))) return 0;
        r = f(t, &sz, FALSE, af, cls, 0);
        if (r == 0) return t;
        rt_free(t);
        if (r != 122) return 0;
    }
    return 0;
}

static void look_net(survey *S)
{
    GETX gt = (GETX)(void *)fn("iphlpapi.dll", "GetExtendedTcpTable");
    GETX gu = (GETX)(void *)fn("iphlpapi.dll", "GetExtendedUdpTable");
    static const u8 zero[16];
    u32 i;
    DWORD *t;
    if (gt && gu) {
        S->net_mode = 1;
        if ((t = get_ext(gt, 2 /* AF_INET */, 5 /* TCP_TABLE_OWNER_PID_ALL */)) != 0) {
            for (i = 0; i < t[0]; i++) {
                DWORD *r = t + 1 + i * 6;           /* state, local addr, local port, remote addr, remote port, pid */
                add_ep(S, r[5], 1, (u8)r[0], (u8 *)&r[1], r[2], (u8 *)&r[3], r[4]);
            }
            rt_free(t);
        }
        if ((t = get_ext(gu, 2, 1 /* UDP_TABLE_OWNER_PID */)) != 0) {
            for (i = 0; i < t[0]; i++) {
                DWORD *r = t + 1 + i * 3;           /* local addr, local port, pid */
                add_ep(S, r[2], 2, 0, (u8 *)&r[0], r[1], zero, 0);
            }
            rt_free(t);
        }
        if ((t = get_ext(gt, 23 /* AF_INET6 */, 5)) != 0) {
            for (i = 0; i < t[0]; i++) {             /* 56 bytes: local[16], scope, port, remote[16], scope, port, state, pid */
                u8 *r = (u8 *)(t + 1) + i * 56;
                DWORD *d1 = (DWORD *)(r + 16), *d2 = (DWORD *)(r + 40);
                add_ep(S, d2[3], 3, (u8)d2[2], r, d1[1], r + 24, d2[1]);
            }
            rt_free(t);
        }
        if ((t = get_ext(gu, 23, 1)) != 0) {
            for (i = 0; i < t[0]; i++) {             /* 28 bytes: local[16], scope, port, pid */
                u8 *r = (u8 *)(t + 1) + i * 28;
                DWORD *d = (DWORD *)(r + 16);
                add_ep(S, d[2], 4, 0, r, d[1], zero, 0);
            }
            rt_free(t);
        }
        return;
    }
    {   /* Windows XP before SP2 */
        ALLOCX at = (ALLOCX)(void *)fn("iphlpapi.dll", "AllocateAndGetTcpExTableFromStack");
        ALLOCX au = (ALLOCX)(void *)fn("iphlpapi.dll", "AllocateAndGetUdpExTableFromStack");
        HANDLE heap = GetProcessHeap();
        if (at && au) {
            S->net_mode = 2;
            t = 0;
            if (!at((PVOID *)&t, FALSE, heap, 0, 2) && t) {
                for (i = 0; i < t[0]; i++) {
                    DWORD *r = t + 1 + i * 6;
                    add_ep(S, r[5], 1, (u8)r[0], (u8 *)&r[1], r[2], (u8 *)&r[3], r[4]);
                }
                HeapFree(heap, 0, t);
            }
            t = 0;
            if (!au((PVOID *)&t, FALSE, heap, 0, 2) && t) {
                for (i = 0; i < t[0]; i++) {
                    DWORD *r = t + 1 + i * 3;
                    add_ep(S, r[2], 2, 0, (u8 *)&r[0], r[1], zero, 0);
                }
                HeapFree(heap, 0, t);
            }
            return;
        }
    }
    {   /* Windows 2000, NT 4: connections without their program */
        GETT tt = (GETT)(void *)fn("iphlpapi.dll", "GetTcpTable");
        DWORD sz = 0;
        if (!tt) return;
        S->net_mode = 3;
        if (tt(0, &sz, FALSE) != 122 || !sz) return;
        sz += 4096;
        if (!(t = rt_alloc(sz))) return;
        if (!tt(t, &sz, FALSE))
            for (i = 0; i < t[0]; i++) {
                DWORD *r = t + 1 + i * 5;           /* state, local addr, local port, remote addr, remote port */
                add_ep(S, 0xffffffffu, 1, (u8)r[0], (u8 *)&r[1], r[2], (u8 *)&r[3], r[4]);
            }
        rt_free(t);
    }
}

static int ep_loopback(const sv_ep *e, const u8 *a)
{
    static const u8 one6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    if (e->proto <= 2) return a[0] == 127;
    return !memcmp(a, one6, 16) || (!memcmp(a, one6, 10) && a[10] == 0xff && a[11] == 0xff && a[12] == 127);
}

static int ep_zero(const sv_ep *e, const u8 *a)
{
    u32 i, n = e->proto > 2 ? 16 : 4;
    for (i = 0; i < n; i++) if (a[i]) return 0;
    return 1;
}

static void sb_addr(sbuf *b, const sv_ep *e, const u8 *a, u16 port)
{
    if (e->proto <= 2) {
        sb_u32(b, a[0]); sb_putc(b, '.'); sb_u32(b, a[1]); sb_putc(b, '.');
        sb_u32(b, a[2]); sb_putc(b, '.'); sb_u32(b, a[3]);
    } else {
        int i, z0 = -1, zl = 0;
        sb_putc(b, '[');
        for (i = 0; i < 8; i++) {           /* longest run of zero groups becomes "::" */
            int k = i;
            while (k < 8 && !a[2 * k] && !a[2 * k + 1]) k++;
            if (k - i > zl && k - i > 1) { z0 = i; zl = k - i; }
            if (k > i) i = k - 1;
        }
        for (i = 0; i < 8; i++) {
            if (i == z0) { sb_str(b, "::"); i += zl - 1; continue; }
            if (i && i != z0 + zl) sb_putc(b, ':');
            sb_hex32(b, (u32)(a[2 * i] << 8 | a[2 * i + 1]), 1);
        }
        sb_putc(b, ']');
    }
    sb_putc(b, ':');
    sb_u32(b, port);
}

static const char *tcp_state(u8 s)
{
    static const char *const n[] = {"", "closed", "listening", "connecting", "connecting", "connected",
                                    "closing", "closing", "closing", "closing", "closing", "closed", "closed"};
    return s < 13 ? n[s] : "";
}

/* the process at the other end of a connection on this PC (its local port is our remote one) */
static sv_ep *other_end(survey *S, const sv_ep *e)
{
    u32 i;
    for (i = 0; i < S->ne; i++) {
        sv_ep *o = &S->e[i];
        if (o != e && o->proto == e->proto && o->lport == e->rport && o->pid != e->pid &&
            (o->rport == e->lport || o->state == 2)) return o;
    }
    return 0;
}

/* ---------------- report ---------------- */

typedef struct { int prio; u32 pid; int window; char *text; } rec;
#define MAXREC 64

static const char *pname(survey *S, u32 pid)
{
    sv_proc *p = proc_of(S, pid);
    return p ? p->name : "a program";
}

static void seen_words(survey *S, sbuf *b, u32 seen)
{
    if (seen >= S->looks) return;
    sb_str(b, " (seen in "); sb_u32(b, seen); sb_str(b, " of "); sb_u32(b, S->looks); sb_str(b, " looks)");
}

static int tls_port(u16 p) { return p == 443 || p == 8443 || p == 4443 || p == 636 || p == 993 || p == 995 || p == 5986; }

static void add_rec(rec *r, int *nr, int prio, sv_proc *p, sbuf *t)
{
    if (*nr >= MAXREC || !t->p) { sb_free(t); return; }
    r[*nr].prio = prio;
    r[*nr].pid = p->pid;
    r[*nr].window = p->window;
    r[*nr].text = t->p;             /* the buffer moves into the list */
    (*nr)++;
}

static void start_rec(sbuf *t, sv_proc *p)
{
    sb_init(t, 300);
    sb_str(t, p->name);
}

static int ghost_listen(survey *S, const sv_ep *e);

/* the best way to record each program that showed anything; one line per program */
static void recommend(survey *S, sv_proc *p, rec *r, int *nr)
{
    u32 i;
    sbuf t;
    sv_handle *best = 0;
    sv_ep *net = 0, *loop = 0, *listen = 0, *udp = 0;
    int nser = 0, ncard = 0;
    for (i = 0; i < S->nh; i++) {
        sv_handle *h = &S->h[i];
        if (h->pid != p->pid) continue;
        if (h->kind == H_SERIAL) { nser++; if (!best || best->kind != H_SERIAL) best = h; }
        else if (h->kind == H_CARD) { ncard++; if (!best || best->kind > H_CARD) best = h; }
        else if (h->kind == H_USB) { if (!best || best->kind > H_USB) best = h; }
        else if (h->kind == H_DEV) { if (!best || best->kind > H_DEV) best = h; }
    }
    for (i = 0; i < S->ne; i++) {
        sv_ep *e = &S->e[i];
        if (e->pid != p->pid) continue;
        if (e->proto & 1) {
            if (e->state == 2) { if (!listen && !ghost_listen(S, e)) listen = e; }
            else if (ep_zero(e, e->ra)) continue;
            else if (ep_loopback(e, e->ra)) { if (!loop || (other_end(S, e) && !other_end(S, loop))) loop = e; }
            else if (!net || (e->state == 5 && net->state != 5)) net = e;
        } else if (!udp && !ep_loopback(e, e->la)) udp = e;
    }
    if (best && best->kind == H_SERIAL) {
        start_rec(&t, p);
        sb_str(&t, " holds "); sb_str(&t, best->name);
        if (nser > 1) { sb_str(&t, " (and "); sb_u32(&t, (u32)nser - 1); sb_str(&t, " more serial port(s))"); }
        sb_str(&t, ": tick Serial and press Record.");
        add_rec(r, nr, 1, p, &t);
    } else if (best && best->kind == H_CARD) {
        start_rec(&t, p);
        sb_str(&t, " holds "); sb_str(&t, best->name); sb_str(&t, " (");
        driver_words(S, &t, best->name, 0);
        sb_str(&t, "): tick Interface card and press Record.");
        if (ncard > 1) { sb_str(&t, " It holds "); sb_u32(&t, (u32)ncard - 1); sb_str(&t, " more such device(s); Tick listens to all of them."); }
        add_rec(r, nr, 2, p, &t);
    } else if (best && best->kind == H_USB) {
        start_rec(&t, p);
        sb_str(&t, " holds the USB device "); sb_str(&t, best->name); sb_str(&t, " (");
        driver_words(S, &t, best->name, 1);
        sb_str(&t, "): tick USB, then Settings... > Start a program... and choose "); sb_str(&t, p->name);
        sb_str(&t, " (Tick does not find USB programs by itself yet; it then records the devices the program opens).");
        add_rec(r, nr, 3, p, &t);
    } else if (net) {
        start_rec(&t, p);
        sb_str(&t, " talks TCP to "); sb_addr(&t, net, net->ra, net->rport);
        sb_str(&t, ": use the mirroring switch / Network (LibreTap on the laptop, the switch between the PC and the "
                   "instrument), or tick Network, then Settings... > Start a program... and choose ");
        sb_str(&t, p->name); sb_putc(&t, '.');
        if (p->hints & M_TLS)
            sb_str(&t, " The connection is probably encrypted (TLS): a mirror shows who talks when and how much, not what "
                       "is said. The program has an SSL/TLS library loaded (see its modules below): with Network ticked, "
                       "Tick also records what it says before encryption when that library is OpenSSL (a DLL, or "
                       "OpenSSL 0.9.8-1.0.2 built into another DLL).");
        else if (tls_port(net->rport))
            sb_str(&t, " The connection is probably encrypted (TLS): a mirror shows who talks when and how much, not what "
                       "is said. No SSL/TLS library was seen loaded; if OpenSSL is built into the program itself, Tick cannot show "
                       "the connection decrypted.");
        add_rec(r, nr, 4, p, &t);
    } else if (best && best->kind == H_DEV) {
        start_rec(&t, p);
        sb_str(&t, " holds "); sb_str(&t, best->name); sb_str(&t, " (");
        driver_words(S, &t, best->name, 0);
        sb_str(&t, "), which Tick's Interface card finder does not take for a card (Windows device type 0x");
        sb_hex32(&t, best->dtype, 2);
        sb_str(&t, ", or other programs hold it too): tick Interface card and press Record; if Tick does not find "
                   "it, use Settings... > Start a program... and choose ");
        sb_str(&t, p->name); sb_putc(&t, '.');
        add_rec(r, nr, 5, p, &t);
    } else if (p->hints & M_PORTIO) {
        start_rec(&t, p);
        sb_str(&t, " loads a direct port I/O library: it reads and writes the card's registers itself, which passes no "
                   "call Tick can record. Record the screen (TickEyes) and look for a cable to tap.");
        add_rec(r, nr, 6, p, &t);
    } else if (loop) {
        sv_ep *o = other_end(S, loop);
        start_rec(&t, p);
        sb_str(&t, " talks to ");
        sb_str(&t, o ? pname(S, o->pid) : "another program");
        sb_str(&t, " on this PC (TCP port "); sb_u32(&t, loop->rport);
        sb_str(&t, "): the instrument link is probably in ");
        sb_str(&t, o ? pname(S, o->pid) : "that program");
        if (o && proc_of(S, o->pid) && proc_of(S, o->pid)->skip)
            sb_str(&t, " (a Windows service: Tick does not look into services)");
        sb_str(&t, "; see its lines below.");
        add_rec(r, nr, 7, p, &t);
    } else if (listen || udp) {
        sv_ep *e = listen ? listen : udp;
        start_rec(&t, p);
        sb_str(&t, listen ? " waits for TCP connections on port " : " has UDP port ");
        sb_u32(&t, e->lport);
        sb_str(&t, listen ? "" : " open");
        sb_str(&t, " but no connection was seen: if the instrument is on the network, press Find out again while "
                   "the program measures, or use the mirroring switch / Network.");
        add_rec(r, nr, 8, p, &t);
    } else if (p->hints & (M_GPIB | M_USB | M_DAQ | M_SERIAL)) {
        start_rec(&t, p);
        sb_str(&t, " loads ");
        sb_str(&t, (p->hints & M_GPIB) ? "an instrument I/O library (VISA/GPIB)" : (p->hints & M_DAQ) ? "a data acquisition library"
                   : (p->hints & M_SERIAL) ? "a serial port control" : "a USB library");
        sb_str(&t, " but held no port, device or connection while Tick looked: press Find out again while it talks to "
                   "the instrument (start a measurement during the 20 s).");
        add_rec(r, nr, 9, p, &t);
    }
}

/* Windows XP lists the local port of every connected TCP socket a second time, as "listening" */
static int ghost_listen(survey *S, const sv_ep *e)
{
    u32 i;
    if (!(e->proto & 1) || e->state != 2) return 0;
    for (i = 0; i < S->ne; i++) {
        const sv_ep *o = &S->e[i];
        if (o != e && o->pid == e->pid && o->proto == e->proto && o->lport == e->lport && o->state != 2) return 1;
    }
    return 0;
}

static void report_process(survey *S, sbuf *b, sv_proc *p)
{
    u32 i, n;
    sb_str(b, p->name); sb_str(b, " (process "); sb_u32(b, p->pid);
    if (p->path[0]) { sb_str(b, ", "); sb_str(b, p->path); }
    sb_putc(b, ')');
    if (p->window) sb_str(b, ", has a window");
    if (p->last + 1 < S->looks) sb_str(b, ", ended during the survey");
    if (p->first > 0) sb_str(b, ", started during the survey");
    nl(b);
    for (i = 0; i < S->nh; i++) {
        sv_handle *h = &S->h[i];
        if (h->pid != p->pid || h->kind == H_PIPE) continue;
        sb_str(b, h->kind == H_SERIAL ? "  Serial port: " : h->kind == H_USB ? "  USB device: " : "  Device: ");
        sb_str(b, h->name);
        if (h->kind != H_SERIAL) {
            sb_str(b, " - ");
            driver_words(S, b, h->name, 1);
            if (h->kind == H_CARD) sb_str(b, " [Interface card finds this]");
        }
        seen_words(S, b, h->seen);
        nl(b);
    }
    for (i = 0; i < S->ne; i++) {
        sv_ep *e = &S->e[i];
        if (e->pid != p->pid || ghost_listen(S, e)) continue;
        sb_str(b, (e->proto & 1) ? "  TCP " : "  UDP ");
        sb_addr(b, e, e->la, e->lport);
        if ((e->proto & 1) && e->state != 2 && !ep_zero(e, e->ra)) {
            sv_ep *o;
            sb_str(b, " -> ");
            sb_addr(b, e, e->ra, e->rport);
            if (ep_loopback(e, e->ra) && (o = other_end(S, e)) != 0) { sb_str(b, " ("); sb_str(b, pname(S, o->pid)); sb_putc(b, ')'); }
        }
        if (e->proto & 1) { sb_putc(b, ' '); sb_str(b, tcp_state(e->state)); }
        else sb_str(b, " open");
        seen_words(S, b, e->seen);
        nl(b);
    }
    if (p->sockets) { sb_str(b, "  Network sockets open: "); sb_u32(b, p->sockets); nl(b); }
    for (i = n = 0; i < S->nh; i++) {
        sv_handle *h = &S->h[i];
        if (h->pid != p->pid || h->kind != H_PIPE) continue;
        if (n++ == 20) { sb_str(b, "  (more named pipes left out)"); nl(b); }
        if (n > 20) continue;
        sb_str(b, "  Named pipe: "); sb_str(b, h->name + 17);
        seen_words(S, b, h->seen);
        nl(b);
    }
    if (p->anon_pipes) { sb_str(b, "  Unnamed pipes: "); sb_u32(b, p->anon_pipes); nl(b); }
    for (i = n = 0; i < S->nm; i++) {
        sv_mod *m = &S->m[i];
        sv_ver *v;
        int hi;
        if (m->pid != p->pid || m->cls == M_VENDOR) continue;
        hi = hint_of(base_of(m->path));
        v = file_version(S, m->path);
        sb_str(b, "  Module: "); sb_str(b, base_of(m->path)); ver_words(b, v);
        if (hi >= 0) { sb_str(b, " - "); sb_str(b, hints[hi].what); }
        nl(b);
    }
    for (i = n = 0; i < S->nm; i++) {
        sv_mod *m = &S->m[i];
        if (m->pid != p->pid || m->cls != M_VENDOR || microsoft(file_version(S, m->path))) continue;
        if (n++ == 25) { sb_str(b, "  (more of its own modules left out)"); nl(b); }
        if (n > 25) continue;
        sb_str(b, "  Its own module: "); sb_str(b, m->path); ver_words(b, file_version(S, m->path));
        nl(b);
    }
    if (p->mods_failed && !p->mods_done) { sb_str(b, "  (its modules could not be listed)"); nl(b); }
}

static int has_findings(survey *S, sv_proc *p)
{
    u32 i;
    if (p->sockets || (p->hints & (M_USB | M_SERIAL | M_GPIB | M_PORTIO | M_DAQ))) return 1;
    for (i = 0; i < S->nh; i++) if (S->h[i].pid == p->pid) return 1;
    for (i = 0; i < S->ne; i++) if (S->e[i].pid == p->pid) return 1;
    return 0;
}

static void report_os(sbuf *b)
{
    OSVERSIONINFOA v;
    typedef BOOL (WINAPI *ISW)(HANDLE, PBOOL);
    ISW isw = (ISW)(void *)fn("kernel32.dll", "IsWow64Process");
    BOOL w = FALSE;
    typedef LONG (WINAPI *RGV)(OSVERSIONINFOW *);
    RGV rgv = (RGV)(void *)fn("ntdll.dll", "RtlGetVersion");
    OSVERSIONINFOW vw;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    GetVersionExA(&v);
    memset(&vw, 0, sizeof vw);
    vw.dwOSVersionInfoSize = sizeof vw;
    if (rgv && rgv(&vw) == 0) {             /* the real version: GetVersionEx says 6.2 on Windows 10 and 11 */
        v.dwMajorVersion = vw.dwMajorVersion;
        v.dwMinorVersion = vw.dwMinorVersion;
        v.dwBuildNumber = vw.dwBuildNumber;
    }
    sb_str(b, "Windows "); sb_u32(b, v.dwMajorVersion); sb_putc(b, '.'); sb_u32(b, v.dwMinorVersion);
    sb_str(b, " build "); sb_u32(b, v.dwBuildNumber & 0xffff);
    if (v.szCSDVersion[0]) { sb_putc(b, ' '); sb_str(b, v.szCSDVersion); }
#ifdef _WIN64
    (void)isw; (void)w;
    sb_str(b, ", 64-bit");
#else
    sb_str(b, isw && isw(GetCurrentProcess(), &w) && w ? ", 64-bit" : ", 32-bit");
#endif
}

static void build_report(survey *S, sbuf *b)
{
    rec *r = rt_alloc(MAXREC * (u32)sizeof(rec));
    int nr = 0, k, j, nothing = 0, ndenied = 0;
    u32 i, nskip = 0;
    char host[64];
    DWORD hl = sizeof host;
    SYSTEMTIME st;
    if (!r) { sb_str(b, "Out of memory."); return; }
    GetLocalTime(&st);
    if (!GetComputerNameA(host, &hl)) host[0] = 0;
    sb_str(b, TICK_NAME " - Find out (a read-only survey)"); nl(b);
    sb_str(b, "PC "); sb_str(b, host[0] ? host : "?"); sb_str(b, ", "); report_os(b); nl(b);
    sb_u32w(b, st.wYear, 4); sb_putc(b, '-'); sb_u32w(b, st.wMonth, 2); sb_putc(b, '-'); sb_u32w(b, st.wDay, 2);
    sb_putc(b, ' '); sb_u32w(b, st.wHour, 2); sb_putc(b, ':'); sb_u32w(b, st.wMinute, 2);
    sb_str(b, ": "); sb_u32(b, S->looks); sb_str(b, " looks over "); sb_u32(b, (S->looks - 1) * 2); sb_str(b, " s."); nl(b);
    sb_str(b, "Tick only looked: it read Windows' lists of open handles, network connections, modules and drivers. "
              "Nothing was loaded into any program and nothing was sent anywhere.");
    nl(b); nl(b);

    for (i = 0; i < S->np; i++) if (!S->p[i].skip) recommend(S, &S->p[i], r, &nr);
    /* best first: the kind of link, then a program with a window */
    for (k = 1; k < nr; k++)
        for (j = k; j > 0 && (r[j].prio < r[j - 1].prio || (r[j].prio == r[j - 1].prio && r[j].window > r[j - 1].window)); j--) {
            rec t = r[j]; r[j] = r[j - 1]; r[j - 1] = t;
        }
    sb_str(b, "RECOMMENDATION"); nl(b);
    if (!nr) {
        sb_str(b, "No program held a serial port, an interface card's device, a USB device or a network connection while "
                  "Tick looked. Start the vendor program, connect it to the instrument (or start a measurement) and press "
                  "Find out again while it works.");
        nl(b);
    } else {
        sb_str(b, r[0].text); nl(b);
        if (nr > 1) { nl(b); sb_str(b, "Also found:"); nl(b); }
        for (k = 1; k < nr; k++) {              /* the same line for several copies of a program: once */
            int same = 1, dup = 0;
            for (j = 0; j < nr; j++) if (j != k && !lstrcmpA(r[j].text, r[k].text)) { if (j < k) dup = 1; same++; }
            if (dup) continue;
            sb_str(b, "- "); sb_str(b, r[k].text);
            if (same > 1) { sb_str(b, " ("); sb_u32(b, (u32)same); sb_str(b, " copies of it)"); }
            nl(b);
        }
    }
    for (i = 0; i < S->np; i++) if (!S->p[i].skip && S->p[i].denied) ndenied++;
    if (ndenied) {
        sb_str(b, "Tick could not look into:");
        for (i = 0; i < S->np; i++) if (!S->p[i].skip && S->p[i].denied) { sb_putc(b, ' '); sb_str(b, S->p[i].name); }
        sb_str(b, ". If the instrument's program is among them, start Tick as administrator and press Find out again.");
        nl(b);
    }
    nl(b);

    sb_str(b, "PROGRAMS (Windows' own programs and services are left out)"); nl(b);
    for (i = 0; i < S->np; i++) {
        sv_proc *p = &S->p[i];
        if (p->skip || !has_findings(S, p)) continue;
        report_process(S, b, p);
        nl(b);
    }
    for (i = 0; i < S->np; i++) {
        sv_proc *p = &S->p[i];
        if (p->skip) { nskip++; continue; }
        if (has_findings(S, p)) continue;
        {
            u32 k, same = 0, before = 0;
            for (k = 0; k < S->np; k++)
                if (!S->p[k].skip && ieq(S->p[k].name, p->name) && !has_findings(S, &S->p[k])) { if (k < i) before = 1; same++; }
            if (before) continue;               /* named once, with the number of copies */
            sb_str(b, nothing++ ? ", " : "Nothing found in: ");
            sb_str(b, p->name);
            if (same > 1) { sb_str(b, " ("); sb_u32(b, same); sb_str(b, " times)"); }
        }
        if (p->denied) sb_str(b, " (could not look into it)");
    }
    if (nothing) { sb_putc(b, '.'); nl(b); }
    if (S->net_mode == 3) {
        u32 n = 0;
        sb_str(b, "Network connections on this PC (this Windows does not say which program holds them):"); nl(b);
        for (i = 0; i < S->ne; i++) {
            sv_ep *e = &S->e[i];
            if (e->pid != 0xffffffffu || e->state == 2 || ep_zero(e, e->ra)) continue;
            sb_str(b, "  TCP "); sb_addr(b, e, e->la, e->lport); sb_str(b, " -> "); sb_addr(b, e, e->ra, e->rport);
            sb_putc(b, ' '); sb_str(b, tcp_state(e->state)); seen_words(S, b, e->seen); nl(b);
            n++;
        }
        if (!n) { sb_str(b, "  none"); nl(b); }
    }
    nl(b);

    sb_str(b, "KERNEL DRIVERS NOT FROM MICROSOFT (loaded now; an interface card's driver would be among them)"); nl(b);
    if (!S->drv_ok) { sb_str(b, "  The list of drivers is not available on this Windows."); nl(b); }
    else {
        u32 n = 0;
        for (i = 0; i < S->nd; i++) {
            sv_ver *v = file_version(S, S->d[i].path);
            if (microsoft(v)) continue;
            sb_str(b, "  "); sb_str(b, S->d[i].base); sb_str(b, "  "); sb_str(b, S->d[i].path); ver_words(b, v); nl(b);
            n++;
        }
        if (!n) { sb_str(b, "  none"); nl(b); }
        sb_str(b, "  ("); sb_u32(b, S->nd_all); sb_str(b, " drivers loaded in all)"); nl(b);
    }
    nl(b);

    sb_str(b, "HOW TICK LOOKED"); nl(b);
    if (S->fs_ok) {
        sb_str(b, "  Open handles: "); sb_u32(b, S->handles_seen); sb_str(b, " in the system at the last look");
        if (S->stuck) { sb_str(b, "; "); sb_u32(b, S->stuck); sb_str(b, " handle(s) did not answer within a second (a pipe or port with a read pending) and were left out"); }
        nl(b);
    } else { sb_str(b, "  Open handles: not available on this Windows (needs Windows 2000 or later)."); nl(b); }
    sb_str(b, "  Network connections with their program: ");
    sb_str(b, S->net_mode == 1 ? "yes" : S->net_mode == 2 ? "yes (Windows XP before SP2)" :
              S->net_mode == 3 ? "not available (Windows 2000: connections without their program)" : "not available on this Windows");
    nl(b);
    sb_str(b, "  Plug and Play device names: "); sb_str(b, S->pnp_ok ? "yes" : "not available"); nl(b);
    sb_str(b, "  Left out: "); sb_u32(b, nskip); sb_str(b, " processes (Windows' own, services, other users, Tick)."); nl(b);
    for (k = 0; k < nr; k++) rt_free(r[k].text);
    rt_free(r);
}

/* ---------------- the worker ---------------- */

typedef HANDLE (WINAPI *GSTD)(DWORD);

static void out_str(HANDLE o, const char *s, u32 n)
{
    while (n) {
        DWORD w = 0;
        if (!WriteFile(o, s, n > 65536 ? 65536 : n, &w, 0) || !w) return;
        s += w; n -= w;
    }
}

u32 survey_worker_main(u32 tick_pid, u32 seconds)
{
    GSTD gs = (GSTD)(void *)fn("kernel32.dll", "GetStdHandle");
    HANDLE o = gs ? gs(STD_OUTPUT_HANDLE) : 0;
    survey *S;
    u32 i, looks;
    sbuf b;
    if (!o || o == INVALID_HANDLE_VALUE) return 2;
    S = rt_alloc(sizeof *S);
    if (!S) { out_str(o, "report\r\nOut of memory.\r\n", 26); return 3; }
    if (seconds < 2) seconds = 2;
    if (seconds > 600) seconds = 600;
    looks = seconds / 2 + 1;
    S->self_pid = GetCurrentProcessId();
    S->tick_pid = tick_pid;
    if (!GetWindowsDirectoryA(S->windir, sizeof S->windir)) S->windir[0] = 0;
    i = (u32)strlen(S->windir);
    if (i && S->windir[i - 1] == '\\') S->windir[i - 1] = 0;
    S->fs_ok = fs_init();
    if (S->fs_ok) {
        fs_exclude(tick_pid);
        fs_kinds(FS_SERIAL | FS_DEVICE | FS_ALL);
    }
    load_pnp(S);
    for (S->looks = 0; S->looks < looks; ) {
        DWORD t0 = GetTickCount();
        sb_init(&b, 32);
        look_handles(S);
        look_processes(S);
        look_net(S);
        for (i = 0; i < S->np; i++)            /* modules: when a program is first seen, and at the last look */
            if (!S->p[i].skip && S->p[i].last == S->looks && (!S->p[i].mods_done || S->looks + 1 == looks))
                look_modules(S, &S->p[i]);
        look_windows(S);
        S->looks++;
        sb_str(&b, "progress "); sb_u32(&b, S->looks); sb_putc(&b, ' '); sb_u32(&b, looks); sb_str(&b, "\n");
        if (b.p) out_str(o, b.p, b.len);
        sb_free(&b);
        /* until the next look: the connection tables every 200 ms (cheap), so that a connection that lasts
         * only a moment is seen too, with the program that made it */
        while (S->looks < looks && GetTickCount() - t0 < 2000) {
            DWORD d = GetTickCount() - t0;
            u32 ne = S->ne;
            Sleep(d + 200 < 2000 ? 200 : 2000 - d);
            S->looks--;                         /* counted as part of the look just made */
            look_net(S);
            S->looks++;
            for (i = ne; i < S->ne; i++)
                if (S->e[i].pid != 0xffffffffu && !proc_of(S, S->e[i].pid)) {
                    u32 k, np = S->np;
                    S->looks--;
                    look_processes(S);
                    for (k = np; k < S->np; k++) if (!S->p[k].skip) look_modules(S, &S->p[k]);
                    S->looks++;
                    break;
                }
        }
    }
    load_drivers(S);
    sb_init(&b, 65536);
    sb_str(&b, "report\n");
    build_report(S, &b);
    if (b.p) out_str(o, b.p, b.len);
    sb_free(&b);
    rt_free(S);
    return 0;
}
#endif
