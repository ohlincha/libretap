/* What the listener must never do to the program it sits in (SAFETY.md).  This program makes Tick's shared ring itself
 * and loads the listener DLL, so no Tick is needed; tests/wine-test-hooksafe.sh runs it.
 *   hooksafe HOOK.dll delay      a DLL whose delay import was not used yet is unloaded by another module, then called
 *   hooksafe HOOK.dll exit       ends with 200 receives pending; hooksafe-end.dll closes the sockets in DLL_PROCESS_DETACH
 *   hooksafe HOOK.dll stuck      closes sockets while a thread of the listener is stopped, perhaps with its lock held
 *   hooksafe HOOK.dll list       buffer lists that another thread takes away; guard pages
 *   hooksafe HOOK.dll last       hooksafe-end.dll sends 3 bytes in DLL_PROCESS_DETACH: received, and one record of them
 *   hooksafe HOOK.dll closing    a socket is closed while the listener asks for its addresses
 *   hooksafe HOOK.dll wait N     time of 100,000 waits with N receives pending
 * HOOK.dll "-": the same without the listener.  Ends with 0: passed, 1: failed, 2: hung, 3: crashed. */
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/ring.h"

#ifdef END_DLL
static SOCKET *list;
static int count;
__declspec(dllexport) void keep(SOCKET *s, int n) { list = s; count = n; }
static SOCKET lamp = INVALID_SOCKET;
__declspec(dllexport) void lamp_off(SOCKET s) { lamp = s; }
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID r)
{
    if (why == DLL_PROCESS_DETACH) while (count) closesocket(list[--count]);
    if (why == DLL_PROCESS_DETACH && lamp != INVALID_SOCKET) send(lamp, "OFF", 3, 0);
    return TRUE;
}
#else
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s (error %lu)\n", __LINE__, #x, GetLastError()); fflush(stdout); \
                      TerminateProcess(GetCurrentProcess(), 1); } } while (0)
static ring_hdr *R;
static const char *hook;
static volatile LONG remarks;
static DWORD ours[8], nours, lastchild;

static LONG WINAPI crashed(EXCEPTION_POINTERS *e)
{
    printf("CRASHED: %08lx at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 3);
    return 0;
}
static DWORD WINAPI watchdog(LPVOID a)
{
    Sleep((DWORD)(UINT_PTR)a);
    printf("HUNG\n"); fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 2);
    return 0;
}
static DWORD WINAPI drain(LPVOID a)
{
    static u8 buf[70000];
    for (;; Sleep(1)) {
        u32 n;
        while ((n = ring_get(R, buf, sizeof buf - 1)) != 0) {
            u32 i;
            for (i = 0; i + 10 < n; i++) if (!memcmp(buf + i, "unrecorded", 10)) { InterlockedIncrement(&remarks); break; }
        }
    }
    return 0;
}
static void attach(void)
{
    char name[40];
    HANDLE m;
    HMODULE h;
    void (WINAPI *init)(void);
    if (!strcmp(hook, "-")) return;
    sprintf(name, "TickRing_%lu", GetCurrentProcessId());
    CHECK(m = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0, sizeof(ring_hdr) + RING_SMALL, name));
    CHECK(R = MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    R->size = RING_SMALL; R->version = RING_VERSION; R->pad[0] = 1; R->active = 1; R->magic = RING_MAGIC;
    if (!lastchild) CloseHandle(CreateThread(0, 0, drain, 0, 0, &ours[nours++]));
    CHECK(h = LoadLibraryA(hook));
    init = (void *)GetProcAddress(h, "TickInit");
    if (!init) init = (void *)GetProcAddress(h, "_TickInit@0");
    CHECK(init);
    init();
    CHECK(R->hooked);
}
static double now(void)
{
    LARGE_INTEGER f, t;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
    return t.QuadPart * 1000.0 / f.QuadPart;
}

