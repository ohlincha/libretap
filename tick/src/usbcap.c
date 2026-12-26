/* usbcap.c - records one USB device with USBPcap (https://github.com/desowin/usbpcap).
 *
 * Tick.exe starts itself once more with administrator rights (/usb-worker, no window; Windows asks once).  The worker
 * runs USBPcapCMD.exe for the one address chosen, reads its output through a pipe and checks every packet's address.
 * It opens no file: Tick, without administrator rights, creates usb.pcap, and the worker takes over that handle.  Tick
 * owns a mutex: given back at Stop, abandoned when Tick crashes; both end the worker, and the worker ends USBPcapCMD (a
 * job object does it if the worker crashes).
 *
 * Keyboards and the like: USBPcap records whole devices, so a device with ANY such part is refused.  What a device is,
 * Windows says (descriptors from the hub, Windows' own hardware ids of all its parts), never its name.  Not known =
 * refused.  An address is given to another device after unplugging, so packets wait in memory until a look at the hubs
 * AFTER them has shown the same device at that address; else they are thrown away. */
#ifndef TICK_SCREEN_ONLY
#include "usbcap.h"
#include <winioctl.h>
#include "syslib.h"
#include "resource.h"

#define MAXDEV 64
typedef struct { int iface, addr; u32 vid, pid; int refused; char name[160]; /* UTF-8 */ } usb_dev;
static usb_dev dev[MAXDEV], chosen;
static int ndev;
static usb_dev want;                    /* the worker looks for this device only */
static int light;                       /* while recording: ask only what the hubs and Windows know, no traffic to the device */
static u32 sig;                         /* changes when anything about the devices looked at changes */
static void sign(const void *d, u32 n) { const u8 *p = d; while (n--) sig = (sig ^ *p++) * 16777619u; }
static char cmd_exe[MAX_PATH], uninst[MAX_PATH];

typedef struct { volatile u32 state, transfers, err, file, iface, addr, vid, pid; } usb_shared;
enum { US_START, US_ON, US_UNPLUGGED, US_FAILED };

/* ---------------- what a device is ---------------- */
static int refuse_class(u32 c, u32 sub, u32 proto)
{   /* boot keyboard/mouse; storage; hub; smart card (PIN); wireless (Bluetooth keyboards) */
    (void)proto;
    return (c == 3 && sub == 1) || c == 8 || c == 9 || c == 0x0b || c == 0xe0;
}
static int refuse_ids(const char *s)
{   /* Windows' ids: keyboard, mouse, game, consumer, system control; generic desktop, keyboard, consumer, digitizer */
    static const char *const bad[] = {"HID_DEVICE_SYSTEM_", "HID_DEVICE_UP:0001", "HID_DEVICE_UP:0007", "HID_DEVICE_UP:000C",
        "HID_DEVICE_UP:000D", "USBSTOR", "4D36E96B-E325", "4D36E96F-E325", "E0CBF06C-CD8B", "4D36E967-E325"};
    u32 i;
    for (i = 0; i < sizeof bad / sizeof *bad; i++) if (strstr(s, bad[i])) return 1;
    return 0;
}
/* a whole configuration descriptor. 1: refused, or not consistent. hid: the largest number of HID interfaces so far */
static int config_refused(const u8 *d, u32 n, int *hid)
{
    u8 seen[32], hids[32];
    u32 i;
    int ifs = 0, h = 0;
    if (n < 18 || d[0] < 9 || d[1] != 2 || (d[2] | (u32)d[3] << 8) != n) return 1;
    memset(seen, 0, sizeof seen); memset(hids, 0, sizeof hids);
    for (i = 0; i < n; i += d[i]) {
        const u8 *p = d + i;
        if (n - i < 2 || p[0] < 2 || p[0] > n - i) return 1;
        if (p[1] != 4) continue;
        if (p[0] < 9 || refuse_class(p[5], p[6], p[7])) return 1;
        if (!(seen[p[2] >> 3] & 1 << (p[2] & 7))) { seen[p[2] >> 3] |= (u8)(1 << (p[2] & 7)); ifs++; }
        if (p[5] == 3 && !(hids[p[2] >> 3] & 1 << (p[2] & 7))) { hids[p[2] >> 3] |= (u8)(1 << (p[2] & 7)); h++; }
    }
    if (h > *hid) *hid = h;
    return !ifs || ifs != d[4];
}
#ifndef TICK_TEST_USB
static void upper(char *s) { for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32; }
#endif

typedef void (*tree_fn)(int iface, int addr, u32 vid, u32 pid, int refused);

#ifdef TICK_TEST_USB
/* the test program reads the tree from usbtree.txt: "IFACE ADDR VID PID CLASS SUB PROTO IDS" (hex) per line;
 * among IDS: CFG=hex, a configuration descriptor; each HID_DEVICE... stands for the HID child of one interface */
