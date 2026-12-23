/* fakedevices.exe - test "vendor program" for Tick's network and USB listener.
 *   fakedevices net PORT   TCP to 127.0.0.1:PORT: send/recv, WSASend + overlapped WSARecv;
 *                          UDP to 127.0.0.1:PORT+1: sendto/recvfrom
 *   fakedevices hold PORT SECONDS [HOST]   for "Find out" (survey.c): keeps one TCP connection to HOST:PORT
 *                          (default 127.0.0.1; in a VirtualBox VM 10.0.2.2 is the host),
 *                          asking every 500 ms, and holds a named pipe \\.\pipe\TickTestInstrument
 *   fakedevices usb        device handle \\.\NUL: WriteFile, ReadFile, DeviceIoControl;
 *                          hid.dll HidD_SetFeature/GetFeature and winusb.dll WinUsb_* through
 *                          GetProcAddress (they fail without a real device; Tick records the calls)
 *   fakedevices load PORT|COMn KIND SECONDS   for "nothing lost": KIND burst = 1 MB as fast as it goes, once a
 *                          second; steady = 1 MB/s in 1460-byte pieces (a COM port: 256-byte writes). A port
 *                          number sends to 127.0.0.1 (a server that only reads: tests/sink.py)
 * Writes one result line to fakedevices.log next to the exe.  Test tool only. */
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void logline(const char *s)
{
    char p[MAX_PATH];
    FILE *f;
    GetModuleFileNameA(0, p, MAX_PATH);
    strcpy(strrchr(p, '\\') + 1, "fakedevices.log");
    if ((f = fopen(p, "a"))) { fprintf(f, "%s\n", s); fclose(f); }
    printf("%s\n", s);
}

static int load(const char *where, int burst, int seconds)
{
    static char buf[65536];
    char line[200];
    WSADATA w;
    SOCKET s = INVALID_SOCKET;
    HANDLE h = INVALID_HANDLE_VALUE;
    LARGE_INTEGER f, t0, t1;
    double worst = 0, busy = 0;
    int com = where[0] == 'C', piece = com ? 256 : burst ? 16384 : 1460, i, sec, n = 0;
    DWORD start, k;
    if (com) h = CreateFileA(where, GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
    else {
        struct sockaddr_in a;
        WSAStartup(MAKEWORD(2, 2), &w);
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_port = htons((u_short)atoi(where)); a.sin_addr.s_addr = inet_addr("127.0.0.1");
        s = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(s, (struct sockaddr *)&a, sizeof a)) { logline("load: connect failed"); return 1; }
    }
    if (com && h == INVALID_HANDLE_VALUE) { logline("load: open failed"); return 1; }
    QueryPerformanceFrequency(&f);
    start = GetTickCount();
    for (sec = 0; sec < seconds; sec++)
        for (i = 0; i < (1 << 20) / piece; i++) {
            memset(buf, 'A' + n % 26, (size_t)piece);
            sprintf(buf, "%09d", n++);
            buf[9] = ' ';
            QueryPerformanceCounter(&t0);
            if (com) { if (!WriteFile(h, buf, (DWORD)piece, &k, 0)) break; }
            else if (send(s, buf, piece, 0) != piece) break;
            QueryPerformanceCounter(&t1);
            { double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000 / (double)f.QuadPart; busy += ms; if (ms > worst) worst = ms; }
            while (GetTickCount() - start < (DWORD)(sec * 1000 + (burst ? 0 : i * 1000.0 * piece / (1 << 20)))) Sleep(1);
        }
    while (GetTickCount() - start < (DWORD)seconds * 1000) Sleep(10);
    sprintf(line, "load %s: %d pieces of %d bytes, in the calls %.0f ms, longest %.1f ms", where, n, piece, busy, worst);
    logline(line);
    if (com) CloseHandle(h); else closesocket(s);
    return 0;
}