/* ---- pending receives ---- */
#define MAXP 200
static SOCKET so[MAXP];
static WSAOVERLAPPED ov[MAXP];
static char data[MAXP][16];
static SOCKET udp(void)
{
    struct sockaddr_in a = {0};
    SOCKET s = WSASocketA(AF_INET, SOCK_DGRAM, 0, 0, 0, WSA_FLAG_OVERLAPPED);
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(s != INVALID_SOCKET);
    CHECK(!bind(s, (struct sockaddr *)&a, sizeof a));
    return s;
}
static void pending(int i)
{
    WSABUF b = {16, data[i]};
    DWORD fl = 0, got;
    HANDLE ev = ov[i].hEvent;
    if (!ev) ev = CreateEventA(0, TRUE, FALSE, 0);
    memset(&ov[i], 0, sizeof ov[i]);
    ov[i].hEvent = ev;
    so[i] = udp();
    CHECK(WSARecv(so[i], &b, 1, &got, &fl, &ov[i], 0) == SOCKET_ERROR && WSAGetLastError() == WSA_IO_PENDING);
}

/* ---- delay: a delay import as the linker makes it, bound to nothing yet ---- */
typedef struct { DWORD attrs, name, hmod, iat, nt, bound, unload, stamp; } delay_desc;
static struct { WORD hint; char name[24]; } fn = {0, "HidD_GetFeature"};
static char dllname[] = "hid.dll";
static volatile UINT_PTR iat[2], names[2];
static delay_desc dd[2];
typedef BOOLEAN (WINAPI *FEATURE)(HANDLE, PVOID, ULONG);
static BOOLEAN WINAPI first_use(HANDLE h, PVOID p, ULONG n)
{
    iat[0] = (UINT_PTR)GetProcAddress(LoadLibraryA(dllname), fn.name);
    return ((FEATURE)iat[0])(h, p, n);
}
static void t_delay(void)
{
    u8 *base = (u8 *)GetModuleHandleA(0);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    DWORD old;
    char buf[8] = {0};
    HMODULE m;
#define RVA(x) (DWORD)((u8 *)(x) - base)
    iat[0] = (UINT_PTR)first_use; names[0] = RVA(&fn);
    dd[0].attrs = 1; dd[0].name = RVA(dllname); dd[0].iat = RVA(iat); dd[0].nt = RVA(names);
    CHECK(VirtualProtect(dir, sizeof *dir, PAGE_READWRITE, &old));
    dir->VirtualAddress = RVA(dd); dir->Size = sizeof dd;
    CHECK(m = LoadLibraryA(dllname));                           /* the other module */
    attach();
    printf("slot bound by the listener: %s\n", iat[0] != (UINT_PTR)first_use ? "yes" : "no");
    FreeLibrary(m);
    printf("still loaded: %s\n", GetModuleHandleA(dllname) ? "yes" : "no"); fflush(stdout);
    CHECK(!((FEATURE)iat[0])(INVALID_HANDLE_VALUE, buf, sizeof buf));
}

/* ---- stuck ---- */
static void t_stuck(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0), th[8];
    THREADENTRY32 te = {sizeof te};
    int i, k, n = 0;
    double worst = 0;
    if (Thread32First(snap, &te)) do {
        u32 j;
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        for (j = 0; j < nours && ours[j] != te.th32ThreadID; j++) ;
        if (j == nours && n < 8 && (th[n] = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID)) != 0) n++;
    } while (Thread32Next(snap, &te));
    printf("threads of the listener: %d\n", n);
    for (k = 0; k < 3000; k++) {
        double t;
        int j = k % MAXP;
        for (i = 0; i < n; i++) SuspendThread(th[i]);
        t = now();
        closesocket(so[j]);
        t = now() - t;
        for (i = 0; i < n; i++) ResumeThread(th[i]);
        if (t > worst) worst = t;
        pending(j);
        for (t = now() + (k * 37 % 1500) / 1000.0; now() < t; ) ;   /* another moment of its round each time */
    }
    Sleep(50);
    printf("longest close %.0f ms, remarks in the session %ld\n", worst, remarks);
    CHECK(worst < 1000);
}

