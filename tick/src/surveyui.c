/* surveyui.c - the "Find out" button: runs the survey (survey.c) in a process of its own, writes the report to
 * TickSessions\<date-time-host>-survey.txt and shows it in a window.
 *
 * 32-bit Windows: Tick.exe /survey-worker TICKPID SECONDS.  64-bit Windows: TickHelper64.exe survey TICKPID
 * SECONDS, unpacked into TickSessions\tick\ (a 32-bit process cannot see 64-bit programs' modules).
 * Its own process, so a handle query that never comes back cannot hold up Tick (see survey.h).
 * Windows 95/98/ME: Find out only says it needs Windows 2000 or later. */
#include "tick.h"

#ifdef TICK_SCREEN_ONLY
int findout_start(const char *root) { (void)root; return 0; }
int findout_running(void) { return 0; }
const char *findout_status(void) { return ""; }
const char *findout_summary(void) { return ""; }
void findout_finished(HINSTANCE hi) { (void)hi; }
u32 findout_worker(void) { return 1; }
#else

#include "resource.h"
#include "survey.h"

static volatile LONG running;
static volatile LONG done_looks, total_looks;
static char root_dir[MAX_PATH], report_path[MAX_PATH], summary[400];
static char *report;                    /* the last report (heap), shown in the window */
static HWND w_report, w_edit;
static HFONT f_mono;

int findout_running(void) { return running; }
const char *findout_summary(void) { return running ? "" : summary; }

const char *findout_status(void)
{
    static char s[200];
    sbuf b;
    if (!running) return "";
    sb_init(&b, 200);
    sb_str(&b, "Find out: looking at what each program holds (read-only, nothing is loaded into programs)... ");
    if (total_looks) {
        sb_u32(&b, (u32)(done_looks > 0 ? (done_looks - 1) * 2 : 0));
        sb_str(&b, " of ");
        sb_u32(&b, (u32)((total_looks - 1) * 2));
        sb_str(&b, " s");
    }
    sb_str(&b, "\r\nUse the vendor program meanwhile (connect, start a measurement): short connections are caught too.");
    copy_str(s, b.p ? b.p : "", sizeof s);
    sb_free(&b);
    return s;
}

/* ---------------- the worker process ---------------- */

static u32 dec(const char **p)
{
    u32 v = 0;
    while (**p == ' ') (*p)++;
    while (**p >= '0' && **p <= '9') v = v * 10 + (u32)(*(*p)++ - '0');
    return v;
}

/* Tick.exe /survey-worker TICKPID SECONDS (called from TickMain before any window) */
u32 findout_worker(void)
{
    const char *p = GetCommandLineA();
    u32 pid, secs;
    /* past the program's name and "/survey-worker" */
    while (*p && !(p[0] == '/' && p[1] == 's')) p++;
    while (*p && *p != ' ') p++;
    pid = dec(&p);
    secs = dec(&p);
    return survey_worker_main(pid, secs ? secs : SURVEY_SECONDS);
}

typedef BOOL (WINAPI *CREATEPIPE)(PHANDLE, PHANDLE, LPSECURITY_ATTRIBUTES, DWORD);
typedef BOOL (WINAPI *PEEKPIPE)(HANDLE, LPVOID, DWORD, LPDWORD, LPDWORD, LPDWORD);
typedef BOOL (WINAPI *ISWOW64)(HANDLE, PBOOL);

static int is_wow64(void)
{
    ISWOW64 f = (ISWOW64)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "IsWow64Process");
    BOOL w = FALSE;
    char t[8];
    if (GetEnvironmentVariableA("TICK_TEST_SURVEY32", t, sizeof t)) return 0;    /* test only: the 32-bit worker */
    return f && f(GetCurrentProcess(), &w) && w;
}

