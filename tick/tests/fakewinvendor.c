/* fakewinvendor.exe - a stand-in vendor program WITH a window ("Fake VendorSoft"), for testing
 * Tick's program list, restart and Pick window.  Logs its command line and working folder to
 * vendor-start.log next to itself, then every second asks the instrument on its COM port.
 *   fakewinvendor [COM1] [dotnet|plain] [COM2]
 * With a second port (like a program that drives two instruments) it also asks
 * "STATUS? <n>" on that one, plain synchronous I/O.
 * "dotnet" behaves like a .NET SerialPort: the serial functions are looked up with GetProcAddress
 * once at start (so later import-table patching cannot see them), the port is opened overlapped
 * and bound to an I/O completion port, and every read and write completes through
 * GetQueuedCompletionStatus.
 * Closes on WM_CLOSE like any program.  Test tool only, not shipped. */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static HANDLE port = INVALID_HANDLE_VALUE, port2 = INVALID_HANDLE_VALUE, iocp;
static int n, dotnet;
typedef BOOL (WINAPI *RW)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *GQCS)(HANDLE, LPDWORD, PULONG_PTR, LPOVERLAPPED *, DWORD);
static RW pRead, pWrite;
static GQCS pGqcs;

/* one overlapped transfer, finished through the completion port */
static DWORD io_iocp(int write, void *buf, DWORD len)
{
    OVERLAPPED ov, *got = 0;
    DWORD k = 0;
    ULONG_PTR key = 0;
    memset(&ov, 0, sizeof ov);
    if (!(write ? pWrite(port, buf, len, 0, &ov) : pRead(port, buf, len, 0, &ov)) && GetLastError() != ERROR_IO_PENDING)
        return 0;
    if (!pGqcs(iocp, &k, &key, &got, 2000)) return 0;
    return k;
}

static LRESULT CALLBACK wp(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_TIMER && port != INVALID_HANDLE_VALUE) {
        char q[32], a[64];
        DWORD k = 0;
        sprintf(q, "*IDN? %d\r", n++);
        if (port2 != INVALID_HANDLE_VALUE) {
            char q2[32], a2[64];
            sprintf(q2, "STATUS? %d\r", n);
            WriteFile(port2, q2, (DWORD)strlen(q2), &k, 0);
            ReadFile(port2, a2, sizeof a2 - 1, &k, 0);
        }
        if (dotnet) {
            io_iocp(1, q, (DWORD)strlen(q));
            io_iocp(0, a, sizeof a - 1);
            return 0;
        }
        WriteFile(port, q, (DWORD)strlen(q), &k, 0);
        ReadFile(port, a, sizeof a - 1, &k, 0);
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE p, LPSTR cmd, int show)
{
    char me[MAX_PATH], log[MAX_PATH], cwd[MAX_PATH], com[64] = "COM1", mode[64] = "", com2[64] = "";
    FILE *f;
    WNDCLASSA wc;
    MSG msg;
    char *s;
    (void)p;
    GetModuleFileNameA(0, me, MAX_PATH);
    strcpy(log, me);
    s = strrchr(log, '\\');
    strcpy(s ? s + 1 : log, "vendor-start.log");
    GetCurrentDirectoryA(MAX_PATH, cwd);
    f = fopen(log, "a");
    if (f) { fprintf(f, "cmdline=[%s] cwd=[%s]\n", GetCommandLineA(), cwd); fclose(f); }
    if (cmd && *cmd) { sscanf(cmd, "%60s %60s %60s", com, mode, com2); }
    dotnet = cmd && strstr(cmd, "dotnet") != 0;
    {
        HMODULE k = GetModuleHandleA("kernel32.dll");
        pRead = (RW)(void *)GetProcAddress(k, "ReadFile");
        pWrite = (RW)(void *)GetProcAddress(k, "WriteFile");
        pGqcs = (GQCS)(void *)GetProcAddress(k, "GetQueuedCompletionStatus");
    }
    {
        char dev[80];
        DCB d;
        COMMTIMEOUTS t = {50, 0, 300, 0, 300};
        sprintf(dev, "\\\\.\\%s", com);
        port = CreateFileA(dev, GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, dotnet ? FILE_FLAG_OVERLAPPED : 0, 0);
        if (dotnet && port != INVALID_HANDLE_VALUE) iocp = CreateIoCompletionPort(port, 0, 1, 0);
        if (port != INVALID_HANDLE_VALUE) {
            memset(&d, 0, sizeof d);
            d.DCBlength = sizeof d;
            GetCommState(port, &d);
            d.BaudRate = 9600; d.ByteSize = 8; d.Parity = NOPARITY; d.StopBits = ONESTOPBIT; d.fBinary = 1;
            SetCommState(port, &d);
            SetCommTimeouts(port, &t);
        }
        if (com2[0]) {
            sprintf(dev, "\\\\.\\%s", com2);
            port2 = CreateFileA(dev, GENERIC_READ | GENERIC_WRITE, 0, 0, OPEN_EXISTING, 0, 0);
            if (port2 != INVALID_HANDLE_VALUE) {
                memset(&d, 0, sizeof d);
                d.DCBlength = sizeof d;
                GetCommState(port2, &d);
                d.BaudRate = 19200; d.ByteSize = 8; d.Parity = NOPARITY; d.StopBits = ONESTOPBIT; d.fBinary = 1;
                SetCommState(port2, &d);
                SetCommTimeouts(port2, &t);
            }
        }
    }
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wp;
    wc.hInstance = hi;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "FakeVendorSoft";
    RegisterClassA(&wc);
    CreateWindowExA(0, "FakeVendorSoft", "Fake VendorSoft", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 360, 200, 0, 0, hi, 0);
    SetTimer(FindWindowA("FakeVendorSoft", 0), 1, 1000, 0);
    while (GetMessageA(&msg, 0, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    if (port != INVALID_HANDLE_VALUE) CloseHandle(port);
    if (port2 != INVALID_HANDLE_VALUE) CloseHandle(port2);
    (void)show;
    return 0;
}