/* ---- list ---- */
static WSABUF *volatile page;
static volatile LONG stop;
static DWORD WINAPI taker(LPVOID a)
{
    char *buf = (char *)a;
    while (!stop) {
        int i;
        if (VirtualAlloc(page, 65536, MEM_COMMIT, PAGE_READWRITE))
            for (i = 0; i < 4096; i++) { page[i].len = 1; page[i].buf = buf; }
        VirtualFree(page, 65536, MEM_DECOMMIT);
    }
    return 0;
}
static void t_list(void)
{
    static char buf[64];
    double t0 = now();
    int sent = 0, refused = 0;
    HANDLE th;
    SOCKET s = udp(), r = udp();
    struct sockaddr_in a;
    int al = sizeof a;
    CHECK(!getsockname(r, (struct sockaddr *)&a, &al));
    CHECK(page = VirtualAlloc(0, 65536, MEM_RESERVE, PAGE_READWRITE));
    th = CreateThread(0, 0, taker, buf, 0, 0);
    while (now() - t0 < 4000) {
        DWORD n = 0, fl = 0;
        WSAOVERLAPPED o = {0};
        if (WSASendTo(s, page, 1024, &n, 0, (struct sockaddr *)&a, al, 0, 0)) refused++; else sent++;
        if (WSARecv(r, page, 16, &n, &fl, &o, 0) && WSAGetLastError() == WSA_IO_PENDING) {
            closesocket(r);                     /* ends the receive: the buffers are free again */
            while (o.Internal == 0x103) Sleep(0);
            r = udp();
            al = sizeof a;
            CHECK(!getsockname(r, (struct sockaddr *)&a, &al));
        }
    }
    stop = 1;
    WaitForSingleObject(th, INFINITE);
    printf("lists: %d sent, %d refused\n", sent, refused);
}

/* ---- closing: getsockname answers slowly ---- */
static volatile LONG asking, closed, after;
static int WINAPI slow_name(SOCKET s, struct sockaddr *a, int *n)
{
    struct sockaddr_in *i = (struct sockaddr_in *)a;
    asking = 1;
    Sleep(400);
    memset(i, 0, sizeof *i); i->sin_family = AF_INET; *n = sizeof *i;
    return 0;
}
static int WINAPI peer_name(SOCKET s, struct sockaddr *a, int *n)
{
    if (closed) after = 1;
    memset(a, 0, 16); a->sa_family = AF_INET; *n = 16;
    return 0;
}
static void redirect(const char *name, void *to)
{
    u8 *f = (u8 *)GetProcAddress(GetModuleHandleA("ws2_32.dll"), name);
    DWORD old;
    CHECK(f && VirtualProtect(f, 16, PAGE_EXECUTE_READWRITE, &old));
#ifdef _WIN64
    f[0] = 0x48; f[1] = 0xb8; memcpy(f + 2, &to, 8); f[10] = 0xff; f[11] = 0xe0;
#else
    f[0] = 0xb8; memcpy(f + 1, &to, 4); f[5] = 0xff; f[6] = 0xe0;
#endif
    FlushInstructionCache(GetCurrentProcess(), f, 16);
}
static void CALLBACK routine(DWORD e, DWORD n, LPWSAOVERLAPPED o, DWORD f) { }
static void t_closing(void)
{
    SOCKET s = udp();
    WSABUF b = {16, data[0]};
    DWORD fl = 0, got;
    double t;
    redirect("getsockname", (void *)slow_name);
    redirect("getpeername", (void *)peer_name);
    t = now();                                  /* a completion routine: seen at the system call, as .NET's */
    WSARecv(s, &b, 1, &got, &fl, &ov[0], routine);
    printf("the receive took %.0f ms\n", now() - t);
    if (R) CHECK(asking);
    CHECK(now() - t < 100);
    t = now();
    closesocket(s);
    closed = 1;
    printf("the close took %.0f ms\n", now() - t);
    CHECK(now() - t < 100);
    Sleep(700);
    printf("the closed socket was used: %s\n", after ? "yes" : "no");
    CHECK(!after);
}