static int net(int port)
{
    WSADATA w;
    SOCKET s, u;
    struct sockaddr_in a;
    char buf[256];
    int ok = 0, n, i;
    WSAStartup(MAKEWORD(2, 2), &w);
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(0x7f000001);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) { logline("net: connect failed"); return 1; }
    for (i = 0; i < 3; i++) {
        sprintf(buf, "*IDN? %d\r", i);
        send(s, buf, (int)strlen(buf), 0);
        n = recv(s, buf, sizeof buf - 1, 0);
        if (n > 0) ok++;
    }
    {   /* WSASend + overlapped WSARecv */
        WSABUF b;
        DWORD sent = 0, got = 0, fl = 0;
        WSAOVERLAPPED ov;
        strcpy(buf, "*WSA?\r");
        b.buf = buf; b.len = (ULONG)strlen(buf);
        WSASend(s, &b, 1, &sent, 0, 0, 0);
        memset(&ov, 0, sizeof ov);
        ov.hEvent = WSACreateEvent();
        b.buf = buf; b.len = sizeof buf;
        if (WSARecv(s, &b, 1, &got, &fl, &ov, 0) == 0 ||
            (WSAGetLastError() == WSA_IO_PENDING && WSAGetOverlappedResult(s, &ov, &got, TRUE, &fl))) {
            if (got) ok++;
        }
        WSACloseEvent(ov.hEvent);
    }
    closesocket(s);
    u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    a.sin_port = htons((u_short)(port + 1));
    sendto(u, "PING\r", 5, 0, (struct sockaddr *)&a, sizeof a);
    {
        struct sockaddr_in from;
        int fl = sizeof from;
        DWORD tmo = 2000;
        setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, (char *)&tmo, sizeof tmo);
        n = recvfrom(u, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (n > 0) ok++;
    }
    closesocket(u);
    sprintf(buf, "net: %d of 5 answered", ok);
    logline(buf);
    return ok == 5 ? 0 : 1;
}

static int hold(int port, int secs, const char *host)
{
    WSADATA w;
    SOCKET s;
    struct sockaddr_in a;
    char buf[256];
    int ok = 0, n;
    DWORD t0 = GetTickCount();
    HANDLE pipe = CreateNamedPipeA("\\\\.\\pipe\\TickTestInstrument", PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 512, 512, 0, 0);
    WSAStartup(MAKEWORD(2, 2), &w);
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = host ? inet_addr(host) : htonl(0x7f000001);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) { logline("hold: connect failed"); return 1; }
    while (GetTickCount() - t0 < (DWORD)secs * 1000) {
        strcpy(buf, "*IDN?\r");
        send(s, buf, (int)strlen(buf), 0);
        n = recv(s, buf, sizeof buf - 1, 0);
        if (n > 0) ok++;
        Sleep(500);
    }
    closesocket(s);
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    sprintf(buf, "hold: %d answers, pipe %s", ok, pipe != INVALID_HANDLE_VALUE ? "held" : "not created");
    logline(buf);
    return 0;
}

typedef BOOLEAN (WINAPI *HIDF)(HANDLE, PVOID, ULONG);
typedef BOOL (WINAPI *WUINIT)(HANDLE, PVOID *);