static u32 hexnum(const char **p)
{
    u32 v = 0;
    while (**p == ' ') ++*p;
    for (; **p > ' '; ++*p) v = v * 16 + (u32)(**p <= '9' ? **p - '0' : (**p | 32) - 'a' + 10);
    return v;
}
static void usb_tree(tree_fn fn)
{
    static char buf[16000];
    static u8 cfg[4000];
    char path[MAX_PATH], *p = buf, *e;
    DWORD n = 0;
    HANDLE f;
    copy_str(path, g_exe_dir, sizeof path); cat_str(path, "usbtree.txt", sizeof path);
    f = CreateFileA(path, GENERIC_READ, 7, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return;
    ReadFile(f, buf, sizeof buf - 1, &n, 0); buf[n] = 0;
    CloseHandle(f);
    for (; (e = strstr(p, "\n")) != 0; p = e + 1) {
        const char *q = p;
        u32 v[7], i;
        *e = 0;
        for (i = 0; i < 7; i++) v[i] = hexnum(&q);
        {
            int bad = refuse_class(v[4], v[5], v[6]) || refuse_ids(q), hid = v[4] == 3, kids = 0;
            const char *c;
            if (!want.vid || v[2] == want.vid) sign(p, (u32)lstrlenA(p));
            for (c = q; (c = strstr(c, "CFG=")) != 0; ) {
                u32 n = 0;
                for (c += 4; c[0] > ' ' && c[1] > ' ' && n < sizeof cfg; c += 2) {
                    char two[3]; const char *t = two;
                    two[0] = c[0]; two[1] = c[1]; two[2] = 0;
                    cfg[n++] = (u8)hexnum(&t);
                }
                bad |= config_refused(cfg, n, &hid);
            }
            for (c = q; (c = strstr(c, "HID_DEVICE")) != 0; c++) kids++;
            fn((int)v[0], (int)v[1], v[2], v[3], bad || kids < hid);
        }
    }
}
#else
/* the same walk over the hubs as USBPcapCMD's own list (its enum.c): no administrator rights needed */
#define HUBIO(n) CTL_CODE(0x22, n, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef DWORD (WINAPI *CMLOC)(DWORD *, char *, ULONG);
typedef DWORD (WINAPI *CMREL)(DWORD *, DWORD, ULONG);
typedef DWORD (WINAPI *CMPROP)(DWORD, ULONG, ULONG *, void *, ULONG *, ULONG);
typedef DWORD (WINAPI *CMLIST)(const char *, char *, ULONG, ULONG);
static CMLOC cm_loc; static CMREL cm_child, cm_next; static CMPROP cm_prop; static CMLIST cm_list;
static char idlist[60000], prop[4096];
static WCHAR hubs[16][300];

static int hid_parts;                   /* interfaces for which Windows has made the HID children */
/* 1: refused, or Windows does not say; 2: a HID child, of a kind that may be recorded */
static int parts_refused(DWORD node, int depth)
{
    DWORD c, e;
    ULONG n, k, what;
    int hid = 0, kids = 0;
    for (what = 2; what <= 9; what += 7) {          /* CM_DRP_HARDWAREID 2, CM_DRP_CLASSGUID 9 */
        n = sizeof prop - 2;
        memset(prop, 0, sizeof prop);
        if (cm_prop(node, what, 0, prop, &n, 0) || !prop[0]) return 1;
        for (k = 0; k + 2 < n; k++) if (!prop[k]) prop[k] = ' ';
        upper(prop);
        sign(prop, (u32)strlen(prop));
        if (refuse_ids(prop)) return 1;
        if (what == 2 && (!strncmp(prop, "HID\\", 4) || strstr(prop, "HID_DEVICE"))) {
            if (!strstr(prop, "HID_DEVICE_UP:")) return 1;
            hid = 1;
        }
    }
    if (depth > 8) return 1;
    for (e = cm_child(&c, node, 0); !e; e = cm_next(&c, c, 0)) {
        int r = parts_refused(c, depth + 1);
        if (r == 1) return 1;
        if (r == 2) kids = 1;
    }
    if (e != 13) return 1;                          /* CR_NO_SUCH_DEVNODE: no more; anything else: not known */
    hid_parts += kids;
    return hid ? 2 : 0;
}
/* the device with this driver key and everything below it; not found, or fewer HID parts than its hid interfaces: refused */
static int windows_refuses(const char *key, int hid)
{
    char *id;
    DWORD node;
    ULONG n;
    if (!cm_loc) {
        HMODULE m = sys_library("cfgmgr32.dll");
        if (!m) return 1;
        cm_child = (CMREL)(void *)GetProcAddress(m, "CM_Get_Child"); cm_next = (CMREL)(void *)GetProcAddress(m, "CM_Get_Sibling");
        cm_prop = (CMPROP)(void *)GetProcAddress(m, "CM_Get_DevNode_Registry_PropertyA");
        cm_list = (CMLIST)(void *)GetProcAddress(m, "CM_Get_Device_ID_ListA");
        cm_loc = (CMLOC)(void *)GetProcAddress(m, "CM_Locate_DevNodeA");
    }
    if (!cm_loc || !cm_child || !cm_next || !cm_prop || !cm_list || cm_list("USB", idlist, sizeof idlist, 0x101 /* only what is there now */)) return 1;
    for (id = idlist; *id; id += strlen(id) + 1) {
        if (cm_loc(&node, id, 0)) continue;
        n = sizeof prop;
        prop[0] = 0;
        if (cm_prop(node, 10 /* CM_DRP_DRIVER */, 0, prop, &n, 0) || lstrcmpiA(prop, key)) continue;
        hid_parts = 0;
        return parts_refused(node, 0) == 1 || hid_parts < hid;
    }
    return 1;
}
/* all configurations of the device at this port, whole. 1: refused, or one cannot be read */
static int configs_refused(HANDLE h, u32 port, int count, int *hid)
{
    u8 *b = rt_alloc(12 + 65535);
    int i, bad = !b || count < 1;
    for (i = 0; i < count && !bad; i++) {
        u32 n = 9, pass;
        for (pass = 0; pass < 2 && !bad; pass++) {      /* its first 9 bytes say how long it is */
            DWORD got = 0;
            memset(b, 0, 12);
            *(u32 *)b = port; b[4] = 0x80; b[5] = 6; b[6] = (u8)i; b[7] = 2; b[10] = (u8)n; b[11] = (u8)(n >> 8);
            if (!DeviceIoControl(h, HUBIO(260), b, 12 + n, b, 12 + n, &got, 0) || got != 12 + n) bad = 1;
            else if (!pass) { n = b[14] | (u32)b[15] << 8; bad = b[13] != 2 || n < 18; }
        }
        if (!bad) { sign(b + 12, n); bad = config_refused(b + 12, n, hid); }
    }
    rt_free(b);
    return bad;
}
static int want_hid;                    /* HID interfaces of the wanted device, from the last full look */
static void walk_hub(int iface, const WCHAR *path, tree_fn fn, int depth)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    u8 io[400];
    char key[200];
    DWORD got;
    u32 port, ports, i;
    if (h == INVALID_HANDLE_VALUE) return;
    memset(io, 0, sizeof io);
    ports = DeviceIoControl(h, HUBIO(258), io, 76, io, 76, &got, 0) ? io[6] : 0;
    for (port = 1; port <= ports; port++) {
        u32 vid, pid;
        int addr, hub, bad, count, hid = 0;
        memset(io, 0, sizeof io);
        *(u32 *)io = port;
        if (!DeviceIoControl(h, HUBIO(259), io, 365, io, 365, &got, 0) || io[31] != 1) continue;    /* 1: connected */
        vid = io[12] | (u32)io[13] << 8; pid = io[14] | (u32)io[15] << 8;
        hub = io[24]; addr = io[25] | io[26] << 8; count = io[21];
        bad = hub || refuse_class(io[8], io[9], io[10]);
        if (want.vid && (vid != want.vid || pid != want.pid)) bad = 1;
        if (!want.vid || !bad) { sign(io, 27); sign(&iface, 4); }
        if (!bad) {
            if (light) hid = want_hid;
            else { bad = configs_refused(h, port, count, &hid); if (want.vid) want_hid = hid; }
        }
        if (!bad) {                             /* no traffic: from Windows' own list */
            memset(io, 0, sizeof io);
            *(u32 *)io = port;
            if (!DeviceIoControl(h, HUBIO(264), io, sizeof io - 2, io, sizeof io - 2, &got, 0)) bad = 1;
            else {
                for (i = 0; i < sizeof key - 1 && 8 + 2 * i < sizeof io && io[8 + 2 * i]; i++) key[i] = (char)io[8 + 2 * i];
                key[i] = 0;
                bad = windows_refuses(key, hid);
            }
        }
        fn(iface, addr, vid, pid, bad);
        if (hub && depth < 7) {
            WCHAR *w = rt_alloc(900);
            memset(io, 0, sizeof io);
            *(u32 *)io = port;
            if (w && DeviceIoControl(h, HUBIO(261), io, sizeof io - 2, io, sizeof io - 2, &got, 0)) {
                w[0] = w[1] = w[3] = '\\'; w[2] = '.';
                for (i = 0; 8 + 2 * i < sizeof io - 2; i++) w[4 + i] = *(WCHAR *)(io + 8 + 2 * i);
                w[4 + i] = 0;
                walk_hub(iface, w, fn, depth + 1);
            }
            rt_free(w);
        }
    }
    CloseHandle(h);
}
static void usb_tree(tree_fn fn)
{
    int i;
    for (i = 1; i < 16; i++) {
        if (!hubs[i][0]) {
            char n[] = "\\\\.\\USBPcap00";
            HANDLE h;
            DWORD got = 0;
            static WCHAR w[300];
            if (i > 9) { n[11] = '1'; n[12] = (char)('0' + i - 10); } else { n[11] = (char)('0' + i); n[12] = 0; }
            h = CreateFileA(n, 0, 0, 0, OPEN_EXISTING, 0, 0);
            if (h == INVALID_HANDLE_VALUE) continue;
            memset(w, 0, sizeof w);
            if (DeviceIoControl(h, HUBIO(0x803), 0, 0, w, sizeof w - 2, &got, 0) && w[0] == '\\') {
                w[1] = '\\'; w[2] = '.'; w[3] = '\\';              /* "\??\USB#ROOT_HUB..." */
                memcpy(hubs[i], w, sizeof w);
            }
            CloseHandle(h);
        }
        if (hubs[i][0]) walk_hub(i, hubs[i], fn, 0);
    }
}
#endif

