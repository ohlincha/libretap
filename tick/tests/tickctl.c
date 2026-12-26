/* tickctl.exe - test helper: drives a running Tick like an operator would.
 *   tickctl start|stop|mark [note]|sync|close|removeusb|find serial,usb,net,card|findout
 * "close" also answers Tick's "Stop recording and close Tick?" with Yes.
 * No C runtime (like Tick), so it runs on Windows 95/98/2000/XP SP1 as well; a test tool, not shipped. */
#include <windows.h>
#include <stdarg.h>

/* the few C functions used, on Win32 alone */
static void ctl_printf(const char *fmt, ...)
{
    char buf[1100];
    DWORD n;
    va_list ap;
    va_start(ap, fmt);
    n = (DWORD)wvsprintfA(buf, fmt, ap);
    va_end(ap);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buf, n, &n, 0);
}
#define printf ctl_printf
#define strcmp lstrcmpA
static char *ctl_strstr(const char *h, const char *n)
{
    int k;
    for (; *h; h++) {
        for (k = 0; n[k] && h[k] == n[k]; k++) {}
        if (!n[k]) return (char *)h;
    }
    return 0;
}
#define strstr ctl_strstr

#define IDC_START 101
#define IDC_MARK  102
#define IDC_SYNC  103
#define IDC_NOTE  104
#define IDC_PROG  108
#define IDC_ADV   109
#define IDC_FSER  110           /* Serial / USB / Network boxes (Tick 0.7) */
#define IDC_STARTPROG 1015      /* Settings: "Start a program..." */
#define IDC_PLIST 1020
#define IDC_PPICK 1022

static HWND wait_dialog(const char *title)
{
    int i;
    for (i = 0; i < 100; i++) {
        HWND d = FindWindowA("#32770", title);
        if (d) return d;
        Sleep(100);
    }
    return 0;
}

static int width_arg(const char *s)
{
    int v = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v;
}

