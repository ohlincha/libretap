/* stuckprobe.exe PID - for every File handle of process PID: which queries come back quickly and which
 * block (synchronous handle with a read pending).  Diagnostic for Tick's finder; test tool, not shipped.
 * Each query runs in its own thread with a 1.5 s limit; a blocked thread is left behind. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { USHORT pid, tag; UCHAR type, attr; USHORT h; PVOID obj; ULONG access; } HENT;
typedef LONG (WINAPI *NTQSI)(ULONG, void *, ULONG, ULONG *);
typedef LONG (WINAPI *NTQO)(HANDLE, ULONG, void *, ULONG, ULONG *);
typedef struct { LONG st; ULONG_PTR info; } IOSB;
typedef LONG (WINAPI *NTQVIF)(HANDLE, IOSB *, void *, ULONG, ULONG);
typedef LONG (WINAPI *NTQIF)(HANDLE, IOSB *, void *, ULONG, ULONG);
static NTQSI qsi; static NTQO qo; static NTQVIF qvif; static NTQIF qif;

typedef struct { int what; HANDLE h; LONG st; char out[200]; } job;

static DWORD WINAPI run(LPVOID a)
{
    job *j = a;
    IOSB io;
    ULONG buf[260], len = 0;
    memset(buf, 0, sizeof buf);
    switch (j->what) {
    case 0: j->st = qo(j->h, 1, buf, sizeof buf - 4, &len);           /* name */
        if (j->st >= 0 && ((USHORT *)buf)[0]) {
            WCHAR *w = *(WCHAR **)((char *)buf + sizeof(void *));
            int n = ((USHORT *)buf)[0] / 2, i;
            for (i = 0; i < n && i < 190; i++) j->out[i] = (char)w[i];
            j->out[i] = 0;
        }
        break;
    case 1: j->st = qvif(j->h, &io, buf, 8, 4);                          /* FileFsDeviceInformation */
        if (j->st >= 0) sprintf(j->out, "type 0x%lx chars 0x%lx", buf[0], buf[1]);
        break;
    case 2: j->st = qif(j->h, &io, buf, 4, 16);                          /* FileModeInformation */
        if (j->st >= 0) sprintf(j->out, "mode 0x%lx (0x30 = synchronous)", buf[0]);
        break;
    case 3: j->st = qo(j->h, 2, buf, sizeof buf - 4, &len);           /* type name */
        if (j->st >= 0) {
            WCHAR *w = *(WCHAR **)((char *)buf + sizeof(void *));
            int n = ((USHORT *)buf)[0] / 2, i;
            for (i = 0; i < n && i < 190; i++) j->out[i] = (char)w[i];
            j->out[i] = 0;
        }
        break;
    case 4: j->st = GetFileType(j->h); sprintf(j->out, "GetFileType %ld", j->st); break;
    }
    return 0;
}

static const char *names[] = {"name", "device", "mode", "objtype", "GetFileType"};

int main(int argc, char **argv)
{
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    DWORD pid = argc > 1 ? (DWORD)atoi(argv[1]) : 0, cap = 1 << 20, need = 0, i, n;
    unsigned char *b;
    HANDLE proc, mine;
    int ftype = -1;
    qsi = (NTQSI)GetProcAddress(nt, "NtQuerySystemInformation");
    qo = (NTQO)GetProcAddress(nt, "NtQueryObject");
    qvif = (NTQVIF)GetProcAddress(nt, "NtQueryVolumeInformationFile");
    qif = (NTQIF)GetProcAddress(nt, "NtQueryInformationFile");
    if (!pid) { printf("usage: stuckprobe PID\n"); return 2; }
    mine = CreateFileA(argv[0], GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    for (;;) {
        b = malloc(cap);
        if (qsi(16, b, cap, &need) == 0) break;
        free(b); cap *= 2;
    }
    n = *(ULONG *)b;
    for (i = 0; i < n; i++) {
        HENT *e = (HENT *)(b + sizeof(ULONG_PTR) + i * sizeof(HENT));
        if (e->pid == GetCurrentProcessId() && (HANDLE)(ULONG_PTR)e->h == mine) ftype = e->type;
    }
    printf("file object type %d; %lu handles\n", ftype, n);
    proc = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
    if (!proc) { printf("cannot open process %lu\n", pid); return 1; }
    for (i = 0; i < n; i++) {
        HENT *e = (HENT *)(b + sizeof(ULONG_PTR) + i * sizeof(HENT));
        HANDLE d;
        int w;
        if (e->pid != pid || e->type != ftype) continue;
        if (!DuplicateHandle(proc, (HANDLE)(ULONG_PTR)e->h, GetCurrentProcess(), &d, 0, FALSE, 0)) {
            printf("handle 0x%x: cannot duplicate\n", e->h); continue;
        }
        printf("handle 0x%x access 0x%lx obj %p\n", e->h, e->access, e->obj);
        for (w = 0; w < 5; w++) {
            job *j = calloc(1, sizeof *j);
            DWORD t0 = GetTickCount();
            HANDLE th;
            j->what = w; j->h = d;
            th = CreateThread(0, 0, run, j, 0, 0);
            if (WaitForSingleObject(th, 1500) == WAIT_TIMEOUT) printf("   %-11s BLOCKED (>1.5 s)\n", names[w]);
            else printf("   %-11s %lu ms st=0x%lx %s\n", names[w], GetTickCount() - t0, (unsigned long)j->st, j->out);
            fflush(stdout);
        }
    }
    return 0;
}