/* ---------------- the driver ---------------- */
int usb_possible(void)
{
    DWORD v = g_winver & 0xff, m = g_winver >> 8 & 0xff;
    return !g_win9x && (v > 6 || (v == 6 && m >= 1));
}
static int reg_text(const char *key, const char *val, char *out)
{
    typedef LONG (WINAPI *ROK)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
    typedef LONG (WINAPI *RQV)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
    typedef LONG (WINAPI *RCK)(HKEY);
    HMODULE a = sys_library("advapi32.dll");
    ROK ok = a ? (ROK)(void *)GetProcAddress(a, "RegOpenKeyExA") : 0;
    RQV qv = a ? (RQV)(void *)GetProcAddress(a, "RegQueryValueExA") : 0;
    RCK ck = a ? (RCK)(void *)GetProcAddress(a, "RegCloseKey") : 0;
    DWORD i, n;
    HKEY k;
    int got = 0;
    out[0] = 0;
    if (ok && qv && ck) for (i = 0; i < 3 && !got; i++)         /* the 64-bit view, the 32-bit one, the only one */
        if (!ok(HKEY_LOCAL_MACHINE, key, 0, KEY_QUERY_VALUE | (i == 0 ? 0x100u : i == 1 ? 0x200u : 0), &k)) {
            n = MAX_PATH - 1;
            got = !val || (!qv(k, val, 0, 0, (LPBYTE)out, &n) && n);
            if (val) out[got ? n : 0] = 0;
            ck(k);
        }
    return got;
}
int usb_installed(void)
{
    char *p = uninst, *q;
    char any[MAX_PATH];
    int i;
    cmd_exe[0] = 0;
    if (!reg_text("SYSTEM\\CurrentControlSet\\Services\\USBPcap", 0, any) ||
        !reg_text("Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\USBPcap", "UninstallString", uninst)) return 0;
    if (*p == '"') { for (i = 0; p[i + 1] && p[i + 1] != '"'; i++) p[i] = p[i + 1]; p[i] = 0; }
    copy_str(cmd_exe, uninst, sizeof cmd_exe);
    for (q = 0, p = cmd_exe; *p; p++) if (*p == '\\') q = p;
    if (!q) return 0;
    q[1] = 0;
    cat_str(cmd_exe, "USBPcapCMD.exe", sizeof cmd_exe);
    return GetFileAttributesA(cmd_exe) != 0xffffffffu;
}

typedef struct { DWORD cb; ULONG mask; HWND w; LPCSTR verb, file, args, dir; int show; HINSTANCE inst; void *idl; LPCSTR cls; HKEY k; DWORD hot; HANDLE icon, proc; } sh_exec;
/* 0: not started (GetLastError; 1223: the user said No) */
static HANDLE run_elevated(const char *file, const char *args, int show)
{
    typedef BOOL (WINAPI *SHX)(sh_exec *);
    HMODULE m = sys_library("shell32.dll");
    SHX x = m ? (SHX)(void *)GetProcAddress(m, "ShellExecuteExA") : 0;
    sh_exec e;
    memset(&e, 0, sizeof e);
    e.cb = sizeof e; e.mask = 0x40; e.w = g_hwnd; e.verb = "runas"; e.file = file; e.args = args; e.show = show;
    return x && x(&e) ? e.proc : 0;
}
static int box(const char *t, UINT f) { return MessageBoxA(g_hwnd, t, "Tick", f); }

