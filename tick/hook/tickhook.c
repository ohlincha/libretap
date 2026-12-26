/* TickHook.dll - loaded by Tick into the vendor program to record what the
 * program does on its serial (COM) ports: opens, port settings, bytes
 * written and read.
 *
 * How: the import tables (IAT) of the program's modules are patched so calls
 * to CreateFile/ReadFile/WriteFile/SetCommState/... go through the hooks
 * below; GetProcAddress and LoadLibrary are hooked too, for modules and
 * functions bound late.  Every hook calls the real function first, keeps its
 * result and GetLastError exactly, and only then describes the call in a
 * record in shared memory (ring.h) that Tick reads.  Writing a record never
 * waits: if the ring is full the record is dropped and counted.  If Tick is
 * gone or stopped recording ('active' is 0) the hooks just pass calls through.
 * Nothing is written to disk or registry; everything ends with the process.
 *
 * Adding a family later (network, USB, files): add hook functions and lines
 * to the hooks[] table; the patching code is generic. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include "../src/rt.h"
#include "../src/ring.h"
#include "../src/devnames.h"
#include "pend.h"

#ifdef _WIN64
#define MY_MACHINE IMAGE_FILE_MACHINE_AMD64     /* TickHook64.dll, for 64-bit programs */
#else
#define MY_MACHINE IMAGE_FILE_MACHINE_I386
#endif

static HINSTANCE self;
static ring_hdr *R;
static int use_qpc, attached, ready;

/* ---------------- originals ---------------- */
typedef HANDLE (WINAPI *CREATEFILEA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE (WINAPI *CREATEFILEW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *READFILE)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *WRITEFILE)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *GETOVERLAPPEDRESULT)(HANDLE, LPOVERLAPPED, LPDWORD, BOOL);
typedef BOOL (WINAPI *DEVICEIOCONTROL)(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *SETCOMMSTATE)(HANDLE, LPDCB);
typedef BOOL (WINAPI *SETCOMMTIMEOUTS)(HANDLE, LPCOMMTIMEOUTS);
typedef BOOL (WINAPI *ESCAPECOMMFUNCTION)(HANDLE, DWORD);
typedef BOOL (WINAPI *PURGECOMM)(HANDLE, DWORD);
typedef BOOL (WINAPI *SETUPCOMM)(HANDLE, DWORD, DWORD);
typedef BOOL (WINAPI *HANDLEFN)(HANDLE);
typedef BOOL (WINAPI *TRANSMITCOMMCHAR)(HANDLE, char);
typedef FARPROC (WINAPI *GETPROCADDRESS)(HMODULE, LPCSTR);
typedef HMODULE (WINAPI *LOADLIBRARYA)(LPCSTR);
typedef HMODULE (WINAPI *LOADLIBRARYW)(LPCWSTR);
typedef HMODULE (WINAPI *LOADLIBRARYEXA)(LPCSTR, HANDLE, DWORD);
typedef HMODULE (WINAPI *LOADLIBRARYEXW)(LPCWSTR, HANDLE, DWORD);

static CREATEFILEA o_CreateFileA;
static CREATEFILEW o_CreateFileW;
static READFILE o_ReadFile;
static WRITEFILE o_WriteFile;
static GETOVERLAPPEDRESULT o_GetOverlappedResult;
static DEVICEIOCONTROL o_DeviceIoControl;
static SETCOMMSTATE o_SetCommState;
static SETCOMMTIMEOUTS o_SetCommTimeouts;
static ESCAPECOMMFUNCTION o_EscapeCommFunction;
static PURGECOMM o_PurgeComm;
static SETUPCOMM o_SetupComm;
static HANDLEFN o_SetCommBreak, o_ClearCommBreak, o_CloseHandle;
static TRANSMITCOMMCHAR o_TransmitCommChar;
static GETPROCADDRESS o_GetProcAddress;
static LOADLIBRARYA o_LoadLibraryA;
static LOADLIBRARYW o_LoadLibraryW;
static LOADLIBRARYEXA o_LoadLibraryExA;
static LOADLIBRARYEXW o_LoadLibraryExW;

/* ---------------- the end of the program ----------------
 * ExitProcess ends the other threads first, wherever they are, then tells the DLLs.  What the DLLs still do then goes
 * straight to Windows, no lock is waited for.  What is sent to the instrument then ("lamp off") is recorded after the
 * call when the lock is free at the first try (end_in); else it passes uncounted.  Windows says itself that the end has
 * begun (XP and later); before that, DllMain. */
static BOOLEAN (NTAPI *p_shutdown)(void);
static volatile LONG ending;
static int leaving(void) { return ending || (p_shutdown && p_shutdown()); }
static int rec_on(void) { return R && R->active && !leaving(); }
static volatile LONG lk;                /* the lock of the tables, see lock() */
static volatile LONG end_rec;           /* set only between end_in and end_out; at the end one thread is left */
static int end_in(void)
{
    if (!R || !R->active || !leaving() || end_rec || __sync_lock_test_and_set(&lk, 1)) return 0;
    end_rec = 1;
    return 1;
}
static void end_out(void) { end_rec = 0; __sync_lock_release(&lk); }

/* ---------------- records ---------------- */

