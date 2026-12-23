/* A network program the way .NET does it: Winsock's functions fetched at run time past every import slot
 * (LdrGetProcedureAddress), ConnectEx through WSAIoctl, overlapped WSASend/WSARecv, several requests on their way,
 * finished on other threads by a completion port; every buffer is overwritten and freed as soon as it is finished.
 *   fakesocket.exe PORT [raw|std|plain|many] [ADDRESS]
 *     raw: receives by NtDeviceIoControlFile (IOCTL_AFD_RECV) itself
 *     plain: a socket made without WSA_FLAG_OVERLAPPED that is given an OVERLAPPED all the same (Windows ignores it), and
 *       a status block nobody marked as pending; what is in them afterwards goes to fields-PORT-BITS.txt, to be compared
 *       with a run without Tick
 *     many: 300 sends still on their way when a receive is asked for (their number goes to many-BITS.txt)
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
static int raw, many;
static volatile LONG waiting;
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
    if (pSend(s, b, 2, 0, 0, &o->ov, 0)) {
        if (WSAGetLastError() != WSA_IO_PENDING) done = 1; else waiting++;
    }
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
        if (kind == 1) { setsockopt(s, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, 0, 0); if (!many) recv_one(); }
    }
}
static void fields(FILE *f, const char *what, const OVERLAPPED *ov)
{
    fprintf(f, "%s %lx %lu %lx %lx\n", what, (long)ov->Internal, (long)ov->InternalHigh, (long)ov->Offset, (long)ov->OffsetHigh);
}
static int plain(struct sockaddr_in *a, const char *portname)
{
    char name[60], m[300], in[2000];
    FILE *f;
    int i;
    OVERLAPPED ov;
    DWORD n, fl, left;
    WSABUF b;
    sprintf(name, "C:\\sockets\\fields-%s-%d.txt", portname, (int)sizeof(void *) * 8);
    if (!(f = fopen(name, "w"))) return 3;
    s = WSASocketA(AF_INET, SOCK_STREAM, 0, 0, 0, 0);
    if (connect(s, (struct sockaddr *)a, sizeof *a)) return 2;
    for (i = 0; i < 20; i++) {
        memset(m, 'a' + i, sizeof m);
        memset(&ov, 0, sizeof ov);
        ov.Internal = i & 1 ? 0 : 0x1234; ov.InternalHigh = 77;
        b.buf = m; b.len = 100 + i; n = 0;
        if (WSASend(s, &b, 1, &n, 0, &ov, 0) || n != b.len) fprintf(f, "send %d\n", WSAGetLastError());
        fields(f, "sent", &ov);
        for (left = 3 * b.len; left; left -= n) {
            WSABUF r;
            r.buf = in; r.len = left; n = fl = 0;           /* waits for the answer */
            ov.Internal = i & 1 ? 0 : 0x1234; ov.InternalHigh = 77;
            if (WSARecv(s, &r, 1, &n, &fl, &ov, 0) || !n) { fprintf(f, "recv %d\n", WSAGetLastError()); break; }
        }
        fields(f, "received", &ov);
        Sleep(20);
    }
    {   /* the system call itself, without STATUS_PENDING put there by the caller: nothing has come yet */
        afd_info x = {&b, 1, 2, 0x20};
        SOCKET o = WSASocketA(AF_INET, SOCK_STREAM, 0, 0, 0, WSA_FLAG_OVERLAPPED), l = socket(AF_INET, SOCK_STREAM, 0), k;
        struct sockaddr_in me = {0};
        int ln = sizeof me;
        LONG st;
        me.sin_family = AF_INET; me.sin_addr.s_addr = inet_addr("127.0.0.1");
        if (bind(l, (struct sockaddr *)&me, sizeof me) || listen(l, 1) || getsockname(l, (struct sockaddr *)&me, &ln) ||
            connect(o, (struct sockaddr *)&me, sizeof me)) return 2;
        k = accept(l, 0, 0);
        b.buf = in; b.len = sizeof in;
        ov.Internal = 0x1234; ov.InternalHigh = 77; ov.hEvent = 0;
        st = pIoctl((HANDLE)o, 0, 0, 0, &ov, 0x12017, &x, sizeof x, 0, 0);
        fprintf(f, "status %lx\n", (long)st);
        fields(f, "waiting", &ov);
        send(k, "abc", 3, 0);
        Sleep(500);
        fields(f, "ended", &ov);
        closesocket(o); closesocket(k); closesocket(l);
    }
    shutdown(s, SD_SEND);
    b.buf = m; b.len = 10; n = 0;
    ov.Internal = 0x1234; ov.InternalHigh = 77;
    WSASend(s, &b, 1, &n, 0, &ov, 0);                       /* refused */
    fields(f, "refused", &ov);
    fclose(f);
    closesocket(s);
    return 0;
}
static void send_len(const char *text, u_long len)
{
    op *o = new_op(2, len, 0);
    memset(o->mem, 'm', len);
    memcpy(o->mem, text, strlen(text));
    if (pSend(s, o->b, 1, 0, 0, &o->ov, 0) && WSAGetLastError() != WSA_IO_PENDING) done = 1;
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
    many = argc > 2 && !strcmp(argv[2], "many");
    a.sin_family = AF_INET;
    if (argc > 2 && !strcmp(argv[2], "plain")) {
        a.sin_port = htons((u_short)atoi(argv[1])); a.sin_addr.s_addr = inet_addr(argc > 3 ? argv[3] : "127.0.0.1");
        Sleep(500);
        return plain(&a, argv[1]);
    }
    s = WSASocketA(AF_INET, SOCK_STREAM, 0, 0, 0, WSA_FLAG_OVERLAPPED);
    if (many) { i = 8192; setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char *)&i, sizeof i); }
    bind(s, (struct sockaddr *)&a, sizeof a);
    port = CreateIoCompletionPort((HANDLE)s, 0, 1, 0);
    WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &g, sizeof g, &cx, sizeof cx, &n, 0, 0);
    a.sin_port = htons((u_short)atoi(argv[1])); a.sin_addr.s_addr = inet_addr(argc > 3 ? argv[3] : "127.0.0.1");
    o = new_op(1, 1, 0);
    if (!cx || (!cx(s, (struct sockaddr *)&a, sizeof a, 0, 0, 0, &o->ov) && WSAGetLastError() != WSA_IO_PENDING)) return 2;
    for (i = 0; i < 3; i++) th[i] = CreateThread(0, 0, worker, 0, 0, 0);
    Sleep(500);
    if (many) {
        char name[60];
        FILE *f;
        send_len("HOLD", 8);            /* the server answers this, then reads nothing for 3 s */
        Sleep(500);
        send_len("fill", 400000);
        for (i = 0; i < 300; i++) send_one();
        sprintf(name, "C:\\sockets\\many-%d.txt", (int)sizeof(void *) * 8);
        if ((f = fopen(name, "w"))) { fprintf(f, "%ld\n", waiting); fclose(f); }
        recv_one();                     /* the answer is there already */
        Sleep(5000);
    } else for (i = 0; i < 400 && !done; i++) { send_one(); if (i % 5 == 0) send_one(); Sleep(10); }
    Sleep(1000);
    shutdown(s, SD_SEND);           /* a send the system refuses: nothing goes out, nothing may be recorded as sent */
    send_one();
    pClose(s); done = 1;
    WaitForMultipleObjects(3, th, TRUE, 3000);
    printf("sent %ld requests\n", seq);
    return 0;
}