/* the installer in front until it is done: Tick's window, on top of all others else, is away meanwhile. 0: Tick is to end */
static int wait_for(HANDLE h)
{
    EnableWindow(g_hwnd, FALSE);
    ShowWindow(g_hwnd, SW_MINIMIZE);
    while (MsgWaitForMultipleObjects(1, &h, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) {
        MSG m;
        while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { PostQuitMessage((int)m.wParam); CloseHandle(h); return 0; }
            TranslateMessage(&m); DispatchMessageA(&m);
        }
    }
    CloseHandle(h);
    EnableWindow(g_hwnd, TRUE);
    ShowWindow(g_hwnd, SW_RESTORE);
    SetForegroundWindow(g_hwnd);
    return 1;
}
static void offer_driver(void)
{
    static const char restart[] = "Restart the computer, then start Tick again.";
    char pat[MAX_PATH], file[MAX_PATH];
    WIN32_FIND_DATAA f;
    HANDLE h;
    if (reg_text("SYSTEM\\CurrentControlSet\\Services\\USBPcap", 0, pat)) { box(restart, MB_OK | MB_ICONINFORMATION); return; }
    if (box("USB needs a small driver (USBPcap). Install it?\n\nAdministrator rights and one restart.\n"
            "On a managed computer ask your IT department first.", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    copy_str(pat, g_exe_dir, sizeof pat); cat_str(pat, "USBPcapSetup*.exe", sizeof pat);
    if ((h = FindFirstFileA(pat, &f)) == INVALID_HANDLE_VALUE) {
        box("The installer is not beside Tick.exe.\n\nGet USBPcapSetup-1.5.4.0.exe from\nhttps://github.com/desowin/usbpcap/releases\n"
            "and put it beside Tick.exe. Then press Record again.", MB_OK | MB_ICONINFORMATION);
        return;
    }
    FindClose(h);
    copy_str(file, g_exe_dir, sizeof file); cat_str(file, f.cFileName, sizeof file);
    if (!(h = run_elevated(file, 0, SW_SHOWNORMAL))) { box("The driver was not installed.", MB_OK | MB_ICONWARNING); return; }
    if (!wait_for(h)) return;
    if (reg_text("SYSTEM\\CurrentControlSet\\Services\\USBPcap", 0, pat)) box(restart, MB_OK | MB_ICONINFORMATION);
    else box("The driver was not installed.", MB_OK | MB_ICONWARNING);
}
void usb_remove_driver(void)
{
    HANDLE h;
    if (!usb_installed()) { box("The USB driver is not installed.", MB_OK | MB_ICONINFORMATION); return; }
    /* said before: the uninstaller goes on in a second program, so its end is not seen here */
    if (box("The uninstaller of the USB driver starts now.\nWhen it has finished: Restart the computer.", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
    if ((h = run_elevated(uninst, 0, SW_SHOWNORMAL)) != 0) { CloseHandle(h); ShowWindow(g_hwnd, SW_MINIMIZE); }
    else box("The USB driver was not removed.", MB_OK | MB_ICONWARNING);
}

/* ---------------- the list ---------------- */
/* USBPcapCMD with its output in a pipe; job: it ends with this process.  Not possible (Windows 7, already in a job that
 * lets nothing out): the caller ends it, and cmd_crash if the caller crashes */
static HANDLE cmd_proc;
static LONG WINAPI cmd_crash(EXCEPTION_POINTERS *e)
{
    (void)e;
    if (cmd_proc) TerminateProcess(cmd_proc, 0);
    return EXCEPTION_EXECUTE_HANDLER;
}
static void end_cmd(HANDLE *p, HANDLE *out)
{
    if (*p) { TerminateProcess(*p, 0); WaitForSingleObject(*p, 2000); CloseHandle(*p); CloseHandle(*out); }
    *p = 0; cmd_proc = 0;
}
static HANDLE run_cmd(const char *args, HANDLE *out)
{
    typedef HANDLE (WINAPI *CJO)(void *, LPCSTR);
    typedef BOOL (WINAPI *SIJ)(HANDLE, int, void *, DWORD);
    typedef BOOL (WINAPI *APJ)(HANDLE, HANDLE);
    static HANDLE job;
    HMODULE k = GetModuleHandleA("kernel32.dll");
    APJ put = (APJ)(void *)GetProcAddress(k, "AssignProcessToJobObject");
    SECURITY_ATTRIBUTES sa = {sizeof sa, 0, TRUE};
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE w, nul;
    char line[MAX_PATH + 300];
    BOOL ok;
    if (!job) {
        CJO mk = (CJO)(void *)GetProcAddress(k, "CreateJobObjectA");
        SIJ set = (SIJ)(void *)GetProcAddress(k, "SetInformationJobObject");
        u32 lim[28];                                    /* JOBOBJECT_EXTENDED_LIMIT_INFORMATION, 32 bit: 112 bytes */
        memset(lim, 0, sizeof lim);
        lim[4] = 0x2000;                                /* KILL_ON_JOB_CLOSE */
        if (mk && set && (job = mk(0, 0)) != 0) set(job, 9, lim, sizeof lim);
    }
    if (!CreatePipe(&nul, &w, &sa, 1 << 20)) return 0;
    if (!DuplicateHandle(GetCurrentProcess(), nul, GetCurrentProcess(), out, 0, FALSE, DUPLICATE_CLOSE_SOURCE | DUPLICATE_SAME_ACCESS)) {
        CloseHandle(w);                 /* our end must not be inherited */
        return 0;
    }
    nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, 3, &sa, OPEN_EXISTING, 0, 0);
    copy_str(line, "\"", sizeof line); cat_str(line, cmd_exe, sizeof line); cat_str(line, "\" ", sizeof line); cat_str(line, args, sizeof line);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    si.hStdInput = si.hStdError = nul; si.hStdOutput = w;
    ok = CreateProcessA(cmd_exe, line, 0, 0, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB, 0, 0, &si, &pi) ||
         CreateProcessA(cmd_exe, line, 0, 0, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW, 0, 0, &si, &pi);
    CloseHandle(w); CloseHandle(nul);
    if (!ok) { CloseHandle(*out); return 0; }
    if (job && put) put(job, pi.hProcess);
    cmd_proc = pi.hProcess;
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
static int num(const char *s) { int v = 0; while (*s >= '0' && *s <= '9' && v < 100000000) v = v * 10 + *s++ - '0'; return v; }

/* the names Windows gives: --extcap-config of every --extcap-interfaces */
static void ask_cmd(const char *args, sbuf *b)
{
    HANDLE r, p = run_cmd(args, &r);
    DWORD t0 = GetTickCount(), n;
    char buf[1000];
    sb_reset(b);
    if (!p) return;
    while (GetTickCount() - t0 < 8000 && b->len < 200000) {
        if (!PeekNamedPipe(r, 0, 0, 0, &n, 0)) break;
        if (!n) { Sleep(10); continue; }
        if (!ReadFile(r, buf, sizeof buf, &n, 0)) break;
        sb_mem(b, buf, n);
    }
    end_cmd(&p, &r);
    sb_putc(b, 0);
}
static void add_dev(int iface, int addr, u32 vid, u32 pid, int refused)
{
    usb_dev *d;
    if (ndev == MAXDEV) return;
    d = &dev[ndev++];
    memset(d, 0, sizeof *d);
    d->iface = iface; d->addr = addr; d->vid = vid; d->pid = pid; d->refused = refused;
}
static void list_devices(void)
{
    sbuf ifs, cfg;
    char *p, *q, *t, args[80];
    u32 before = 0;
    int i, j;
    for (i = 0; ; i++) {                /* Windows adds the parts of a new device one by one: the same twice */
        ndev = 0; sig = 2166136261u;
        usb_tree(add_dev);
        if (i && sig == before) break;
        if (i == 10) { ndev = 0; break; }
        before = sig;
        Sleep(500);
    }
    sb_init(&ifs, 500); sb_init(&cfg, 4000);
    ask_cmd("--extcap-interfaces", &ifs);
    for (p = ifs.p; p && (p = strstr(p, "{value=\\\\.\\USBPcap")) != 0; p += 7) {
        int iface = num(p + 18);
        if (iface < 1 || iface > 15) continue;
        copy_str(args, "--extcap-interface \\\\.\\USBPcap", sizeof args);
        i = lstrlenA(args); args[i++] = p[18]; if (iface > 9) args[i++] = p[19]; args[i] = 0;
        cat_str(args, " --extcap-config", sizeof args);
        ask_cmd(args, &cfg);
        for (q = cfg.p; q; q = t) {             /* each line on its own; one without its end was cut off */
            char *v, *d;
            int addr, part;
            if (!(t = strstr(q, "\n"))) break;
            *t++ = 0;
            if (!strstr(q, "value {arg=") || !(v = strstr(q, "{value=")) || !(d = strstr(q, "{display="))) continue;
            addr = num(v += 7);
            while (*v >= '0' && *v <= '9') v++;
            part = *v == '_';
            d += 9;
            if (!part && *d == '[') while (*d && *d != '}' && *d++ != ' ') ;
            for (j = 0; j < ndev; j++) if (dev[j].iface == iface && dev[j].addr == addr) {
                char *o = dev[j].name;
                if (part && lstrlenA(o) > 80) continue;
                if (o[0]) cat_str(o, ", ", sizeof dev[j].name);
                for (i = lstrlenA(o); *d && *d != '}' && i < (int)sizeof dev[j].name - 1; ) o[i++] = *d++;
                o[i] = 0;
            }
        }
    }
    for (i = j = 0; i < ndev; i++) if (!dev[i].refused && dev[i].name[0]) dev[j++] = dev[i];
    ndev = j;
    sb_free(&ifs); sb_free(&cfg);
}
static void sb_vidpid(sbuf *b, const usb_dev *d) { sb_hex32(b, d->vid, 4); sb_putc(b, ':'); sb_hex32(b, d->pid, 4); }
static void ansi_name(const usb_dev *d, char *out, int cap)
{
    WCHAR w[200];
    int n = MultiByteToWideChar(65001, 0, d->name, -1, w, 199);
    out[0] = 0;
    if (n) WideCharToMultiByte(CP_ACP, 0, w, n, out, cap, 0, 0);
    out[cap - 1] = 0;
}
static int testing;   /* the unplug test compares lists: no new one in between */
static void fill(HWND d, const usb_dev *sel)
{
    HWND l = GetDlgItem(d, IDC_ULIST);
    char n[200];
    int i, at = -1;
    sbuf b;
    SendMessageA(l, LB_RESETCONTENT, 0, 0);
    sb_init(&b, 300);
    for (i = 0; i < ndev; i++) {
        sb_reset(&b);
        ansi_name(&dev[i], n, sizeof n);
        sb_str(&b, n); sb_str(&b, "  ("); sb_vidpid(&b, &dev[i]); sb_putc(&b, ')');
        SendMessageA(l, LB_ADDSTRING, 0, (LPARAM)b.p);
        if (sel && dev[i].vid == sel->vid && dev[i].pid == sel->pid) at = i;
    }
    sb_free(&b);
    SendMessageA(l, LB_SETCURSEL, (WPARAM)at, 0);
    EnableWindow(GetDlgItem(d, IDOK), at >= 0);
    EnableWindow(GetDlgItem(d, IDC_UNPLUG), ndev > 0 || testing);
    SetDlgItemTextA(d, IDC_UHEAD, ndev ? "Which device is the instrument? Not sure: press Unplug test."
                                       : "No instrument found on USB. Plug it in and switch it on.");
}
static void unplug_test(HWND d)
{
    static usb_dev old[MAXDEV];
    usb_dev gone;
    int n, i, j, k = 0;
    testing = 1;
    list_devices();
    n = ndev; memcpy(old, dev, sizeof old);
    MessageBoxA(d, "Unplug the instrument's USB cable. Wait 3 seconds. Then press OK.", "Tick", MB_OK);
    list_devices();
    for (i = 0; i < n; i++) {
        for (j = 0; j < ndev; j++) if (dev[j].iface == old[i].iface && dev[j].addr == old[i].addr) break;
        if (j == ndev) { gone = old[i]; k++; }
    }
    MessageBoxA(d, k == 1 ? "Found. Plug the cable in again. Wait 3 seconds. Then press OK." :
                k ? "More than one device is gone. Plug the cable in again, then press OK. Unplug only the instrument." :
                "No device in this list is gone. Plug the cable in again, then press OK.", "Tick", MB_OK);
    list_devices();
    testing = 0;
    fill(d, k == 1 ? &gone : 0);
}
static INT_PTR CALLBACK usb_dlg(HWND d, UINT m, WPARAM w, LPARAM l)
{
    int i;
    if (m == WM_INITDIALOG) { fill(d, chosen.vid ? &chosen : 0); return TRUE; }
    i = (int)SendMessageA(GetDlgItem(d, IDC_ULIST), LB_GETCURSEL, 0, 0);
    if (m == WM_DEVICECHANGE) SetTimer(d, 1, 1500, 0);   /* something plugged in or out: a new list when Windows is done with it */
    if (m == WM_TIMER && !testing) {
        usb_dev sel;
        int had = i >= 0 && i < ndev;
        KillTimer(d, 1);
        if (had) sel = dev[i];
        list_devices();
        fill(d, had ? &sel : 0);
    }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDC_ULIST && HIWORD(w) == LBN_SELCHANGE) EnableWindow(GetDlgItem(d, IDOK), i >= 0);
    if (LOWORD(w) == IDC_UNPLUG) unplug_test(d);
    if (LOWORD(w) == IDCANCEL) EndDialog(d, 0);
    if (LOWORD(w) == IDOK && i >= 0 && i < ndev) { chosen = dev[i]; EndDialog(d, 1); }
    return TRUE;
}
static int old_worker(void);
int usb_choose(HINSTANCE hi)
{
    if (old_worker()) return 0;
    if (!usb_possible()) { box("USB needs Windows 7 or later.", MB_OK | MB_ICONINFORMATION); return 0; }
    if (!usb_installed()) { offer_driver(); return 0; }
    list_devices();
    return DialogBoxParamA(hi, MAKEINTRESOURCEA(IDD_USB), g_hwnd, usb_dlg, 0) == 1;
}

/* ---------------- Tick's side of the recording ---------------- */
static HANDLE mx, map, wproc, pcap;     /* wproc stays while an old worker lives */
static usb_shared *sh;
static DWORD started, last_told;
static int on;
static i64 offset0;
static void obj_name(char *out, const char *what, const char *rnd)
{
    copy_str(out, "TickUsb", 60); cat_str(out, what, 60); cat_str(out, rnd, 60);
}
static int random_name(char *out)       /* 128 bits */
{
    typedef BOOLEAN (WINAPI *RGR)(void *, ULONG);
    HMODULE a = sys_library("advapi32.dll");
    RGR f = a ? (RGR)(void *)GetProcAddress(a, "SystemFunction036") : 0;
    u8 b[16];
    int i;
    if (!f || !f(b, sizeof b)) return 0;
    for (i = 0; i < 32; i++) out[i] = "0123456789abcdef"[i & 1 ? b[i / 2] & 15 : b[i / 2] >> 4];
    out[32] = 0;
    return 1;
}
/* rights for Tick's user and SYSTEM, and what admins says for administrators: the one who agreed may be another user.
 * To be freed with LocalFree */
static void *rights(const char *all, const char *admins)
{
    typedef BOOL (WINAPI *OPT)(HANDLE, DWORD, HANDLE *);
    typedef BOOL (WINAPI *GTI)(HANDLE, int, void *, DWORD, DWORD *);
    typedef BOOL (WINAPI *S2S)(void *, char **);
    typedef BOOL (WINAPI *S2D)(const char *, DWORD, void **, ULONG *);
    HMODULE a = sys_library("advapi32.dll");
    OPT opt = a ? (OPT)(void *)GetProcAddress(a, "OpenProcessToken") : 0;
    GTI gti = a ? (GTI)(void *)GetProcAddress(a, "GetTokenInformation") : 0;
    S2S s2s = a ? (S2S)(void *)GetProcAddress(a, "ConvertSidToStringSidA") : 0;
    S2D s2d = a ? (S2D)(void *)GetProcAddress(a, "ConvertStringSecurityDescriptorToSecurityDescriptorA") : 0;
    HANDLE t;
    DWORD n;
    void *buf[64], *sd = 0;             /* TOKEN_USER: the SID's address first */
    char *sid;
    sbuf b;
    if (!opt || !gti || !s2s || !s2d || !opt(GetCurrentProcess(), TOKEN_QUERY, &t)) return 0;
    if (gti(t, 1, buf, sizeof buf, &n) && s2s(buf[0], &sid)) {
        sb_init(&b, 300);
        sb_str(&b, "D:P(A;;"); sb_str(&b, all); sb_str(&b, ";;;"); sb_str(&b, sid);
        sb_str(&b, ")(A;;"); sb_str(&b, all); sb_str(&b, ";;;SY)(A;;"); sb_str(&b, admins); sb_str(&b, ";;;BA)");
        if (b.p && !s2d(b.p, 1, &sd, 0)) sd = 0;
        sb_free(&b); LocalFree(sid);
    }
    CloseHandle(t);
    return sd;
}
/* the worker may take over a handle, no more: an administrator who is another user has no right to this process otherwise */
static void let_worker_in(void)
{
    typedef BOOL (WINAPI *SKO)(HANDLE, DWORD, void *);
    HMODULE a = sys_library("advapi32.dll");
    SKO f = a ? (SKO)(void *)GetProcAddress(a, "SetKernelObjectSecurity") : 0;
    void *sd = rights("0x1fffff", "0x101040");      /* SYNCHRONIZE, QUERY_LIMITED_INFORMATION, DUP_HANDLE */
    if (f && sd) f(GetCurrentProcess(), 4 /* DACL */, sd);
    if (sd) LocalFree(sd);
}
static int old_worker(void)
{
    if (!wproc) return 0;
    if (WaitForSingleObject(wproc, 0) == WAIT_TIMEOUT) {
        box("The last USB recording has not ended yet. Wait a few seconds, then press Record again.", MB_OK | MB_ICONINFORMATION);
        return 1;
    }
    CloseHandle(wproc); wproc = 0;
    return 0;
}
int usb_recording(void) { return on; }

static void sb_i64(sbuf *b, i64 v) { if (v < 0) sb_putc(b, '-'); sb_u64(b, v < 0 ? (u64)0 - (u64)v : (u64)v); }
static void source(int end)
{   /* pcap times are Windows' UTC clock; the session's clock starts from it and then runs on its own.  Both offsets: a clock
     * that drifted differs a little at the end, one that was set by much */
    FILETIME ft;
    i64 off;
    sbuf b;
    GetSystemTimeAsFileTime(&ft);
    off = (i64)clock_now_us() - (i64)clock_ft_to_us((u64)ft.dwHighDateTime << 32 | ft.dwLowDateTime);
    if (!end) offset0 = off;
    sb_init(&b, 400);
    sb_str(&b, "{\"id\": \"usb\", \"kind\": \"usbpcap\", \"file\": \"usb.pcap\", \"name\": "); sb_jsonz(&b, chosen.name);
    sb_str(&b, ", \"device\": \""); sb_vidpid(&b, &chosen);
    sb_str(&b, "\", \"pcap_clock\": \"UTC\", \"pcap_offset_us\": "); sb_i64(&b, offset0);
    if (end) { sb_str(&b, ", \"pcap_offset_end_us\": "); sb_i64(&b, off); }
    sb_putc(&b, '}');
    if (b.p) { if (end) session_set_source("usb", b.p); else session_add_source("usb", b.p); }
    sb_free(&b);
}
int usb_start(void)
{
    SECURITY_ATTRIBUTES sa = {sizeof sa, 0, FALSE};
    char n[60], rnd[40], exe[MAX_PATH];
    sbuf a;
    int ok;
    if (old_worker()) return 0;
    ok = random_name(rnd) && (sa.lpSecurityDescriptor = rights("GA", "GA")) != 0;
    if (ok) {                                           /* a name that exists is somebody else's */
        obj_name(n, "Map", rnd);
        SetLastError(0);
        map = CreateFileMappingA(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof *sh, n);
        ok = map && GetLastError() != ERROR_ALREADY_EXISTS && (sh = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0)) != 0;
    }
    if (ok) {
        obj_name(n, "Mx", rnd);
        SetLastError(0);
        mx = CreateMutexA(&sa, TRUE, n);
        ok = mx && GetLastError() != ERROR_ALREADY_EXISTS;
    }
    if (sa.lpSecurityDescriptor) LocalFree(sa.lpSecurityDescriptor);
    sb_init(&a, 400);
    if (ok) {
        sb_str(&a, session_dir()); sb_str(&a, "usb.pcap");
        pcap = a.p ? CreateFileA(a.p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_NEW, 0, 0) : INVALID_HANDLE_VALUE;
        if (pcap == INVALID_HANDLE_VALUE) { pcap = 0; ok = 0; }
    }
    if (!ok) { sb_free(&a); usb_stop(); box("USB is not recorded: the recording could not be prepared.", MB_OK | MB_ICONWARNING); return 0; }
    memset((void *)sh, 0, sizeof *sh);
    sh->file = (u32)(ULONG_PTR)pcap;
    sh->iface = (u32)chosen.iface; sh->addr = (u32)chosen.addr; sh->vid = chosen.vid; sh->pid = chosen.pid;
    let_worker_in();
    GetModuleFileNameA(0, exe, sizeof exe);
    sb_reset(&a);
    sb_str(&a, "/usb-worker "); sb_u32(&a, GetCurrentProcessId()); sb_putc(&a, ' '); sb_str(&a, rnd);
    wproc = a.p ? run_elevated(exe, a.p, SW_HIDE) : 0;
    ok = wproc != 0;
    sb_free(&a);
    if (!ok) { usb_stop(); box("USB is not recorded: Windows did not give administrator rights.", MB_OK | MB_ICONWARNING); return 0; }
    on = 1; started = GetTickCount(); last_told = 0;
    source(0);
    return 1;
}
void usb_stop(void)
{
    int was = on;
    on = 0;
    if (mx) {
        ReleaseMutex(mx);
        if (wproc && WaitForSingleObject(wproc, 10000) == WAIT_OBJECT_0) { CloseHandle(wproc); wproc = 0; }
        CloseHandle(mx); mx = 0;
    }
    if (was) source(1);                     /* after the last packet */
    if (pcap) { CloseHandle(pcap); pcap = 0; }
    if (sh) { UnmapViewOfFile((void *)sh); sh = 0; }
    if (map) { CloseHandle(map); map = 0; }
}
const char *usb_status(void)
{
    static char out[300];
    char n[160];
    sbuf b;
    u32 st;
    if (!on) return "";
    st = sh->state;
    if (st != US_FAILED && WaitForSingleObject(wproc, 0) == WAIT_OBJECT_0) st = US_FAILED;
    sb_init(&b, 300);
    ansi_name(&chosen, n, 100);
    if (st == US_FAILED && (sh->err == ERROR_DISK_FULL || sh->err == ERROR_HANDLE_DISK_FULL)) sb_str(&b, "USB is not recorded any more: the disk is full.");
    else if (st == US_FAILED) sb_str(&b, "USB is not recorded any more. Press Stop, then Record.");
    else if (st == US_UNPLUGGED) { sb_str(&b, n); sb_str(&b, " is unplugged. Plug it in again."); }
    else if (!sh->transfers && GetTickCount() - started > 15000) sb_str(&b, "Nothing from this device. Unplug it and plug it in again.");
    else { sb_str(&b, "USB: "); sb_u32(&b, sh->transfers); sb_str(&b, " transfers from "); sb_str(&b, n); }
    copy_str(out, b.p ? b.p : "", sizeof out);
    if (st != last_told && (st == US_UNPLUGGED || st == US_FAILED || last_told == US_UNPLUGGED))
        ev_status(st == US_FAILED ? "error" : "status", st == US_ON ? "USB: the device is back" : out);
    last_told = st;
    sb_free(&b);
    return out;
}

/* ---------------- the worker ---------------- */
static int found, clash;
static void look(int iface, int addr, u32 vid, u32 pid, int refused)
{
    if (refused || vid != want.vid || pid != want.pid) { if (iface == want.iface && addr == want.addr) clash = 1; return; }
    if (!found || (iface == want.iface && addr == want.addr)) { found = 1; dev[0].iface = iface; dev[0].addr = addr; }
}
/* 1: the device is there, dev[0] says where */
static int here(void) { found = clash = 0; usb_tree(look); return found; }

/* what the pipe gave, whole packets of the chosen address moved from pk to held; from there to the file only when a look
 * after them has shown the same device */
#ifdef TICK_TEST_USB
#define HOLD (1u << 20)                 /* the test fills it */
#else
#define HOLD (64u << 20)
#endif
static u8 pk[1 << 20], *held, first[24], devdesc[18];
static u32 npk, nheld, held_transfers;
static int hdr_in, hdr_out, have_desc;
static u64 last_us;                     /* when the last packet was seen, UTC: any device of the hub */
static HANDLE out_file;
static u64 out_size;
enum { P_OK, P_GONE, P_FAIL, P_DISK };          /* GONE: another device, or none, has this address now */

static int put_file(const u8 *p, u32 n)
{
    DWORD put;
    u32 done = 0, whole = 0;
    while (done < n) {
        put = 0;
        SetLastError(0);
        if (WriteFile(out_file, p + done, n - done, &put, 0) && put) { done += put; continue; }
        sh->err = GetLastError() ? GetLastError() : ERROR_DISK_FULL;
        done += put;                            /* the file ends with a whole packet */
        while (n != 24 && done - whole >= 16 && done - whole >= 16 + *(u32 *)(p + whole + 8)) whole += 16 + *(u32 *)(p + whole + 8);
        out_size += whole;
        {
            LONG hi = (LONG)(out_size >> 32);
            SetFilePointer(out_file, (LONG)out_size, &hi, FILE_BEGIN);
            SetEndOfFile(out_file);
        }
        return 0;
    }
    out_size += n;
    return 1;
}
static int same_device(void)
{
    light = 1; (void)light;
    return here() && !clash && dev[0].iface == want.iface && dev[0].addr == want.addr;
}
/* a look, then what is held goes to the file, or away */
static int commit(DWORD *t_look)
{
    int same = same_device();
    *t_look = GetTickCount();
    if (!same) { nheld = held_transfers = 0; return P_GONE; }
    if (!hdr_in) return P_OK;
    if (!hdr_out) { if (!put_file(first, 24)) return P_DISK; hdr_out = 1; }
    if (nheld && !put_file(held, nheld)) return P_DISK;
    sh->transfers += held_transfers;
    nheld = held_transfers = 0;
    return P_OK;
}
/* does this packet say that a new device is starting at this address?  p: USBPcap's header, h its length */
static int other_device(const u8 *p, u32 h, u32 len)
{
    static u8 asked[16][8];                 /* the last requests for a device descriptor, by USBPcap's number of the transfer */
    static u32 nasked;
    const u8 *d = p + h;
    u32 n = len - h, i;
    if (p[22] != 2 || h < 28) return 0;
    if (!(p[16] & 1)) {
        if (p[27] != 0 || n < 8) return 0;                                          /* only the setup, not data that look like one */
        if (d[0] == 0x80 && d[1] == 6 && d[3] == 1) memcpy(asked[nasked++ & 15], p + 2, 8);
        return n == 8 && !d[0] && d[1] == 5 && !(d[4] | d[5] | d[6] | d[7]);        /* SET_ADDRESS */
    }
    for (i = 0; i < 16 && i < nasked && memcmp(asked[i], p + 2, 8); i++) {}
    if (i == 16 || i == nasked) return 0;                                           /* an answer to something else */
    if (n < 8 || n > 18 || d[0] != 18 || d[1] != 1) return 0;                       /* the answer: a device descriptor */
    if (have_desc) { for (i = 0; i < n; i++) if (d[i] != devdesc[i]) return 1; return 0; }
    if (n < 12 || (u32)(d[8] | d[9] << 8) != want.vid || (u32)(d[10] | d[11] << 8) != want.pid) return 1;
    if (n == 18) { memcpy(devdesc, d, 18); have_desc = 1; }
    return 0;
}
static int packets(DWORD *t_look)
{
    u32 at = 0;
    if (!hdr_in) {
        if (npk < 24) return P_OK;
        if (*(u32 *)pk != 0xa1b2c3d4 || *(u32 *)(pk + 20) != 249) return P_FAIL;
        memcpy(first, pk, 24);
        hdr_in = 1; at = 24;
    }
    while (npk - at >= 16) {
        u32 len = *(u32 *)(pk + at + 8), h;
        const u8 *p = pk + at + 16;
        if (len > sizeof pk - 16) return P_FAIL;
        if (npk - at < 16 + len) break;
        last_us = (u64)*(u32 *)(pk + at) * 1000000u + *(u32 *)(pk + at + 4);
        h = len >= 27 ? p[0] | (u32)p[1] << 8 : 0;
        if (h >= 27 && h <= len && (p[19] | p[20] << 8) == want.addr) {
            if (other_device(p, h, len)) return P_FAIL;
            if (nheld + 16 + len > HOLD) { int e = commit(t_look); if (e) return e; }
            memcpy(held + nheld, pk + at, 16 + len);
            nheld += 16 + len;
            if ((p[16] & 1) && (*(u32 *)(p + 2) || *(u32 *)(p + 6))) held_transfers++;       /* irp 0: put in by USBPcapCMD */
        }
        at += 16 + len;
    }
    npk -= at;
    memmove(pk, pk + at, npk);
    return P_OK;
}
/* usb.pcap as Tick opened it: from Tick's process, if that is the same program as this one.  No right is added to the
 * handle, and a handle that is no file is refused */
static HANDLE take_file(DWORD pid, u32 value)
{
    typedef BOOL (WINAPI *QFI)(HANDLE, DWORD, WCHAR *, DWORD *);
    static WCHAR mine[1000], its[1000];
    QFI q = (QFI)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "QueryFullProcessImageNameW");
    HANDLE t = OpenProcess(0x101040, FALSE, pid), f = 0;
    DWORD a = 999, b = 999;
    if (!t) return 0;
    if (q && q(GetCurrentProcess(), 1, mine, &a) && q(t, 1, its, &b) && a && a == b && !memcmp(mine, its, a * sizeof *mine) &&
        DuplicateHandle(t, (HANDLE)(ULONG_PTR)value, GetCurrentProcess(), &f, 0, FALSE, DUPLICATE_SAME_ACCESS) &&
        GetFileType(f) != FILE_TYPE_DISK) { CloseHandle(f); f = 0; }
    CloseHandle(t);
    return f;
}
u32 usb_worker(void)
{
    typedef BOOL (WINAPI *SDD)(DWORD);
    char args[200], n[60], rnd[40];
    const char *p = GetCommandLineA();
    HANDLE r = 0, proc = 0;
    DWORD pid, got, t_look = 0, t_flush = 0, t_same = 0, t_quit = 0;
    int fails = 0, quit = 0, had = 0, q = 0;
    u32 before = 0;
    u64 quit_us = 0;
    FILETIME ft;
    sbuf b;
    SDD sdd = (SDD)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetDefaultDllDirectories");
    if (sdd) sdd(0x800);                                            /* System32 only */
    else {                                                          /* an old Windows 7: at least not the current folder */
        typedef BOOL (WINAPI *SDL)(LPCSTR);
        SDL sdl = (SDL)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetDllDirectoryA");
        if (sdl) sdl("");
    }
    if (GetSystemDirectoryA(args, sizeof args)) SetCurrentDirectoryA(args);     /* USBPcapCMD starts there, too */
    SetUnhandledExceptionFilter(cmd_crash);
    while (*p && (q || *p != ' ')) if (*p++ == '"') q = !q;         /* Tick.exe */
    while (*p == ' ') p++;
    while (*p && *p != ' ') p++;                                    /* /usb-worker */
    while (*p == ' ') p++;
    pid = (DWORD)num(p);
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    for (q = 0; q < 32 && ((p[q] >= '0' && p[q] <= '9') || (p[q] >= 'a' && p[q] <= 'f')); q++) rnd[q] = p[q];
    if (q != 32) return 1;
    rnd[32] = 0;
    obj_name(n, "Map", rnd);
    map = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, n);
    sh = map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : 0;
    obj_name(n, "Mx", rnd);
    mx = OpenMutexA(SYNCHRONIZE, FALSE, n);
    if (!sh || !mx) return 1;
    want.iface = (int)sh->iface; want.addr = (int)sh->addr; want.vid = sh->vid; want.pid = sh->pid;
    if (!want.vid || !usb_installed()) { sh->state = US_FAILED; return 1; }
    out_file = take_file(pid, sh->file);
    held = rt_alloc(HOLD);
    if (!out_file || !held) { sh->state = US_FAILED; return 2; }
    for (;;) {
        DWORD w = WaitForSingleObject(mx, proc ? 10 : 100);
        int e = P_OK;
        if (w != WAIT_TIMEOUT && !quit) {                           /* Stop, or Tick has crashed */
            quit = 1; t_quit = GetTickCount();
            GetSystemTimeAsFileTime(&ft);
            quit_us = clock_ft_to_us((u64)ft.dwHighDateTime << 32 | ft.dwLowDateTime);
        }
        if (!proc && quit) break;
        if (!proc && GetTickCount() - t_look > 200) {       /* start when the device has been the same for 500 ms */
            int there;
            light = 0; sig = 2166136261u;
            there = here();
            t_look = GetTickCount();
            if (!there) { had = 0; sh->state = US_UNPLUGGED; }
            else if (!had || sig != before || dev[0].addr != want.addr || dev[0].iface != want.iface) {
                had = 1; before = sig; t_same = t_look;
                want.iface = dev[0].iface; want.addr = dev[0].addr;
            } else if (t_look - t_same >= 500) {
                sb_init(&b, 200);
                sb_str(&b, "-d \\\\.\\USBPcap"); sb_u32(&b, (u32)want.iface);
                sb_str(&b, " -o - --inject-descriptors --devices "); sb_u32(&b, (u32)want.addr);
                copy_str(args, b.p ? b.p : "", sizeof args);
                sb_free(&b);
                npk = nheld = held_transfers = 0; hdr_in = have_desc = had = 0;
                if ((proc = run_cmd(args, &r)) != 0) sh->state = US_ON;
                else e = P_FAIL;
            }
        }
        /* all that is in the pipe; at Stop until it is empty or a packet is from after Stop, but not for ever */
        while (proc && !e) {
            if (!PeekNamedPipe(r, 0, 0, 0, &got, 0)) { e = P_FAIL; break; }
            if (!got) {
                if (!quit || GetTickCount() - t_quit > 3000) break;
                Sleep(20);                                  /* USBPcapCMD may have been waiting for room */
                if (!PeekNamedPipe(r, 0, 0, 0, &got, 0) || !got) break;
            }
            if (npk == sizeof pk || !ReadFile(r, pk + npk, sizeof pk - npk, &got, 0)) { e = P_FAIL; break; }
            npk += got;
            e = packets(&t_look);
            if (quit ? last_us > quit_us || GetTickCount() - t_quit > 3000 : GetTickCount() - t_look > 300) break;
        }
        if (proc && !e && (quit || GetTickCount() - t_look > 300)) {
            u32 before_t = sh->transfers;
            e = commit(&t_look);
            if (sh->transfers != before_t) fails = 0;       /* it works */
        }
        if (GetTickCount() - t_flush > 1000) { FlushFileBuffers(out_file); t_flush = GetTickCount(); }
        if (e == P_FAIL) fails++;
        if (e || quit) {
            end_cmd(&proc, &r);
            nheld = held_transfers = 0; had = 0;
            if (e == P_DISK || fails >= 5) { sh->state = US_FAILED; break; }
            if (!quit) { sh->state = US_UNPLUGGED; t_look = GetTickCount(); }
        }
        if (quit) break;
    }
    end_cmd(&proc, &r);
    FlushFileBuffers(out_file);
    CloseHandle(out_file);
    return 0;
}
#endif