/* run the worker; its output (progress lines, then the report) into out; 0 if it could not run */
static int run_worker(sbuf *out, char *err, u32 errcap)
{
    HMODULE k = GetModuleHandleA("kernel32.dll");
    CREATEPIPE cp = (CREATEPIPE)(void *)GetProcAddress(k, "CreatePipe");
    PEEKPIPE peek = (PEEKPIPE)(void *)GetProcAddress(k, "PeekNamedPipe");
    char exe[MAX_PATH], dir[MAX_PATH], line[64];
    HANDLE rd = 0, wr = 0, me = GetCurrentProcess();
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD deadline, code = 99;
    sbuf cmd;
    int ok, in_report = 0;
    u32 ln = 0;
    err[0] = 0;
    if (!cp || !peek) { copy_str(err, "This Windows cannot run Find out (no pipes).", errcap); return 0; }
    if (is_wow64()) {
        copy_str(dir, root_dir, sizeof dir);
        cat_str(dir, "tick\\", sizeof dir);
        CreateDirectoryA(dir, 0);
        if (!listener_extract_to(IDR_HELPER64, "TickHelper64.exe", dir, exe)) {
            copy_str(err, "Tick could not write TickHelper64.exe (which does Find out on 64-bit Windows) into ", errcap);
            cat_str(err, dir, errcap);
            return 0;
        }
    } else if (!GetModuleFileNameA(0, exe, sizeof exe)) return 0;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = 0;
    sa.bInheritHandle = TRUE;
    if (!cp(&rd, &wr, &sa, 0)) { copy_str(err, "Find out: no pipe.", errcap); return 0; }
    DuplicateHandle(me, rd, me, &rd, 0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);    /* not inherited */
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = 0;
    si.hStdOutput = wr;
    si.hStdError = wr;
    sb_init(&cmd, 400);
    sb_putc(&cmd, '"'); sb_str(&cmd, exe);
    sb_str(&cmd, is_wow64() ? "\" survey " : "\" /survey-worker ");
    sb_u32(&cmd, GetCurrentProcessId()); sb_putc(&cmd, ' '); sb_u32(&cmd, SURVEY_SECONDS);
    ok = cmd.p && CreateProcessA(0, cmd.p, 0, 0, TRUE, 0x08000000 /* CREATE_NO_WINDOW */, 0, 0, &si, &pi);
    if (!ok) {
        sbuf e;
        sb_init(&e, 200);
        sb_str(&e, "Windows did not start the Find out worker (error ");
        sb_u32(&e, GetLastError());
        sb_str(&e, GetLastError() == 225 ? ": a virus scanner blocked it)." : ").");
        copy_str(err, e.p ? e.p : "", errcap);
        sb_free(&e);
    }
    sb_free(&cmd);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return 0; }
    CloseHandle(pi.hThread);
    deadline = GetTickCount() + SURVEY_SECONDS * 1000 + 120000;
    for (;;) {
        DWORD avail = 0, r = 0;
        char buf[1024];
        if (!peek(rd, 0, 0, 0, &avail, 0)) break;              /* the worker has ended and all is read */
        if (!avail) {
            if ((long)(GetTickCount() - deadline) > 0) { TerminateProcess(pi.hProcess, 1); break; }
            Sleep(50);
            continue;
        }
        if (avail > sizeof buf) avail = sizeof buf;
        if (!ReadFile(rd, buf, avail, &r, 0) || !r) break;
        if (in_report) { sb_mem(out, buf, r); continue; }
        {
            DWORD i;
            for (i = 0; i < r; i++) {
                if (in_report) { sb_mem(out, buf + i, r - i); break; }
                if (buf[i] != '\n') { if (ln + 1 < sizeof line) line[ln++] = buf[i]; continue; }
                line[ln] = 0;
                ln = 0;
                if (!lstrcmpA(line, "report")) in_report = 1;
                else if (!memcmp(line, "progress ", 9)) {
                    const char *q = line + 9;
                    InterlockedExchange(&done_looks, (LONG)dec(&q));
                    InterlockedExchange(&total_looks, (LONG)dec(&q));
                    if (g_hwnd) PostMessageA(g_hwnd, WM_TICK_SURVEY, 0, 0);
                }
            }
        }
    }
    WaitForSingleObject(pi.hProcess, 3000);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    if (!in_report) {
        sbuf e;
        sb_init(&e, 200);
        sb_str(&e, "The Find out worker ended without a report (exit code ");
        sb_u32(&e, code);
        sb_str(&e, ").");
        copy_str(err, e.p ? e.p : "", errcap);
        sb_free(&e);
        return 0;
    }
    return 1;
}

/* the report's first recommendation line, for the main window */
static void take_summary(const char *r)
{
    const char *p = r;
    u32 n = 0;
    summary[0] = 0;
    for (; *p; p++)
        if (!memcmp(p, "RECOMMENDATION\r\n", 16)) { p += 16; break; }
    if (!*p) return;
    copy_str(summary, "Find out: ", sizeof summary);
    n = (u32)lstrlenA(summary);
    while (*p && *p != '\r' && n + 1 < sizeof summary) summary[n++] = *p++;
    summary[n] = 0;
}

