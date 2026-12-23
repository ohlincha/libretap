/* fakecard.exe - test "vendor program" for Tick's "Interface card" finder: it uses a device the way an
 * instrument program uses its card's driver, through a handle opened at start.
 *   fakecard vboxguest SECONDS   \\.\VBoxGuest (VirtualBox Guest Additions; real Windows in a VM):
 *                                the driver-version query (harmless, read-only) every 500 ms
 *   fakecard beep SECONDS        \\.\Beep: IOCTL_BEEP_SET with frequency 0 and duration 0 (silence)
 *   fakecard nul SECONDS         \\.\NUL: WriteFile, ReadFile, DeviceIoControl (Wine)
 *   fakecard disk SECONDS        \\.\PhysicalDrive0, read-only: the drive-geometry query, an I/O control
 *                                that answers with data (needs administrator; with
 *                                TICK_TEST_CARD_NAME=Harddisk0\DR0, test only)
 * After a third of the time it opens the same device a second time and uses both handles, so the
 * hook's "opened while Tick listens" path is exercised too.  Writes fakecard.log next to the exe.
 * Test tool only (normal C runtime); never sends anything to an instrument. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void logline(const char *s)
{
    char p[MAX_PATH];
    FILE *f;
    GetModuleFileNameA(0, p, MAX_PATH);
    strcpy(strrchr(p, '\\') + 1, "fakecard.log");
    if ((f = fopen(p, "a"))) { fprintf(f, "%s\n", s); fclose(f); }
    printf("%s\n", s);
    fflush(stdout);
}

/* VBoxGuest 6.x: VBGL_IOCTL_DRIVER_VERSION_INFO = CTL_CODE(FILE_DEVICE_UNKNOWN, 2048 + 0, METHOD_BUFFERED,
 * FILE_WRITE_ACCESS); a VBGLREQHDR (24 bytes) then the request/answer */
#define VBG_VERSION_INFO 0x0022A000u
typedef struct { DWORD cbIn, uVersion, uType; INT rc; DWORD cbOut, uReserved; } vbg_hdr;
typedef struct { vbg_hdr h; union { struct { DWORD req, min, r1, r2; } in; struct { DWORD ses, drv, rev, r1, r2; } out; } u; } vbg_ver;

static int use(HANDLE h, const char *mode, int i, char *note, int cap)
{
    DWORD got = 0;
    BOOL ok;
    if (!strcmp(mode, "vboxguest")) {
        vbg_ver v;
        memset(&v, 0, sizeof v);
        v.h.cbIn = sizeof(vbg_hdr) + 16;
        v.h.uVersion = 0x10001;
        v.h.cbOut = sizeof v;
        v.u.in.req = 0x00010000;
        v.u.in.min = 0x00010000;
        ok = DeviceIoControl(h, VBG_VERSION_INFO, &v, sizeof v, &v, sizeof v, &got, 0);
        snprintf(note, cap, "ioctl %d: %s, %lu bytes back, rc %d, driver version 0x%08lx", i, ok ? "ok" : "failed",
                 (unsigned long)got, v.h.rc, (unsigned long)v.u.out.drv);
        return ok;
    }
    if (!strcmp(mode, "disk")) {
        BYTE geo[24];                                           /* DISK_GEOMETRY: an answer with data */
        ok = DeviceIoControl(h, 0x00070000u /* IOCTL_DISK_GET_DRIVE_GEOMETRY */, 0, 0, geo, sizeof geo, &got, 0);
        snprintf(note, cap, "disk ioctl %d: %s, %lu bytes back, %lu cylinders", i, ok ? "ok" : "failed",
                 (unsigned long)got, ok ? (unsigned long)*(DWORD *)geo : 0ul);
        return ok;
    }
    if (!strcmp(mode, "beep")) {
        DWORD fd[2] = {0, 0};                                   /* frequency 0, duration 0: no sound */
        ok = DeviceIoControl(h, 0x00010000u /* IOCTL_BEEP_SET */, fd, sizeof fd, 0, 0, &got, 0);
        snprintf(note, cap, "beep ioctl %d: %s (error %lu)", i, ok ? "ok" : "failed", ok ? 0ul : (unsigned long)GetLastError());
        return ok;
    }
    {
        char buf[64];
        DWORD n = 0;
        sprintf(buf, "CARD-COMMAND %d", i);
        WriteFile(h, buf, (DWORD)strlen(buf), &n, 0);
        ReadFile(h, buf, sizeof buf, &got, 0);
        ok = DeviceIoControl(h, 0x00222004u, buf, 8, buf, sizeof buf, &got, 0);
        snprintf(note, cap, "nul %d: wrote %lu, ioctl %s", i, (unsigned long)n, ok ? "ok" : "failed");
        return 1;
    }
}

/* a window like an instrument program's: Tick does not listen to programs without one */
static DWORD WINAPI window_thread(LPVOID p)
{
    MSG m;
    (void)p;
    if (!CreateWindowA("STATIC", "Fake card program", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 320, 120, 0, 0, GetModuleHandleA(0), 0)) return 1;
    while (GetMessageA(&m, 0, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageA(&m); }
    return 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "nul";
    int secs = argc > 2 ? atoi(argv[2]) : 20, i, oks = 0;
    const char *path = !strcmp(mode, "vboxguest") ? "\\\\.\\VBoxGuest" : !strcmp(mode, "beep") ? "\\\\.\\Beep"
                     : !strcmp(mode, "disk") ? "\\\\.\\PhysicalDrive0" : "\\\\.\\NUL";
    DWORD acc = !strcmp(mode, "disk") ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE;   /* the disk: read-only */
    HANDLE h, h2 = INVALID_HANDLE_VALUE;
    DWORD t0 = GetTickCount();
    char note[200];
    CloseHandle(CreateThread(0, 0, window_thread, 0, 0, 0));
    h = CreateFileA(path, acc, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) {
        snprintf(note, sizeof note, "%s: cannot open %s (error %lu)", mode, path, (unsigned long)GetLastError());
        logline(note);
        return 1;
    }
    snprintf(note, sizeof note, "%s: opened %s, handle 0x%lx", mode, path, (unsigned long)(UINT_PTR)h);
    logline(note);
    for (i = 0; GetTickCount() - t0 < (DWORD)secs * 1000; i++) {
        if (h2 == INVALID_HANDLE_VALUE && GetTickCount() - t0 > (DWORD)secs * 1000 / 3) {
            h2 = CreateFileA(path, acc, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
            snprintf(note, sizeof note, "%s: second handle 0x%lx", mode, (unsigned long)(UINT_PTR)h2);
            logline(note);
        }
        oks += use(h, mode, i, note, sizeof note);
        if (i < 2) logline(note);
        if (h2 != INVALID_HANDLE_VALUE) use(h2, mode, 1000 + i, note, sizeof note);
        Sleep(500);
    }
    snprintf(note, sizeof note, "%s: done, %d calls, %d ok", mode, i, oks);
    logline(note);
    if (h2 != INVALID_HANDLE_VALUE) CloseHandle(h2);
    CloseHandle(h);
    return 0;
}
