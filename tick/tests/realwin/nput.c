/* nput.exe HOST PORT NAME [FILE]: hands a file (or only a name) to tests/realwin/catch.py; for a test PC without a shell */
#include <winsock2.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static int all(SOCKET s, const char *p, int n)
{
    while (n > 0) { int k = send(s, p, n, 0); if (k <= 0) return 0; p += k; n -= k; }
    return 1;
}
int main(int argc, char **argv)
{
    WSADATA w; struct sockaddr_in a; SOCKET s; char b[8192]; FILE *f = 0; int n; long len = 0;
    if (argc < 4 || WSAStartup(0x202, &w)) return 2;
    if (argc > 4) {
        if (!(f = fopen(argv[4], "rb"))) return 3;
        fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    }
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((u_short)atoi(argv[2])); a.sin_addr.s_addr = inet_addr(argv[1]);
    s = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) return 4;
    n = sprintf(b, "%.300s\n%ld\n", argv[3], len);
    if (!all(s, b, n)) return 5;
    while (f && (n = (int)fread(b, 1, sizeof b, f)) > 0) if (!all(s, b, n)) return 5;
    shutdown(s, SD_SEND);
    n = recv(s, b, 1, 0);                       /* "k": it has everything */
    closesocket(s);
    return n == 1 && b[0] == 'k' ? 0 : 6;
}