static int ctl_main(int argc, char **argv)
{
    HWND w = FindWindowA("TickRecorder", NULL);
    if (argc < 2) { printf("usage: tickctl start|stop|mark [note]|sync|close\n"); return 2; }
    if (!w) { printf("Tick window not found\n"); return 1; }
    if (!strcmp(argv[1], "start") || !strcmp(argv[1], "stop")) {
        char t[32];
        GetWindowTextA(GetDlgItem(w, IDC_START), t, sizeof t);    /* "Record" (Tick 0.7) or "Start", then "Stop" */
        if ((!strcmp(argv[1], "start")) == (strcmp(t, "Stop") != 0))
            SendMessageA(w, WM_COMMAND, MAKEWPARAM(IDC_START, BN_CLICKED), (LPARAM)GetDlgItem(w, IDC_START));
    } else if (!strcmp(argv[1], "mark")) {
        if (argc > 2) SetWindowTextA(GetDlgItem(w, IDC_NOTE), argv[2]);
        SendMessageA(w, WM_COMMAND, MAKEWPARAM(IDC_MARK, BN_CLICKED), (LPARAM)GetDlgItem(w, IDC_MARK));
    } else if (!strcmp(argv[1], "enter")) {   /* type a note and press Enter in the note field */
        HWND e = GetDlgItem(w, IDC_NOTE);
        if (argc > 2) SetWindowTextA(e, argv[2]);
        SendMessageA(e, WM_KEYDOWN, VK_RETURN, 0);
        SendMessageA(e, WM_CHAR, '\r', 0);
    } else if (!strcmp(argv[1], "programs")) {   /* open Start a program, list it; with TEXT: choose that entry */
        HWND d, lb;
        int i, k, pick = -1;
        if (GetDlgItem(w, IDC_PROG))            /* Tick 0.6: a button in the main window */
            PostMessageA(w, WM_COMMAND, MAKEWPARAM(IDC_PROG, BN_CLICKED), (LPARAM)GetDlgItem(w, IDC_PROG));
        else {                                  /* Tick 0.7: Settings, "Start a program..." */
            PostMessageA(w, WM_COMMAND, MAKEWPARAM(IDC_ADV, BN_CLICKED), (LPARAM)GetDlgItem(w, IDC_ADV));
            if (!(d = wait_dialog("Tick - Settings"))) { printf("no Settings dialog\n"); return 1; }
            PostMessageA(d, WM_COMMAND, MAKEWPARAM(IDC_STARTPROG, BN_CLICKED), (LPARAM)GetDlgItem(d, IDC_STARTPROG));
        }
        if (!(d = wait_dialog("Start a program"))) { printf("no Start a program dialog\n"); return 1; }
        lb = GetDlgItem(d, IDC_PLIST);
        k = (int)SendMessageA(lb, LB_GETCOUNT, 0, 0);
        for (i = 0; i < k; i++) {
            char t[400];
            WCHAR wt[400];
            wt[0] = 0;
            SendMessageW(lb, LB_GETTEXT, i, (LPARAM)wt);   /* the wide form survives Wine's cross-process copy */
            WideCharToMultiByte(CP_ACP, 0, wt, -1, t, sizeof t, 0, 0);
            printf("  [%d] %s\n", i, t);
            if (argc > 2 && pick < 0 && strstr(t, argv[2])) pick = i;
        }
        if (argc > 2 && !strcmp(argv[2], "--pick")) {
            PostMessageA(d, WM_COMMAND, MAKEWPARAM(IDC_PPICK, BN_CLICKED), 0);
            printf("Pick window pressed\n");
        } else if (pick >= 0) {
            char det[600];
            SendMessageA(lb, LB_SETCURSEL, pick, 0);
            SendMessageA(d, WM_COMMAND, MAKEWPARAM(IDC_PLIST, LBN_SELCHANGE), (LPARAM)lb);
            GetDlgItemTextA(d, 1021, det, sizeof det);
            printf("chosen [%d], details: %s\n", pick, det);
            PostMessageA(d, WM_COMMAND, IDOK, 0);
        } else PostMessageA(d, WM_COMMAND, IDCANCEL, 0);
    } else if (!strcmp(argv[1], "removeusb")) {  /* Settings, "Remove the USB driver" */
        HWND d;
        PostMessageA(w, WM_COMMAND, MAKEWPARAM(IDC_ADV, BN_CLICKED), (LPARAM)GetDlgItem(w, IDC_ADV));
        if (!(d = wait_dialog("Tick - Settings"))) { printf("no Settings dialog\n"); return 1; }
        PostMessageA(d, WM_COMMAND, 1032, (LPARAM)GetDlgItem(d, 1032));
    } else if (!strcmp(argv[1], "answer")) {      /* answer Tick's next question: yes|no|ok|cancel */
        HWND d = wait_dialog("Tick");
        char text[1000] = "";
        if (!d) { printf("no question\n"); return 1; }
        {   /* the message box text is its static control 0xFFFF */
            HWND s = GetDlgItem(d, 0xFFFF);
            if (s) GetWindowTextA(s, text, sizeof text);
        }
        printf("question: %s\n", text);
        PostMessageA(d, WM_COMMAND, !strcmp(argv[2], "yes") ? IDYES : !strcmp(argv[2], "no") ? IDNO :
                                    !strcmp(argv[2], "ok") ? IDOK : IDCANCEL, 0);
    } else if (!strcmp(argv[1], "usb")) {   /* the USB list: print it, choose the entry with TEXT, press Record */
        HWND d = 0, l;
        char t[300];
        int i, n;
        for (i = 0; i < 100 && !(d = FindWindowA(0, "Tick - USB")); i++) Sleep(100);
        if (!d) { printf("no USB list\n"); return 1; }
        Sleep(300);
        l = GetDlgItem(d, 1030);
        n = (int)SendMessageA(l, LB_GETCOUNT, 0, 0);
        for (i = 0; i < n; i++) {
            WCHAR w[300] = {0};
            SendMessageW(l, LB_GETTEXT, (WPARAM)i, (LPARAM)w);
            WideCharToMultiByte(CP_ACP, 0, w, -1, t, sizeof t, 0, 0);
            printf("%s\n", t);
            if (argc > 2 && strstr(t, argv[2])) {
                SendMessageA(l, LB_SETCURSEL, (WPARAM)i, 0);
                SendMessageA(d, WM_COMMAND, MAKEWPARAM(1030, LBN_SELCHANGE), (LPARAM)l);
                PostMessageA(d, WM_COMMAND, IDOK, 0);
                return 0;
            }
        }
        PostMessageA(d, WM_COMMAND, IDCANCEL, 0);
    } else if (!strcmp(argv[1], "activate")) {    /* bring a window to the front (by title) */
        HWND t = FindWindowA(0, argv[2]);
        if (!t) { printf("window %s not found\n", argv[2]); return 1; }
        SetForegroundWindow(t);
        printf("activated %s\n", argv[2]);
    } else if (!strcmp(argv[1], "status")) {
        char t[400];
        int id;
        for (id = 105; id <= 107; id++) { GetWindowTextA(GetDlgItem(w, id), t, sizeof t); printf("  %s\n", t); }
    } else if (!strcmp(argv[1], "find")) {  /* tick the Serial / USB / Network / Interface card boxes: find serial,usb,net,card */
        static const char *names[4] = {"serial", "usb", "net", "card"};
        int i;
        for (i = 0; i < 4; i++) {
            HWND c = GetDlgItem(w, IDC_FSER + i);
            int want = argc > 2 && strstr(argv[2], names[i]) != 0;
            if (!c && i == 3 && !want) continue;   /* Tick 0.7: no Interface card box */
            if (!c) { printf("no %s box\n", names[i]); return 1; }
            if ((SendMessageA(c, BM_GETCHECK, 0, 0) == BST_CHECKED) != want) {
                SendMessageA(c, BM_SETCHECK, want ? BST_CHECKED : BST_UNCHECKED, 0);
                SendMessageA(w, WM_COMMAND, MAKEWPARAM(IDC_FSER + i, BN_CLICKED), (LPARAM)c);
            }
            printf("  %s %s\n", names[i], want ? "on" : "off");
        }
    } else if (!strcmp(argv[1], "findout")) {   /* press Find out (Tick 0.8.1), wait for its report window */
        int i;
        HWND b = GetDlgItem(w, 114), r = 0;
        char t[600];
        if (!b) { printf("no Find out button\n"); return 1; }
        PostMessageA(w, WM_COMMAND, MAKEWPARAM(114, BN_CLICKED), (LPARAM)b);
        for (i = 0; i < 1200 && !(r = FindWindowA("TickSurvey", NULL)); i++) Sleep(100);
        if (!r) { printf("no Find out report window\n"); return 1; }
        GetWindowTextA(r, t, sizeof t);
        printf("report window: %s\n", t);
    } else if (!strcmp(argv[1], "width") && argc > 2) {   /* resize Tick's window to WIDTH px (it widens only) */
        RECT r;
        GetWindowRect(w, &r);
        SetWindowPos(w, 0, 0, 0, width_arg(argv[2]), r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
        GetWindowRect(w, &r);
        printf("%ld x %ld\n", r.right - r.left, r.bottom - r.top);
    } else if (!strcmp(argv[1], "sync")) {
        SendMessageA(w, WM_COMMAND, MAKEWPARAM(IDC_SYNC, BN_CLICKED), (LPARAM)GetDlgItem(w, IDC_SYNC));
    } else if (!strcmp(argv[1], "front")) {       /* Tick's own window is the active one, as after a click on it */
        SetForegroundWindow(w);
    } else if (!strcmp(argv[1], "close")) {
        int i;
        PostMessageA(w, WM_CLOSE, 0, 0);
        for (i = 0; i < 50; i++) {
            HWND d;
            Sleep(100);
            d = FindWindowA("#32770", "Tick");
            if (d) {
                PostMessageA(d, WM_COMMAND, IDYES, 0);
                printf("answered Yes to: Tick question\n");
            }
            if (!IsWindow(w)) break;
        }
        printf(IsWindow(w) ? "Tick still open\n" : "Tick closed\n");
    } else {
        printf("unknown command\n");
        return 2;
    }
    return 0;
}

/* entry point: split the command line (double quotes group words), run, exit */
void __stdcall CtlMain(void)
{
    static char line[2048];
    char *argv[16], *p = line;
    int argc = 0;
    lstrcpynA(line, GetCommandLineA(), sizeof line);
    while (*p && argc < 15) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '"') {
            argv[argc++] = ++p;
            while (*p && *p != '"') p++;
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
        }
        if (*p) *p++ = 0;
    }
    argv[argc] = 0;
    ExitProcess((UINT)ctl_main(argc, argv));
}
