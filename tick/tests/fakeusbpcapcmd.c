/* stands in for USBPcapCMD.exe: answers the extcap questions, writes a growing pcap of the devices asked for (--devices N)
 * to its standard output.  Also sends packets of address 3 (the keyboard, bytes "SECRET"), which Tick must leave out.
 * Files beside it: "silent": no transfers; "garbage": no pcap; "swap": from now on a keyboard has the instrument's address
 * (usbtree.new becomes usbtree.txt, then keystrokes, bytes "SECRET"); "swapdesc": the same, the tree still old, keystrokes
 * and then the keyboard's device descriptor; "burst": holds its reader (Tick's worker) for 3 s and writes 3 MB meanwhile */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <io.h>
#include <fcntl.h>
#include <tlhelp32.h>
static void w32(unsigned char *p, unsigned v) { memcpy(p, &v, 4); }
static unsigned long long stamp;    /* the time of a burst: the driver stamps a transfer when it happens, not when it is read */
static int stage = -1;    /* of a control packet, when not setup or done */
static void pkt(int irp, int addr, int ep, int type, int in, const void *d, int n)
{
    unsigned char b[200] = {0};
    int h = type == 2 ? 28 : 27;
    FILETIME ft;
    unsigned long long t;
    GetSystemTimeAsFileTime(&ft);
    t = (((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10 - 11644473600000000ull;
    if (stamp) t = stamp++;
    w32(b, (unsigned)(t / 1000000)); w32(b + 4, (unsigned)(t % 1000000)); w32(b + 8, h + n); w32(b + 12, h + n);
    b[16] = (unsigned char)h; w32(b + 18, irp); b[30] = type == 2 ? 8 : 9; b[32] = (unsigned char)in; b[33] = 1; b[35] = (unsigned char)addr;
    b[37] = (unsigned char)ep; b[38] = (unsigned char)type; w32(b + 39, n);
    if (type == 2) b[43] = (unsigned char)(stage >= 0 ? stage : in ? 3 : 0);
    memcpy(b + 16 + h, d, n);
    fwrite(b, 1, 16 + h + n, stdout);
}
static char dir[300];
static const char *beside(const char *name) { static char p[2][340]; static int k; k = !k; sprintf(p[k], "%s%s", dir, name); return p[k]; }
static int there(const char *name) { return GetFileAttributesA(beside(name)) != INVALID_FILE_ATTRIBUTES; }
static void keys(int addr, int n) { while (n--) pkt(9, addr, 0x81, 1, 1, "SECRET", 6); fflush(stdout); }
static HANDLE held[64];
static int nheld;
static DWORD WINAPI let_go(void *x) { (void)x; Sleep(3000); while (nheld) ResumeThread(held[--nheld]); return 0; }
static void hold_parent(void)
{
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
    PROCESSENTRY32 p = {sizeof p};
    THREADENTRY32 t = {sizeof t};
    DWORD up = 0;
    BOOL ok;
    for (ok = Process32First(s, &p); ok; ok = Process32Next(s, &p)) if (p.th32ProcessID == GetCurrentProcessId()) up = p.th32ParentProcessID;
    for (ok = Thread32First(s, &t); ok; ok = Thread32Next(s, &t))
        if (up && t.th32OwnerProcessID == up && nheld < 64 && (held[nheld] = OpenThread(THREAD_SUSPEND_RESUME, FALSE, t.th32ThreadID)) != 0) SuspendThread(held[nheld++]);
    CloseHandle(s);
    CloseHandle(CreateThread(0, 0, let_go, 0, 0, 0));
}
int main(int c, char **v)
{
    static const unsigned char hdr[24] = {0xd4, 0xc3, 0xb2, 0xa1, 2, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 0, 0, 249};
    static const unsigned char ask[8] = {0x80, 6, 0, 1, 0, 0, 18, 0}, desc[18] = {18, 1, 0, 2, 255, 0, 0, 64, 0x34, 0x12, 0x78, 0x56, 0, 1, 0, 0, 0, 1};
    static const unsigned char set[8] = {0x40, 9, 1, 0, 0, 0, 0, 0};
    char all[1000] = "", d[20];
    int i, n = 0, silent, quick = 0;
    for (i = 1; i < c; i++) { strcat(all, " "); strcat(all, v[i]); if (!strcmp(v[i], "--devices")) n = atoi(v[i + 1]); }
    GetModuleFileNameA(0, dir, 280); strrchr(dir, '\\')[1] = 0;
    _setmode(1, _O_BINARY);
    if (strstr(all, "--extcap-interfaces")) { printf("interface {value=\\\\.\\USBPcap1}{display=USBPcap1}\n"); return 0; }
    if (strstr(all, "--extcap-config")) {
        static const char *const names[] = {"", "USB Root Hub", "", "USB Input Device", "USB Input Device", "USB Mass Storage Device", "USB Composite Device", "Lab Instrument"};
        printf("value {arg=99}{value=8}\n");           /* a line cut short: the next one's name is not its name */
        for (i = 1; i < 8; i++) if (names[i][0]) printf("value {arg=99}{value=%d}{display=[%d] %s}{enabled=true}\n", i, i, names[i]);
        printf("value {arg=99}{value=9}{display=[9] Lab Instrument}{enabled=true}\n");
        for (i = 10; i < 20; i++) printf("value {arg=99}{value=%d}{display=[%d] Case %d}{enabled=true}\n", i, i, i);
        printf("value {arg=99}{value=7_1}{display=USB Serial Port}{enabled=false}{parent=7}\n");
        return 0;
    }
    if (!strstr(all, "-d \\\\.\\USBPcap1") || !strstr(all, "-o -") || strstr(all, "new-devices") || strstr(all, " -A") || !n) return 9;
    silent = there("silent");
    if (there("garbage")) { for (i = 0; i < 100; i++) printf("no pcap"); fflush(stdout); Sleep(5000); return 0; }
    fwrite(hdr, 1, 24, stdout);
    pkt(0, n, 0x80, 2, 0, ask, 8); pkt(0, n, 0x80, 2, 1, desc, 18);
    if (!silent) {
        static const unsigned char vend[8] = {0xc0, 1, 0, 1, 0, 0, 12, 0}, looks[12] = {18, 1, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9}, data[8] = {0, 5, 9};
        pkt(1, n, 0, 2, 0, set, 8);
        stage = 1; pkt(1, n, 0, 2, 0, data, 8); stage = -1;      /* data that look like SET_ADDRESS */
        pkt(1, n, 0, 2, 1, "", 0);
        pkt(3, n, 0x80, 2, 0, vend, 8); pkt(3, n, 0x80, 2, 1, looks, 12);   /* an answer that looks like a device descriptor */
    }
    fflush(stdout);
    for (i = 1;; i++) {
        if (there("swap")) {
            DeleteFileA(beside("swap"));
            MoveFileExA(beside("usbtree.new"), beside("usbtree.txt"), MOVEFILE_REPLACE_EXISTING);
            for (;;) { keys(n, 3); Sleep(20); }
        }
        if (there("swapdesc")) {
            DeleteFileA(beside("swapdesc"));
            memcpy(d, desc, 18); d[8] = d[9] = 0x11;
            keys(n, 5); pkt(10, n, 0x80, 2, 0, ask, 8); pkt(10, n, 0x80, 2, 1, d, 18);
            for (;;) { keys(n, 3); Sleep(20); }
        }
        if (!quick && there("burst")) { DeleteFileA(beside("burst")); quick = 20000; hold_parent();
            { FILETIME f; GetSystemTimeAsFileTime(&f); stamp = (((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime) / 10 - 11644473600000000ull; } }
        if (!silent) {
            sprintf(d, "CMD%05d", i);
            pkt(2 * i, n, 2, 3, 0, d, 8); pkt(2 * i, n, 2, 3, 1, "", 0);
            sprintf(d, "ANS%05d", i);
            pkt(2 * i + 1, n, 0x81, 3, 1, d, 8);
            pkt(7, n, 0x83, 1, 1, "\1\2\3", 3);
            pkt(8, 3, 0x81, 1, 1, "SECRET", 6);
            if ((!quick || quick == 1) && fflush(stdout)) return 0;
        }
        if (quick) { if (!--quick) stamp = 0; } else Sleep(50);
    }
}
