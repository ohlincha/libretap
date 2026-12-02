/* tlsclient.c - a test program for Tick's TLS listener (tests/wine-test-tls.sh): talks TLS to a local
 * server through an OpenSSL 0.9.8/1.0.x DLL (ssleay32.dll + libeay32.dll).  Those DLLs are not part of
 * Tick or of this repository: the test copies them from TICK_TEST_OPENSSL_DIR (a build of your own, or the
 * copy a vendor program ships) next to this program.  No OpenSSL headers are needed: the few functions
 * used are declared here.
 *   tlsclient.exe PORT [N]        through the import table (built with an import library for ssleay32.dll)
 *   tlsclient-dyn.exe PORT [N]    LoadLibrary + GetProcAddress (built with -DTLS_DYNAMIC)
 * Sends "TICK-TLS-HELLO <i>\n" N times (default 3) and reads the answer "TICK-TLS-REPLY <i>\n" each time,
 * then a 20 kB message (answered by its length), then shuts the connection down.  Log: tlsclient.log. */
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

typedef struct ssl_st SSL;
typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_method_st SSL_METHOD;

#ifdef TLS_DYNAMIC
static int (__cdecl *SSL_library_init)(void);
static void (__cdecl *SSL_load_error_strings)(void);
static const SSL_METHOD *(__cdecl *SSLv23_client_method)(void);
static SSL_CTX *(__cdecl *SSL_CTX_new)(const SSL_METHOD *);
static void (__cdecl *SSL_CTX_free)(SSL_CTX *);
static SSL *(__cdecl *SSL_new)(SSL_CTX *);
static int (__cdecl *SSL_set_fd)(SSL *, int);
static int (__cdecl *SSL_connect)(SSL *);
static int (__cdecl *SSL_write)(SSL *, const void *, int);
static int (__cdecl *SSL_read)(SSL *, void *, int);
static int (__cdecl *SSL_shutdown)(SSL *);
static void (__cdecl *SSL_free)(SSL *);
#define FN(name) (*(FARPROC *)&name = GetProcAddress(m, #name))
#else
__declspec(dllimport) int __cdecl SSL_library_init(void);
__declspec(dllimport) void __cdecl SSL_load_error_strings(void);
__declspec(dllimport) const SSL_METHOD *__cdecl SSLv23_client_method(void);
__declspec(dllimport) SSL_CTX *__cdecl SSL_CTX_new(const SSL_METHOD *);
__declspec(dllimport) void __cdecl SSL_CTX_free(SSL_CTX *);
__declspec(dllimport) SSL *__cdecl SSL_new(SSL_CTX *);
__declspec(dllimport) int __cdecl SSL_set_fd(SSL *, int);
__declspec(dllimport) int __cdecl SSL_connect(SSL *);
__declspec(dllimport) int __cdecl SSL_write(SSL *, const void *, int);
__declspec(dllimport) int __cdecl SSL_read(SSL *, void *, int);
__declspec(dllimport) int __cdecl SSL_shutdown(SSL *);
__declspec(dllimport) void __cdecl SSL_free(SSL *);
#endif

static FILE *lg;

static void say(const char *fmt, const char *a, int n)
{
    fprintf(lg, fmt, a, n);
    fputc('\n', lg);
    fflush(lg);
}

/* read one line (up to '\n') through SSL_read */
static int read_line(SSL *ssl, char *buf, int cap)
{
    int n = 0;
    while (n < cap - 1) {
        int r = SSL_read(ssl, buf + n, cap - 1 - n);
        if (r <= 0) return -1;
        n += r;
        if (buf[n - 1] == '\n') break;
    }
    buf[n] = 0;
    return n;
}

int main(int argc, char **argv)
{
    WSADATA wd;
    struct sockaddr_in a;
    SOCKET s;
    SSL_CTX *ctx;
    SSL *ssl;
    char line[256], *big;
    int port = argc > 1 ? atoi(argv[1]) : 5900, count = argc > 2 ? atoi(argv[2]) : 3, i;
    lg = fopen("tlsclient.log", "a");
    if (!lg) return 1;
#ifdef TLS_DYNAMIC
    {
        HMODULE m = LoadLibraryA("ssleay32.dll");
        if (!m) { say("%s ssleay32.dll not found (%d)", "", (int)GetLastError()); return 2; }
        FN(SSL_library_init); FN(SSL_load_error_strings); FN(SSLv23_client_method); FN(SSL_CTX_new);
        FN(SSL_CTX_free); FN(SSL_new); FN(SSL_set_fd); FN(SSL_connect); FN(SSL_write); FN(SSL_read);
        FN(SSL_shutdown); FN(SSL_free);
        if (!SSL_read || !SSL_write || !SSL_library_init) { say("%s missing functions%d", "", 0); return 2; }
    }
#endif
    SSL_library_init();
    SSL_load_error_strings();
    WSAStartup(MAKEWORD(2, 2), &wd);
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(0x7f000001);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) { say("%sconnect failed %d", "", WSAGetLastError()); return 3; }
    ctx = SSL_CTX_new(SSLv23_client_method());     /* no certificate check: a test server */
    ssl = SSL_new(ctx);
    SSL_set_fd(ssl, (int)s);
    if (SSL_connect(ssl) != 1) { say("%sSSL_connect failed%d", "", 0); return 4; }
    say("%sconnected (TLS), port %d", "", port);
    for (i = 1; i <= count; i++) {
        sprintf(line, "TICK-TLS-HELLO %d\n", i);
        if (SSL_write(ssl, line, (int)strlen(line)) <= 0) { say("%sSSL_write failed%d", "", i); return 5; }
        if (read_line(ssl, line, sizeof line) < 0) { say("%sSSL_read failed%d", "", i); return 6; }
        say("got %s (%d)", line, i);
        Sleep(200);
    }
    big = malloc(20001);
    memset(big, 'x', 20000);
    big[19999] = '\n';
    if (SSL_write(ssl, big, 20000) != 20000) { say("%sbig SSL_write failed%d", "", 0); return 7; }
    if (read_line(ssl, line, sizeof line) < 0) { say("%sbig SSL_read failed%d", "", 0); return 8; }
    say("got %s (%d)", line, 20000);
    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    closesocket(s);
    say("%sdone%d", "", 0);
    Sleep(1000);
    return 0;
}