static DWORD WINAPI findout_thread(LPVOID arg)
{
    sbuf out;
    char err[300];
    SYSTEMTIME st;
    char host[64];
    DWORD hl = sizeof host;
    int i;
    (void)arg;
    sb_init(&out, 65536);
    if (g_win9x) {
        sb_str(&out, TICK_NAME " - Find out\r\n\r\nFind out needs Windows 2000 or later: Windows 95, 98 and ME do not "
                     "tell which program holds which port. Use Settings... > Start a program... instead.\r\n");
    } else if (!run_worker(&out, err, sizeof err)) {
        sb_reset(&out);
        sb_str(&out, TICK_NAME " - Find out\r\n\r\n");
        sb_str(&out, err[0] ? err : "Find out did not work.");
        sb_str(&out, "\r\n");
    }
    /* <root>\<date-time-host>-survey.txt, named like the session folders */
    GetLocalTime(&st);
    if (!GetComputerNameA(host, &hl)) host[0] = 0;
    {
        sbuf n;
        sb_init(&n, 300);
        sb_str(&n, root_dir);
        sb_u32w(&n, st.wYear, 4); sb_u32w(&n, st.wMonth, 2); sb_u32w(&n, st.wDay, 2); sb_putc(&n, '-');
        sb_u32w(&n, st.wHour, 2); sb_u32w(&n, st.wMinute, 2); sb_u32w(&n, st.wSecond, 2);
        if (host[0]) {
            sb_putc(&n, '-');
            for (i = 0; host[i] && i < 24; i++) {
                char c = host[i];
                if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) c = '_';
                sb_putc(&n, c);
            }
        }
        sb_str(&n, "-survey.txt");
        copy_str(report_path, n.p ? n.p : "", sizeof report_path);
        sb_free(&n);
    }
    {
        HANDLE f = CreateFileA(report_path, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
        DWORD w = 0;
        if (f == INVALID_HANDLE_VALUE || !out.p || !WriteFile(f, out.p, out.len, &w, 0) || w != out.len) report_path[0] = 0;
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    rt_free(report);
    report = out.p;                     /* kept for the window */
    take_summary(report ? report : "");
    InterlockedExchange(&running, 0);
    if (g_hwnd) PostMessageA(g_hwnd, WM_TICK_SURVEY, 1, 0);
    return 0;
}

int findout_start(const char *root)
{
    HANDLE th;
    DWORD id;
    if (running) return 1;
    copy_str(root_dir, root, sizeof root_dir);
    done_looks = total_looks = 0;
    summary[0] = 0;
    InterlockedExchange(&running, 1);
    th = CreateThread(0, 0, findout_thread, 0, 0, &id);
    if (!th) { InterlockedExchange(&running, 0); return 0; }
    CloseHandle(th);
    return 1;
}

/* ---------------- the report window ---------------- */

static LRESULT CALLBACK report_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_SIZE:
        if (w_edit) SetWindowPos(w_edit, 0, 0, 0, LOWORD(l), HIWORD(l), SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    case WM_SETFOCUS:
        if (w_edit) SetFocus(w_edit);
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        w_report = w_edit = 0;
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

void findout_finished(HINSTANCE hi)
{
    sbuf t;
    RECT wa;
    if (!report) return;
    if (!w_report) {
        static int registered;
        if (!registered) {
            WNDCLASSA wc;
            memset(&wc, 0, sizeof wc);
            wc.lpfnWndProc = report_proc;
            wc.hInstance = hi;
            wc.hIcon = LoadIconA(hi, MAKEINTRESOURCEA(IDI_TICK));
            wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
            wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
            wc.lpszClassName = "TickSurvey";
            registered = RegisterClassA(&wc) != 0;
        }
        if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0)) { wa.left = wa.top = 0; wa.right = 800; wa.bottom = 600; }
        {
            int ww = wa.right - wa.left - 40, wh = wa.bottom - wa.top - 40;
            if (ww > 900) ww = 900;
            if (wh > 640) wh = 640;
            /* owned by Tick's window, so it stays above it (Tick is usually on top) */
            w_report = CreateWindowExA(0, "TickSurvey", "Tick - Find out", WS_OVERLAPPEDWINDOW,
                                       wa.left + 20, wa.top + 20, ww, wh, g_hwnd, 0, hi, 0);
        }
        if (!w_report) return;
        w_edit = CreateWindowExA(0, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                                 ES_READONLY | ES_AUTOVSCROLL, 0, 0, 10, 10, w_report, 0, hi, 0);     /* long lines wrap */
        if (!f_mono) f_mono = CreateFontA(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                          CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, "Courier New");
        SendMessageA(w_edit, WM_SETFONT, (WPARAM)f_mono, 0);
        SendMessageA(w_edit, EM_LIMITTEXT, 0, 0);
        {
            RECT rc;
            GetClientRect(w_report, &rc);
            SetWindowPos(w_edit, 0, 0, 0, rc.right, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    SetWindowTextA(w_edit, report);
    sb_init(&t, 400);
    sb_str(&t, "Tick - Find out");
    if (report_path[0]) { sb_str(&t, " - saved as "); sb_str(&t, report_path); }
    else sb_str(&t, " - could not be saved");
    if (t.p) SetWindowTextA(w_report, t.p);
    sb_free(&t);
    ShowWindow(w_report, SW_SHOWNORMAL);
    SetForegroundWindow(w_report);
}
#endif
