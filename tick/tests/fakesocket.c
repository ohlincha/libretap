/* A network program the way .NET does it: Winsock's functions fetched at run time past every import slot
 * (LdrGetProcedureAddress), ConnectEx through WSAIoctl, overlapped WSASend/WSARecv, several requests on their way,
 * finished on other threads by a completion port; every buffer is overwritten and freed as soon as it is finished.
 *   fakesocket.exe PORT [raw|std] [ADDRESS]     raw: receives by NtDeviceIoControlFile (IOCTL_AFD_RECV) itself
 * Talks to tests/fake_bulk_server.py  (127.0.0.1 or ADDRESS) until that closes. */
#include <winsock2.h>
#include <mswsock.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct { USHORT n, max; char *p; } astr;
typedef LONG (NTAPI *LDRGPA)(HMODULE, astr *, ULONG, void **);
typedef struct { OVERLAPPED ov; int kind; WSABUF b[2]; char *mem; } op;      /* 1 connect, 2 send, 3 receive */
typedef struct { LPWSABUF b; ULONG nb, afd, tdi; } afd_info;
static LDRGPA ldr;
static HANDLE port;
static SOCKET s;
static int raw;
static int (WINAPI *pSend)(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static int (WINAPI *pRecv)(SOCKET, LPWSABUF, DWORD, LPDWORD, LPDWORD, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static int (WINAPI *pClose)(SOCKET);
static LONG (NTAPI *pIoctl)(HANDLE, HANDLE, PVOID, PVOID, PVOID, ULONG, PVOID, ULONG, PVOID, ULONG);
static volatile LONG done, seq;

static void *get(HMODULE m, const char *n)
{
    astr a; void *f = 0;
    a.n = (USHORT)strlen(n); a.max = a.n + 1; a.p = (char *)n;
    return ldr(m, &a, 0, &f) == 0 ? f : 0;
}
static op *new_op(int kind, u_long n0, u_long n1)
{
    op *o = calloc(1, sizeof *o);
    o->kind = kind; o->mem = malloc(n0 + n1);
    o->b[0].buf = o->mem; o->b[0].len = n0; o->b[1].buf = o->mem + n0; o->b[1].len = n1;
    return o;
}
static void send_one(void)
{
    LONG n = InterlockedIncrement(&seq);
    u_long len = n % 7 == 0 ? 9000 : 40, i;
    op *o = new_op(2, 8, len);
    WSABUF b[2];
    sprintf(o->mem, "R%06ld", n); o->mem[7] = '\n';
    for (i = 0; i < len; i++) o->mem[8 + i] = (char)(n * 31 + i);
    b[0] = o->b[0]; b[1] = o->b[1];
    if (pSend(s, b, 2, 0, 0, &o->ov, 0) && WSAGetLastError() != WSA_IO_PENDING) done = 1;
    memset(b, 0xEE, sizeof b);
}
static void recv_one(void)
{
    op *o = new_op(3, 1000, 5000);
    DWORD fl = 0;
    WSABUF b[2];
    b[0] = o->b[0]; b[1] = o->b[1];
    if (raw) {
        afd_info a = {b, 2, 2, 0x20};
        LONG st;
        o->ov.Internal = 0x103;
        st = pIoctl((HANDLE)s, 0, 0, &o->ov, &o->ov, 0x12017, &a, sizeof a, 0, 0);
        if (st < 0) done = 1;
    } else if (pRecv(s, b, 2, 0, &fl, &o->ov, 0) && WSAGetLastError() != WSA_IO_PENDING) done = 1;
    memset(b, 0xEE, sizeof b);
}
static DWORD WINAPI worker(LPVOID x)
{
    (void)x;
    for (;;) {
        DWORD n = 0; ULONG_PTR key; OVERLAPPED *ov = 0;
        BOOL ok = GetQueuedCompletionStatus(port, &n, &key, &ov, 500);
        op *o = (op *)ov;
        int kind;
        if (!o) { if (done) return 0; continue; }
        kind = o->kind;
        memset(o->mem, 0xDD, kind == 1 ? 1 : o->b[0].len + o->b[1].len);
        free(o->mem); memset(o, 0xDD, sizeof *o); free(o);
        if (kind == 3) { if (!ok || !n) done = 1; else recv_one(); }
        if (kind == 1) { setsockopt(s, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, 0, 0); recv_one(); }
    }
}
int main(int argc, char **argv)
{
    WSADATA w; struct sockaddr_in a = {0}; GUID g = WSAID_CONNECTEX; LPFN_CONNECTEX cx = 0; DWORD n; int i;
    HMODULE ws; HANDLE th[3];
    op *o;
    ldr = (LDRGPA)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "LdrGetProcedureAddress");
    raw = argc > 2 && !strcmp(argv[2], "raw");
    WSAStartup(0x202, &w);
    ws = GetModuleHandleA("ws2_32.dll");
    pSend = get(ws, "WSASend"); pRecv = get(ws, "WSARecv"); pClose = get(ws, "closesocket");
    pIoctl = get(GetModuleHandleA("ntdll.dll"), "NtDeviceIoControlFile");
    s = WSASocketA(AF_INET, SOCK_STREAM, 0, 0, 0, WSA_FLAG_OVERLAPPED);
    a.sin_family = AF_INET;
    bind(s, (struct sockaddr *)&a, sizeof a);
    port = CreateIoCompletionPort((HANDLE)s, 0, 1, 0);
    WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &g, sizeof g, &cx, sizeof cx, &n, 0, 0);
    a.sin_port = htons((u_short)atoi(argv[1])); a.sin_addr.s_addr = inet_addr(argc > 3 ? argv[3] : "127.0.0.1");
    o = new_op(1, 1, 0);
    if (!cx || (!cx(s, (struct sockaddr *)&a, sizeof a, 0, 0, 0, &o->ov) && WSAGetLastError() != WSA_IO_PENDING)) return 2;
    for (i = 0; i < 3; i++) th[i] = CreateThread(0, 0, worker, 0, 0, 0);
    Sleep(500);
    for (i = 0; i < 400 && !done; i++) { send_one(); if (i % 5 == 0) send_one(); Sleep(10); }
    Sleep(1000);
    shutdown(s, SD_SEND);           /* a send the system refuses: nothing goes out, nothing may be recorded as sent */
    send_one();
    pClose(s); done = 1;
    WaitForMultipleObjects(3, th, TRUE, 3000);
    printf("sent %ld requests\n", seq);
    return 0;
}