/* ---- last: this program starts itself; the child ends and its DLL sends "OFF" while it does ---- */
static void t_last(const char *self)
{
    static u8 buf[70000];
    char cmd[400], got[8] = "", name[40];
    struct sockaddr_in a;
    int al = sizeof a, n = 0, ms = 5000;
    u32 k, seen = 0;
    SOCKET s = udp();
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    HANDLE m;
    CHECK(!getsockname(s, (struct sockaddr *)&a, &al));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&ms, sizeof ms);
    sprintf(cmd, "%s %s lastchild %d", self, hook, ntohs(a.sin_port));
    CHECK(CreateProcessA(0, cmd, 0, 0, TRUE, CREATE_SUSPENDED, 0, 0, &si, &pi));
    sprintf(name, "TickRing_%lu", pi.dwProcessId);
    CHECK(m = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0, sizeof(ring_hdr) + RING_SMALL, name));
    CHECK(R = MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    ResumeThread(pi.hThread);
    CHECK(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0);
    CHECK(recv(s, got, 8, 0) == 2 && !memcmp(got, "ON", 2));
    CHECK((n = recv(s, got, 8, 0)) == 3 && !memcmp(got, "OFF", 3));
    while (R->tail != R->reserve) {
        if (!(k = ring_get(R, buf, sizeof buf))) { ring_skip(R); continue; }
        ring_rec *r = (ring_rec *)buf;
        if (r->type == REC_NET_SEND && k >= sizeof *r + sizeof(tick_net) + 3 && r->dlen == sizeof(tick_net) + 3 &&
            !memcmp(buf + sizeof *r + sizeof(tick_net), "OFF", 3)) seen++;
    }
    printf("sent at the end: received, recorded %u time(s), %u lost\n", seen, R->drops);
    CHECK(seen == 1);
}
static void last_child(int port)
{
    struct sockaddr_in a = {0};
    HMODULE e = LoadLibraryA("hooksafe-end.dll");
    void (*lamp_off)(SOCKET) = (void *)GetProcAddress(e, "lamp_off");
    SOCKET s = udp();
    CHECK(lamp_off);
    attach();
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons((u16)port);
    CHECK(!connect(s, (struct sockaddr *)&a, sizeof a));
    CHECK(send(s, "ON", 2, 0) == 2);
    lamp_off(s);
    ExitProcess(0);
}

int main(int argc, char **argv)
{
    WSADATA w;
    const char *m = argc > 2 ? argv[2] : "";
    int i, n = argc > 3 ? atoi(argv[3]) : 0;
    if (argc < 3) return 1;
    hook = argv[1];
    SetUnhandledExceptionFilter(crashed);
    CloseHandle(CreateThread(0, 0, watchdog, (LPVOID)(UINT_PTR)(!strcmp(m, "exit") ? 5000 : 30000), 0, &ours[nours++]));
    WSAStartup(MAKEWORD(2, 2), &w);
    if (!strcmp(m, "delay")) { t_delay(); printf("passed\n"); return 0; }
    if (!strcmp(m, "exit")) {
        HMODULE e = LoadLibraryA("hooksafe-end.dll");
        void (*keep)(SOCKET *, int) = (void *)GetProcAddress(e, "keep");
        CHECK(keep);
        attach();
        for (i = 0; i < MAXP; i++) pending(i);
        keep(so, MAXP);
        Sleep(3 + GetTickCount() % 5);
        ExitProcess(0);                         /* no watchdog any more: the script has a limit */
    }
    if (!strcmp(m, "lastchild")) { lastchild = 1; last_child(n); }
    if (!strcmp(m, "last")) { t_last(argv[0]); printf("passed\n"); return 0; }
    attach();
    if (!strcmp(m, "stuck")) { for (i = 0; i < MAXP; i++) pending(i); t_stuck(); }
    else if (!strcmp(m, "list")) t_list();
    else if (!strcmp(m, "closing")) t_closing();
    else if (!strcmp(m, "wait")) {
        HANDLE ev = CreateEventA(0, TRUE, TRUE, 0);
        double t, best = 1e9;
        int k;
        for (i = 0; i < n; i++) pending(i);
        for (k = 0; k < 5; k++) {
            t = now();
            for (i = 0; i < 20000; i++) WaitForSingleObject(ev, 0);
            t = now() - t;
            if (t < best) best = t;
        }
        printf("%d pending: %.2f us per wait\n", n, best / 20.0);
    } else return 1;
    printf("passed\n"); fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);   /* the end itself is what "exit" tests */
    return 0;
}
#endif