static void emit(u16 type, HANDLE h, const char *port, u32 a, u32 b, u32 c,
                 const void *p1, u32 n1, const void *p2, u32 n2)
{
    ring_rec rec;
    int i;
    if (!rec_on() && !(end_rec && R && R->active)) return;
    memset(&rec, 0, sizeof rec);
    rec.type = type;
    rec.tid = GetCurrentThreadId();
    rec.handle = (u32)(UINT_PTR)h;
    rec.a = a; rec.b = b; rec.c = c;
    for (i = 0; port && port[i] && i < 7; i++) rec.port[i] = port[i];
    if (use_qpc) {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        rec.t = (u64)q.QuadPart;
        rec.flags = RECF_QPC;
    } else {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        rec.t = ((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    }
    if (n1 + n2 <= RING_MAXREC) { ring_put(R, &rec, p1, n1, p2, n2); return; }
    while (n1) {                    /* long transfers: several records */
        u32 k = n1 < RING_MAXREC ? n1 : RING_MAXREC;
        ring_put(R, &rec, p1, k, 0, 0);
        p1 = (const u8 *)p1 + k;
        n1 -= k;
    }
}

/* ---- the program's memory ----
 * Another thread of the program may free or reuse a buffer, an OVERLAPPED, a status block as soon as the program can know
 * that the operation has ended.  Everything read from then on goes through safe_copy: Windows copies it into Tick's
 * memory, and a page that has gone is an error, not a crash (IsBadReadPtr and then reading would be a race).  Only the copy
 * is recorded.  ReadProcessMemory is not hooked; no lock of Tick's may be held here. */
static int safe_copy(void *dst, const void *src, u32 n)
{
    SIZE_T got = 0;
    DWORD err = GetLastError();
    int ok = ReadProcessMemory(GetCurrentProcess(), src, dst, n, &got) && got == n;
    SetLastError(err);
    return ok;
}

static void lost(void) { __sync_fetch_and_add(&R->drops, 1); }

/* room for the copies: no heap (its lock may be held by the program), no big frames on the program's stacks.  Held for
 * microseconds, or until a call returns whose end another thread was told first.  Nobody waits for one: is there none, the
 * bytes are lost and counted */
#define NSNAP 8
static u8 snap_mem[NSNAP][RING_MAXREC];
static volatile LONG snap_used[NSNAP];

static u8 *snap_get(void)
{
    int i;
    for (i = 0; i < NSNAP; i++) if (!__sync_lock_test_and_set(&snap_used[i], 1)) return snap_mem[i];
    return 0;
}

static void snap_put(void *s)
{
    if (s) __sync_lock_release(&snap_used[((u8 *)s - snap_mem[0]) / RING_MAXREC]);
}

/* n bytes of the program's into dst; returns how many there are now: n, or 0 and counted as lost */
static u32 grab(u8 *dst, const void *src, u32 n)
{
    if (!n) return 0;
    if (dst && safe_copy(dst, src, n)) return n;
    lost();
    return 0;
}

/* a record of n bytes of the program's (long ones: several records).  late: set when the program has gone on and may have
 * used the buffer for something else */
static void emit_copy(u16 type, HANDLE h, const char *port, u32 a, u32 b, u32 c, const void *src, u32 n,
                      const volatile int *late)
{
    u8 *t;
    if ((!rec_on() && !end_rec) || !n) return;
    t = snap_get();
    while (t && n) {
        u32 k = n < RING_MAXREC ? n : RING_MAXREC;
        int ok = safe_copy(t, src, k);
        __sync_synchronize();
        if (!ok || (late && *late)) break;
        emit(type, h, port, a, b, c, t, k, 0, 0);
        src = (const u8 *)src + k;
        n -= k;
    }
    if (n) lost();                      /* missing and counted, never wrong bytes */
    snap_put(t);
}

/* ---- is it finished? ----
 * An OVERLAPPED or I/O status block belongs to the program: Tick only reads it, never marks it.  Before the call it may
 * still hold the outcome of an earlier use, so what was there (was) is kept in Tick's own table, and only another
 * outcome than that counts (io_over, pend.h), unless the program is told of the end.  Winsock and kernel32 write STATUS_PENDING themselves before they ask the system. */
static void io_snap(const void *io, ULONG_PTR was[2])
{
    if (!io || !safe_copy(was, io, 2 * sizeof *was)) { was[0] = IO_PENDING; was[1] = 0; }
}
static void emit_text(u16 type, const char *s)
{
    emit(type, 0, 0, 0, 0, 0, s, (u32)strlen(s), 0, 0);
}

/* ---------------- re-entry guard ----------------
 * Tick's own calls inside a hook (GetCommState, GetFileType, ...) go through
 * the system-call hooks again; a per-thread counter lets those pass straight
 * through.  TlsGetValue/TlsSetValue touch GetLastError, so callers keep it. */
static DWORD tls = TLS_OUT_OF_INDEXES;
static int tick_busy(void) { return tls == TLS_OUT_OF_INDEXES || TlsGetValue(tls) != 0; }
static void tick_in(void) { if (tls != TLS_OUT_OF_INDEXES) TlsSetValue(tls, (LPVOID)((UINT_PTR)TlsGetValue(tls) + 1)); }
static void tick_out(void) { if (tls != TLS_OUT_OF_INDEXES) TlsSetValue(tls, (LPVOID)((UINT_PTR)TlsGetValue(tls) - 1)); }

/* ---------------- COM handle table ---------------- */

#define MAXH 64
static struct { volatile HANDLE h; char port[8]; } ht[MAXH];
static struct { volatile HANDLE h; } nocom[16];     /* attach mode: handles known not to be COM */

#define LOCK_MS 200
static volatile LONG lk_stuck;

/* 0: not taken, the tables must not be touched and the call passes unrecorded.  A thread that holds it may have been
 * ended or stopped: nobody waits longer than LOCK_MS, and after the first who did, nobody waits until it is free again */
static int lock(void)
{
    int k = 0;                  /* Sleep(1): Sleep(0) never lets a thread of lower priority finish what it holds */
    DWORD t0 = 0;
    if (leaving()) return 0;
    while (__sync_lock_test_and_set(&lk, 1)) {
        if (leaving()) return 0;
        if (!k) t0 = GetTickCount();
        if (lk_stuck || GetTickCount() - t0 > LOCK_MS) {
            lost();
            if (!__sync_lock_test_and_set(&lk_stuck, 1))
                emit_text(REC_TEXT, "A thread of this program was stopped inside Tick's listener: until it goes on, some calls "
                                    "pass unrecorded (counted as lost)");
            return 0;
        }
        Sleep(k++ < 50 ? 0 : 1);
    }
    return 1;
}
static void unlock(void) { lk_stuck = 0; __sync_lock_release(&lk); }

static int find_sock(SOCKET s);
static int nt_ok;                   /* serial/device/socket calls recorded at the system-call level */

static int port_of(HANDLE h, char *port)
{
    int i, j;
    if (!h || h == INVALID_HANDLE_VALUE) return 0;
    for (i = 0; i < MAXH; i++)
        if (ht[i].h == h) {
            for (j = 0; j < 8; j++) port[j] = ht[i].port[j];
            return 1;
        }
    return 0;
}

static void add_handle(HANDLE h, const char *port)
{
    int i, j;
    if (!lock()) return;
    for (i = 0; i < MAXH; i++)
        if (!ht[i].h) {
            for (j = 0; j < 7 && port[j]; j++) ht[i].port[j] = port[j];
            ht[i].port[j] = 0;
            __sync_synchronize();
            ht[i].h = h;
            break;
        }
    unlock();
}

static void remove_handle(HANDLE h)
{
    int i;
    int k = lock();            /* also without it: a handle that is gone must not stay in the table */
    for (i = 0; i < MAXH; i++) if (ht[i].h == h) ht[i].h = 0;
    for (i = 0; i < 16; i++) if (nocom[i].h == h) nocom[i].h = 0;
    if (k) unlock();
}

/* ---------------- the device behind a handle ----------------
 * A port the program opened before Tick attached has no COM name in Tick's records.  Its kernel
 * object's name ("\Device\Serial0") is asked here; Tick.exe turns it into "COM1" with the registry
 * (HKLM\HARDWARE\DEVICEMAP\SERIALCOMM).  The question can wait while a synchronous read is pending
 * on the handle, so it is asked in a thread of its own and given up after half a second (that
 * thread finishes on its own later).  NtQueryObject is looked up by name: Windows 2000 and later;
 * Windows 9x has none (no name then). */
typedef LONG (NTAPI *NTQUERYOBJECT)(HANDLE, int, PVOID, ULONG, PULONG);
typedef struct { volatile LONG refs; HANDLE h; char name[96]; } name_job;

static void job_release(name_job *j)
{
    if (InterlockedDecrement(&j->refs) == 0) rt_free(j);
}

static DWORD WINAPI name_worker(LPVOID arg)
{
    name_job *j = arg;
    ULONG buf[200], len = 0;                /* OBJECT_NAME_INFORMATION: UNICODE_STRING + name */
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    NTQUERYOBJECT q = nt ? (NTQUERYOBJECT)(void *)GetProcAddress(nt, "NtQueryObject") : 0;
    tick_in();
    if (q && q(j->h, 1 /* ObjectNameInformation */, buf, sizeof buf - 4, &len) >= 0) {
        const USHORT n = ((const USHORT *)buf)[0] / 2;
        const WCHAR *w = *(WCHAR *const *)((const u8 *)buf + sizeof(void *));
        u32 i;
        if (w && n < sizeof j->name) {
            for (i = 0; i < n; i++) j->name[i] = w[i] > 32 && w[i] < 127 ? (char)w[i] : '?';
            j->name[n] = 0;
        }
    }
    tick_out();
    job_release(j);
    return 0;
}

/* "\Device\Serial0" into name, or "" when it cannot be found out */
static void device_name(HANDLE h, char *name, u32 cap)
{
    name_job *j = rt_alloc(sizeof *j);
    HANDLE th;
    name[0] = 0;
    if (!j) return;
    j->refs = 2;
    j->h = h;
    if (!(th = CreateThread(0, 0, name_worker, j, 0, 0))) { rt_free(j); return; }
    if (WaitForSingleObject(th, 500) == WAIT_OBJECT_0) {
        u32 i;
        for (i = 0; i + 1 < cap && j->name[i]; i++) name[i] = j->name[i];
        name[i] = 0;
    }
    CloseHandle(th);
    job_release(j);
}

/* a serial port Tick did not see being opened: recorded as "COM?" with its handle; the open record
 * carries why, then a NUL, then the device's name when known (Tick.exe names the port from it) */
static void adopted_open(HANDLE h, const char *port, const char *why)
{
    char buf[200];
    u32 n = 0, k;
    for (k = 0; why[k] && n < 100; k++) buf[n++] = why[k];
    buf[n++] = 0;
    device_name(h, buf + n, sizeof buf - n);
    while (buf[n]) n++;
    emit(REC_OPEN, h, port, 1, 0, 1, buf, n, 0, 0);
}

/* attached to a running program: COM ports opened before we came are found
 * by asking the handle itself (character device that answers GetCommState) */
static int is_com(HANDLE h, char *port)
{
    static volatile LONG next;
    DCB d;
    int i;
    if (port_of(h, port)) return 1;
    if (!attached || !h || h == INVALID_HANDLE_VALUE) return 0;
    for (i = 0; i < 16; i++) if (nocom[i].h == h) return 0;
    memset(&d, 0, sizeof d);
    d.DCBlength = sizeof d;
    if (GetFileType(h) == FILE_TYPE_CHAR && GetCommState(h, &d)) {
        port[0] = 'C'; port[1] = 'O'; port[2] = 'M'; port[3] = '?'; port[4] = 0;
        add_handle(h, port);
        adopted_open(h, port, "(opened before Tick attached)");
        emit(REC_DCB, h, port, 1, 0, 1, &d, sizeof d, 0, 0);
        return 1;
    }
    nocom[(u32)__sync_fetch_and_add(&next, 1) % 16].h = h;
    return 0;
}

/* "COM3", "\\.\COM12", "com1:" -> "COM3" etc. */
static int parse_com(const char *n, char *port)
{
    int i = 0, k;
    if (!n) return 0;
    if (n[0] == '\\' && n[1] == '\\' && (n[2] == '.' || n[2] == '?') && n[3] == '\\') n += 4;
    if ((n[0] | 32) != 'c' || (n[1] | 32) != 'o' || (n[2] | 32) != 'm') return 0;
    port[0] = 'C'; port[1] = 'O'; port[2] = 'M';
    for (k = 3; n[k] >= '0' && n[k] <= '9' && i < 3; k++, i++) port[3 + i] = n[k];
    port[3 + i] = 0;
    if (!i || n[3] == '0') return 0;
    if (n[k] == ':') k++;
    return n[k] == 0;
}

/* ---------------- pending overlapped reads ---------------- */

#define MAXOV 32
static struct { OVERLAPPED *volatile ov; HANDLE h; void *buf; u32 req, id; char port[8]; volatile int busy, late; } ovt[MAXOV];
static u32 ovt_ids;                     /* the same OVERLAPPED comes back: id says which use of it */

static void ov_add(OVERLAPPED *ov, HANDLE h, void *buf, u32 req, const char *port)
{
    int i, j;
    if (!lock()) return;
    for (i = 0; i < MAXOV; i++)
        if (!ovt[i].ov || (ovt[i].ov == ov && !ovt[i].busy)) {
            ovt[i].late = 0;
            ovt[i].h = h; ovt[i].buf = buf; ovt[i].req = req;
            for (j = 0; j < 8; j++) ovt[i].port[j] = port[j];
            while (!(ovt[i].id = ++ovt_ids)) ;
            ovt[i].ov = ov;
            break;
        }
    unlock();
}

/* the read running on ov now; 0: none */
static u32 ov_id(const OVERLAPPED *ov)
{
    int i;
    u32 id = 0;
    if (!lock()) return 0;
    for (i = 0; i < MAXOV; i++) if (ov && ovt[i].ov == ov && !ovt[i].late) { id = ovt[i].id; break; }
    unlock();
    return id;
}

/* the poller waits for nobody: it does not go back to the program */
static DWORD poller_tid;
static int on_poller(void) { return GetCurrentThreadId() == poller_tid; }

/* another thread is copying the bytes of the same operation (*busy, while *is == id): let it finish, because the program uses
 * the buffer again as soon as this thread returns.  That takes microseconds; this thread gives way for at most one or two
 * ticks of the clock (about 20 ms), and only once for each operation.  Is the other one still not ready then (it may have been ended), its
 * copy is not trusted and nobody waits for it again */
static void copy_wait(const volatile u32 *is, u32 id, const volatile int *busy, volatile int *late)
{
    DWORD t0 = GetTickCount();
    if (on_poller() || *late) return;
    while (*is == id && *busy && GetTickCount() - t0 < 16) Sleep(0);
    if (!lock()) { *late = 1; return; }
    if (*is == id && *busy) *late = 1;
    unlock();
}

/* the read 'id' on ov is finished: log it (call 3 = GetOverlappedResult, 4 = noticed later) */
static void ov_done(OVERLAPPED *ov, u32 id, u32 n, u32 call)
{
    int i, busy;
    void *buf;
    HANDLE h;
    u32 req;
    char port[8];
    if (!id) return;
    if (!lock()) return;
    for (i = 0; i < MAXOV && !(ovt[i].ov == ov && ovt[i].id == id); i++) ;
    if (i == MAXOV) { unlock(); return; }
    busy = ovt[i].busy;
    ovt[i].busy = 1;
    buf = ovt[i].buf; h = ovt[i].h; req = ovt[i].req;
    memcpy(port, ovt[i].port, 8);
    unlock();
    if (busy) { copy_wait(&ovt[i].id, id, &ovt[i].busy, &ovt[i].late); return; }
    if (buf && n && n <= req) emit_copy(REC_READ, h, port, req, 0, call, buf, n, &ovt[i].late);
    busy = lock();                      /* this thread has the entry: it is given back in any case */
    ovt[i].ov = 0;
    ovt[i].busy = 0;
    if (busy) unlock();
}

/* which kinds Tick asked to leave out (Advanced) */
static int left_out(u32 kind) { return R && (R->pad[2] & kind); }

static volatile LONG dev_counter;

/* a device path worth listening to (USB, HID, a vendor driver): "\\?\usb#...",
 * "\\.\SomeDriver"; not COM ports, pipes, disks, volumes or files */
static int device_path(const char *n)
{
    const char *p;
    static const char *skip[] = {"pipe\\", "mailslot\\", "physicaldrive", "harddisk", "volume", "cdrom", "tape",
                                 "globalroot", "unc\\", "con", "conin$", "conout$", 0};
    int i;
    if (!(n[0] == '\\' && n[1] == '\\' && (n[2] == '.' || n[2] == '?') && n[3] == '\\')) return 0;
    p = n + 4;
    if (p[0] && p[1] == ':') return 0;                       /* \\?\C:\... is a file */
    if (devname_windows(p) && !devname_usb(p)) return 0;    /* \\?\Nsi, \\?\MountPointManager: Windows' own */
    for (i = 0; skip[i]; i++) {
        const char *a = p, *b = skip[i];
        while (*b && ((*a >= 'A' && *a <= 'Z') ? *a | 32 : *a) == *b) { a++; b++; }  /* not '\\' | 32 */
        if (!*b && (skip[i][strlen(skip[i]) - 1] == '\\' || !*a || *a == '\\')) return 0;
    }
    return 1;
}

static void dev_port(char *port)
{
    u32 n = (u32)__sync_add_and_fetch(&dev_counter, 1), i = 1, k = 0;
    char d[8];
    do { d[k++] = (char)('0' + n % 10); n /= 10; } while (n && k < 6);
    port[0] = 'u';
    while (k) port[i++] = d[--k];
    port[i] = 0;
}

/* "\Device\Name..." opened by its kernel name: a vendor driver's device unless it is one of Windows' own */
static int kernel_device(const char *n)
{
    if (!devname_prefix(n, "\\device\\") || !n[8] || n[8] == '\\') return 0;
    return !devname_windows(n + 8);
}

static void after_create(HANDLE h, const char *name, u32 len, DWORD err, DWORD flags)
{
    char port[8];
    if (parse_com(name, port)) {
        if (left_out(KIND_SERIAL)) return;
    } else if (device_path(name) || kernel_device(name)) {
        if (left_out(devname_usb(name) ? KIND_USB : KIND_CARD)) return;
        dev_port(port);
    } else return;
    if (h != INVALID_HANDLE_VALUE) add_handle(h, port);
    emit(REC_OPEN, h, port, h != INVALID_HANDLE_VALUE, h != INVALID_HANDLE_VALUE ? 0 : err, flags, name, len, 0, 0);
}

/* ---------------- hooks ---------------- */
static u32 nov_find(LPWSAOVERLAPPED ov);
static void nov_done(u32 id, u32 n);
static u32 pend_find(const void *ev, const void *io);
static void pend_told(u32 id, u32 call);

static HANDLE WINAPI hk_CreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                    DWORD disp, DWORD flags, HANDLE tmpl)
{
    HANDLE h = o_CreateFileA(name, acc, share, sa, disp, flags, tmpl);
    DWORD err = GetLastError();
    if (rec_on() && !IsBadStringPtrA(name, 512)) after_create(h, name, (u32)strlen(name), err, flags);
    SetLastError(err);
    return h;
}

static HANDLE WINAPI hk_CreateFileW(LPCWSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                    DWORD disp, DWORD flags, HANDLE tmpl)
{
    HANDLE h = o_CreateFileW(name, acc, share, sa, disp, flags, tmpl);
    DWORD err = GetLastError();
    char a[300];
    int i;
    if (rec_on() && !IsBadReadPtr(name, 2)) {
        for (i = 0; i < 299 && name[i]; i++) a[i] = name[i] < 128 ? (char)name[i] : '?';
        a[i] = 0;
        if (i < 299) after_create(h, a, (u32)i, err, flags);
    }
    SetLastError(err);
    return h;
}

static BOOL WINAPI hk_ReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov)
{
    char port[8];
    BOOL r;
    DWORD err;
    int com = rec_on() && is_com(h, port);
    ULONG_PTR v[2];
    if (com && ov) { io_snap(ov, v); ov_done(ov, ov_id(ov), (LONG)v[0] != IO_PENDING ? (u32)v[1] : 0, 4); }   /* reused ov */
    r = o_ReadFile(h, buf, n, got, ov);
    err = GetLastError();
    if (com) {
        if (r) {
            DWORD k = 0;
            if (got ? !safe_copy(&k, got, sizeof k) : ov && !safe_copy(v, ov, sizeof v)) lost();
            else if (!got && ov) k = (DWORD)v[1];
            if (k && k <= n) emit_copy(REC_READ, h, port, n, 0, 1, buf, k, 0);
        } else if (ov && err == ERROR_IO_PENDING) ov_add(ov, h, buf, n, port);
    }
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_WriteFile(HANDLE h, LPCVOID buf, DWORD n, LPDWORD put, LPOVERLAPPED ov)
{
    char port[8];
    BOOL r;
    DWORD err;
    int com = rec_on() && is_com(h, port);
    r = o_WriteFile(h, buf, n, put, ov);
    err = GetLastError();
    if (com && n) {
        DWORD k = n;
        if (r && put && !safe_copy(&k, put, sizeof k)) k = 0xffffffffu;
        emit_copy(REC_WRITE, h, port, n, r ? k : ov && err == ERROR_IO_PENDING ? 0xffffffffu : 0, r ? 2 : 0, buf, n, 0);
    }
    if (!com && n && !nt_ok && end_in()) {      /* Windows 95/98; later ones: nh_NtWriteFile */
        if (port_of(h, port)) emit_copy(REC_WRITE, h, port, n, r ? n : 0, r ? 2 : 0, buf, n, 0);
        end_out();
    }
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_GetOverlappedResult(HANDLE h, LPOVERLAPPED ov, LPDWORD n, BOOL wait)
{
    /* which use of ov the answer is about: once it is there, another thread may already have used ov again */
    int on = rec_on();
    u32 a = on ? ov_id(ov) : 0, b = on ? nov_find((LPWSAOVERLAPPED)ov) : 0, c = on ? pend_find(0, ov) : 0;
    BOOL r = o_GetOverlappedResult(h, ov, n, wait);
    DWORD err = GetLastError();
    if (r && n && (a || b || c) && R->active) { ov_done(ov, a, *n, 3); nov_done(b, *n); pend_told(c, 3); }
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD nin, LPVOID out, DWORD nout,
                                      LPDWORD got, LPOVERLAPPED ov)
{
    char port[8];
    BOOL r;
    DWORD err;
    int com = rec_on() && is_com(h, port);
    r = o_DeviceIoControl(h, code, in, nin, out, nout, got, ov);
    err = GetLastError();
    if (com) {
        u8 *t = snap_get();
        DWORD k = 0;
        u32 ni = grab(t, in, in && nin <= 4096 ? nin : 0), no;
        if (r && out && got && !safe_copy(&k, got, sizeof k)) { lost(); k = 0; }
        no = grab(t ? t + 4096 : 0, out, k <= nout && k <= 4096 ? k : 0);
        emit(REC_IOCTL, h, port, code, ni, no, t, ni, t ? t + 4096 : 0, no);
        snap_put(t);
    }
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_SetCommState(HANDLE h, LPDCB d)
{
    char port[8];
    BOOL r = o_SetCommState(h, d);
    DWORD err = GetLastError();
    if (rec_on() && d && is_com(h, port)) emit(REC_DCB, h, port, r != 0, err, 0, d, sizeof(DCB), 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_SetCommTimeouts(HANDLE h, LPCOMMTIMEOUTS t)
{
    char port[8];
    BOOL r = o_SetCommTimeouts(h, t);
    DWORD err = GetLastError();
    if (rec_on() && t && is_com(h, port)) emit(REC_TIMEOUTS, h, port, r != 0, 0, 0, t, sizeof *t, 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_EscapeCommFunction(HANDLE h, DWORD f)
{
    char port[8];
    BOOL r = o_EscapeCommFunction(h, f);
    DWORD err = GetLastError();
    if (rec_on() && is_com(h, port)) emit(REC_ESCAPE, h, port, f, r != 0, 0, 0, 0, 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_SetCommBreak(HANDLE h)
{
    char port[8];
    BOOL r = o_SetCommBreak(h);
    DWORD err = GetLastError();
    if (rec_on() && is_com(h, port)) emit(REC_ESCAPE, h, port, SETBREAK, r != 0, 0, 0, 0, 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_ClearCommBreak(HANDLE h)
{
    char port[8];
    BOOL r = o_ClearCommBreak(h);
    DWORD err = GetLastError();
    if (rec_on() && is_com(h, port)) emit(REC_ESCAPE, h, port, CLRBREAK, r != 0, 0, 0, 0, 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_PurgeComm(HANDLE h, DWORD f)
{
    char port[8];
    BOOL r = o_PurgeComm(h, f);
    DWORD err = GetLastError();
    if (rec_on() && is_com(h, port)) emit(REC_PURGE, h, port, f, r != 0, 0, 0, 0, 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_SetupComm(HANDLE h, DWORD in, DWORD out)
{
    char port[8];
    BOOL r = o_SetupComm(h, in, out);
    DWORD err = GetLastError();
    if (rec_on() && is_com(h, port)) emit(REC_SETUP, h, port, in, out, 0, 0, 0, 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_TransmitCommChar(HANDLE h, char c)
{
    char port[8];
    BOOL r = o_TransmitCommChar(h, c);
    DWORD err = GetLastError();
    if (rec_on() && is_com(h, port)) emit(REC_WRITE, h, port, 1, r ? 1 : 0, 5, &c, 1, 0, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_CloseHandle(HANDLE h)
{
    char port[8];
    int com = port_of(h, port);
    BOOL r = o_CloseHandle(h);
    DWORD err = GetLastError();
    if (com) {
        remove_handle(h);
        emit(REC_CLOSE, h, port, r != 0, 0, 0, 0, 0, 0, 0);
    } else if (attached) remove_handle(h);
    SetLastError(err);
    return r;
}

static void scan_modules(void);
static void resolve_originals(void);
static FARPROC WINAPI hk_GetProcAddress(HMODULE m, LPCSTR name);

static void after_load(HMODULE m)
{
    if (m && ready) scan_modules();
}

static HMODULE WINAPI hk_LoadLibraryA(LPCSTR n)
{
    HMODULE m = o_LoadLibraryA(n);
    DWORD err = GetLastError();
    after_load(m);
    SetLastError(err);
    return m;
}

static HMODULE WINAPI hk_LoadLibraryW(LPCWSTR n)
{
    HMODULE m = o_LoadLibraryW(n);
    DWORD err = GetLastError();
    after_load(m);
    SetLastError(err);
    return m;
}

static HMODULE WINAPI hk_LoadLibraryExA(LPCSTR n, HANDLE f, DWORD fl)
{
    HMODULE m = o_LoadLibraryExA(n, f, fl);
    DWORD err = GetLastError();
    if (!(fl & (LOAD_LIBRARY_AS_DATAFILE | 0x20 /* AS_IMAGE_RESOURCE */))) after_load(m);
    SetLastError(err);
    return m;
}

static HMODULE WINAPI hk_LoadLibraryExW(LPCWSTR n, HANDLE f, DWORD fl)
{
    HMODULE m = o_LoadLibraryExW(n, f, fl);
    DWORD err = GetLastError();
    if (!(fl & (LOAD_LIBRARY_AS_DATAFILE | 0x20))) after_load(m);
    SetLastError(err);
    return m;
}

/* ---------------- network (Winsock) ---------------- */

typedef int (WINAPI *CONNECT_)(SOCKET, const struct sockaddr *, int);
typedef SOCKET (WINAPI *ACCEPT_)(SOCKET, struct sockaddr *, int *);
typedef int (WINAPI *SEND_)(SOCKET, const char *, int, int);
typedef int (WINAPI *RECV_)(SOCKET, char *, int, int);
typedef int (WINAPI *SENDTO_)(SOCKET, const char *, int, int, const struct sockaddr *, int);
typedef int (WINAPI *RECVFROM_)(SOCKET, char *, int, int, struct sockaddr *, int *);
typedef int (WINAPI *WSASEND_)(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
typedef int (WINAPI *WSARECV_)(SOCKET, LPWSABUF, DWORD, LPDWORD, LPDWORD, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
typedef int (WINAPI *WSASENDTO_)(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD, const struct sockaddr *, int, LPWSAOVERLAPPED,
                                 LPWSAOVERLAPPED_COMPLETION_ROUTINE);
typedef int (WINAPI *WSARECVFROM_)(SOCKET, LPWSABUF, DWORD, LPDWORD, LPDWORD, struct sockaddr *, LPINT, LPWSAOVERLAPPED,
                                   LPWSAOVERLAPPED_COMPLETION_ROUTINE);
typedef BOOL (WINAPI *WSAGETOVL_)(SOCKET, LPWSAOVERLAPPED, LPDWORD, BOOL, LPDWORD);
typedef int (WINAPI *CLOSESOCKET_)(SOCKET);
typedef int (WINAPI *GETNAME_)(SOCKET, struct sockaddr *, int *);
typedef int (WINAPI *GETSOCKOPT_)(SOCKET, int, int, char *, int *);

static CONNECT_ o_connect;
static ACCEPT_ o_accept;
static SEND_ o_send;
static RECV_ o_recv;
static SENDTO_ o_sendto;
static RECVFROM_ o_recvfrom;
static WSASEND_ o_WSASend;
static WSARECV_ o_WSARecv;
static WSASENDTO_ o_WSASendTo;
static WSARECVFROM_ o_WSARecvFrom;
static WSAGETOVL_ o_WSAGetOverlappedResult;
static CLOSESOCKET_ o_closesocket;
static GETNAME_ o_getsockname, o_getpeername;     /* used, not hooked */
static GETSOCKOPT_ o_getsockopt;

#define MAXS 128
static struct { volatile SOCKET s; char port[8]; tick_net info; volatile LONG need; } st[MAXS];
static volatile LONG nst;                /* entries in st[] (never less than there are) */

/* Winsock calls Tick records in its wrappers: the system calls they make are not recorded again */
static DWORD ws_depth = TLS_OUT_OF_INDEXES;
static int ws_quiet(void) { return ws_depth == TLS_OUT_OF_INDEXES || TlsGetValue(ws_depth) != 0; }
static void ws_add(int d)
{
    DWORD err = GetLastError();         /* TlsGetValue clears it, and it is the program's Winsock error */
    if (ws_depth != TLS_OUT_OF_INDEXES) TlsSetValue(ws_depth, (LPVOID)((UINT_PTR)TlsGetValue(ws_depth) + (UINT_PTR)(INT_PTR)d));
    SetLastError(err);
}
#define WS(r, call) do { ws_add(1); r = call; ws_add(-1); } while (0)
static struct { volatile SOCKET s; } nonet[16];
static volatile LONG net_counter;
/* the socket each thread used last (a hint for TLS connections whose socket OpenSSL does not know) */
#define NLAST 64
static struct { volatile DWORD tid; volatile int e; } last_sock[NLAST];

static int inet_family(int f) { return f == 2 || f == 23; }     /* AF_INET, AF_INET6 */

static void copy_addr(u8 *dst, const struct sockaddr *a, int len)
{
    int n = len < 28 ? len : 28, i;
    for (i = 0; i < 28; i++) dst[i] = 0;
    if (a && n > 0 && !safe_copy(dst, a, (u32)n)) for (i = 0; i < 28; i++) dst[i] = 0;
}

/* the socket's table entry; tracked on first use if it is a TCP/UDP socket */
static int sock_entry(SOCKET s, const struct sockaddr *remote_hint, int hint_len)
{
    u8 la[28], ra[28];
    int i, ln = 28, rn = 28, type = 0, tl = sizeof type;
    if (s == INVALID_SOCKET || left_out(KIND_NET)) return -1;
    for (i = 0; i < MAXS; i++) if (st[i].s == s) return i;
    for (i = 0; i < 16; i++) if (nonet[i].s == s) return -1;
    if (!o_getsockname) return -1;
    for (i = 0; i < 28; i++) la[i] = ra[i] = 0;
    if (o_getsockname(s, (struct sockaddr *)la, &ln) != 0 || !inet_family(*(u16 *)la)) {
        static volatile LONG next;
        if (!remote_hint || !inet_family(((const struct sockaddr *)remote_hint)->sa_family)) {
            nonet[(u32)__sync_fetch_and_add(&next, 1) % 16].s = s;
            return -1;
        }
    }
    if (o_getpeername && o_getpeername(s, (struct sockaddr *)ra, &rn) != 0) for (i = 0; i < 28; i++) ra[i] = 0;
    if (remote_hint && !ra[0] && !ra[1]) copy_addr(ra, remote_hint, hint_len);
    if (o_getsockopt) o_getsockopt(s, SOL_SOCKET, SO_TYPE, (char *)&type, &tl);
    if (!lock()) return -1;
    for (i = 0; i < MAXS; i++)
        if (!st[i].s) {
            u32 n = (u32)__sync_add_and_fetch(&net_counter, 1), k = 0, j = 1;
            char d[8];
            do { d[k++] = (char)('0' + n % 10); n /= 10; } while (n && k < 6);
            st[i].port[0] = 'n';
            while (k) st[i].port[j++] = d[--k];
            st[i].port[j] = 0;
            st[i].info.proto = type == SOCK_DGRAM ? 17 : 6;
            for (k = 0; k < 28; k++) { st[i].info.local[k] = la[k]; st[i].info.remote[k] = ra[k]; }
            st[i].need = 0;
            __sync_fetch_and_add(&nst, 1);
            __sync_synchronize();
            st[i].s = s;
            break;
        }
    unlock();
    return i < MAXS ? i : -1;
}

/* refresh the local/remote addresses (after connect/accept) */
static void sock_refresh(int e)
{
    int ln = 28, rn = 28;
    u8 a[28];
    if (o_getsockname && o_getsockname(st[e].s, (struct sockaddr *)a, &ln) == 0) copy_addr(st[e].info.local, (struct sockaddr *)a, ln);
    if (o_getpeername && o_getpeername(st[e].s, (struct sockaddr *)a, &rn) == 0) copy_addr(st[e].info.remote, (struct sockaddr *)a, rn);
}

static void net_emit_id(u16 type, int e, u32 call, u32 a, u32 b, const struct sockaddr *peer, int peerlen,
                        const void *data, u32 n, u16 id)
{
    tick_net ni = st[e].info;
    ni.pad = id;
    if (peer) copy_addr(ni.remote, peer, peerlen);
    last_sock[GetCurrentThreadId() % NLAST].tid = GetCurrentThreadId();
    last_sock[GetCurrentThreadId() % NLAST].e = e;
    emit(type, (HANDLE)(UINT_PTR)st[e].s, st[e].port, a, b, call, &ni, sizeof ni, data, n);
}

static void net_emit(u16 type, int e, u32 call, u32 a, u32 b, const struct sockaddr *peer, int peerlen,
                     const void *data, u32 n)
{
    net_emit_id(type, e, call, a, b, peer, peerlen, data, n, 0);
}

/* scatter/gather buffers -> one or more records.  send_id: a send noted before its call (its outcome follows in a
 * REC_NET_SENT); late: set when the program has gone on and may have used the buffers for something else */
static void net_emit_bufs(u16 type, int e, u32 call, LPWSABUF b, DWORD nb, u32 total, u16 send_id, volatile int *late,
                          const struct sockaddr *peer, int peerlen)
{
    u8 tmp[2048];               /* under a page: this runs on the vendor program's threads, and Tick is
                                 * built without stack probes (a bigger frame can skip the guard page) */
    u32 used = 0, k, at = 0;
    for (k = 0; k < nb && total; k++) {
        WSABUF w;
        const u8 *p;
        u32 len;
        if (!safe_copy(&w, &b[k], sizeof w)) { lost(); break; }
        p = (const u8 *)w.buf;
        len = w.len < total ? w.len : total;
        total -= len;
        if (!p) continue;
        while (len) {
            u32 c = len < sizeof tmp - used ? len : (u32)sizeof tmp - used;
            int ok = safe_copy(tmp + used, p, c);
            __sync_synchronize();
            if (!ok || (late && *late)) {       /* missing and counted, never wrong bytes */
                lost();
                total = 0;
                break;
            }
            used += c; p += c; len -= c;
            if (used == sizeof tmp) {
                net_emit_id(type, e, call, send_id ? at : used, send_id ? 0xffffffffu : used, peer, peerlen, tmp, used, send_id);
                at += used;
                used = 0;
            }
        }
    }
    if (used) net_emit_id(type, e, call, send_id ? at : used, send_id ? 0xffffffffu : used, peer, peerlen, tmp, used, send_id);
}

/* what became of a send: n of its 'asked' bytes went out (~0: still on its way) */
static void net_sent(int e, u32 call, u16 id, u32 asked, u32 n)
{
    net_emit_id(REC_NET_SENT, e, call, asked, n, 0, 0, 0, 0, id);
}

static int WINAPI hk_connect(SOCKET s, const struct sockaddr *a, int n)
{
    int r = o_connect(s, a, n);
    DWORD err = GetLastError();
    int e;
    if (rec_on() && (e = sock_entry(s, a, n)) >= 0) {
        int ok = r == 0 || err == WSAEWOULDBLOCK;
        if (r == 0) sock_refresh(e);
        copy_addr(st[e].info.remote, a, n);
        net_emit(REC_NET_OPEN, e, CALL_CONNECT, (u32)ok, r == 0 ? 0 : err, 0, 0, 0, 0);
    }
    SetLastError(err);
    return r;
}

static SOCKET WINAPI hk_accept(SOCKET s, struct sockaddr *a, int *n)
{
    SOCKET r = o_accept(s, a, n);
    DWORD err = GetLastError();
    int e;
    if (r != INVALID_SOCKET && rec_on() && (e = sock_entry(r, 0, 0)) >= 0) {
        sock_refresh(e);
        net_emit(REC_NET_OPEN, e, CALL_ACCEPT, 1, 0, 0, 0, 0, 0);
    }
    SetLastError(err);
    return r;
}

static int WINAPI hk_send(SOCKET s, const char *buf, int n, int fl)
{
    int r;
    DWORD err;
    WS(r, o_send(s, buf, n, fl));
    err = GetLastError();
    int e;
    if (n > 0 && rec_on() && (e = sock_entry(s, 0, 0)) >= 0 && !IsBadReadPtr(buf, (UINT_PTR)n))
        net_emit(REC_NET_SEND, e, CALL_SEND, (u32)n, r < 0 ? 0 : (u32)r, 0, 0, buf, (u32)n);
    if (r > 0 && !nt_ok && end_in()) {          /* later Windows: end_ioctl */
        if ((e = find_sock(s)) >= 0 && !IsBadReadPtr(buf, (UINT_PTR)n))
            net_emit(REC_NET_SEND, e, CALL_SEND, (u32)n, (u32)r, 0, 0, buf, (u32)n);
        end_out();
    }
    SetLastError(err);
    return r;
}

static int WINAPI hk_recv(SOCKET s, char *buf, int n, int fl)
{
    int r;
    DWORD err;
    WS(r, o_recv(s, buf, n, fl));
    err = GetLastError();
    int e;
    if (r > 0 && rec_on() && (e = sock_entry(s, 0, 0)) >= 0)
        net_emit(REC_NET_RECV, e, CALL_RECV, (u32)n, 0, 0, 0, buf, (u32)r);
    SetLastError(err);
    return r;
}

static int WINAPI hk_sendto(SOCKET s, const char *buf, int n, int fl, const struct sockaddr *to, int tl)
{
    int r;
    DWORD err;
    WS(r, o_sendto(s, buf, n, fl, to, tl));
    err = GetLastError();
    int e;
    if (n > 0 && rec_on() && (e = sock_entry(s, to, tl)) >= 0 && !IsBadReadPtr(buf, (UINT_PTR)n))
        net_emit(REC_NET_SEND, e, CALL_SENDTO, (u32)n, r < 0 ? 0 : (u32)r, to, tl, buf, (u32)n);
    SetLastError(err);
    return r;
}

static int WINAPI hk_recvfrom(SOCKET s, char *buf, int n, int fl, struct sockaddr *from, int *fl2)
{
    int r;
    DWORD err;
    WS(r, o_recvfrom(s, buf, n, fl, from, fl2));
    err = GetLastError();
    int e;
    if (r > 0 && rec_on() && (e = sock_entry(s, 0, 0)) >= 0)
        net_emit(REC_NET_RECV, e, CALL_RECVFROM, (u32)n, 0, from, from && fl2 ? *fl2 : 0, buf, (u32)r);
    SetLastError(err);
    return r;
}

/* receives still running: overlapped WSARecv/WSARecvFrom, and every receive seen at the system call */
#define MAXNOV 512
#define NOVRECV 256                 /* the first ones are for receives only, the rest for sends: neither can fill the other's */
#define NOVB 16
enum { NOV_CALL, NOV_SYS, NOV_SEEN };   /* in Winsock's function, whose socket may ignore the OVERLAPPED; at the system
                                         * call; under way for certain (the call said so: STATUS_PENDING was written) */
/* the WSABUF array itself may be gone once WSARecv returns (it often lives on the caller's stack): its entries are
 * copied; the buffers they point to stay the program's until the receive is finished.  ov: the OVERLAPPED or I/O
 * status block (both start with status and byte count); ctx: what a completion port hands out for it */
typedef struct {
    LPWSAOVERLAPPED volatile ov;
    PVOID ctx;
    volatile u32 id;            /* which use of this entry: the same OVERLAPPED comes back again and again */
    volatile int busy, seen;    /* busy: a thread is copying its bytes now */
    volatile int late;          /* the program went on before that thread was ready: what it copies now may be wrong */
    volatile int state;         /* NOV_* */
    ULONG_PTR was[2];           /* what *ov held before the call */
    u16 send; u32 asked;        /* a send (its bytes are recorded already): only its outcome is awaited */
    SOCKET s; WSABUF b[NOVB]; DWORD nb; u32 call; struct sockaddr *from; LPINT fromlen;
} nov_entry;
static nov_entry nov[MAXNOV];

static volatile LONG nnov;               /* entries in nov[] */
static volatile LONG nov_ids;

static int data_status(LONG s) { return s >= 0 || s == (LONG)0x80000005; }   /* also a datagram cut short */

static int find_sock(SOCKET s)
{
    int i;
    if (nst) for (i = 0; i < MAXS; i++) if (st[i].s == s) return i;
    return -1;
}

static void sock_free(int e, SOCKET s)
{
    if (__sync_bool_compare_and_swap(&st[e].s, s, 0)) __sync_fetch_and_sub(&nst, 1);    /* needs no lock */
}

/* what is needed of an entry to look at the program's OVERLAPPED without the lock */
typedef struct { LPWSAOVERLAPPED ov; PVOID ctx; SOCKET s; u32 id; int state, seen; u16 send; ULONG_PTR was[2]; } nov_snap;

static int nov_look(int i, nov_snap *c)
{
    if (!nov[i].ov) return 0;
    if (!lock()) return 0;
    c->ov = nov[i].ov; c->ctx = nov[i].ctx; c->s = nov[i].s; c->id = nov[i].id;
    c->state = nov[i].state; c->seen = nov[i].seen; c->send = nov[i].send;
    c->was[0] = nov[i].was[0]; c->was[1] = nov[i].was[1];
    unlock();
    return c->ov != 0;
}
/* entry i is still the one that was looked at (with the lock) */
static int nov_same(int i, const nov_snap *c) { return nov[i].ov && nov[i].ov == c->ov && nov[i].id == c->id; }

static void nov_finish(int i, const nov_snap *c, u32 n);

/* how many bytes the outcome v means for an entry; ~0: cannot be said */
static u32 nov_count(const nov_snap *c, const ULONG_PTR v[2])
{
    LONG stt = (LONG)v[0];
    /* a send's OVERLAPPED may be gone and its memory used again: only what looks like an outcome counts */
    if (c->send && (stt == 0 ? !v[1] : (u32)stt >> 30 != 3 || v[1])) return 0xffffffffu;
    return data_status(stt) ? (u32)v[1] : 0;
}

/* the program uses ov again: what it was used for before is over, also when it ended exactly as the use before that */
static void nov_reuse(LPWSAOVERLAPPED ov)
{
    int i;
    ULONG_PTR v[2];
    if (nnov) for (i = 0; i < MAXNOV; i++) {
        nov_snap c;
        if (nov[i].ov != ov || !nov_look(i, &c) || c.ov != ov) continue;
        if (c.state != NOV_CALL && safe_copy(v, ov, sizeof v) && (LONG)v[0] != IO_PENDING) nov_finish(i, &c, nov_count(&c, v));
        if (!lock()) return;
        if (nov_same(i, &c) && !nov[i].busy) {                          /* nobody can say how it ended */
            if (!c.send) __sync_fetch_and_add(&R->drops, 1);
            nov[i].ov = 0;
            __sync_fetch_and_sub(&nnov, 1);
        }
        unlock();
    }
}

static u32 nov_add(LPWSAOVERLAPPED ov, PVOID ctx, SOCKET s, LPWSABUF b, DWORD nb, u32 call, struct sockaddr *from, LPINT fl,
                   u16 send, u32 asked)
{
    int i, end = send ? MAXNOV : NOVRECV;
    u32 id = 0;
    ULONG_PTR was[2];
    WSABUF list[NOVB];
    if (nb > NOVB) { nb = NOVB; lost(); }
    if (nb && !safe_copy(list, b, nb * (u32)sizeof *b)) { lost(); return 0; }       /* never read with the lock held */
    nov_reuse(ov);
    io_snap(ov, was);
    if (!lock()) return 0;
    for (i = send ? NOVRECV : 0; i < end && nov[i].ov; i++) ;
    if (i < end) {
        DWORD k;
        nov_entry *e = &nov[i];
        __sync_fetch_and_add(&nnov, 1);
        for (k = 0; k < nb; k++) e->b[k] = list[k];
        while (!(id = (u32)__sync_add_and_fetch(&nov_ids, 1))) ;
        e->s = s; e->nb = nb; e->call = call; e->from = from; e->fromlen = fl;
        e->state = call == CALL_AFD_SEND || call == CALL_AFD_RECV ? NOV_SYS : NOV_CALL;
        e->was[0] = was[0]; e->was[1] = was[1];
        e->ctx = ctx; e->seen = 0; e->late = 0; e->send = send; e->asked = asked; e->id = id;
        __sync_synchronize();
        e->ov = ov;
    } else if (!send) __sync_fetch_and_add(&R->drops, 1);    /* its data will be missing: say so */
    unlock();
    return id;
}

/* Winsock said WSA_IO_PENDING: it has written STATUS_PENDING into the OVERLAPPED, so anything else there is the outcome */
static void nov_seen(u32 id)
{
    int i;
    if (!id) return;
    if (!lock()) return;
    for (i = 0; i < MAXNOV; i++)
        if (nov[i].ov && nov[i].id == id) { nov[i].was[0] = IO_PENDING; nov[i].state = NOV_SEEN; break; }
    unlock();
}

/* entry i, if it is still the one looked at: record n bytes and free it.  A thread that finds another one copying waits for
 * it (copy_wait).  n = ~0: not known (sends) */
static void nov_finish(int i, const nov_snap *was, u32 n)
{
    u32 id = was->id;
    int e;
    nov_entry c;
    if (!lock()) return;
    if (!nov_same(i, was)) { unlock(); return; }
    if (nov[i].busy) {
        unlock();
        copy_wait(&nov[i].id, id, &nov[i].busy, &nov[i].late);
        return;
    }
    nov[i].busy = 1;
    c = nov[i];
    unlock();
    if (c.send) {
        if (n <= c.asked && (e = find_sock(c.s)) >= 0) net_sent(e, c.call, c.send, c.asked, n);
    } else if (n && (e = find_sock(c.s)) >= 0) {
        u8 from[28];                                /* the sender's address may go the same way as the buffers */
        int fl = 0;
        if (!c.from || !c.fromlen || !safe_copy(&fl, c.fromlen, sizeof fl) || fl < 0) fl = 0;
        if (fl > (int)sizeof from) fl = sizeof from;
        if (fl && !safe_copy(from, c.from, (u32)fl)) fl = 0;
        __sync_synchronize();
        if (nov[i].late) fl = 0;
        net_emit_bufs(REC_NET_RECV, e, c.call, c.b, c.nb, n, 0, &nov[i].late, fl ? (struct sockaddr *)from : 0, fl);
    }
    e = lock();                         /* this thread has the entry: it is given back in any case */
    nov[i].ov = 0;
    nov[i].busy = 0;
    __sync_fetch_and_sub(&nnov, 1);
    if (e) unlock();
}

/* the use 'id' has ended with its call: n bytes, or as many as the call's own count got says, or else io (both read
 * only while the entry is there) */
static void nov_end(u32 id, const LPWSAOVERLAPPED io, const DWORD *got, u32 n)
{
    int i;
    if (id) for (i = 0; i < MAXNOV; i++)
        if (nov[i].ov && nov[i].id == id) {
            nov_snap c;
            ULONG_PTR v[2];
            DWORD k;
            if (!nov_look(i, &c) || c.id != id) return;
            if (got ? !safe_copy(&k, got, sizeof k) : io && !safe_copy(v, io, sizeof v)) {
                n = 0;                                  /* gone meanwhile: then the entry should be too */
                if (!lock()) return;
                if (nov_same(i, &c) && !nov[i].busy && !c.send) lost();
                unlock();
            } else if (got) n = k;
            else if (io) n = (u32)v[1];
            nov_finish(i, &c, n);
            return;
        }
}

/* what is running on ov now; 0: nothing */
static u32 nov_find(LPWSAOVERLAPPED ov)
{
    int i;
    nov_snap c;
    if (ov && nnov) for (i = 0; i < MAXNOV; i++) if (nov[i].ov == ov && nov_look(i, &c) && c.ov == ov) return c.id;
    return 0;
}

/* the program asked about the use 'id' and was told: finished, with n bytes */
static void nov_done(u32 id, u32 n) { nov_end(id, 0, 0, n); }

/* the socket is closed: forget what was still running */
static void nov_drop(SOCKET s, u32 upto)     /* upto: nov_ids before the close; a new socket may have the same number */
{
    int i;
    if (!nnov) return;
    if (!lock()) {                                      /* then at least nothing wrong is recorded */
        for (i = 0; i < MAXNOV; i++) if (nov[i].ov && nov[i].s == s && id_upto(nov[i].id, upto)) nov[i].late = 1;
        return;
    }
    for (i = 0; i < MAXNOV; i++)
        if (nov[i].ov && nov[i].s == s && id_upto(nov[i].id, upto)) {
            if (nov[i].busy) nov[i].late = 1;
            else { nov[i].ov = 0; __sync_fetch_and_sub(&nnov, 1); }
        }
    unlock();
}

/* Receives that finished without the program asking WSAGetOverlappedResult: WinINet (http:// pages through
 * Windows) and others learn about them from an I/O completion port or the thread pool, inside Windows.  The
 * OVERLAPPED then no longer says STATUS_PENDING (io_over) and holds the byte count.  Checked after the program's waits, for a
 * socket just before the program receives on it again or closes it (so its buffer still holds those bytes), and by
 * the 1 ms poller (all = 2), which leaves an entry one round to the thread that is being told. */
static void nov_check(SOCKET s, int all)
{
    int i;
    if (!nnov) return;
    for (i = 0; i < MAXNOV; i++) {
        nov_snap c;
        LONG stt;
        ULONG_PTR v[2];
        if (!nov_look(i, &c) || (!all && c.s != s) || (all == 2 && c.state == NOV_CALL)) continue;
        if (!safe_copy(v, c.ov, sizeof v)) {                                   /* gone: nobody can say what became of it */
            if (!lock()) return;
            if (nov_same(i, &c) && !nov[i].busy && !c.send) __sync_fetch_and_add(&R->drops, 1);
            unlock();
            nov_finish(i, &c, c.send ? 0xffffffffu : 0);
            continue;
        }
        stt = (LONG)v[0];
        if (!io_over(v, c.was)) continue;
        if (all == 2 && !c.seen) {
            if (!lock()) return;
            if (nov_same(i, &c)) nov[i].seen = 1;
            unlock();
            continue;
        }
        if (!safe_copy(v, c.ov, sizeof v) || (LONG)v[0] != stt) continue;     /* the count is written before the status is seen */
        nov_finish(i, &c, nov_count(&c, v));
    }
}

/* ---- sends ----
 * Their bytes are copied into the ring before the call: once the system has them another thread can see the send
 * finish and reuse the buffers.  How many really went out follows in a REC_NET_SENT, at once when the call says so
 * itself, else when the program learns it (nov[]).  Tick books the bytes by that. */
typedef struct { u16 id; u32 call, asked, entry; } send_note;

/* 0: its list of buffers cannot be read, nothing is recorded */
static int send_before(send_note *w, int e, SOCKET s, LPWSABUF b, DWORD nb, u32 call, LPWSAOVERLAPPED ov, PVOID ctx,
                        const struct sockaddr *to, int tl)
{
    static volatile LONG ids;
    ULONG_PTR was[2];
    WSABUF part[NOVB];
    u32 k, m, j;
    w->asked = w->entry = 0;
    w->call = call;
    while (!(w->id = (u16)__sync_add_and_fetch(&ids, 1))) ;
    for (k = 0; k < nb; k += m) {
        m = nb - k < NOVB ? nb - k : NOVB;
        if (!safe_copy(part, b + k, m * (u32)sizeof *b)) { lost(); return 0; }
        for (j = 0; j < m; j++) w->asked += part[j].len;
    }
    net_emit_bufs(REC_NET_SEND, e, call, b, nb, w->asked, w->id, 0, to, tl);
    if (ov && safe_copy(was, ov, sizeof was)) w->entry = nov_add(ov, ctx, s, 0, 0, call, 0, 0, w->id, w->asked);
    return 1;
}

/* the count of a call that has already finished; ~0 when it does not say */
static u32 sent_now(const send_note *w, const void *io)
{
    ULONG_PTR v[2];
    if (!safe_copy(v, io, sizeof v) || (LONG)v[0] != 0 || !v[1] || v[1] > w->asked) return 0xffffffffu;
    return (u32)v[1];
}

/* the call has returned: n bytes sent, 0 refused, ~0 on its way.  The entry in nov[] is gone when another thread
 * has already told the outcome */
static void send_after(const send_note *w, SOCKET s, u32 n)
{
    int e;
    if (n != 0xffffffffu && w->entry) { nov_end(w->entry, 0, 0, n > w->asked ? w->asked : n); return; }
    if ((e = find_sock(s)) >= 0) net_sent(e, w->call, w->id, w->asked, n != 0xffffffffu && n > w->asked ? w->asked : n);
}

/* the same for Winsock's functions.  A socket made without WSA_FLAG_OVERLAPPED ignores ov, and Tick cannot know that
 * for certain: the count the call itself returns goes first, ov is only read, and only when there is no such count */
static void send_after_ws(const send_note *w, SOCKET s, int r, DWORD err, LPWSAOVERLAPPED ov, const DWORD *sent)
{
    DWORD k;
    if (r != 0 && err != WSA_IO_PENDING) { send_after(w, s, 0); return; }
    if (r != 0) nov_seen(w->entry);
    send_after(w, s, r != 0 ? 0xffffffffu : sent ? (safe_copy(&k, sent, sizeof k) ? k : 0xffffffffu)
                                          : ov ? sent_now(w, ov) : w->asked);
}

static int WINAPI hk_WSASend(SOCKET s, LPWSABUF b, DWORD nb, LPDWORD sent, DWORD fl, LPWSAOVERLAPPED ov,
                             LPWSAOVERLAPPED_COMPLETION_ROUTINE cr)
{
    int r, e = -1;
    send_note w;
    DWORD err;
    if (cr && nt_ok) return o_WSASend(s, b, nb, sent, fl, ov, cr);     /* recorded at the system call */
    if (rec_on() && b && nb && nb <= 4096 && (e = sock_entry(s, 0, 0)) >= 0 && !send_before(&w, e, s, b, nb, CALL_WSASEND, cr ? 0 : ov, ov, 0, 0)) e = -1;
    WS(r, o_WSASend(s, b, nb, sent, fl, ov, cr));
    err = GetLastError();
    if (e >= 0) send_after_ws(&w, s, r, err, ov, sent);
    SetLastError(err);
    return r;
}

static int WINAPI hk_WSASendTo(SOCKET s, LPWSABUF b, DWORD nb, LPDWORD sent, DWORD fl, const struct sockaddr *to, int tl, LPWSAOVERLAPPED ov,
                             LPWSAOVERLAPPED_COMPLETION_ROUTINE cr)
{
    int r, e = -1;
    send_note w;
    DWORD err;
    if (cr && nt_ok) return o_WSASendTo(s, b, nb, sent, fl, to, tl, ov, cr);     /* recorded at the system call */
    if (rec_on() && b && nb && nb <= 4096 && (e = sock_entry(s, to, tl)) >= 0 && !send_before(&w, e, s, b, nb, CALL_WSASENDTO, cr ? 0 : ov, ov, to, tl)) e = -1;
    WS(r, o_WSASendTo(s, b, nb, sent, fl, to, tl, ov, cr));
    err = GetLastError();
    if (e >= 0) send_after_ws(&w, s, r, err, ov, sent);
    SetLastError(err);
    return r;
}

static int peek(const DWORD *fl)
{
    DWORD v;
    return fl && safe_copy(&v, fl, sizeof v) && (v & MSG_PEEK);
}

static int WINAPI hk_WSARecv(SOCKET s, LPWSABUF b, DWORD nb, LPDWORD got, LPDWORD fl, LPWSAOVERLAPPED ov,
                             LPWSAOVERLAPPED_COMPLETION_ROUTINE cr)
{
    int r, e = -1;
    u32 id = 0;
    int use = 0;                    /* ov is one (a socket that ignores it may be given anything) */
    ULONG_PTR was[2];
    DWORD err, k;
    if (nnov && rec_on()) nov_check(s, 0);
    if (cr && nt_ok) return o_WSARecv(s, b, nb, got, fl, ov, cr);     /* recorded at the system call */
    if (rec_on() && b && nb && nb <= 4096 && !peek(fl) &&
        (e = sock_entry(s, 0, 0)) >= 0 && ov && !cr && (use = safe_copy(was, ov, sizeof was)) != 0) {
        id = nov_add(ov, ov, s, b, nb, CALL_WSARECV, 0, 0, 0, 0);
    }
    WS(r, o_WSARecv(s, b, nb, got, fl, ov, cr));
    err = GetLastError();
    if (id) {       /* noted before the call: another thread may see it finish before the call returns */
        if (r == 0) nov_end(id, ov, got, 0);        /* got and ov may be gone: read only if nobody was told yet */
        else if (err == WSA_IO_PENDING) nov_seen(id);
        else nov_end(id, 0, 0, 0);
    } else if (e >= 0 && r == 0 && !use && got && !safe_copy(&k, got, sizeof k)) lost();
    else if (e >= 0 && r == 0 && !use && got && k)
        net_emit_bufs(REC_NET_RECV, e, CALL_WSARECV, b, nb, k, 0, 0, 0, 0);
    SetLastError(err);
    return r;
}

static int WINAPI hk_WSARecvFrom(SOCKET s, LPWSABUF b, DWORD nb, LPDWORD got, LPDWORD fl, struct sockaddr *from,
                                 LPINT fromlen, LPWSAOVERLAPPED ov, LPWSAOVERLAPPED_COMPLETION_ROUTINE cr)
{
    int r, e = -1;
    u32 id = 0;
    int use = 0;                    /* ov is one (a socket that ignores it may be given anything) */
    ULONG_PTR was[2];
    DWORD err, k;
    int fl2;
    if (nnov && rec_on()) nov_check(s, 0);
    if (cr && nt_ok) return o_WSARecvFrom(s, b, nb, got, fl, from, fromlen, ov, cr);     /* recorded at the system call */
    if (rec_on() && b && nb && nb <= 4096 && !peek(fl) &&
        (e = sock_entry(s, 0, 0)) >= 0 && ov && !cr && (use = safe_copy(was, ov, sizeof was)) != 0) {
        id = nov_add(ov, ov, s, b, nb, CALL_WSARECVFROM, from, fromlen, 0, 0);
    }
    WS(r, o_WSARecvFrom(s, b, nb, got, fl, from, fromlen, ov, cr));
    err = GetLastError();
    if (id) {       /* noted before the call: another thread may see it finish before the call returns */
        if (r == 0) nov_end(id, ov, got, 0);        /* got and ov may be gone: read only if nobody was told yet */
        else if (err == WSA_IO_PENDING) nov_seen(id);
        else nov_end(id, 0, 0, 0);
    } else if (e >= 0 && r == 0 && !use && got && !safe_copy(&k, got, sizeof k)) lost();
    else if (e >= 0 && r == 0 && !use && got && k)
        net_emit_bufs(REC_NET_RECV, e, CALL_WSARECVFROM, b, nb, k, 0, 0, from,
                      from && fromlen && safe_copy(&fl2, fromlen, sizeof fl2) ? fl2 : 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_WSAGetOverlappedResult(SOCKET s, LPWSAOVERLAPPED ov, LPDWORD n, BOOL wait, LPDWORD fl)
{
    u32 id = rec_on() ? nov_find(ov) : 0;      /* before the call: see hk_GetOverlappedResult */
    BOOL r = o_WSAGetOverlappedResult(s, ov, n, wait, fl);
    DWORD err = GetLastError();
    if (r && n && id && R->active) nov_done(id, *n);
    SetLastError(err);
    return r;
}

/* the poller is asking for this socket's addresses at this moment: it must not be closed under it (at most some 20 ms) */
static volatile SOCKET resolving;
static void resolve_wait(SOCKET s)
{
    DWORD err, t0;
    if (resolving != s) return;
    err = GetLastError();
    t0 = GetTickCount();
    while (resolving == s && !leaving() && GetTickCount() - t0 < 16) Sleep(0);
    SetLastError(err);
}

static int WINAPI hk_closesocket(SOCKET s)
{
    int i, e = -1;
    int r;
    u32 upto;
    DWORD err;
    if (nnov && rec_on()) nov_check(s, 0);          /* receives finished before the close */
    for (i = 0; i < MAXS; i++) if (st[i].s == s) { e = i; break; }
    if (e >= 0) st[e].need = 0;
    __sync_synchronize();
    resolve_wait(s);
    upto = (u32)nov_ids;
    WS(r, o_closesocket(s));
    err = GetLastError();
    if (r != 0) { SetLastError(err); return r; }        /* still open (WSAEWOULDBLOCK) */
    if (e >= 0 && rec_on()) net_emit(REC_NET_CLOSE, e, CALL_CLOSESOCKET, 0, 0, 0, 0, 0, 0);
    if (e >= 0) sock_free(e, s);
    nov_drop(s, upto);                                      /* receives still pending end with the socket */
    for (i = 0; i < 16; i++) if (nonet[i].s == s) nonet[i].s = 0;
    SetLastError(err);
    return r;
}

/* ---------------- TLS: OpenSSL, what the program says before encryption ----------------
 * Part of Network (left out with it).  Read-only like every hook here: the real function runs first and its
 * result, data and error are passed back unchanged; the hook only copies the bytes it returned or was given.
 * Two ways in:
 * 1. An OpenSSL DLL (ssleay32.dll / libssl32.dll for 0.9.8-1.0.2, libssl-1_1*.dll, libssl-3*.dll: any module
 *    exporting SSL_read, SSL_write and SSL_get_fd): the program's imports of SSL_read, SSL_write, SSL_read_ex,
 *    SSL_write_ex, SSL_connect, SSL_do_handshake and SSL_free are patched like the Winsock ones.
 * 2. OpenSSL 0.9.8/1.0.x compiled into a module (which exports none of it): SSL_read/SSL_write/SSL_connect/SSL_free call through the protocol tables (SSL_METHOD: int
 *    version 0x0300-0x0303, then 28 pointers, all into the module's code except the 25th, which points to
 *    data).  In a module that contains "TLSv1 part of OpenSSL" Tick looks for tables of exactly that shape in the
 *    read-only data and replaces their read, write, connect and free pointers (one aligned pointer write
 *    each).  Calls nested inside an outer one (SSL_read export -> table, SSLv23 -> TLS table) are recorded once.
 * Each connection (SSL object) is "t1", "t2", ...; its addresses come from its socket (SSL_get_fd, or a 1.0.x
 * socket BIO), else from the socket the same thread used last.  Records: REC_NET_* with CALL_SSL_*. */

typedef int (__cdecl *SSLRW_)(void *, void *, int);
typedef int (__cdecl *SSLRWEX_)(void *, void *, size_t, size_t *);
typedef int (__cdecl *SSL1_)(void *);
typedef void (__cdecl *SSLFREE_)(void *);

#define MAXT 64
static struct { void *volatile ssl; char port[8]; tick_net info; u8 tried, opened, known; } tt[MAXT];
static volatile LONG tls_counter;
static DWORD ssl_depth = TLS_OUT_OF_INDEXES;
static int ssl_static_only;         /* test setting TICK_TEST_SSL=static: leave the DLL exports alone */

static int ssl_enter(void)          /* 1 for the outermost OpenSSL call on this thread */
{
    UINT_PTR d;
    if (ssl_depth == TLS_OUT_OF_INDEXES) return 0;
    d = (UINT_PTR)TlsGetValue(ssl_depth);
    TlsSetValue(ssl_depth, (LPVOID)(d + 1));
    return d == 0;
}

static void ssl_leave(void)
{
    if (ssl_depth != TLS_OUT_OF_INDEXES) TlsSetValue(ssl_depth, (LPVOID)((UINT_PTR)TlsGetValue(ssl_depth) - 1));
}

/* the socket OpenSSL reads from */
static SOCKET ssl_socket(void *ssl, SSL1_ get_fd)
{
    u8 *p, *bio, *meth;
    int type;
    if (get_fd) {
        int fd = get_fd(ssl);
        return fd < 0 ? INVALID_SOCKET : (SOCKET)(UINT_PTR)(u32)fd;
    }
    /* OpenSSL 0.9.8/1.0.x: struct ssl_st { int version, type; SSL_METHOD *method; BIO *rbio; ... };
     * struct bio_st { BIO_METHOD *method; long (*callback)(); char *cb_arg; int init, shutdown, flags,
     * retry_reason, num; ... }; BIO_METHOD starts with int type */
    p = (u8 *)ssl + 8 + sizeof(void *);
    if (IsBadReadPtr(p, sizeof(void *))) return INVALID_SOCKET;
    bio = *(u8 **)p;
    if (!bio || IsBadReadPtr(bio, 3 * sizeof(void *) + 5 * 4)) return INVALID_SOCKET;
    meth = *(u8 **)bio;
    if (!meth || IsBadReadPtr(meth, 4)) return INVALID_SOCKET;
    type = *(int *)meth;
    if (type != 0x0505 && type != 0x050c) return INVALID_SOCKET;   /* BIO_TYPE_SOCKET, BIO_TYPE_CONNECT */
    return (SOCKET)(UINT_PTR)(u32)*(int *)(bio + 3 * sizeof(void *) + 4 * 4);
}

static void ssl_addresses(void *ssl, SSL1_ get_fd, tick_net *ni, u8 *known)
{
    SOCKET s = ssl_socket(ssl, get_fd);
    DWORD tid = GetCurrentThreadId();
    int k;
    if (s != INVALID_SOCKET && (k = sock_entry(s, 0, 0)) >= 0) { *ni = st[k].info; *known = 1; return; }
    k = last_sock[tid % NLAST].e;
    if (last_sock[tid % NLAST].tid == tid && k >= 0 && k < MAXS && st[k].s) { *ni = st[k].info; *known = 2; }
}

static int ssl_entry(void *ssl, SSL1_ get_fd)
{
    tick_net ni;
    u8 known = 0;
    int i, e = -1;
    for (i = 0; i < MAXT; i++)
        if (tt[i].ssl == ssl) {
            if (!tt[i].known) ssl_addresses(ssl, get_fd, &tt[i].info, &tt[i].known);
            return i;
        }
    memset(&ni, 0, sizeof ni);
    ni.proto = 6;
    ssl_addresses(ssl, get_fd, &ni, &known);
    if (!lock()) return -1;
    for (i = 0; i < MAXT; i++)
        if (!tt[i].ssl) {
            u32 n = (u32)__sync_add_and_fetch(&tls_counter, 1), k = 0, j = 1;
            char d[8];
            do { d[k++] = (char)('0' + n % 10); n /= 10; } while (n && k < 6);
            tt[i].port[0] = 't';
            while (k) tt[i].port[j++] = d[--k];
            tt[i].port[j] = 0;
            tt[i].info = ni;
            tt[i].known = known;
            tt[i].tried = tt[i].opened = 0;
            __sync_synchronize();
            tt[i].ssl = ssl;
            e = i;
            break;
        }
    unlock();
    return e;
}

static void ssl_emit(u16 type, int e, u32 call, u32 a, u32 b, const void *data, u32 n)
{
    emit(type, (HANDLE)tt[e].ssl, tt[e].port, a, b, call, &tt[e].info, sizeof(tick_net), data, n);
}

static void ssl_opened(int e)
{
    if (tt[e].opened) return;
    tt[e].opened = 1;
    ssl_emit(REC_NET_OPEN, e, CALL_SSL_CONNECT, 1, 0, 0, 0);
}

static int tls_on(void) { return rec_on() && !left_out(KIND_NET); }

static void ssl_data(void *ssl, SSL1_ get_fd, int out, u32 call, u32 asked, const void *buf, u32 n)
{
    int e;
    if (!buf || !n || IsBadReadPtr(buf, n) || (e = ssl_entry(ssl, get_fd)) < 0) return;
    ssl_opened(e);
    ssl_emit(out ? REC_NET_SEND : REC_NET_RECV, e, call, out ? n : asked, n, buf, n);
}

static int ssl_rw(SSLRW_ real, void *ssl, void *buf, int n, int out, SSL1_ get_fd, u32 call)
{
    int outer = ssl_enter();
    int r = real(ssl, buf, n);
    DWORD err = GetLastError();
    ssl_leave();
    if (outer && r > 0 && tls_on()) ssl_data(ssl, get_fd, out, call, (u32)n, buf, (u32)r);
    SetLastError(err);
    return r;
}

static int ssl_rwex(SSLRWEX_ real, void *ssl, void *buf, size_t n, size_t *done, int out, SSL1_ get_fd, u32 call)
{
    int outer = ssl_enter();
    int r = real(ssl, buf, n, done);
    DWORD err = GetLastError();
    ssl_leave();
    if (outer && r == 1 && done && !IsBadReadPtr(done, sizeof *done) && *done && tls_on())
        ssl_data(ssl, get_fd, out, call, (u32)n, buf, (u32)*done);
    SetLastError(err);
    return r;
}

/* SSL_connect / SSL_do_handshake: note that a handshake was tried, and when it completed */
static int ssl_hs(SSL1_ real, void *ssl, SSL1_ get_fd)
{
    int r = real(ssl), e;
    DWORD err = GetLastError();
    if (tls_on() && (e = ssl_entry(ssl, get_fd)) >= 0) {
        tt[e].tried = 1;
        if (r == 1) ssl_opened(e);
    }
    SetLastError(err);
    return r;
}

/* SSL_free: the connection ends (recorded before the object is gone) */
static void ssl_free_hook(SSLFREE_ real, void *ssl)
{
    int outer = ssl_enter(), e;
    DWORD err = GetLastError();
    if (outer && ssl && R) {
        for (e = 0; e < MAXT; e++) if (tt[e].ssl == ssl) break;
        if (e < MAXT) {
            if (R->active && !left_out(KIND_NET)) {
                if (tt[e].opened) ssl_emit(REC_NET_CLOSE, e, CALL_SSL_FREE, 0, 0, 0, 0);
                else if (tt[e].tried) ssl_emit(REC_NET_OPEN, e, CALL_SSL_CONNECT, 0, 0, 0, 0);  /* never completed */
            }
            tt[e].ssl = 0;                              /* needs no lock */
        }
    }
    SetLastError(err);
    real(ssl);
    ssl_leave();
}

/* ---- way 1: OpenSSL DLLs, by their exports ---- */

#define NSSL 4
static struct { HMODULE m; SSLRW_ read, write; SSLRWEX_ read_ex, write_ex; SSL1_ connect, handshake, get_fd; SSLFREE_ free; } ss[NSSL];
static const char *const ssl_names[7] = {"SSL_read", "SSL_write", "SSL_read_ex", "SSL_write_ex", "SSL_connect",
                                         "SSL_do_handshake", "SSL_free"};

#define SSL_HOOKS(k) \
static int __cdecl hk_SSL_read_##k(void *s, void *b, int n) { return ssl_rw(ss[k].read, s, b, n, 0, ss[k].get_fd, CALL_SSL_READ); } \
static int __cdecl hk_SSL_write_##k(void *s, void *b, int n) { return ssl_rw(ss[k].write, s, b, n, 1, ss[k].get_fd, CALL_SSL_WRITE); } \
static int __cdecl hk_SSL_read_ex_##k(void *s, void *b, size_t n, size_t *d) \
    { return ssl_rwex(ss[k].read_ex, s, b, n, d, 0, ss[k].get_fd, CALL_SSL_READ); } \
static int __cdecl hk_SSL_write_ex_##k(void *s, void *b, size_t n, size_t *d) \
    { return ssl_rwex(ss[k].write_ex, s, b, n, d, 1, ss[k].get_fd, CALL_SSL_WRITE); } \
static int __cdecl hk_SSL_connect_##k(void *s) { return ssl_hs(ss[k].connect, s, ss[k].get_fd); } \
static int __cdecl hk_SSL_do_handshake_##k(void *s) { return ssl_hs(ss[k].handshake, s, ss[k].get_fd); } \
static void __cdecl hk_SSL_free_##k(void *s) { ssl_free_hook(ss[k].free, s); }
SSL_HOOKS(0)
SSL_HOOKS(1)
SSL_HOOKS(2)
SSL_HOOKS(3)

#define SSL_ROW(k) \
    {(void **)&ss[k].read, (void *)hk_SSL_read_##k}, {(void **)&ss[k].write, (void *)hk_SSL_write_##k}, \
    {(void **)&ss[k].read_ex, (void *)hk_SSL_read_ex_##k}, {(void **)&ss[k].write_ex, (void *)hk_SSL_write_ex_##k}, \
    {(void **)&ss[k].connect, (void *)hk_SSL_connect_##k}, {(void **)&ss[k].handshake, (void *)hk_SSL_do_handshake_##k}, \
    {(void **)&ss[k].free, (void *)hk_SSL_free_##k},
static struct { void **orig; void *hook; } sslh[] = { SSL_ROW(0) SSL_ROW(1) SSL_ROW(2) SSL_ROW(3) };
#define NSSLH (sizeof sslh / sizeof sslh[0])

static void mod_text(const char *what, const char *name, const char *rest)
{
    sbuf b;
    sb_init(&b, 300);
    sb_str(&b, what);
    sb_str(&b, name);
    sb_str(&b, rest);
    if (b.p) emit_text(REC_TEXT, b.p);
    sb_free(&b);
}

static void ssl_dll(HMODULE m, const char *name)
{
    int k, i;
    FARPROC f[7];
    if (ssl_static_only || !GetProcAddress(m, "SSL_read") || !GetProcAddress(m, "SSL_write") ||
        !GetProcAddress(m, "SSL_get_fd"))
        return;
    for (k = 0; k < NSSL; k++) if (ss[k].m == m) return;
    for (k = 0; k < NSSL && ss[k].m; k++) ;
    if (k == NSSL) { mod_text("TLS: one OpenSSL DLL too many, not listened to: ", name, ""); return; }
    for (i = 0; i < 7; i++) f[i] = GetProcAddress(m, ssl_names[i]);
    ss[k].get_fd = (SSL1_)(void *)GetProcAddress(m, "SSL_get_fd");
    ss[k].read = (SSLRW_)(void *)f[0];
    ss[k].write = (SSLRW_)(void *)f[1];
    ss[k].read_ex = (SSLRWEX_)(void *)f[2];
    ss[k].write_ex = (SSLRWEX_)(void *)f[3];
    ss[k].connect = (SSL1_)(void *)f[4];
    ss[k].handshake = (SSL1_)(void *)f[5];
    ss[k].free = (SSLFREE_)(void *)f[6];
    __sync_synchronize();
    ss[k].m = m;
    mod_text("TLS: OpenSSL DLL ", name, " found: the program's SSL_read/SSL_write calls are recorded "
                                       "(decrypted) as connections t1, t2, ...");
}

/* ---- way 2: OpenSSL 0.9.8/1.0.x inside a module, through its SSL_METHOD tables ---- */

#define NMT 6       /* distinct functions per kind (OpenSSL 1.0.1 has two: ssl3_* and ssl23_*) */
static void *mt_orig[4][NMT];       /* [0] ssl_read, [1] ssl_write, [2] ssl_connect, [3] ssl_free */

#define MT_HOOKS(k) \
static int __cdecl mt_read_##k(void *s, void *b, int n) { return ssl_rw((SSLRW_)mt_orig[0][k], s, b, n, 0, 0, CALL_SSL_READ); } \
static int __cdecl mt_write_##k(void *s, void *b, int n) { return ssl_rw((SSLRW_)mt_orig[1][k], s, b, n, 1, 0, CALL_SSL_WRITE); } \
static int __cdecl mt_connect_##k(void *s) { return ssl_hs((SSL1_)mt_orig[2][k], s, 0); } \
static void __cdecl mt_free_##k(void *s) { ssl_free_hook((SSLFREE_)mt_orig[3][k], s); }
MT_HOOKS(0)
MT_HOOKS(1)
MT_HOOKS(2)
MT_HOOKS(3)
MT_HOOKS(4)
MT_HOOKS(5)
static void *const mt_hook[4][NMT] = {
    {(void *)mt_read_0, (void *)mt_read_1, (void *)mt_read_2, (void *)mt_read_3, (void *)mt_read_4, (void *)mt_read_5},
    {(void *)mt_write_0, (void *)mt_write_1, (void *)mt_write_2, (void *)mt_write_3, (void *)mt_write_4, (void *)mt_write_5},
    {(void *)mt_connect_0, (void *)mt_connect_1, (void *)mt_connect_2, (void *)mt_connect_3, (void *)mt_connect_4,
     (void *)mt_connect_5},
    {(void *)mt_free_0, (void *)mt_free_1, (void *)mt_free_2, (void *)mt_free_3, (void *)mt_free_4, (void *)mt_free_5}};

static int mt_patch(UINT_PTR *slot, int kind)
{
    void *v = (void *)*slot;
    DWORD old;
    int k;
    for (k = 0; k < NMT; k++) if (mt_hook[kind][k] == v) return 1;     /* done before */
    for (k = 0; k < NMT && mt_orig[kind][k] != v; k++) ;
    if (k == NMT) for (k = 0; k < NMT && mt_orig[kind][k]; k++) ;
    if (k == NMT) return 0;
    mt_orig[kind][k] = v;
    __sync_synchronize();
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old) &&
        !VirtualProtect(slot, sizeof *slot, PAGE_EXECUTE_READWRITE, &old))
        return 0;
    *(volatile UINT_PTR *)slot = (UINT_PTR)mt_hook[kind][k];   /* aligned: one write */
    VirtualProtect(slot, sizeof *slot, old, &old);
    return 1;
}

static IMAGE_SECTION_HEADER *section_of(u8 *base, IMAGE_NT_HEADERS *nt, UINT_PTR v)
{
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    u32 i, rva;
    if (v < (UINT_PTR)base || v >= (UINT_PTR)base + nt->OptionalHeader.SizeOfImage) return 0;
    rva = (u32)(v - (UINT_PTR)base);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (rva >= sec[i].VirtualAddress && rva < sec[i].VirtualAddress + sec[i].Misc.VirtualSize) return &sec[i];
    return 0;
}

#define SCN_DATA(s) (((s)->Characteristics & IMAGE_SCN_CNT_INITIALIZED_DATA) && !((s)->Characteristics & IMAGE_SCN_MEM_EXECUTE))

static int is_method_table(u8 *base, IMAGE_NT_HEADERS *nt, const u8 *p)
{
    const UINT_PTR *f = (const UINT_PTR *)(p + sizeof(void *));
    u32 ver = *(const u32 *)p, k;
    if (ver < 0x300 || ver > 0x303) return 0;
#ifdef _WIN64
    if (*(const u32 *)(p + 4)) return 0;
#endif
    for (k = 0; k < 28; k++) {
        IMAGE_SECTION_HEADER *s = section_of(base, nt, f[k]);
        if (!s) return 0;
        if (k == 24 ? !SCN_DATA(s) : !(s->Characteristics & IMAGE_SCN_MEM_EXECUTE)) return 0;  /* field 25: ssl3_enc */
    }
    return 1;
}

static int find_text(const u8 *p, u32 n, const char *t)
{
    u32 tl = (u32)strlen(t), i;
    for (i = 0; i + tl <= n; i++) if (p[i] == (u8)t[0] && !memcmp(p + i, t, tl)) return 1;
    return 0;
}

static void copy_text(char *d, const char *s, u32 cap)
{
    u32 i;
    for (i = 0; i + 1 < cap && s[i]; i++) d[i] = s[i];
    d[i] = 0;
}

static void ssl_tables(u8 *base, const char *name)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    IMAGE_SECTION_HEADER *sec;
    u32 i, tables = 0, failed = 0;
    int marker = 0;
    if (IsBadReadPtr(dos, sizeof *dos) || dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (IsBadReadPtr(nt, sizeof *nt) || nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != MY_MACHINE) return;
    sec = IMAGE_FIRST_SECTION(nt);
    char want[32];
    /* "TLSv1 part of OpenSSL " is in libssl, not libcrypto; put together here so that this DLL (and Tick.exe,
     * which carries it) do not contain it */
    copy_text(want, "TLSv1 part of ", sizeof want);
    copy_text(want + 14, "OpenSSL ", sizeof want - 14);
    for (i = 0; i < nt->FileHeader.NumberOfSections && !marker; i++) {
        u8 *a = base + sec[i].VirtualAddress;
        u32 n = sec[i].Misc.VirtualSize;
        if (SCN_DATA(&sec[i]) && n && !IsBadReadPtr(a, n)) marker = find_text(a, n, want);
    }
    if (!marker) return;
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        u8 *a = base + sec[i].VirtualAddress, *p;
        u32 n = sec[i].Misc.VirtualSize;
        if (!SCN_DATA(&sec[i]) || n < 29 * sizeof(void *) || IsBadReadPtr(a, n)) continue;
        for (p = a; p + 29 * sizeof(void *) <= a + n; p += sizeof(void *)) {
            UINT_PTR *f = (UINT_PTR *)(p + sizeof(void *));
            if (!is_method_table(base, nt, p)) continue;
            tables++;
            /* pointers 3 ssl_free, 5 ssl_connect, 6 ssl_read, 8 ssl_write (field 0 is the version) */
            if (!mt_patch(&f[5], 0) || !mt_patch(&f[7], 1) || !mt_patch(&f[4], 2) || !mt_patch(&f[2], 3)) failed++;
        }
    }
    if (tables) {
        sbuf b;
        sb_init(&b, 300);
        sb_str(&b, "TLS: OpenSSL built into ");
        sb_str(&b, name);
        sb_str(&b, ": ");
        sb_u32(&b, tables);
        sb_str(&b, " protocol tables found, its SSL_read/SSL_write calls are recorded (decrypted)");
        if (failed) { sb_str(&b, "; "); sb_u32(&b, failed); sb_str(&b, " tables could not be changed"); }
        if (b.p) emit_text(REC_TEXT, b.p);
        sb_free(&b);
    } else mod_text("TLS: ", name, " contains OpenSSL, but no protocol table of a known version (0.9.8-1.0.2) was found: "
                                  "its TLS traffic is recorded encrypted only");
}

/* Reading all of a module's data costs time (pages come in from disk; a large program may load hundreds of DLLs), so
 * only these are searched for OpenSSL inside: names with "ssl", "tls", "eay" or "crypt" in them, and modules that use Winsock themselves with at most 8 MB of data (OpenSSL linked into the
 * program or into its network DLL). */
static int name_has(const char *n, const char *w)
{
    u32 i, k;
    for (i = 0; n[i]; i++) {
        for (k = 0; w[k] && n[i + k] && (n[i + k] | 32) == w[k]; k++) ;
        if (!w[k]) return 1;
    }
    return 0;
}

static int ssl_candidate(u8 *base, const char *name)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    IMAGE_IMPORT_DESCRIPTOR *d;
    u32 rva;
    if (name_has(name, "ssl") || name_has(name, "tls") || name_has(name, "eay") || name_has(name, "crypt")) return 1;
    nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (IsBadReadPtr(nt, sizeof *nt) || nt->OptionalHeader.SizeOfInitializedData > 8u << 20) return 0;
    rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!rva || rva >= nt->OptionalHeader.SizeOfImage) return 0;
    for (d = (IMAGE_IMPORT_DESCRIPTOR *)(base + rva); !IsBadReadPtr(d, sizeof *d) && d->Name; d++) {
        const char *dn = (const char *)base + d->Name;
        if (d->Name < nt->OptionalHeader.SizeOfImage && !IsBadReadPtr(dn, 12) &&
            (name_has(dn, "ws2_32") || name_has(dn, "wsock32")))
            return 1;
    }
    return 0;
}

/* a module seen for the first time: an OpenSSL DLL, or OpenSSL inside it? (not Windows' own DLLs) */
static char windir[MAX_PATH];
static u32 windir_len;

static void tls_module(u8 *base, const char *path, const char *name)
{
    u32 i;
    if (left_out(KIND_NET)) return;
    if (!windir_len) {
        windir_len = GetWindowsDirectoryA(windir, sizeof windir);
        if (windir_len >= sizeof windir) windir_len = 0;
    }
    if (windir_len) {
        for (i = 0; i < windir_len; i++) {
            char x = path[i], y = windir[i];
            if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
            if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
            if (x != y) break;
        }
        if (i == windir_len && (path[i] == '\\' || path[i] == '/')) return;
    }
    ssl_dll((HMODULE)base, name);
    if (ssl_candidate(base, name)) ssl_tables(base, name);
}

/* modules already looked at for TLS (base and link time; a module loaded again at the same place is not new) */
#define MAXSEEN 512
static struct { u8 *base; u32 stamp; } seen_mod[MAXSEEN];
static u32 nseen_mod;

static int first_look(u8 *base)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    u32 i, stamp;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (IsBadReadPtr(nt, sizeof *nt) || nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    stamp = nt->FileHeader.TimeDateStamp ^ nt->OptionalHeader.SizeOfImage;
    for (i = 0; i < nseen_mod; i++) if (seen_mod[i].base == base && seen_mod[i].stamp == stamp) return 0;
    if (nseen_mod == MAXSEEN) return 0;
    seen_mod[nseen_mod].base = base;
    seen_mod[nseen_mod].stamp = stamp;
    nseen_mod++;
    return 1;
}

/* ---------------- USB: HID and WinUSB ---------------- */

typedef BOOLEAN (WINAPI *HIDBUF_)(HANDLE, PVOID, ULONG);
#pragma pack(push, 1)
typedef struct { u8 RequestType, Request; u16 Value, Index, Length; } tk_setup;
#pragma pack(pop)
typedef BOOL (WINAPI *WUINIT_)(HANDLE, PVOID *);
typedef BOOL (WINAPI *WUCTRL_)(PVOID, tk_setup, PUCHAR, ULONG, PULONG, LPOVERLAPPED);
typedef BOOL (WINAPI *WUPIPE_)(PVOID, UCHAR, PUCHAR, ULONG, PULONG, LPOVERLAPPED);
typedef BOOL (WINAPI *WUFREE_)(PVOID);

static HIDBUF_ o_HidD_GetFeature, o_HidD_SetFeature, o_HidD_GetInputReport, o_HidD_SetOutputReport;
static WUINIT_ o_WinUsb_Initialize;
static WUCTRL_ o_WinUsb_ControlTransfer;
static WUPIPE_ o_WinUsb_ReadPipe, o_WinUsb_WritePipe;
static WUFREE_ o_WinUsb_Free;

/* port of a device handle; a device opened before Tick attached gets one now */
static int usb_port(HANDLE h, char *port)
{
    if (left_out(KIND_USB) || !h || h == INVALID_HANDLE_VALUE) return 0;
    if (port_of(h, port)) return port[0] == 'u';
    dev_port(port);
    add_handle(h, port);
    emit(REC_OPEN, h, port, 1, 0, 0, "(device opened before Tick saw it)", 34, 0, 0);
    return 1;
}

static BOOLEAN hid_call(HIDBUF_ f, u32 call, int in, HANDLE h, PVOID buf, ULONG n)
{
    BOOLEAN r;
    DWORD err;
    tick_in();
    r = f(h, buf, n);
    err = GetLastError();
    tick_out();
    char port[8];
    if (rec_on() && buf && n && usb_port(h, port) && !IsBadReadPtr(buf, n))
        emit(REC_USB_XFER, h, port, r != 0, in ? 0x80u : 0, call, buf, in && !r ? 0 : n, 0, 0);   /* failed read: no data */
    SetLastError(err);
    return r;
}

static BOOLEAN WINAPI hk_HidD_GetFeature(HANDLE h, PVOID b, ULONG n) { return hid_call(o_HidD_GetFeature, CALL_HID_GETFEATURE, 1, h, b, n); }
static BOOLEAN WINAPI hk_HidD_SetFeature(HANDLE h, PVOID b, ULONG n) { return hid_call(o_HidD_SetFeature, CALL_HID_SETFEATURE, 0, h, b, n); }
static BOOLEAN WINAPI hk_HidD_GetInputReport(HANDLE h, PVOID b, ULONG n) { return hid_call(o_HidD_GetInputReport, CALL_HID_GETINPUT, 1, h, b, n); }
static BOOLEAN WINAPI hk_HidD_SetOutputReport(HANDLE h, PVOID b, ULONG n) { return hid_call(o_HidD_SetOutputReport, CALL_HID_SETOUTPUT, 0, h, b, n); }

/* WinUSB interface handle -> the device's port */
static struct { PVOID volatile ih; HANDLE dev; } wu[16];

static int wu_port(PVOID ih, char *port, HANDLE *dev)
{
    int i;
    for (i = 0; i < 16; i++)
        if (wu[i].ih == ih) { *dev = wu[i].dev; return usb_port(wu[i].dev, port); }
    return 0;
}

static BOOL WINAPI hk_WinUsb_Initialize(HANDLE dev, PVOID *ih)
{
    BOOL r;
    DWORD err;
    tick_in();
    r = o_WinUsb_Initialize(dev, ih);
    err = GetLastError();
    tick_out();
    char port[8];
    if (r && ih && rec_on() && usb_port(dev, port)) {
        int i;
        if (lock()) {
        for (i = 0; i < 16; i++) if (!wu[i].ih) { wu[i].dev = dev; wu[i].ih = *ih; break; }
        unlock();
        }
    }
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_WinUsb_ControlTransfer(PVOID ih, tk_setup sp, PUCHAR buf, ULONG n, PULONG done, LPOVERLAPPED ov)
{
    BOOL r;
    DWORD err;
    tick_in();
    r = o_WinUsb_ControlTransfer(ih, sp, buf, n, done, ov);
    err = GetLastError();
    tick_out();
    char port[8];
    HANDLE dev;
    if (rec_on() && wu_port(ih, port, &dev)) {
        ULONG got = 0;
        u32 k;
        u8 *t = snap_get();
        if (r && done && !safe_copy(&got, done, sizeof got)) { lost(); got = 0; }
        k = (sp.RequestType & 0x80) ? got : n;                  /* in: what arrived; out: what was sent */
        if (k > n) k = n;
        k = grab(t, buf, buf && k < RING_MAXREC ? k : 0);
        emit(REC_USB_CTRL, dev, port, r != 0, got, CALL_WINUSB_CONTROL, &sp, 8, t, k);
        snap_put(t);
    }
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_WinUsb_ReadPipe(PVOID ih, UCHAR pipe, PUCHAR buf, ULONG n, PULONG done, LPOVERLAPPED ov)
{
    BOOL r;
    DWORD err;
    tick_in();
    r = o_WinUsb_ReadPipe(ih, pipe, buf, n, done, ov);
    err = GetLastError();
    tick_out();
    char port[8];
    HANDLE dev;
    if (rec_on() && wu_port(ih, port, &dev)) {
        ULONG k = 0;
        int ok = !r || !done || safe_copy(&k, done, sizeof k);
        if (k > n) k = n;
        if (!ok) lost();
        else if (r && k) emit_copy(REC_USB_XFER, dev, port, 1, pipe, CALL_WINUSB_READ, buf, k, 0);
        else if (r) emit(REC_USB_XFER, dev, port, 1, pipe, CALL_WINUSB_READ, 0, 0, 0, 0);
        else if (err != ERROR_IO_PENDING) emit(REC_USB_XFER, dev, port, 0, pipe, CALL_WINUSB_READ, 0, 0, 0, 0);
    }
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_WinUsb_WritePipe(PVOID ih, UCHAR pipe, PUCHAR buf, ULONG n, PULONG done, LPOVERLAPPED ov)
{
    BOOL r;
    DWORD err;
    tick_in();
    r = o_WinUsb_WritePipe(ih, pipe, buf, n, done, ov);
    err = GetLastError();
    tick_out();
    char port[8];
    HANDLE dev;
    if (rec_on() && wu_port(ih, port, &dev) && buf && n)
        emit_copy(REC_USB_XFER, dev, port, r || err == ERROR_IO_PENDING, pipe, CALL_WINUSB_WRITE, buf, n, 0);
    SetLastError(err);
    return r;
}

static BOOL WINAPI hk_WinUsb_Free(PVOID ih)
{
    BOOL r;
    DWORD err;
    int i;
    tick_in();
    r = o_WinUsb_Free(ih);
    err = GetLastError();
    tick_out();
    for (i = 0; i < 16; i++) if (wu[i].ih == ih) wu[i].ih = 0;
    SetLastError(err);
    return r;
}

/* ---------------- system-call level (Windows NT family) ----------------
 * Import-table hooks miss calls that do not go through a patched import:
 * .NET (P/Invoke binds the address once), function pointers looked up before
 * Tick attached, system DLLs that import from KernelBase or api-ms-* sets.
 * Every one of them ends in the same few ntdll stubs, so on NT the serial and
 * device calls are recorded there instead: the stub's first instruction
 * (mov eax, <service number>; on x64 mov r10, rcx first) is copied to a
 * trampoline and replaced by a jump to the hook.  Only that exact, position-
 * independent pattern is patched; anything else (a stub already patched by
 * another program, an unusual Windows) leaves the import-table hooks in use.
 *
 * Reads that finish later (overlapped I/O: events, completion ports as .NET
 * uses them, completion routines) are noticed when the program learns about
 * them: right after its wait or completion-port call returns, before it can
 * reuse the buffer; a 1 ms poller catches the rest. */

typedef struct { union { LONG Status; PVOID Pointer; } u; ULONG_PTR Information; } tk_iosb;
typedef struct { USHORT Length, MaximumLength; PWSTR Buffer; } tk_ustr;
typedef struct { ULONG Length; HANDLE RootDirectory; tk_ustr *ObjectName; ULONG Attributes; PVOID sd, sqos; } tk_oa;
#define ST_PENDING 0x103
#define NT_OK(s) ((LONG)(s) >= 0)

typedef LONG (NTAPI *NTCREATEFILE)(PHANDLE, ACCESS_MASK, tk_oa *, tk_iosb *, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG,
                                   PVOID, ULONG);
typedef LONG (NTAPI *NTRWFILE)(HANDLE, HANDLE, PVOID, PVOID, tk_iosb *, PVOID, ULONG, PLARGE_INTEGER, PULONG);
typedef LONG (NTAPI *NTDEVIOCTL)(HANDLE, HANDLE, PVOID, PVOID, tk_iosb *, ULONG, PVOID, ULONG, PVOID, ULONG);
typedef LONG (NTAPI *NTCLOSE)(HANDLE);
typedef LONG (NTAPI *NTWAIT1)(HANDLE, BOOLEAN, PLARGE_INTEGER);
typedef LONG (NTAPI *NTWAITN)(ULONG, HANDLE *, int, BOOLEAN, PLARGE_INTEGER);
typedef LONG (NTAPI *NTREMOVEIOC)(HANDLE, PVOID *, PVOID *, tk_iosb *, PLARGE_INTEGER);
typedef LONG (NTAPI *NTREMOVEIOCEX)(HANDLE, PVOID, ULONG, PULONG, PLARGE_INTEGER, BOOLEAN);
typedef ULONG (NTAPI *NTSTATUSTODOS)(LONG);

static NTCREATEFILE t_NtCreateFile;
static NTRWFILE t_NtReadFile, t_NtWriteFile;
static NTDEVIOCTL t_NtDeviceIoControlFile;
static NTCLOSE t_NtClose;
static NTWAIT1 t_NtWaitForSingleObject;
static NTWAITN t_NtWaitForMultipleObjects;
static NTREMOVEIOC t_NtRemoveIoCompletion;
static NTREMOVEIOCEX t_NtRemoveIoCompletionEx;
static NTSTATUSTODOS p_RtlNtStatusToDosError;
static u32 nt_hooked;               /* how many ntdll stubs were patched */

static u32 dev_cap(HANDLE h, const char *port, const char *what, u32 n, u32 cap);
#define DEV_CAP 32768u          /* DeviceIoControl: input + output must fit one record (RING_MAXREC) */
#define DEV_CAP_RW 262144u      /* ReadFile / WriteFile (split into several records) */

/* Reads still running (pend.h).  The program's status block is looked at without the lock, then the entry is taken only if
 * it is still the same use of it.  sure: over even when the block says the same as before the call, because the program was
 * told so or uses the block again.  Whoever learns of an end copies the bytes before it goes back to the program, or waits
 * for the thread that is copying them. */
static void pend_wait(int i, u32 id)
{
    if (pend[i].id == id && pend[i].busy) copy_wait(&pend[i].id, id, &pend[i].busy, &pend[i].late);
}

static void pend_free(int i)
{
    void *s;
    int k = lock();         /* this thread has the entry: it is given back in any case */
    s = pend_end(i);
    if (k) unlock();
    snap_put(s);
}

/* a DeviceIoControl's output that came after its input was recorded */
static void pend_publish(int i)
{
    pend_entry *e = &pend[i];                           /* busy: nobody else changes it */
    if (e->snap) emit(REC_IOCTL, e->h, e->port, e->code, 0, e->snap_n, 0, 0, e->snap, e->snap_n);
    pend_free(i);
}

static void pend_finish(int i, const pend_entry *c, u32 call, int sure)
{
    LONG st = -1;
    u32 n = 0;
    int k, gone = 1;
    ULONG_PTR v[2];
    if (c->told) return;                                /* its bytes are copied already */
    if (safe_copy(v, c->io, sizeof v)) {
        st = (LONG)v[0];
        /* not over; or its bytes are being copied by a thread that knows better.  The count is written before the status is
         * seen, hence the second look */
        if (st == ST_PENDING || (!sure && !io_over(v, c->was)) || !safe_copy(v, c->io, sizeof v) || (LONG)v[0] != st) {
            pend_wait(i, c->id);
            return;
        }
        n = (u32)v[1];
        gone = 0;
    }
    if (!lock()) return;
    k = pend_begin(i, c->id, 0);
    unlock();
    if (k < 0) pend_wait(i, c->id);
    if (k <= 0) return;
    if (gone) lost();                                   /* nobody can say what became of it */
    if (!NT_OK(st) || n > c->req) n = 0;
    if (!c->code) {
        if (n && c->port[0] == 'u') n = dev_cap(c->h, c->port, "read", n, DEV_CAP_RW);
        emit_copy(REC_READ, c->h, c->port, c->req, 0, call, c->buf, n, &pend[i].late);
        pend_free(i);
    } else {                                            /* a device's DeviceIoControl, finished later */
        u8 *s = 0;
        if (n) {
            n = dev_cap(c->h, c->port, "DeviceIoControl output", n, DEV_CAP);
            n = grab(s = snap_get(), c->buf, n);
        }
        if (!lock()) { snap_put(s); return; }
        if (n && pend[i].late) { n = 0; lost(); }
        if (!n) { snap_put(s); s = 0; }
        k = pend_keep(i, s, n);                         /* still in its call: the input is recorded first, then this */
        unlock();
        if (!k) pend_publish(i);
    }
}

static int pend_copy(int i, pend_entry *c)
{
    int ok;
    if (!pend[i].io) return 0;
    if (!lock()) return 0;
    ok = pend_look(i, c);
    unlock();
    return ok;
}

static void pend_check(u32 call)
{
    int i;
    pend_entry c;
    /* the poller leaves calls that have not returned to their thread; a thread of the program that comes from a wait may
     * have been told of their end */
    if (npend) for (i = 0; i < MAXPEND; i++)
        if (pend_copy(i, &c) && (c.state == PEND_RUN || !on_poller())) pend_finish(i, &c, call, 0);
}

/* the same status block used again: what it held is finished (or abandoned) */
static void pend_reuse(tk_iosb *io)
{
    int i;
    pend_entry c;
    if (npend) for (i = 0; i < MAXPEND; i++)
        if (pend[i].io == io && pend_copy(i, &c) && c.io == io) {
            pend_finish(i, &c, 4, 1);
            if (!lock()) return;
            if (pend_begin(i, c.id, 0) > 0) { pend_end(i); lost(); }        /* nobody can say how it ended */
            unlock();
        }
}

/* the running operation that signals ev or has the status block io; asked before the program waits, because afterwards
 * another thread may have started the next one with them */
static u32 pend_find(const void *ev, const void *io)
{
    u32 id;
    if (!npend || (!ev && !io)) return 0;
    if (!lock()) return 0;
    id = pend_of(ev, io);
    unlock();
    return id;
}

/* the program was told that operation 'id' is finished */
static void pend_told(u32 id, u32 call)
{
    int i;
    pend_entry c;
    if (!id || !npend) return;
    if (!lock()) return;
    if ((i = pend_index(id)) >= 0) pend_look(i, &c);
    unlock();
    if (i >= 0) pend_finish(i, &c, call, c.state == PEND_RUN);  /* in its call the block may still hold the old outcome */
}

/* a completion port handed out ctx with this outcome */
static void pend_port(PVOID ctx, LONG status, ULONG_PTR n)
{
    int i;
    pend_entry c;
    ULONG_PTR v[2];
    if (!ctx || !npend) return;
    for (i = 0; i < MAXPEND; i++) {
        if (pend[i].ctx != ctx || !pend_copy(i, &c) || c.ctx != ctx || c.told || c.late) continue;
        if (!safe_copy(v, c.io, sizeof v) || (LONG)v[0] != status || v[1] != n) continue;    /* the message is about something else */
        pend_finish(i, &c, 6, 1);
        return;
    }
}

static u32 pend_add(tk_iosb *io, HANDLE h, HANDLE ev, PVOID ctx, void *buf, u32 req, const char *port, u32 code,
                    const ULONG_PTR was[2], int state)
{
    pend_entry e;
    u32 id;
    memset(&e, 0, sizeof e);
    e.io = io; e.h = h; e.ev = ev; e.ctx = ctx; e.buf = buf; e.req = req; e.code = code; e.state = state;
    e.was[0] = was[0]; e.was[1] = was[1];
    memcpy(e.port, port, 8);
    if (!lock()) return 0;
    id = pend_put(&e);
    unlock();
    return id;
}

/* before the call, when the program can be told of the end by a completion port or an event: another thread may be told
 * before the call returns */
static u32 pend_before(tk_iosb *io, HANDLE h, HANDLE ev, PVOID apc, PVOID ctx, void *buf, u32 req, const char *port,
                       u32 code, ULONG_PTR was[2])
{
    pend_reuse(io);
    io_snap(io, was);
    if (apc) ctx = 0;                                   /* then ctx is for the routine, not for a port */
    return ev || ctx ? pend_add(io, h, ev, ctx, buf, req, port, code, was, PEND_CALL) : 0;
}

/* the call said "pending" */
static void pend_after(u32 id, tk_iosb *io, HANDLE h, HANDLE ev, PVOID apc, PVOID ctx, void *buf, u32 req, const char *port,
                       u32 code, const ULONG_PTR was[2])
{
    int i, told = 0;
    if (!id) {
        if (!pend_add(io, h, ev, apc ? 0 : ctx, buf, req, port, code, was, PEND_RUN)) __sync_fetch_and_add(&R->drops, 1);
        return;
    }
    if (!lock()) return;
    told = (i = pend_index(id)) >= 0 && pend_run(i);
    unlock();
    if (told) pend_publish(i);
}

/* the call has finished at once.  1: its thread records the data and then calls pend_done with *at; 0: another thread was
 * told first and has recorded it */
static int pend_own(u32 id, int *at)
{
    int i, k, tries;
    *at = -1;
    if (!id) return 1;
    for (tries = 0; tries < 2; tries++) {
        if (!lock()) return 0;
        k = (i = pend_index(id)) >= 0 ? pend_begin(i, id, 1) : 0;
        unlock();
        if (k > 0) *at = i;
        if (k >= 0) return k;
        pend_wait(i, id);
    }
    return 0;
}

static void pend_done(int at) { if (at >= 0) pend_free(at); }

/* a call Tick does not follow is about to use this event */
static void pend_other_use(HANDLE ev)
{
    if (!ev || !npend) return;
    if (!lock()) return;
    pend_event_shared(ev);
    unlock();
}

static void pend_drop_handle(HANDLE h, u32 upto)
{
    int i;
    if (!npend) return;
    for (i = 0; i < MAXPEND; i++) if (pend[i].io && pend[i].h == h && pend[i].busy) pend_wait(i, pend[i].id);
    if (!lock()) {
        for (i = 0; i < MAXPEND; i++) if (pend[i].io && pend[i].h == h && id_upto(pend[i].id, upto)) pend[i].late = 1;
        return;
    }
    pend_forget(h, upto);
    unlock();
}

/* devices (interface cards, vendor drivers): at most DEV_CAP bytes of each call are recorded; the first
 * larger call on a handle is noted once (large buffers can also mean the driver moves data some other
 * way, e.g. into memory it shares with the program, which no call shows) */
static HANDLE capnoted[16];
static volatile LONG capnoted_n;

static u32 dev_cap(HANDLE h, const char *port, const char *what, u32 n, u32 cap)
{
    int i;
    if (n <= cap) return n;
    for (i = 0; i < 16; i++) if (capnoted[i] == h) return cap;
    capnoted[(u32)__sync_fetch_and_add(&capnoted_n, 1) % 16] = h;
    {
        sbuf b;
        sb_init(&b, 200);
        sb_str(&b, "Device ");
        sb_str(&b, port);
        sb_str(&b, ": ");
        sb_str(&b, what);
        sb_str(&b, " of ");
        sb_u32(&b, n);
        sb_str(&b, " bytes; Tick records the first ");
        sb_u32(&b, cap / 1024);
        sb_str(&b, " kB of such calls on a device");
        if (b.p) emit_text(REC_TEXT, b.p);
        sb_free(&b);
    }
    return cap;
}

/* last port settings reported per handle, so SetCommState's four steps give one record */
static struct { HANDLE h; DCB d; } lastdcb[8];
static volatile LONG lastdcb_n;

static void report_dcb(HANDLE h, const char *port)
{
    DCB d;
    int i;
    memset(&d, 0, sizeof d);
    d.DCBlength = sizeof d;
    if (!GetCommState(h, &d)) return;
    for (i = 0; i < 8; i++)
        if (lastdcb[i].h == h) {
            if (!memcmp(&lastdcb[i].d, &d, sizeof d)) return;
            lastdcb[i].d = d;
            emit(REC_DCB, h, port, 1, 0, 2, &d, sizeof d, 0, 0);
            return;
        }
    i = (int)((u32)__sync_fetch_and_add(&lastdcb_n, 1) % 8);
    lastdcb[i].h = h;
    lastdcb[i].d = d;
    emit(REC_DCB, h, port, 1, 0, 2, &d, sizeof d, 0, 0);
}

/* a handle that receives serial-port requests is a serial port, however it was opened */
static int adopt_serial(HANDLE h, char *port, const char *why)
{
    if (left_out(KIND_SERIAL) || !h || h == INVALID_HANDLE_VALUE) return 0;
    port[0] = 'C'; port[1] = 'O'; port[2] = 'M'; port[3] = '?'; port[4] = 0;
    add_handle(h, port);
    adopted_open(h, port, why);
    report_dcb(h, port);
    return 1;
}

/* "\??\COM3", "\DosDevices\COM3", "\GLOBAL??\usb#..." -> "\\?\COM3" etc.; "\Device\Name" stays as it is;
 * 0 if not that kind of name */
static int nt_name(const tk_oa *oa, char *out, u32 cap)
{
    static const char *pre[] = {"\\??\\", "\\DosDevices\\", "\\GLOBAL??\\", "\\Device\\", 0};
    const WCHAR *w;
    u32 n, i, k, p;
    if (!oa || IsBadReadPtr(oa, sizeof *oa) || oa->RootDirectory || !oa->ObjectName ||
        IsBadReadPtr(oa->ObjectName, sizeof(tk_ustr)))
        return 0;
    w = oa->ObjectName->Buffer;
    n = oa->ObjectName->Length / 2;
    if (!w || !n || n > 290 || IsBadReadPtr(w, n * 2)) return 0;
    for (p = 0; pre[p]; p++) {
        for (k = 0; pre[p][k] && k < n && (w[k] | (w[k] >= 'A' && w[k] <= 'Z' ? 32 : 0)) == (pre[p][k] | (pre[p][k] >= 'A' && pre[p][k] <= 'Z' ? 32 : 0)); k++) ;
        if (!pre[p][k]) break;
    }
    if (!pre[p]) return 0;
    if (pre[p + 1] == 0) {                                      /* "\Device\": kept as it is */
        for (i = 0, k = 0; k < n && i < cap - 1; k++, i++) out[i] = w[k] < 128 ? (char)w[k] : '?';
        out[i] = 0;
        return (int)i;
    }
    out[0] = '\\'; out[1] = '\\'; out[2] = '?'; out[3] = '\\';
    for (i = 4; k < n && i < cap - 1; k++, i++) out[i] = w[k] < 128 ? (char)w[k] : '?';
    out[i] = 0;
    return (int)i;
}

static LONG NTAPI nh_NtCreateFile(PHANDLE ph, ACCESS_MASK acc, tk_oa *oa, tk_iosb *io, PLARGE_INTEGER al, ULONG fa,
                                  ULONG sh, ULONG disp, ULONG opt, PVOID ea, ULONG eal)
{
    LONG st = t_NtCreateFile(ph, acc, oa, io, al, fa, sh, disp, opt, ea, eal);
    if (rec_on()) {
        DWORD err = GetLastError();
        if (!tick_busy()) {
            char a[300];
            int n;
            tick_in();
            if ((n = nt_name(oa, a, sizeof a)) > 0) {
                HANDLE h = NT_OK(st) && ph && !IsBadReadPtr(ph, sizeof *ph) ? *ph : INVALID_HANDLE_VALUE;
                DWORD e = NT_OK(st) ? 0 : p_RtlNtStatusToDosError ? p_RtlNtStatusToDosError(st) : (DWORD)st;
                after_create(h, a, (u32)n, e, (opt & 0x30) ? 0 : FILE_FLAG_OVERLAPPED);
            }
            tick_out();
        }
        SetLastError(err);
    }
    return st;
}

static LONG NTAPI nh_NtReadFile(HANDLE h, HANDLE ev, PVOID apc, PVOID ctx, tk_iosb *io, PVOID buf, ULONG len,
                                PLARGE_INTEGER off, PULONG key)
{
    char port[8];
    int ours = 0;
    u32 id = 0;
    ULONG_PTR was[2] = {IO_PENDING, 0};
    LONG st;
    if (rec_on()) {
        DWORD err = GetLastError();
        if (!tick_busy() && port_of(h, port)) {
            ours = 1;
            tick_in();
            if (io) id = pend_before(io, h, ev, apc, ctx, buf, len, port, 0, was);
            tick_out();
        }
        SetLastError(err);
    }
    st = t_NtReadFile(h, ev, apc, ctx, io, buf, len, off, key);
    if (ours) {
        DWORD err = GetLastError();
        tick_in();
        if (st == ST_PENDING) {
            if (io) pend_after(id, io, h, ev, apc, ctx, buf, len, port, 0, was);
        } else {
            int at, mine = pend_own(id, &at);
            tk_iosb v;
            if (mine && NT_OK(st) && io) {
                if (!safe_copy(&v, io, sizeof v)) lost();
                else if (v.Information <= len) {
                    u32 n = (u32)v.Information;
                    if (n && port[0] == 'u') n = dev_cap(h, port, "read", n, DEV_CAP_RW);
                    emit_copy(REC_READ, h, port, len, 0, 1, buf, n, at >= 0 ? &pend[at].late : 0);
                }
            }
            pend_done(at);
        }
        tick_out();
        SetLastError(err);
    }
    return st;
}

static LONG NTAPI nh_NtWriteFile(HANDLE h, HANDLE ev, PVOID apc, PVOID ctx, tk_iosb *io, PVOID buf, ULONG len,
                                 PLARGE_INTEGER off, PULONG key)
{
    char port[8];
    int ours = 0;
    LONG st;
    if (rec_on()) {
        DWORD err = GetLastError();
        ours = !tick_busy() && port_of(h, port);
        if (ours) pend_other_use(ev);
        SetLastError(err);
    }
    st = t_NtWriteFile(h, ev, apc, ctx, io, buf, len, off, key);
    if (ours && len) {
        DWORD err = GetLastError();
        tick_in();
        int done = NT_OK(st) && st != ST_PENDING;
        tk_iosb v;
        u32 written = st == ST_PENDING ? 0xffffffffu
                    : !done || !io ? 0 : safe_copy(&v, io, sizeof v) ? (u32)v.Information : 0xffffffffu;
        u32 n = port[0] == 'u' ? dev_cap(h, port, "write", len, DEV_CAP_RW) : len;
        emit_copy(REC_WRITE, h, port, len, written, done ? 2 : 0, buf, n, 0);
        tick_out();
        SetLastError(err);
    } else if (len && leaving()) {
        DWORD err = GetLastError();
        if (end_in()) {
            if (port_of(h, port))
                emit_copy(REC_WRITE, h, port, len, st == ST_PENDING ? 0xffffffffu : NT_OK(st) ? len : 0, NT_OK(st) && st != ST_PENDING ? 2 : 0,
                          buf, port[0] == 'u' && len > DEV_CAP_RW ? DEV_CAP_RW : len, 0);
            end_out();
        }
        SetLastError(err);
    }
    return st;
}

#define SER_IOCTL(fn) ((0x1bu << 16) | ((fn) << 2))

static void serial_ioctl(HANDLE h, const char *port, ULONG code, PVOID in, ULONG nin, LONG st)
{
    int ok = NT_OK(st);
    u32 v[5], need = code == SER_IOCTL(7) ? 20 : code == SER_IOCTL(19) ? 4 : code == SER_IOCTL(2) ? 8 : code == SER_IOCTL(6);
    if (need && (!in || nin < need)) return;
    if (need && !safe_copy(v, in, need)) { lost(); return; }
    switch (code) {
    case SER_IOCTL(1): case SER_IOCTL(3): case SER_IOCTL(23): case SER_IOCTL(25):    /* baud, line, chars, handflow */
        if (ok) report_dcb(h, port);
        break;
    case SER_IOCTL(7):                                                                /* timeouts */
        emit(REC_TIMEOUTS, h, port, ok, 0, 2, v, 20, 0, 0);
        break;
    case SER_IOCTL(9): emit(REC_ESCAPE, h, port, SETDTR, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(10): emit(REC_ESCAPE, h, port, CLRDTR, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(12): emit(REC_ESCAPE, h, port, SETRTS, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(13): emit(REC_ESCAPE, h, port, CLRRTS, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(14): emit(REC_ESCAPE, h, port, SETXOFF, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(15): emit(REC_ESCAPE, h, port, SETXON, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(4): emit(REC_ESCAPE, h, port, SETBREAK, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(5): emit(REC_ESCAPE, h, port, CLRBREAK, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(11): emit(REC_ESCAPE, h, port, RESETDEV, ok, 2, 0, 0, 0, 0); break;
    case SER_IOCTL(19):                                                               /* purge */
        emit(REC_PURGE, h, port, v[0], ok, 2, 0, 0, 0, 0);
        break;
    case SER_IOCTL(2):                                                                /* queue sizes (SetupComm) */
        emit(REC_SETUP, h, port, v[0], v[1], 2, 0, 0, 0, 0);
        break;
    case SER_IOCTL(6):                                                                /* TransmitCommChar */
        emit(REC_WRITE, h, port, 1, ok ? 1 : 0, 5, v, 1, 0, 0);
        break;
    default:
        break;                      /* queries, waits for events: not recorded */
    }
}

/* ---- sockets at the system-call level ----
 * .NET (WCF) and other run-time linked programs fetch Winsock's functions themselves, often before Tick comes, so no
 * import slot leads to Tick.  All of them end in NtDeviceIoControlFile with these codes of Windows' socket driver.
 * No Winsock function may be called from here (the caller may hold Winsock's locks): the poller looks up the addresses. */
#define AFD_RECV 0x12017u
#define AFD_RECV_DGRAM 0x1201bu
#define AFD_SEND 0x1201fu
#define AFD_SEND_DGRAM 0x12023u
#define WINE_RECVMSG 0x120334u      /* the same under Wine */
#define WINE_SENDMSG 0x120338u
typedef struct { LPWSABUF b; ULONG nb, afd, tdi; } afd_info;     /* AFD_SEND_INFO, AFD_RECV_INFO */
typedef struct { u64 control, addr, addr_len, flags; int force; u32 nb; u64 b; } wine_recvmsg;
typedef struct { u64 addr; u32 addr_len, flags; int force; u32 nb; u64 b; } wine_sendmsg;
static int on_wine;
static HANDLE poll_wake;

/* 1 send, 2 receive, 0 something else; the buffers */
static int afd_parse(ULONG code, PVOID in, ULONG nin, LPWSABUF *b, u32 *nb, int *dgram)
{
    int kind = 0;
    if (code == AFD_SEND || code == AFD_SEND_DGRAM || code == AFD_RECV || code == AFD_RECV_DGRAM) {
        afd_info v, *a = &v;
        if (!in || nin < sizeof v || !safe_copy(&v, in, sizeof v)) return 0;
        kind = code == AFD_SEND || code == AFD_SEND_DGRAM ? 1 : 2;
        if (kind == 2 && (a->tdi & 0x80)) return 0;             /* TDI_RECEIVE_PEEK: read again later */
        *b = a->b; *nb = a->nb;
        *dgram = code == AFD_SEND_DGRAM || code == AFD_RECV_DGRAM;
    } else if (on_wine && code == WINE_SENDMSG && in && nin >= sizeof(wine_sendmsg)) {
        kind = 1; *b = (LPWSABUF)(UINT_PTR)((wine_sendmsg *)in)->b; *nb = ((wine_sendmsg *)in)->nb;
    } else if (on_wine && code == WINE_RECVMSG && in && nin >= sizeof(wine_recvmsg)) {
        if (peek((const DWORD *)(UINT_PTR)((wine_recvmsg *)in)->flags)) return 0;
        kind = 2; *b = (LPWSABUF)(UINT_PTR)((wine_recvmsg *)in)->b; *nb = ((wine_recvmsg *)in)->nb;
    }
    if (!kind || !*b || !*nb || *nb > 4096) return 0;
    return kind;
}

/* the socket's entry; a new one gets its addresses from the poller, for which the first call on a socket waits at
 * most some 20 ms (normally well under 1) */
static int afd_entry(SOCKET s, int dgram)
{
    int i, k;
    if ((i = find_sock(s)) < 0) {
        for (k = 0; k < 16; k++) if (nonet[k].s == s) return -1;
        if (!lock()) return -1;
        if ((i = find_sock(s)) < 0) {
            for (i = 0; i < MAXS && st[i].s; i++) ;
            if (i < MAXS) {
                u32 n = (u32)__sync_add_and_fetch(&net_counter, 1), j = 1;
                char d[8];
                k = 0;
                do { d[k++] = (char)('0' + n % 10); n /= 10; } while (n && k < 6);
                st[i].port[0] = 'n';
                while (k) st[i].port[j++] = d[--k];
                st[i].port[j] = 0;
                memset(&st[i].info, 0, sizeof st[i].info);
                st[i].info.proto = dgram ? 17 : 6;
                st[i].need = 1;
                __sync_fetch_and_add(&nst, 1);
                __sync_synchronize();
                st[i].s = s;
            }
        }
        unlock();
        if (i == MAXS) { __sync_fetch_and_add(&R->drops, 1); return -1; }
        if (poll_wake) SetEvent(poll_wake);
    }
    if (st[i].s == s && st[i].need == 1) {
        DWORD t0 = GetTickCount();
        while (st[i].s == s && st[i].need == 1 && GetTickCount() - t0 < 16) Sleep(0);
    }
    if (st[i].s != s) return -1;
    if (st[i].need == 1) st[i].need = 2;                        /* later, then; nobody waits again */
    return i;
}

/* poller: the addresses of sockets first seen at the system call */
static void sock_resolve(void)
{
    int i;
    for (i = 0; i < MAXS; i++) {
        SOCKET s = st[i].s;
        u8 la[28], ra[28];
        int ln = 28, rn = 28, r;
        char port[8];
        if (!s || !st[i].need) continue;
        resolve_originals();
        if (!o_getsockname || !o_getpeername) continue;
        memset(la, 0, 28); memset(ra, 0, 28);
        memcpy(port, st[i].port, 8);
        resolving = s;
        __sync_synchronize();
        if (st[i].s != s || !st[i].need) { resolving = 0; continue; }
        r = o_getsockname(s, (struct sockaddr *)la, &ln);
        __sync_synchronize();
        /* the one who closes it waits only a short time: is it being closed, it is not touched again */
        if (r == 0 && st[i].s == s && st[i].need) o_getpeername(s, (struct sockaddr *)ra, &rn);
        __sync_synchronize();
        resolving = 0;
        if (st[i].s != s || !st[i].need || memcmp(port, st[i].port, 8)) continue;       /* closed meanwhile */
        if (r == 0 && !inet_family(*(u16 *)la)) {               /* a socket, but not to a network */
            static u32 next;
            nonet[next++ % 16].s = s;
            sock_free(i, s);
            continue;
        }
        if (r == 0) { memcpy(st[i].info.local, la, 28); memcpy(st[i].info.remote, ra, 28); }
        __sync_synchronize();
        st[i].need = 0;
        net_emit(REC_NET_OPEN, i, CALL_AFD_SEEN, 1, 0, 0, 0, 0, 0);
    }
}

static LONG afd_call(int kind, LPWSABUF b, u32 nb, int dgram, HANDLE h, HANDLE ev, PVOID apc, PVOID ctx,
                     tk_iosb *io, ULONG code, PVOID in, ULONG nin, PVOID out, ULONG nout)
{
    DWORD err = GetLastError();
    int e;
    LONG r;
    u32 id = 0;
    send_note w;
    ULONG_PTR was[2];
    int mine = 0;
    tick_in();
    if (nnov && kind == 2) nov_check((SOCKET)h, 0);
    e = afd_entry((SOCKET)h, dgram);
    if (e >= 0 && io) mine = safe_copy(was, io, sizeof was);
    if (e >= 0 && kind == 1) { if (!send_before(&w, e, (SOCKET)h, b, nb, CALL_AFD_SEND, mine ? (LPWSAOVERLAPPED)io : 0, ctx, 0, 0)) e = -1; }
    else if (mine) id = nov_add((LPWSAOVERLAPPED)io, ctx, (SOCKET)h, b, nb, CALL_AFD_RECV, 0, 0, 0, 0);
    tick_out();
    SetLastError(err);
    r = t_NtDeviceIoControlFile(h, ev, apc, ctx, io, code, in, nin, out, nout);
    if (e < 0) return r;
    err = GetLastError();
    tick_in();
    if (kind == 1) {
        send_after(&w, (SOCKET)h, !NT_OK(r) ? 0 : r != ST_PENDING && mine ? sent_now(&w, io) : 0xffffffffu);
    } else if (id && r != ST_PENDING) nov_end(id, data_status(r) ? (LPWSAOVERLAPPED)io : 0, 0, 0);
    tick_out();
    SetLastError(err);
    return r;
}

/* the program is ending: what this call has sent to a port, a device or a socket Tick knows already.  Only tables and
 * kernel32, nothing of Winsock */
static void end_ioctl(HANDLE h, tk_iosb *io, ULONG code, PVOID in, ULONG nin, PVOID out, ULONG nout, LONG st)
{
    char port[8];
    LPWSABUF b;
    WSABUF w;
    u32 nb, k, total = 0;
    int e, dgram = 0;
    if (!end_in()) return;
    if (port_of(h, port)) {
        if (port[0] == 'u') {
            tk_iosb v;
            u32 ni = in && nin ? nin < DEV_CAP ? nin : DEV_CAP : 0, no = 0;
            u8 *t = snap_get();
            ni = grab(t, in, ni);
            if (NT_OK(st) && st != ST_PENDING && out && io && safe_copy(&v, io, sizeof v) && v.Information && v.Information <= nout)
                no = grab(t ? t + DEV_CAP : 0, out, v.Information < DEV_CAP ? (u32)v.Information : DEV_CAP);
            emit(REC_IOCTL, h, port, code, ni, no, t, ni, t ? t + DEV_CAP : 0, no);
            snap_put(t);
        } else if (code >> 16 == 0x1b) serial_ioctl(h, port, code, in, nin, st);
    } else if ((code >> 16 == 1 || code >> 16 == 0x12) && NT_OK(st) && (e = find_sock((SOCKET)h)) >= 0 && !left_out(KIND_NET) &&
               afd_parse(code, in, nin, &b, &nb, &dgram) == 1) {
        for (k = 0; k < nb; k++) if (safe_copy(&w, &b[k], sizeof w)) total += w.len;
        net_emit_bufs(REC_NET_SEND, e, CALL_AFD_SEND, b, nb, total, 0, 0, 0, 0);
    }
    end_out();
}

static LONG NTAPI nh_NtDeviceIoControlFile(HANDLE h, HANDLE ev, PVOID apc, PVOID ctx, tk_iosb *io, ULONG code,
                                           PVOID in, ULONG nin, PVOID out, ULONG nout)
{
    char port[8];
    int ours = 0;
    u32 id = 0;
    ULONG_PTR was[2] = {IO_PENDING, 0};
    u8 small[256];                  /* a short input, copied before the call: later the program may use its buffer again */
    int have = 0;
    LONG st;
    if (rec_on() && (code >> 16 == 1 || code >> 16 == 0x12)) {
        DWORD err = GetLastError();
        LPWSABUF b;
        u32 nb;
        int dgram = 0, kind = 0;
        if (!ws_quiet() && !tick_busy() && !left_out(KIND_NET)) kind = afd_parse(code, in, nin, &b, &nb, &dgram);
        SetLastError(err);
        if (kind) return afd_call(kind, b, nb, dgram, h, ev, apc, ctx, io, code, in, nin, out, nout);
    }
    if (rec_on()) {
        DWORD err = GetLastError();
        if (!tick_busy()) {
            ours = port_of(h, port);
            if (!ours && (code >> 16) == 0x1b && (code & 0xfffc) >= SER_IOCTL(1) && (code & 0xffff) <= (SER_IOCTL(40) & 0xffff)) {
                tick_in();
                ours = adopt_serial(h, port, attached ? "(opened before Tick attached)" : "(serial port opened without a COM name)");
                tick_out();
            }
            if (ours && port[0] == 'u' && out && nout && io) {
                tick_in();                      /* a device's output may arrive later: see when it does */
                id = pend_before(io, h, ev, apc, ctx, out, nout, port, code, was);
                tick_out();
            } else if (ours) pend_other_use(ev);
            have = ours && port[0] == 'u' && in && nin && nin <= sizeof small && safe_copy(small, in, nin);
        }
        SetLastError(err);
    }
    st = t_NtDeviceIoControlFile(h, ev, apc, ctx, io, code, in, nin, out, nout);
    if (ours) {
        DWORD err = GetLastError();
        tick_in();
        if (port[0] == 'u') {                                           /* a USB/vendor device */
            u32 ni = in && nin ? dev_cap(h, port, "DeviceIoControl input", nin, DEV_CAP) : 0;
            int at = -1, mine = st != ST_PENDING && pend_own(id, &at);
            u32 no = 0;
            u8 *t = snap_get(), *o = t ? t + DEV_CAP : 0;
            tk_iosb v;
            /* the call is recorded also when its bytes could not be copied (counted as lost) */
            if (have && t) memcpy(t, small, ni);
            else if (ni && at >= 0 && pend[at].told) { ni = 0; lost(); }        /* the program has gone on: not to be trusted */
            else ni = grab(t, in, ni);
            if (at >= 0 && pend[at].told) {             /* the program heard of the end first: that thread has copied it */
                if (NT_OK(st)) { o = pend[at].snap; no = pend[at].snap_n; }
            } else if (mine && NT_OK(st) && out && io) {
                if (!safe_copy(&v, io, sizeof v)) lost();
                else if (v.Information && v.Information <= nout) {
                    no = grab(o, out, dev_cap(h, port, "DeviceIoControl output", (u32)v.Information, DEV_CAP));
                    if (no && at >= 0 && pend[at].late) { no = 0; lost(); }
                }
            }
            if (!no && nout > DEV_CAP) dev_cap(h, port, "DeviceIoControl output buffer", nout, DEV_CAP);
            emit(REC_IOCTL, h, port, code, ni, no, t, ni, o, no);
            pend_done(at);
            snap_put(t);
            if (st == ST_PENDING && out && nout && io) pend_after(id, io, h, ev, apc, ctx, out, nout, port, code, was);
        } else serial_ioctl(h, port, code, in, nin, st);
        tick_out();
        SetLastError(err);
    } else if (leaving()) {
        DWORD err = GetLastError();
        tick_in();
        end_ioctl(h, io, code, in, nin, out, nout, st);
        tick_out();
        SetLastError(err);
    }
    return st;
}

static LONG NTAPI nh_NtClose(HANDLE h)
{
    char port[8];
    int ours = 0;
    u32 upto;
    LONG st;
    if (R && !leaving()) {
        DWORD err = GetLastError();
        int e;
        ours = port_of(h, port);
        if (nst && !ws_quiet() && !tick_busy() && (e = find_sock((SOCKET)h)) >= 0) {   /* closesocket Tick did not see */
            tick_in();
            if (R->active) {
                nov_check((SOCKET)h, 0);
                net_emit(REC_NET_CLOSE, e, CALL_CLOSESOCKET, 0, 0, 0, 0, 0, 0);
            }
            sock_free(e, (SOCKET)h);
            __sync_synchronize();
            resolve_wait((SOCKET)h);
            nov_drop((SOCKET)h, (u32)nov_ids);
            tick_out();
        }
        SetLastError(err);
    }
    upto = pend_ids;
    st = t_NtClose(h);
    if (ours) {
        DWORD err = GetLastError();
        int i;
        tick_in();
        pend_drop_handle(h, upto);
        remove_handle(h);
        for (i = 0; i < 8; i++) if (lastdcb[i].h == h) lastdcb[i].h = 0;   /* handle values are reused */
        emit(REC_CLOSE, h, port, NT_OK(st), 0, 0, 0, 0, 0, 0);
        tick_out();
        SetLastError(err);
    }
    return st;
}

/* ---- interface cards: devices the program opened before Tick attached (the finder names them) ---- */

static u32 dev_seen;

static void adopt_devices(void)
{
    int i;
    if (!R || !R->dev_seq || R->dev_seq == dev_seen) return;
    dev_seen = R->dev_seq;
    for (i = 0; i < 4; i++) {
        HANDLE h = (HANDLE)(UINT_PTR)R->dev_handle[i];
        char name[64], port[8];
        u32 n;
        if (!h) continue;
        for (n = 0; n < sizeof R->dev_name[i] && n < sizeof name - 1 && R->dev_name[i][n]; n++) name[n] = R->dev_name[i][n];
        name[n] = 0;
        if (port_of(h, port) || left_out(devname_usb(name) ? KIND_USB : KIND_CARD)) continue;
        dev_port(port);
        add_handle(h, port);
        emit(REC_OPEN, h, port, 1, 0, 0, name, n, 0, 0);
        {
            sbuf b;
            sb_init(&b, 200);
            sb_str(&b, name);
            sb_str(&b, " was opened by the program before Tick attached; its calls are recorded from now on");
            if (b.p) emit_text(REC_TEXT, b.p);
            sb_free(&b);
        }
    }
}

/* ---- direct hardware memory: old card drivers let the program map \Device\PhysicalMemory; data moved
 * that way passes no call Tick can see, so its use is noted ---- */

typedef LONG (NTAPI *NTOPENSECTION)(PHANDLE, ACCESS_MASK, tk_oa *);
typedef LONG (NTAPI *NTMAPVIEW)(HANDLE, HANDLE, PVOID *, ULONG_PTR, SIZE_T, PLARGE_INTEGER, PSIZE_T, DWORD, ULONG, ULONG);
static NTOPENSECTION t_NtOpenSection;
static NTMAPVIEW t_NtMapViewOfSection;
static HANDLE physsec[4];
static volatile LONG nphyssec;

static LONG NTAPI nh_NtOpenSection(PHANDLE ph, ACCESS_MASK acc, tk_oa *oa)
{
    LONG st = t_NtOpenSection(ph, acc, oa);
    if (NT_OK(st) && rec_on() && ph && oa && !IsBadReadPtr(oa, sizeof *oa) && oa->ObjectName &&
        !IsBadReadPtr(oa->ObjectName, sizeof(tk_ustr))) {
        static const char want[] = "\\device\\physicalmemory";
        const WCHAR *w = oa->ObjectName->Buffer;
        u32 n = oa->ObjectName->Length / 2, k;
        DWORD err = GetLastError();
        if (w && n == sizeof want - 1 && !IsBadReadPtr(w, n * 2)) {
            for (k = 0; k < n && (w[k] < 128 ? (char)((w[k] >= 'A' && w[k] <= 'Z') ? w[k] + 32 : w[k]) : '?') == want[k]; k++) ;
            if (k == n) {
                physsec[(u32)__sync_fetch_and_add(&nphyssec, 1) % 4] = *ph;
                emit_text(REC_TEXT, "The program opened \\Device\\PhysicalMemory: it reads or writes hardware memory "
                                    "directly, and data moved that way is not recorded");
            }
        }
        SetLastError(err);
    }
    return st;
}

static LONG NTAPI nh_NtMapViewOfSection(HANDLE sec, HANDLE proc, PVOID *base, ULONG_PTR zb, SIZE_T commit,
                                        PLARGE_INTEGER off, PSIZE_T size, DWORD inh, ULONG type, ULONG prot)
{
    LONG st = t_NtMapViewOfSection(sec, proc, base, zb, commit, off, size, inh, type, prot);
    if (nphyssec && NT_OK(st) && rec_on() && sec) {
        int i;
        for (i = 0; i < 4; i++)
            if (physsec[i] == sec) {
                DWORD err = GetLastError();
                sbuf b;
                sb_init(&b, 200);
                sb_str(&b, "The program mapped physical memory at 0x");
                sb_hex32(&b, off && !IsBadReadPtr(off, sizeof *off) ? (u32)off->QuadPart : 0, 8);
                sb_str(&b, ", ");
                sb_u32(&b, size && !IsBadReadPtr(size, sizeof *size) ? (u32)*size : 0);
                sb_str(&b, " bytes (data moved through it is not recorded)");
                if (b.p) emit_text(REC_TEXT, b.p);
                sb_free(&b);
                SetLastError(err);
                break;
            }
    }
    return st;
}

/* the program learns that I/O finished: record finished reads before it touches their buffers */
static void after_wait(void)
{
    DWORD err;
    if ((!npend && !nnov) || !rec_on()) return;
    err = GetLastError();
    if (!tick_busy()) {
        tick_in();
        pend_check(6);
        nov_check(0, 1);
        tick_out();
    }
    SetLastError(err);
}

/* the events of these operations were signalled: they are finished, whatever their status blocks said before */
static void after_event(const u32 *id, u32 n)
{
    DWORD err = GetLastError();
    if (rec_on()) {
        tick_in();
        while (n--) pend_told(*id++, 6);
        tick_out();
    }
    SetLastError(err);
}

static LONG NTAPI nh_NtWaitForSingleObject(HANDLE h, BOOLEAN al, PLARGE_INTEGER to)
{
    u32 id = 0;
    LONG st;
    if (npend && rec_on()) {
        DWORD err = GetLastError();
        if (!tick_busy()) id = pend_find(h, 0);
        SetLastError(err);
    }
    st = t_NtWaitForSingleObject(h, al, to);
    if (id && st == 0) after_event(&id, 1);
    after_wait();
    return st;
}

static LONG NTAPI nh_NtWaitForMultipleObjects(ULONG n, HANDLE *hs, int type, BOOLEAN al, PLARGE_INTEGER to)
{
    u32 id[64], i, any = 0;
    LONG st;
    if (npend && n && n <= 64 && rec_on()) {
        DWORD err = GetLastError();
        HANDLE h[64];
        if (!tick_busy() && safe_copy(h, hs, n * (u32)sizeof *h)) for (i = 0; i < n; i++) any |= id[i] = pend_find(h[i], 0);
        SetLastError(err);
    }
    st = t_NtWaitForMultipleObjects(n, hs, type, al, to);
    if (any && st >= 0 && (ULONG)st < n) {
        if (type == 0) after_event(id, n);              /* WaitAll */
        else after_event(id + st, 1);
    }
    after_wait();
    return st;
}

/* taken from a completion port (WinINet, the thread pool): the bytes are in the program's buffer now, before the program
 * has looked at them.  Only an entry whose status block says the same as the message is meant */
static void io_port(PVOID ctx, LONG status, ULONG_PTR n)
{
    int i, at = -1;
    nov_snap c, hit;
    ULONG_PTR v[2];
    if (!ctx || !rec_on() || tick_busy()) return;
    tick_in();
    pend_port(ctx, status, n);
    if (nnov) for (i = 0; i < MAXNOV; i++) {
        if (nov[i].ctx != ctx || !nov_look(i, &c) || c.ctx != ctx) continue;
        if (!safe_copy(v, c.ov, sizeof v) || (LONG)v[0] != status || (u32)v[1] != (u32)n) continue;
        if (at >= 0) { at = -1; break; }                /* two that fit: nov_check decides */
        at = i;
        hit = c;
    }
    if (at >= 0) nov_finish(at, &hit, data_status(status) ? (u32)n : 0);
    tick_out();
}

typedef struct { PVOID key, ctx; ULONG_PTR status, info; } tk_ioc_info;     /* FILE_IO_COMPLETION_INFORMATION */

static LONG NTAPI nh_NtRemoveIoCompletion(HANDLE port, PVOID *key, PVOID *ctx, tk_iosb *io, PLARGE_INTEGER to)
{
    LONG st = t_NtRemoveIoCompletion(port, key, ctx, io, to);
    DWORD err = GetLastError();
    if (st == 0 && (nnov || npend) && ctx && io) io_port(*ctx, io->u.Status, io->Information);
    SetLastError(err);
    after_wait();
    return st;
}

static LONG NTAPI nh_NtRemoveIoCompletionEx(HANDLE port, PVOID info, ULONG n, PULONG got, PLARGE_INTEGER to, BOOLEAN al)
{
    LONG st = t_NtRemoveIoCompletionEx(port, info, n, got, to, al);
    DWORD err = GetLastError();
    if (st == 0 && (nnov || npend) && info && got) {
        tk_ioc_info *e = (tk_ioc_info *)info;
        ULONG i;
        for (i = 0; i < *got && i < n; i++) io_port(e[i].ctx, (LONG)e[i].status, e[i].info);
    }
    SetLastError(err);
    after_wait();
    return st;
}

/* ---- patching the stubs ---- */

static u8 *tramp_mem;
static u32 tramp_used;

static u8 *tramp_alloc(u8 *near_to, u32 n)
{
    u8 *p;
    if (!tramp_mem) {
#ifdef _WIN64
        UINT_PTR base = (UINT_PTR)near_to & ~(UINT_PTR)0xffff;
        u32 i;
        for (i = 1; i < 0x7000 && !tramp_mem; i++) {
            if (base > (UINT_PTR)i * 0x10000 + 0x10000)
                tramp_mem = VirtualAlloc((void *)(base - (UINT_PTR)i * 0x10000), 4096, MEM_RESERVE | MEM_COMMIT,
                                         PAGE_EXECUTE_READWRITE);
            if (!tramp_mem)
                tramp_mem = VirtualAlloc((void *)(base + (UINT_PTR)i * 0x10000 + 0x1000000), 4096, MEM_RESERVE | MEM_COMMIT,
                                         PAGE_EXECUTE_READWRITE);
        }
#else
        (void)near_to;
        tramp_mem = VirtualAlloc(0, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#endif
        if (!tramp_mem) return 0;
    }
    if (tramp_used + n > 4096) return 0;
    p = tramp_mem + tramp_used;
    tramp_used += (n + 15) & ~15u;
    return p;
}

static int cas8(volatile u64 *p, u64 oldv, u64 newv)
{
#ifdef _WIN64
    return __sync_bool_compare_and_swap((volatile long long *)p, (long long)oldv, (long long)newv);
#else
    unsigned char ok;
    __asm__ __volatile__("lock; cmpxchg8b %1\n\tsete %0"
                         : "=q"(ok), "+m"(*p), "+A"(oldv)
                         : "b"((u32)newv), "c"((u32)(newv >> 32))
                         : "memory", "cc");
    return ok;
#endif
}

/* write the 5-byte jump in one step whenever it fits in an aligned 8-byte word
 * (another thread may be running the stub when Tick attaches) */
static int write_jump(u8 *f, const u8 *jmp)
{
    DWORD old;
    UINT_PTR a = (UINT_PTR)f;
    u32 off = (u32)(a & 7), i, tries;
    int ok = 0;
    if (!VirtualProtect(f, 16, PAGE_EXECUTE_READWRITE, &old)) return 0;
    if (off <= 3) {
        volatile u64 *q = (volatile u64 *)(a - off);
        for (tries = 0; tries < 8 && !ok; tries++) {
            u64 o = *q, nv = o;
            u8 *b = (u8 *)&nv;
            for (i = 0; i < 5; i++) b[off + i] = jmp[i];
            ok = cas8(q, o, nv);
        }
    } else {
        for (i = 0; i < 5; i++) f[i] = jmp[i];
        ok = 1;
    }
    VirtualProtect(f, 16, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 16);
    return ok;
}

/* does this ntdll stub start the way Tick can move? */
static u8 *stub_of(HMODULE nt, const char *name)
{
    u8 *f = (u8 *)(void *)GetProcAddress(nt, name);
    if (!f || IsBadReadPtr(f, 16)) return 0;
#ifdef _WIN64
    if (f[0] == 0x4c && f[1] == 0x8b && f[2] == 0xd1 && f[3] == 0xb8) return f;    /* mov r10, rcx; mov eax, imm32 */
#else
    if (f[0] == 0xb8) return f;                                                     /* mov eax, imm32 */
#endif
    return 0;
}

static int nt_hook(u8 *f, void *hook, void **tramp)
{
    u8 jmp[5], *t;
    INT_PTR rel;
    if (!f) return 0;
#ifdef _WIN64
    if (!(t = tramp_alloc(f, 40))) return 0;
    memcpy(t, f, 8);                                            /* mov r10, rcx; mov eax, N */
    t[8] = 0xff; t[9] = 0x25; t[10] = t[11] = t[12] = t[13] = 0;   /* jmp [rip+0] */
    *(u64 *)(t + 14) = (u64)(UINT_PTR)(f + 8);
    t[24] = 0xff; t[25] = 0x25; t[26] = t[27] = t[28] = t[29] = 0; /* relay: jmp [rip+0] -> hook */
    *(u64 *)(t + 30) = (u64)(UINT_PTR)hook;
    rel = (INT_PTR)(t + 24) - (INT_PTR)(f + 5);
    if (rel > 0x7fffffffLL || rel < -0x7fffffffLL) return 0;
#else
    if (!(t = tramp_alloc(f, 10))) return 0;
    memcpy(t, f, 5);                                            /* mov eax, N */
    t[5] = 0xe9;
    *(u32 *)(t + 6) = (u32)((f + 5) - (t + 10));
    rel = (INT_PTR)hook - (INT_PTR)(f + 5);
#endif
    jmp[0] = 0xe9;
    *(u32 *)(jmp + 1) = (u32)rel;
    *tramp = t;
    __sync_synchronize();
    if (!write_jump(f, jmp)) return 0;
    nt_hooked++;
    return 1;
}

static DWORD WINAPI pend_poller(LPVOID arg)
{
    (void)arg;
    poller_tid = GetCurrentThreadId();
    tick_in();
    for (;;) {
        if (poll_wake) WaitForSingleObject(poll_wake, npend || nnov ? 1 : 20);
        else Sleep(npend || nnov ? 1 : 20);
        if (nst && rec_on()) sock_resolve();
        if (rec_on()) pend_check(4);
        if (nnov && rec_on()) nov_check(0, 2);
        if (R && R->dev_seq != dev_seen) adopt_devices();   /* Tick named a card's device (again) */
    }
    return 0;
}

/* attached to a running program: find the serial ports it opened before Tick came
 * (GetFileType can block on a busy pipe, so not on the program's threads) */
static DWORD WINAPI scan_handles(LPVOID arg)
{
    UINT_PTR v;
    char port[8];
    (void)arg;
    tick_in();
    for (v = 4; v < 0x10000; v += 4) {
        HANDLE h = (HANDLE)v;
        DCB d;
        if (port_of(h, port)) continue;
        if (GetFileType(h) != FILE_TYPE_CHAR) continue;
        memset(&d, 0, sizeof d);
        d.DCBlength = sizeof d;
        if (GetCommState(h, &d)) adopt_serial(h, port, "(opened before Tick attached)");
    }
    return 0;
}

static int nt_install(void)
{
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    u8 *cf, *rf, *wf, *io, *cl;
    if (!nt || tls == TLS_OUT_OF_INDEXES) return 0;
    on_wine = GetProcAddress(nt, "wine_get_version") != 0;
    p_RtlNtStatusToDosError = (NTSTATUSTODOS)(void *)GetProcAddress(nt, "RtlNtStatusToDosError");
    cf = stub_of(nt, "NtCreateFile");
    rf = stub_of(nt, "NtReadFile");
    wf = stub_of(nt, "NtWriteFile");
    io = stub_of(nt, "NtDeviceIoControlFile");
    cl = stub_of(nt, "NtClose");
    if (!cf || !rf || !wf || !io || !cl) return 0;      /* all five, or the import-table way */
    if (!nt_hook(cf, (void *)nh_NtCreateFile, (void **)&t_NtCreateFile) ||
        !nt_hook(rf, (void *)nh_NtReadFile, (void **)&t_NtReadFile) ||
        !nt_hook(wf, (void *)nh_NtWriteFile, (void **)&t_NtWriteFile) ||
        !nt_hook(io, (void *)nh_NtDeviceIoControlFile, (void **)&t_NtDeviceIoControlFile) ||
        !nt_hook(cl, (void *)nh_NtClose, (void **)&t_NtClose))
        return 0;                   /* cannot happen after the checks; the patched ones still pass calls through */
    /* where finished reads become visible; optional */
    nt_hook(stub_of(nt, "NtWaitForSingleObject"), (void *)nh_NtWaitForSingleObject, (void **)&t_NtWaitForSingleObject);
    nt_hook(stub_of(nt, "NtWaitForMultipleObjects"), (void *)nh_NtWaitForMultipleObjects, (void **)&t_NtWaitForMultipleObjects);
    nt_hook(stub_of(nt, "NtRemoveIoCompletion"), (void *)nh_NtRemoveIoCompletion, (void **)&t_NtRemoveIoCompletion);
    nt_hook(stub_of(nt, "NtRemoveIoCompletionEx"), (void *)nh_NtRemoveIoCompletionEx, (void **)&t_NtRemoveIoCompletionEx);
    /* interface cards: note direct hardware memory use; optional */
    if (!left_out(KIND_CARD)) {
        nt_hook(stub_of(nt, "NtOpenSection"), (void *)nh_NtOpenSection, (void **)&t_NtOpenSection);
        nt_hook(stub_of(nt, "NtMapViewOfSection"), (void *)nh_NtMapViewOfSection, (void **)&t_NtMapViewOfSection);
    }
    return 1;
}

/* ---------------- hook table and IAT patching ---------------- */

static struct { const char *dll; const char *name; void *hook; void **orig; } hooks[] = {
    {"kernel32.dll", "CreateFileA", (void *)hk_CreateFileA, (void **)&o_CreateFileA},
    {"kernel32.dll", "CreateFileW", (void *)hk_CreateFileW, (void **)&o_CreateFileW},
    {"kernel32.dll", "ReadFile", (void *)hk_ReadFile, (void **)&o_ReadFile},
    {"kernel32.dll", "WriteFile", (void *)hk_WriteFile, (void **)&o_WriteFile},
    {"kernel32.dll", "GetOverlappedResult", (void *)hk_GetOverlappedResult, (void **)&o_GetOverlappedResult},
    {"kernel32.dll", "DeviceIoControl", (void *)hk_DeviceIoControl, (void **)&o_DeviceIoControl},
    {"kernel32.dll", "SetCommState", (void *)hk_SetCommState, (void **)&o_SetCommState},
    {"kernel32.dll", "SetCommTimeouts", (void *)hk_SetCommTimeouts, (void **)&o_SetCommTimeouts},
    {"kernel32.dll", "EscapeCommFunction", (void *)hk_EscapeCommFunction, (void **)&o_EscapeCommFunction},
    {"kernel32.dll", "SetCommBreak", (void *)hk_SetCommBreak, (void **)&o_SetCommBreak},
    {"kernel32.dll", "ClearCommBreak", (void *)hk_ClearCommBreak, (void **)&o_ClearCommBreak},
    {"kernel32.dll", "PurgeComm", (void *)hk_PurgeComm, (void **)&o_PurgeComm},
    {"kernel32.dll", "SetupComm", (void *)hk_SetupComm, (void **)&o_SetupComm},
    {"kernel32.dll", "TransmitCommChar", (void *)hk_TransmitCommChar, (void **)&o_TransmitCommChar},
    {"kernel32.dll", "CloseHandle", (void *)hk_CloseHandle, (void **)&o_CloseHandle},
    {"kernel32.dll", "GetProcAddress", (void *)hk_GetProcAddress, (void **)&o_GetProcAddress},
    {"kernel32.dll", "LoadLibraryA", (void *)hk_LoadLibraryA, (void **)&o_LoadLibraryA},
    {"kernel32.dll", "LoadLibraryW", (void *)hk_LoadLibraryW, (void **)&o_LoadLibraryW},
    {"kernel32.dll", "LoadLibraryExA", (void *)hk_LoadLibraryExA, (void **)&o_LoadLibraryExA},
    {"kernel32.dll", "LoadLibraryExW", (void *)hk_LoadLibraryExW, (void **)&o_LoadLibraryExW},
    /* network: Winsock 2 (wsock32.dll forwards these to ws2_32.dll on NT) */
    {"ws2_32.dll", "connect", (void *)hk_connect, (void **)&o_connect},
    {"ws2_32.dll", "accept", (void *)hk_accept, (void **)&o_accept},
    {"ws2_32.dll", "send", (void *)hk_send, (void **)&o_send},
    {"ws2_32.dll", "recv", (void *)hk_recv, (void **)&o_recv},
    {"ws2_32.dll", "sendto", (void *)hk_sendto, (void **)&o_sendto},
    {"ws2_32.dll", "recvfrom", (void *)hk_recvfrom, (void **)&o_recvfrom},
    {"ws2_32.dll", "WSASend", (void *)hk_WSASend, (void **)&o_WSASend},
    {"ws2_32.dll", "WSARecv", (void *)hk_WSARecv, (void **)&o_WSARecv},
    {"ws2_32.dll", "WSASendTo", (void *)hk_WSASendTo, (void **)&o_WSASendTo},
    {"ws2_32.dll", "WSARecvFrom", (void *)hk_WSARecvFrom, (void **)&o_WSARecvFrom},
    {"ws2_32.dll", "WSAGetOverlappedResult", (void *)hk_WSAGetOverlappedResult, (void **)&o_WSAGetOverlappedResult},
    {"ws2_32.dll", "closesocket", (void *)hk_closesocket, (void **)&o_closesocket},
    /* USB: HID and WinUSB (device handles themselves come from CreateFile) */
    {"hid.dll", "HidD_GetFeature", (void *)hk_HidD_GetFeature, (void **)&o_HidD_GetFeature},
    {"hid.dll", "HidD_SetFeature", (void *)hk_HidD_SetFeature, (void **)&o_HidD_SetFeature},
    {"hid.dll", "HidD_GetInputReport", (void *)hk_HidD_GetInputReport, (void **)&o_HidD_GetInputReport},
    {"hid.dll", "HidD_SetOutputReport", (void *)hk_HidD_SetOutputReport, (void **)&o_HidD_SetOutputReport},
    {"winusb.dll", "WinUsb_Initialize", (void *)hk_WinUsb_Initialize, (void **)&o_WinUsb_Initialize},
    {"winusb.dll", "WinUsb_ControlTransfer", (void *)hk_WinUsb_ControlTransfer, (void **)&o_WinUsb_ControlTransfer},
    {"winusb.dll", "WinUsb_ReadPipe", (void *)hk_WinUsb_ReadPipe, (void **)&o_WinUsb_ReadPipe},
    {"winusb.dll", "WinUsb_WritePipe", (void *)hk_WinUsb_WritePipe, (void **)&o_WinUsb_WritePipe},
    {"winusb.dll", "WinUsb_Free", (void *)hk_WinUsb_Free, (void **)&o_WinUsb_Free},
};
#define NHOOKS (sizeof hooks / sizeof hooks[0])
/* the first NSERIAL entries (CreateFile ... CloseHandle) are recorded by the
 * system-call hooks when those are in place: not patched then (no doubles) */
#define NSERIAL 15
#define SKIP_HOOK(i) (nt_ok && (i) < NSERIAL)

/* the hook for an original function's address, or 0 */
static void *hook_for(UINT_PTR v)
{
    u32 i;
    for (i = 0; i < NHOOKS; i++)
        if (!SKIP_HOOK(i) && *hooks[i].orig && v == (UINT_PTR)*hooks[i].orig) return hooks[i].hook;
    for (i = 0; i < NSSLH; i++)
        if (*sslh[i].orig && v == (UINT_PTR)*sslh[i].orig) return sslh[i].hook;
    return 0;
}

static FARPROC WINAPI hk_GetProcAddress(HMODULE m, LPCSTR name)
{
    FARPROC r = o_GetProcAddress(m, name);
    DWORD err = GetLastError();
    if (r && ready) {
        void *h = hook_for((UINT_PTR)r);
        if (h) r = (FARPROC)h;
    }
    SetLastError(err);
    return r;
}

static int ieq(const char *a, const char *b)
{
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
    }
    return *a == *b;
}

static volatile LONG patched_slots;
static volatile LONG scan_lock;

static void put_slot(UINT_PTR *slot, void *h)
{
    DWORD old;
    if (VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old) ||
        VirtualProtect(slot, sizeof *slot, PAGE_EXECUTE_READWRITE, &old)) {
        *slot = (UINT_PTR)h;
        VirtualProtect(slot, sizeof *slot, old, &old);
        __sync_fetch_and_add(&patched_slots, 1);
    }
}

/* the DLLs whose functions Tick hooks (a delay import from one of them is bound by Tick itself) */
static int hooked_dll(const char *n)
{
    u32 i;
    if (ieq(n, "wsock32.dll")) return 1;
    for (i = 0; i < NHOOKS; i++) if (ieq(n, hooks[i].dll)) return 1;
    for (; *n; n++)                     /* OpenSSL DLLs: ssleay32, libssl32, libssl-1_1, libssl-3, ... */
        if ((n[0] | 32) == 's' && (n[1] | 32) == 's' && (n[2] | 32) == 'l') return 1;
        else if ((n[0] | 32) == 'e' && (n[1] | 32) == 'a' && (n[2] | 32) == 'y') return 1;
    return 0;
}

/* Delay imports (IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT): Windows' own WinINet (and so every program that fetches
 * http:// pages through it) takes Winsock this way on Windows 8 and later.  A slot already bound holds the real
 * address and is replaced like a normal import; a slot not yet bound still points into the module (Windows binds
 * it at the first call, without GetProcAddress, so Tick would never see it): when its DLL is loaded, Tick binds
 * it to the hook itself, which is what Windows would do with the real function.  Windows would also load the DLL once
 * more for this module, so that nobody else can unload it: Tick keeps the DLL loaded for that (pin), else the call
 * would go into nothing.  (Only taking slots already bound would lose every call made this way: nothing tells Tick when
 * Windows binds one.)  Slots of other functions are left to Windows. */
typedef struct { DWORD attrs, name, hmod, iat, nt, bound, unload, stamp; } delay_desc;

/* m stays for the life of the program; f: a function in it.  0: it is just being unloaded */
static int pin(HMODULE m, FARPROC f)
{
    typedef BOOL (WINAPI *GETEX)(DWORD, LPCSTR, HMODULE *);
    static GETEX ex;                                    /* Windows XP and later */
    HMODULE got = 0;
    char path[MAX_PATH];
    if (!ex) ex = (GETEX)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetModuleHandleExA");
    if (ex) return ex(1 | 4 /* PIN | FROM_ADDRESS */, (LPCSTR)(UINT_PTR)f, &got) && got == m;
    return GetModuleFileNameA(m, path, sizeof path) && LoadLibraryA(path) == m;
}

static void patch_delay(u8 *base, IMAGE_NT_HEADERS *nt)
{
    u32 rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress;
    u32 size = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].Size;
    u32 img = nt->OptionalHeader.SizeOfImage;
    delay_desc *d;
    if (IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT >= nt->OptionalHeader.NumberOfRvaAndSizes) return;
    if (!rva || !size || rva >= img) return;
    for (d = (delay_desc *)(base + rva); !IsBadReadPtr(d, sizeof *d) && d->name; d++) {
        /* attrs bit 0: fields are RVAs; otherwise (old linkers) addresses */
        UINT_PTR off = (d->attrs & 1) ? (UINT_PTR)base : 0;
        const char *dll = (const char *)(off + d->name);
        UINT_PTR *slot, *name;
        HMODULE m;
        int kept = 0;
        if ((d->attrs & 1) && (d->name >= img || d->iat >= img || d->nt >= img)) continue;
        if (IsBadReadPtr(dll, 2) || !hooked_dll(dll)) continue;
        m = GetModuleHandleA(dll);
        slot = (UINT_PTR *)(off + d->iat);
        name = (UINT_PTR *)(off + d->nt);
        for (; !IsBadReadPtr(slot, sizeof *slot) && !IsBadReadPtr(name, sizeof *name) && *slot && *name; slot++, name++) {
            void *h = hook_for(*slot);
            if (!h && m && *slot >= (UINT_PTR)base && *slot < (UINT_PTR)base + img) {      /* not bound yet */
                FARPROC f;
                if (IMAGE_SNAP_BY_ORDINAL(*name))
                    f = GetProcAddress(m, (LPCSTR)(UINT_PTR)IMAGE_ORDINAL(*name));
                else {
                    const char *fn = (const char *)((d->attrs & 1) ? (UINT_PTR)base + *name : *name) + 2;
                    if (IsBadReadPtr(fn, 2)) continue;
                    f = GetProcAddress(m, fn);
                }
                if (f) h = hook_for((UINT_PTR)f);
                if (h && !kept && !(kept = pin(m, f))) break;
            }
            if (h) put_slot(slot, h);
        }
    }
}

static void patch_module(u8 *base, u32 region)
{
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    IMAGE_IMPORT_DESCRIPTOR *d;
    u32 rva, size;
    if (region < 512 || dos->e_magic != IMAGE_DOS_SIGNATURE || (u32)dos->e_lfanew > region - 256) return;
    nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != MY_MACHINE) return;
    patch_delay(base, nt);
    rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    size = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size;
    if (!rva || !size || rva >= nt->OptionalHeader.SizeOfImage) return;
    for (d = (IMAGE_IMPORT_DESCRIPTOR *)(base + rva); !IsBadReadPtr(d, sizeof *d) && d->Name; d++) {
        UINT_PTR *slot;
        if (!d->FirstThunk || d->FirstThunk >= nt->OptionalHeader.SizeOfImage) continue;
        for (slot = (UINT_PTR *)(base + d->FirstThunk); !IsBadReadPtr(slot, sizeof *slot) && *slot; slot++) {
            void *h = hook_for(*slot);
            if (h) put_slot(slot, h);
        }
    }
}

/* originals of the hooked functions, from their DLLs once those are loaded
 * (ws2_32/wsock32, hid, winusb are often loaded late) */
static void resolve_originals(void)
{
    u32 i;
    HMODULE ws = GetModuleHandleA("ws2_32.dll");
    if (!ws) ws = GetModuleHandleA("wsock32.dll");       /* Windows 95 without Winsock 2 */
    for (i = 0; i < NHOOKS; i++) {
        HMODULE m;
        if (*hooks[i].orig) continue;
        m = !strcmp(hooks[i].dll, "ws2_32.dll") ? ws : GetModuleHandleA(hooks[i].dll);
        if (m) *hooks[i].orig = (void *)GetProcAddress(m, hooks[i].name);
    }
    if (ws && !o_getsockname) {
        o_getsockname = (GETNAME_)(void *)GetProcAddress(ws, "getsockname");
        o_getpeername = (GETNAME_)(void *)GetProcAddress(ws, "getpeername");
        o_getsockopt = (GETSOCKOPT_)(void *)GetProcAddress(ws, "getsockopt");
    }
}

/* walk the address space for loaded modules (works on Windows 9x and NT) */
static void scan_modules(void)
{
    u8 *a = (u8 *)0x10000;
#ifdef _WIN64
    u8 *limit = (u8 *)(UINT_PTR)0x7ffffffeffffull;
#else
    u8 *limit = (GetVersion() & 0x80000000u) ? (u8 *)0x80000000u : (u8 *)0xfffe0000u;
#endif
    MEMORY_BASIC_INFORMATION mbi;
    char path[MAX_PATH];
    int pass;
    if (__sync_lock_test_and_set(&scan_lock, 1)) return;    /* another thread is scanning */
    resolve_originals();
    /* pass 0: modules not seen before - OpenSSL in them? (before patching, so an OpenSSL DLL found now is
     * hooked in every module that imports it, whatever their order in memory); pass 1: patch the imports */
    for (pass = 0; pass < 2; pass++, a = (u8 *)0x10000)
    while (a < limit && VirtualQuery(a, &mbi, sizeof mbi) == sizeof mbi) {
        u8 *next = (u8 *)mbi.BaseAddress + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && mbi.BaseAddress == mbi.AllocationBase && (u8 *)mbi.BaseAddress != (u8 *)self &&
            !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
            GetModuleFileNameA((HMODULE)mbi.BaseAddress, path, sizeof path)) {
            const char *b = path, *p;
            for (p = path; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
            if (pass == 0) {
                if (first_look((u8 *)mbi.BaseAddress)) tls_module((u8 *)mbi.BaseAddress, path, b);
            } else
            /* not the system DLLs that implement hooked functions themselves (their own
             * internal calls would be recorded twice) */
            if (!ieq(b, "kernel32.dll") && !ieq(b, "kernelbase.dll") && !ieq(b, "ntdll.dll") &&
                !ieq(b, "ws2_32.dll") && !ieq(b, "mswsock.dll") && !ieq(b, "hid.dll") && !ieq(b, "winusb.dll"))
                patch_module((u8 *)mbi.BaseAddress, (u32)mbi.RegionSize);
        }
        if (next <= a) break;
        a = next;
    }
    __sync_lock_release(&scan_lock);
}

/* Called by Tick's loader stub right after LoadLibrary (outside the loader
 * lock).  Without Tick's shared ring nothing is hooked at all. */
__declspec(dllexport) void WINAPI TickInit(void)
{
    char name[32], text[300];
    sbuf b;
    HANDLE m;
    HMODULE k;
    LARGE_INTEGER f;
    u32 i;
    if (ready || R) return;
    b.p = 0;
    sb_init(&b, 32);
    sb_str(&b, "TickRing_");
    sb_u32(&b, GetCurrentProcessId());
    for (i = 0; i < 31 && b.p[i]; i++) name[i] = b.p[i];
    name[i] = 0;
    sb_free(&b);
    m = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!m) return;
    R = MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!R) {   /* no 4 MB in one piece free in this program: use the first 1 MB, unless a hook uses the ring already */
        R = MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ring_hdr) + RING_SMALL);
        if (R && R->magic == RING_MAGIC && R->version == RING_VERSION && R->size > RING_SMALL) {
            sb_init(&b, 40);
            sb_str(&b, "TickHookIn_");
            sb_u32(&b, GetCurrentProcessId());
            m = OpenEventA(SYNCHRONIZE, FALSE, b.p);
            sb_free(&b);
            if (m || R->reserve) { UnmapViewOfFile(R); R = 0; return; }
            R->size = RING_SMALL;           /* nothing written yet: Tick reads the size with each record */
        }
    }
    if (!R || R->magic != RING_MAGIC || R->version != RING_VERSION) { R = 0; return; }
    attached = R->pad[0] == 2;
    use_qpc = QueryPerformanceFrequency(&f) && f.QuadPart > 1000;
    {   /* Tick listened to this process before: that copy's hooks are still in place and
         * write into the same ring (same name), so this copy stays out of the way.  The
         * first copy leaves a named event for the life of the process as its mark. */
        char mark[40];
        HANDLE ev;
        sb_init(&b, 40);
        sb_str(&b, "TickHookIn_");
        sb_u32(&b, GetCurrentProcessId());
        for (i = 0; i < 39 && b.p[i]; i++) mark[i] = b.p[i];
        mark[i] = 0;
        sb_free(&b);
        ev = CreateEventA(0, TRUE, FALSE, mark);
        if (ev && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(ev);
            emit_text(REC_TEXT, "TickHook was already active in this program (Tick listened to it before): using it");
            return;
        }
    }
    if ((k = GetModuleHandleA("ntdll.dll")) != 0)
        p_shutdown = (BOOLEAN (NTAPI *)(void))(void *)GetProcAddress(k, "RtlDllShutdownInProgress");
    tls = TlsAlloc();
    ssl_depth = TlsAlloc();
    ws_depth = TlsAlloc();
    poll_wake = CreateEventA(0, FALSE, FALSE, 0);
    {   /* test setting: OpenSSL DLLs are listened to through their protocol tables only */
        char v[16];
        DWORD n = GetEnvironmentVariableA("TICK_TEST_SSL", v, sizeof v);
        ssl_static_only = n == 6 && !memcmp(v, "static", 6);
    }
    resolve_originals();
    /* NT: serial and device calls at the system-call level (every caller) */
    if (!(GetVersion() & 0x80000000u)) nt_ok = nt_install();
    /* a hook whose original is missing (Windows 95: some W functions) is
     * simply never installed: patch_module only replaces known originals */
    ready = 1;
    scan_modules();
    R->hooked = (u32)patched_slots + nt_hooked;
    sb_init(&b, 400);
    sb_str(&b, "TickHook active in ");
    GetModuleFileNameA(0, text, sizeof text);
    sb_str(&b, text);
#ifdef _WIN64
    sb_str(&b, " (64-bit): ");
#else
    sb_str(&b, " (32-bit): ");
#endif
    if (nt_ok) {
        sb_str(&b, "system-call hooks on (");
        sb_u32(&b, nt_hooked);
        sb_str(&b, " ntdll stubs), ");
    } else if (!(GetVersion() & 0x80000000u)) {
        sb_str(&b, "system-call hooks NOT possible (ntdll stubs unexpected), import-table hooks only; ");
    }
    sb_u32(&b, (u32)patched_slots);
    sb_str(&b, " import slots hooked");
    emit_text(REC_TEXT, b.p);
    sb_free(&b);
    adopt_devices();
    if (nt_ok) {
        HANDLE th = CreateThread(0, 0, pend_poller, 0, 0, 0);
        if (th) CloseHandle(th);
        if (attached && (th = CreateThread(0, 0, scan_handles, 0, 0, 0)) != 0) CloseHandle(th);
    }
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r)
{
    if (reason == DLL_PROCESS_ATTACH) self = h;
    if (reason == DLL_PROCESS_DETACH && r) ending = 1;
    return TRUE;
}