static int usb(void)
{
    HANDLE h = CreateFileA("\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
    DWORD n = 0;
    char buf[64] = "\x01\x02\x03\x04usb-out";
    HMODULE hid = LoadLibraryA("hid.dll"), wu = LoadLibraryA("winusb.dll");
    char m[200];
    if (h == INVALID_HANDLE_VALUE) { logline("usb: cannot open \\\\.\\NUL"); return 1; }
    WriteFile(h, buf, 11, &n, 0);
    ReadFile(h, buf, sizeof buf, &n, 0);
    DeviceIoControl(h, 0x00220004, buf, 4, buf, sizeof buf, &n, 0);
    if (hid) {
        HIDF set = (HIDF)(void *)GetProcAddress(hid, "HidD_SetFeature");
        HIDF get = (HIDF)(void *)GetProcAddress(hid, "HidD_GetFeature");
        unsigned char rep[9] = {0, 0xa5, 0x5a};
        if (set) set(h, rep, sizeof rep);
        if (get) get(h, rep, sizeof rep);
    }
    if (wu && !getenv("TICK_TEST_NO_WINUSB")) {     /* Wine's winusb.dll aborts in WinUsb_Initialize */
        WUINIT init = (WUINIT)(void *)GetProcAddress(wu, "WinUsb_Initialize");
        PVOID ih = 0;
        if (init) init(h, &ih);
    }
    CloseHandle(h);
    sprintf(m, "usb: done (hid.dll %s, winusb.dll %s)", hid ? "loaded" : "missing", wu ? "loaded" : "missing");
    logline(m);
    return 0;
}

/* ---- a program that calls ntdll itself ----
 * NREADS reads of 16 bytes from a "device" (a pipe behind a name of its own), each waited for by event, then as many
 * through a completion port.  The status block is never cleared, so every read ends as the one before; the buffer is wiped
 * after each.  Then the same number of each with a buffer of its own for every read, which a second thread, the one that is
 * told of the end, wipes and frees at once; every other read finds its bytes waiting, so that it ends inside its call. */
#define NREADS 100
typedef struct { USHORT len, max; WCHAR *s; } nt_str;
typedef struct { ULONG len; HANDLE root; nt_str *name; ULONG attr; PVOID sd, qos; } nt_oa;
typedef struct { union { LONG st; PVOID p; } u; ULONG_PTR n; } nt_iosb;
typedef LONG (NTAPI *NTLINK)(HANDLE *, ACCESS_MASK, nt_oa *, nt_str *);
typedef LONG (NTAPI *NTREAD)(HANDLE, HANDLE, PVOID, PVOID, nt_iosb *, PVOID, ULONG, PLARGE_INTEGER, PULONG);

static void nt_name(nt_str *u, WCHAR *s) { u->s = s; u->len = (USHORT)(lstrlenW(s) * 2); u->max = (USHORT)(u->len + 2); }

static struct { HANDLE ev, cp, done; nt_iosb io; char *buf, msg[24]; int ok; } fr;

static DWORD WINAPI freer(LPVOID arg)
{
    int i;
    (void)arg;
    for (i = 0; i < NREADS; i++) {
        OVERLAPPED *o = 0;
        ULONG_PTR key;
        DWORD n;
        if (fr.cp ? !GetQueuedCompletionStatus(fr.cp, &n, &key, &o, 5000) : WaitForSingleObject(fr.ev, 5000) != 0) break;
        if (fr.io.n == 16 && !memcmp(fr.buf, fr.msg, 16)) fr.ok++;
        memset(fr.buf, '#', 16);
        VirtualFree(fr.buf, 0, MEM_RELEASE);
        SetEvent(fr.done);
    }
    return 0;
}

/* returns how many reads were right for the program itself */
static int reads_freed(NTREAD rd, HANDLE h, HANDLE srv, HANDLE cp, HANDLE ev, int first)
{
    HANDLE th;
    DWORD n;
    int i;
    memset(&fr, 0, sizeof fr);
    fr.ev = ev; fr.cp = cp; fr.done = CreateEventA(0, FALSE, FALSE, 0);
    th = CreateThread(0, 0, freer, 0, 0, 0);
    for (i = 0; i < NREADS; i++) {
        char *b = fr.buf = VirtualAlloc(0, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        sprintf(fr.msg, "free read %06d", first + i);
        if (i & 1) WriteFile(srv, fr.msg, 16, &n, 0);
        rd(h, cp ? 0 : ev, 0, cp ? b : 0, &fr.io, b, 16, 0, 0);
        if (!(i & 1)) WriteFile(srv, fr.msg, 16, &n, 0);
        if (WaitForSingleObject(fr.done, 6000)) break;
    }
    WaitForSingleObject(th, 6000);
    CloseHandle(th);
    CloseHandle(fr.done);
    return fr.ok;
}

static int reads(void)
{
    static WCHAR ln[] = L"\\??\\TickTestReads", to[] = L"\\Device\\NamedPipe\\ticktestreads";
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    NTLINK mklink = (NTLINK)(void *)GetProcAddress(nt, "NtCreateSymbolicLinkObject");
    NTREAD rd = (NTREAD)(void *)GetProcAddress(nt, "NtReadFile");
    HANDLE link = 0, ev = CreateEventA(0, FALSE, FALSE, 0);
    nt_str a, b;
    nt_oa oa;
    char buf[16], msg[24], m[120];
    int port, i, ok = 0, same = 0, freed = 0;
    LONG st;
    nt_name(&a, ln); nt_name(&b, to);
    memset(&oa, 0, sizeof oa);
    oa.len = sizeof oa; oa.name = &a; oa.attr = 0x40;
    if ((st = mklink(&link, 0xf0001, &oa, &b)) < 0) { sprintf(m, "reads: no link %08lx", (unsigned long)st); logline(m); return 1; }
    for (port = 0; port < 2; port++) {
        HANDLE srv = CreateNamedPipeA("\\\\.\\pipe\\ticktestreads", PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 4096, 4096, 0, 0);
        HANDLE h = CreateFileA("\\\\.\\TickTestReads", GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, 0);
        HANDLE cp = 0;
        nt_iosb io;
        DWORD n;
        if (h == INVALID_HANDLE_VALUE) { sprintf(m, "reads: cannot open (%lu)", GetLastError()); logline(m); return 1; }
        if (port) cp = CreateIoCompletionPort(h, 0, 1, 1);
        memset(&io, 0, sizeof io);
        for (i = 0; i < NREADS; i++) {
            OVERLAPPED *o = 0;
            ULONG_PTR key;
            ULONG_PTR old = io.n;
            sprintf(msg, "%s read %06d", port ? "port" : "wait", i);
            st = rd(h, port ? 0 : ev, 0, port ? buf : 0, &io, buf, sizeof buf, 0, 0);
            if (st == 0x103 && io.u.st == 0 && io.n == old) same++;
            WriteFile(srv, msg, 16, &n, 0);
            if (port) GetQueuedCompletionStatus(cp, &n, &key, &o, 5000);
            else WaitForSingleObject(ev, 5000);
            if (io.n == 16 && !memcmp(buf, msg, 16)) ok++;
            memset(buf, '#', sizeof buf);
            if (i % 10 == 9) Sleep(5);
        }
        freed += reads_freed(rd, h, srv, cp, ev, port * NREADS);
        CloseHandle(h);
        CloseHandle(srv);
        if (cp) CloseHandle(cp);
    }
    CloseHandle(link);
    sprintf(m, "reads: %d of %d right, %d pending with the old outcome in place", ok, 2 * NREADS, same);
    logline(m);
    sprintf(m, "reads: %d of %d right with the buffer freed at once", freed, 2 * NREADS);
    logline(m);
    return ok != 2 * NREADS || freed != 2 * NREADS;
}

int main(int argc, char **argv)
{
    if (argc > 4 && !strcmp(argv[1], "load")) return load(argv[2], argv[3][0] == 'b', atoi(argv[4]));
    if (argc > 2 && !strcmp(argv[1], "net")) return net(atoi(argv[2]));
    if (argc > 1 && !strcmp(argv[1], "usb")) return usb();
    if (argc > 1 && !strcmp(argv[1], "reads")) return reads();
    if (argc > 3 && !strcmp(argv[1], "hold")) return hold(atoi(argv[2]), atoi(argv[3]), argc > 4 ? argv[4] : 0);
    printf("usage: fakedevices net PORT | usb | reads\n");
    return 2;
}
