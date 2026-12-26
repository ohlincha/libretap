/* tick.c - Tick's window: big clock, Serial/USB/Network boxes, Record/Stop, Mark (+ note), Sync, status.
 *
 * Tick runs on the instrument's own (old) PC next to the vendor program and
 * records the screen, and finds and listens to the program that uses the
 * serial port / USB device / network (finder.c), into a session folder for
 * LibreTap.  The operator only ticks Serial / USB / Network and presses Record.  No installation, no
 * registry, nothing written outside the session folder (and Tick.ini when
 * the operator saves options). */
#include "tick.h"
#include "conn.h"
#include "resource.h"
#include "syslib.h"
#include "usbcap.h"
#ifndef TICK_SCREEN_ONLY
#include "finder.h"
#endif
#include <commdlg.h>
#include <shellapi.h>

#define IDC_START  101
#define IDC_MARK   102
#define IDC_SYNC   103
#define IDC_NOTE   104
#define IDC_STAT1  105
#define IDC_STAT2  106
#define IDC_STAT3  107
#define IDC_PROG   108
#define IDC_ADV    109
#define IDC_FSER   110          /* what to record: serial / USB / network / interface card */
#define IDC_FUSB   111
#define IDC_FNET   112
#define IDC_FCARD  113
#define IDC_FINDOUT 114         /* "Find out": which port does the vendor program use? (survey.c) */

tick_cfg g_cfg;
HWND g_hwnd;
char g_exe_dir[MAX_PATH];
int g_win9x;
DWORD g_winver;

static HINSTANCE hinst;
static HWND h_start, h_mark, h_sync, h_note, h_stat1, h_stat2, h_stat3, h_fser, h_fusb, h_fnet, h_fcard, h_findout;
static HFONT f_clock, f_small, f_button, f_text;
#ifndef TICK_SCREEN_ONLY
static HFONT f_bold;
#endif
static int S100 = 100;                  /* DPI scale in percent */
static char clock_text[32], last_msg[160];
static DWORD rec_start_tick, flash_until, msg_until;
static int flash_n;
static WNDPROC note_proc;
static DWORD pick_until;                /* "click the program's window" pending until */
static int pick_for_program;            /* 1: the picked program is to be listened to */
static char ini_path[MAX_PATH];

#define SC(v) ((v) * S100 / 100)
#ifdef TICK_SCREEN_ONLY
#define MIN_W 400
#define STAT3_H 60               /* 4 lines */
#define KINDS_H 0
#define PORTS_H 0
#else
#define MIN_W 540
#define STAT3_H 46               /* 3 lines */
#define KINDS_H 24
#define PORTS_H 154             /* the live view: two lines of text, a header, six connections; never scrolled */
#endif
static int g_w = MIN_W;                 /* client width in unscaled pixels; the window widens, never narrows below this */
#define PORTS_Y (230 + STAT3_H + KINDS_H) /* below the status lines */
#define CLIENT_H (264 + STAT3_H + KINDS_H + PORTS_H)

static void update_status_later(void);

/* ---------------- settings ---------------- */

/* a program found by Tick: the listener records what the main window's boxes say (none ticked:
 * everything); a program the operator started or picked: everything (tick_start_recording) */
static void cfg_sync_kinds(void)
{
    int any = g_cfg.find_serial || g_cfg.find_usb || g_cfg.find_net || g_cfg.find_card;
    g_cfg.rec_serial = !any || g_cfg.find_serial;
    g_cfg.rec_usb = !any || g_cfg.find_usb;
    g_cfg.rec_net = !any || g_cfg.find_net;
    g_cfg.rec_card = !any || g_cfg.find_card;
}

void cfg_load(void)
{
    copy_str(ini_path, g_exe_dir, MAX_PATH);
    lstrcatA(ini_path, "Tick.ini");
    g_cfg.interval_ms = GetPrivateProfileIntA("tick", "interval_ms", 500, ini_path);
    g_cfg.full_every = GetPrivateProfileIntA("tick", "full_every", 60, ini_path);
    g_cfg.tile = GetPrivateProfileIntA("tick", "tile", 32, ini_path);
    g_cfg.cursor = GetPrivateProfileIntA("tick", "cursor", 1, ini_path) != 0;
    g_cfg.titles = GetPrivateProfileIntA("tick", "window_titles", 1, ini_path) != 0;
    g_cfg.mask_self = GetPrivateProfileIntA("tick", "hide_tick_window", 1, ini_path) != 0;
    g_cfg.topmost = GetPrivateProfileIntA("tick", "on_top", 1, ini_path) != 0;
    g_cfg.copy_settings = GetPrivateProfileIntA("tick", "copy_settings", 1, ini_path) != 0;
    g_cfg.program_only = GetPrivateProfileIntA("tick", "program_windows_only", 0, ini_path) != 0;
    g_cfg.find_serial = GetPrivateProfileIntA("tick", "find_serial", 1, ini_path) != 0;
    g_cfg.find_usb = GetPrivateProfileIntA("tick", "find_usb", 0, ini_path) != 0;
    g_cfg.find_net = GetPrivateProfileIntA("tick", "find_net", 0, ini_path) != 0;
    g_cfg.find_card = GetPrivateProfileIntA("tick", "find_card", 0, ini_path) != 0;
    cfg_sync_kinds();
    if (g_cfg.interval_ms < 100) g_cfg.interval_ms = 100;
    if (g_cfg.interval_ms > 600000) g_cfg.interval_ms = 600000;
    if (g_cfg.full_every < 1) g_cfg.full_every = 1;
    if (g_cfg.full_every > 100000) g_cfg.full_every = 100000;
    if (g_cfg.tile < 8) g_cfg.tile = 8;
    if (g_cfg.tile > 256) g_cfg.tile = 256;
}

static BOOL put_int(const char *key, u32 v)
{
    sbuf b;
    BOOL ok;
    sb_init(&b, 16);
    sb_u32(&b, v);
    ok = WritePrivateProfileStringA("tick", key, b.p, ini_path);
    sb_free(&b);
    return ok;
}

int cfg_save(void)
{
    BOOL ok = put_int("interval_ms", g_cfg.interval_ms);
    ok = ok && put_int("full_every", g_cfg.full_every);
    ok = ok && put_int("cursor", (u32)g_cfg.cursor);
    ok = ok && put_int("window_titles", (u32)g_cfg.titles);
    ok = ok && put_int("hide_tick_window", (u32)g_cfg.mask_self);
    ok = ok && put_int("on_top", (u32)g_cfg.topmost);
    ok = ok && put_int("copy_settings", (u32)g_cfg.copy_settings);
    ok = ok && put_int("program_windows_only", (u32)g_cfg.program_only);
    ok = ok && put_int("find_serial", (u32)g_cfg.find_serial);
    ok = ok && put_int("find_usb", (u32)g_cfg.find_usb);
    ok = ok && put_int("find_net", (u32)g_cfg.find_net);
    ok = ok && put_int("find_card", (u32)g_cfg.find_card);
    return ok != 0;
}

/* ---------------- window ---------------- */

static void show_msg(const char *m)
{
    copy_str(last_msg, m, sizeof last_msg);
    msg_until = GetTickCount() + 8000;
}

void tick_show_msg(const char *m) { show_msg(m); update_status_later(); }

static void update_status(void);
static void update_status_later(void) { if (g_hwnd) PostMessageA(g_hwnd, WM_TICK_LISTENER, 0, 0); }

/* the third status field (two lines): what the finder and the listener are doing */
static void status_line3(sbuf *b, int rec)
{
#ifdef TICK_SCREEN_ONLY
    (void)rec;
    sb_str(b, "TickEyes records the screen only.");
#else
    const char *fs = finder_status();
    char h1[2], h2[2];
    if (findout_running()) sb_str(b, findout_status());
    else if (usb_recording()) sb_str(b, usb_status());
    else if (!rec && g_cfg.find_usb)
        sb_str(b, usb_possible() ? "Press Record, then choose the device. USB is recorded alone.\r\n"
                                 "Instrument on a COM port, also through a USB adapter: choose Serial." : "USB needs Windows 7 or later.");
    else if (rec && listener_failed(h1, sizeof h1, h2, sizeof h2)) sb_str(b, listener_status());
    else if (listener_running()) {                  /* what is recorded: the live view below */
        if (fs[0]) sb_str(b, fs);
        else { sb_str(b, "Listening to "); sb_str(b, listener_program()); sb_putc(b, '.'); }
        if (!session_active()) sb_str(b, "\r\nPaused, not recording: press Record.");
    }
    else if (fs[0]) {
        sb_str(b, fs);
        if (listener_program()[0]) { sb_str(b, "\r\n"); sb_str(b, listener_status()); }   /* "X has ended." */
    } else if (rec && listener_program()[0]) sb_str(b, listener_status());
    else if (rec) sb_str(b, "Recording the screen only (Serial, USB, Network, Interface card not ticked).");
    else if (listener_program()[0]) sb_str(b, listener_status());
    else if (findout_summary()[0]) sb_str(b, findout_summary());
    else if (g_win9x && (g_cfg.find_serial || g_cfg.find_usb || g_cfg.find_card))
        sb_str(b, "Windows 95/98: Tick cannot find the program itself. Start it from Settings, "
                  "\"Start a program\".");
    else if (g_cfg.find_serial || g_cfg.find_usb || g_cfg.find_net || g_cfg.find_card)
        sb_str(b, "Press Record. Tick finds the program that uses the instrument and listens to it.");
    else sb_str(b, "Nothing ticked: Tick records the screen only.");
#endif
}

/* the folder's name stays readable when the path is shortened in the middle: not with a separator at its end */
static void sb_chop_sep(sbuf *b)
{
    if (b->p && b->len && b->p[b->len - 1] == '\\') b->p[--b->len] = 0;
}

static void update_status(void)
{
    sbuf b;
    char ln[300];
    int rec = session_active();
    sb_init(&b, 300);
    if (msg_until && GetTickCount() < msg_until) sb_str(&b, last_msg);
    else if (rec && session_write_failed())
        sb_str(&b, "Cannot write to the session folder (USB stick removed? disk full?)");
    else if (rec) {
        DWORD s = (GetTickCount() - rec_start_tick) / 1000;
        u32 kb = session_bytes_kb();
        sb_str(&b, "Recording ");
        sb_u32w(&b, s / 3600, 2); sb_putc(&b, ':');
        sb_u32w(&b, s / 60 % 60, 2); sb_putc(&b, ':');
        sb_u32w(&b, s % 60, 2);
        sb_str(&b, " - ");
        sb_u32(&b, (u32)g_frames_stored);
        sb_str(&b, " screenshots, ");
        if (kb < 1024) { sb_u32(&b, kb); sb_str(&b, " kB"); }
        else { sb_u32(&b, kb / 1024); sb_putc(&b, '.'); sb_u32(&b, kb % 1024 * 10 / 1024); sb_str(&b, " MB"); }
        if (g_mark_n) { sb_str(&b, ", "); sb_u32(&b, (u32)g_mark_n); sb_str(&b, g_mark_n == 1 ? " mark" : " marks"); }
    } else sb_str(&b, "Not recording.");
    GetWindowTextA(h_stat1, ln, sizeof ln);
    if (lstrcmpA(ln, b.p)) SetWindowTextA(h_stat1, b.p);

    sb_reset(&b);
    if (rec) { sb_str(&b, "Folder: "); sb_str(&b, session_dir()); sb_chop_sep(&b); }
    else if (session_dir()[0]) { sb_str(&b, "Last session: "); sb_str(&b, session_dir()); sb_chop_sep(&b); }
    else if (g_cfg.dir[0]) { sb_str(&b, "Recordings go to: "); sb_str(&b, g_cfg.dir); }
    else { sb_str(&b, "Recordings go to: "); sb_str(&b, g_exe_dir); sb_str(&b, "TickSessions"); }
    GetWindowTextA(h_stat2, ln, sizeof ln);
    if (lstrcmpA(ln, b.p)) SetWindowTextA(h_stat2, b.p);

    sb_reset(&b);
    status_line3(&b, rec);
    GetWindowTextA(h_stat3, ln, sizeof ln);
    if (lstrcmpA(ln, b.p ? b.p : "")) SetWindowTextA(h_stat3, b.p ? b.p : "");
    sb_free(&b);
}

static void update_buttons(void)
{
    int rec = session_active();
    SetWindowTextA(h_start, rec ? "Stop" : "Record");
    EnableWindow(h_start, rec || !findout_running());
    if (h_findout) {
        EnableWindow(h_findout, !rec && !findout_running());
        SetWindowTextA(h_findout, findout_running() ? "Finding out..." : "Find out...");
    }
    EnableWindow(h_mark, rec);
    EnableWindow(h_sync, rec);
    if (h_fser) { EnableWindow(h_fser, !rec); EnableWindow(h_fusb, !rec); EnableWindow(h_fnet, !rec); EnableWindow(h_fcard, !rec); }
    InvalidateRect(g_hwnd, 0, FALSE);
    update_status();
}

static int start_recording(int find);
static int has_prefix_i(const char *s, const char *pre);

/* Tick cannot write next to Tick.exe: the user chooses a folder (kept until Tick closes) */
typedef struct { HWND owner; void *root; LPSTR display; LPCSTR title; UINT flags; void *fn; LPARAM lp; int image; } tk_browseinfo;
typedef void *(WINAPI *SHBFF)(tk_browseinfo *);
typedef BOOL (WINAPI *SHGPFIL)(void *, LPSTR);
typedef LONG (WINAPI *COINIT)(void *);
static int ask_folder(char *out)
{
    HMODULE sh = sys_library("shell32.dll"), ole = sys_library("ole32.dll");
    SHBFF bff = sh ? (SHBFF)(void *)GetProcAddress(sh, "SHBrowseForFolderA") : 0;
    SHGPFIL gp = sh ? (SHGPFIL)(void *)GetProcAddress(sh, "SHGetPathFromIDListA") : 0;
    COINIT ci = ole ? (COINIT)(void *)GetProcAddress(ole, "CoInitialize") : 0;
    char disp[MAX_PATH];
    tk_browseinfo bi;
    void *pidl;
    sbuf b;
    int ok = 0;
    sb_init(&b, 400);
    sb_str(&b, "Tick cannot save recordings next to Tick.exe (");
    sb_str(&b, g_exe_dir);
    sb_str(&b, ").\n\nChoose another folder for the recordings.");
    MessageBoxA(g_hwnd, b.p ? b.p : "Choose a folder for the recordings.", "Tick", MB_OK | MB_ICONWARNING);
    sb_free(&b);
    if (!bff || !gp) return 0;
    if (ci) ci(0);
    memset(&bi, 0, sizeof bi);
    bi.owner = g_hwnd;
    bi.display = disp;
    bi.title = "Folder for Tick's recordings (a TickSessions folder is made inside):";
    bi.flags = 0x1 | 0x10;          /* file-system folders only; edit box */
    pidl = bff(&bi);
    if (pidl && gp(pidl, out) && out[0]) {
        int n = lstrlenA(out);
        if (n + 14 < MAX_PATH) {
            if (out[n - 1] != '\\') lstrcatA(out, "\\");
            lstrcatA(out, "TickSessions");
            ok = 1;
        }
    }
    if (!ok) out[0] = 0;
    return ok;
}
/* programs.c: the operator chose a program himself, so Tick does not look for one and records all
 * it uses (serial, network, USB) */
int tick_start_recording(void)
{
#ifndef TICK_SCREEN_ONLY
    finder_stop();
#endif
    g_cfg.rec_serial = g_cfg.rec_usb = g_cfg.rec_net = g_cfg.rec_card = 1;
    return start_recording(0);
}

#ifndef TICK_SCREEN_ONLY
/* "Find out": which ports, devices and connections the programs hold (read-only), into the sessions folder */
static void find_out(void)
{
    char root[MAX_PATH];
    if (session_active() || findout_running()) return;
    copy_str(root, g_cfg.dir[0] ? g_cfg.dir : g_exe_dir, sizeof root);
    if (!g_cfg.dir[0]) lstrcatA(root, "TickSessions");
    if (!p_mkdir(root)) {
        if (g_cfg.dir[0] || !ask_folder(g_cfg.dir)) { g_cfg.dir[0] = 0; return; }
        copy_str(root, g_cfg.dir, sizeof root);
        if (!p_mkdir(root)) {
            MessageBoxA(g_hwnd, "Tick cannot write to that folder either.", "Tick", MB_OK | MB_ICONERROR);
            g_cfg.dir[0] = 0;
            return;
        }
    }
    if (lstrlenA(root) + 2 < MAX_PATH && root[lstrlenA(root) - 1] != '\\') lstrcatA(root, "\\");
    if (!findout_start(root)) show_msg("Find out could not start.");
    update_buttons();
}

static int find_kinds(void)
{
    return (g_cfg.find_serial ? FIND_SERIAL : 0) | (g_cfg.find_usb ? FIND_USB : 0) | (g_cfg.find_net ? FIND_NET : 0) |
           (g_cfg.find_card ? FIND_CARD : 0);
}
#endif

/* find: look for the program that uses the ticked kinds (finder.c) */
static void stop_recording(void);
static int start_recording(int find)
{
    char err[200];
    if (session_active()) return 1;
    if (find) cfg_sync_kinds();
#ifndef TICK_SCREEN_ONLY
    if (find && g_cfg.find_usb && !usb_choose(hinst)) return 0;
#endif
    if (!session_start(err, sizeof err)) {
        /* not next to Tick.exe (write-protected stick, read-only folder): ask, never guess */
        if (session_stuck()) { MessageBoxA(g_hwnd, err, "Tick", MB_OK | MB_ICONERROR); return 0; }
        if (g_cfg.dir[0] || !ask_folder(g_cfg.dir)) {
            if (g_cfg.dir[0]) MessageBoxA(g_hwnd, err, "Tick", MB_OK | MB_ICONERROR);
            g_cfg.dir[0] = 0;
            return 0;
        }
        if (!session_start(err, sizeof err)) {
            MessageBoxA(g_hwnd, "Tick cannot write to that folder either. Nothing is recorded.", "Tick", MB_OK | MB_ICONERROR);
            g_cfg.dir[0] = 0;
            return 0;
        }
    }
    rec_start_tick = GetTickCount();
    capture_start();
    listener_session_changed();
#ifndef TICK_SCREEN_ONLY
    if (find && g_cfg.find_usb) {               /* from outside: nothing is put into the instrument's program */
        if (!usb_start()) { stop_recording(); return 0; }
    } else if (find && find_kinds()) finder_start(find_kinds());
#else
    (void)find;
#endif
    msg_until = 0;
    update_buttons();
    return 1;
}

static void stop_recording(void)
{
#ifndef TICK_SCREEN_ONLY
    finder_stop();
#endif
    if (!session_active()) return;
    capture_stop();
#ifndef TICK_SCREEN_ONLY
    usb_stop();
    listener_pause();
#endif
    if (session_pending_kb() > 1024) {      /* a slow stick: closing takes a moment */
        SetWindowTextA(h_stat1, "Writing the rest of the recording. Please wait...");
        UpdateWindow(h_stat1);
    }
    if (!session_stop()) show_msg("The drive does not answer. The end of the recording may be missing.");
    update_buttons();
}

static void get_note(sbuf *u)
{
    char t[256];
    t[0] = 0;
    GetWindowTextA(h_note, t, sizeof t);
    ansi_to_utf8(u, t);
}

static void do_mark(void)
{
    sbuf b, u;
    LONG n;
    if (!session_active()) return;
    n = InterlockedIncrement((LONG *)&g_mark_n);
    sb_init(&b, 256);
    sb_init(&u, 256);
    get_note(&u);
    ev_begin(&b, clock_now_us(), "mark");
    sb_str(&b, ",\"n\":");
    sb_u32(&b, (u32)n);
    sb_str(&b, ",\"note\":");
    sb_json(&b, u.p ? u.p : "", u.len);
    ev_end(&b);
    sb_reset(&b);
    sb_str(&b, "Mark ");
    sb_u32(&b, (u32)n);
    sb_str(&b, " saved at ");
    sb_str(&b, clock_text);
    show_msg(b.p);
    SetWindowTextA(h_note, "");
    sb_free(&b);
    sb_free(&u);
    update_status();
}

static void do_sync(void)
{
    sbuf b;
    LONG n;
    if (!session_active()) return;
    n = InterlockedIncrement((LONG *)&g_sync_n);
    sb_init(&b, 64);
    ev_begin(&b, clock_now_us(), "sync");
    sb_str(&b, ",\"n\":");
    sb_u32(&b, (u32)n);
    ev_end(&b);
    sb_free(&b);
    flash_n = (int)n;
    flash_until = GetTickCount() + 1000;
    InvalidateRect(g_hwnd, 0, FALSE);
}

static LRESULT CALLBACK note_wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if ((m == WM_CHAR || m == WM_KEYDOWN) && w == VK_RETURN) {
        if (m == WM_KEYDOWN) do_mark();
        return 0;
    }
    return CallWindowProcA(note_proc, h, m, w, l);
}

#define WIN_STYLE (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME)
static HWND h_notelabel, h_settings;

/* the controls that follow the window's width (the height is fixed: nothing scrolls) */
static void layout(void)
{
    int k = KINDS_H, w = g_w;
#define MV(h, x, y, cw, ch) SetWindowPos(h, 0, SC(x), SC(y), SC(cw), SC(ch), SWP_NOZORDER | SWP_NOACTIVATE)
    MV(h_start, 10, 92 + k, w - 210, 48);
    MV(h_mark, w - 192, 92 + k, 88, 48);
    MV(h_sync, w - 98, 92 + k, 88, 48);
    MV(h_notelabel, 10, 148 + k, w - 20, 16);
    MV(h_note, 10, 165 + k, w - 20, 22);
    MV(h_stat1, 10, 194 + k, w - 20, 16);
    MV(h_stat2, 10, 211 + k, w - 20, 16);
    MV(h_stat3, 10, 228 + k, w - 20, STAT3_H);
    MV(h_settings, w - 110, 230 + STAT3_H + k + PORTS_H, 100, 26);
#undef MV
    InvalidateRect(g_hwnd, 0, TRUE);
}

static HWND mk(const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id, HFONT f)
{
    HWND c = CreateWindowExA(lstrcmpA(cls, "EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, cls, text,
                             WS_CHILD | WS_VISIBLE | style, SC(x), SC(y), SC(w), SC(h),
                             g_hwnd, (HMENU)(UINT_PTR)id, hinst, 0);
    SendMessageA(c, WM_SETFONT, (WPARAM)f, 0);
    return c;
}

static HFONT font(int px, int bold, const char *face)
{
    return CreateFontA(-SC(px), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
}

static void create_controls(void)
{
    f_clock = font(54, 1, "Arial");
    f_small = font(13, 0, "Arial");
    f_button = font(20, 1, "Arial");
    f_text = font(13, 0, "Arial");
#ifndef TICK_SCREEN_ONLY
    f_bold = font(14, 1, "Arial");
#endif
    int k = KINDS_H;            /* the Serial / USB / Network row above the buttons (not in TickEyes) */
#ifndef TICK_SCREEN_ONLY
    mk("STATIC", "Instrument on:", SS_LEFT, 10, 94, 84, 16, -1, f_text);
    h_fser = mk("BUTTON", "Serial", BS_AUTOCHECKBOX | WS_TABSTOP, 94, 92, 56, 18, IDC_FSER, f_text);
    h_fusb = mk("BUTTON", "USB", BS_AUTOCHECKBOX | WS_TABSTOP, 152, 92, 46, 18, IDC_FUSB, f_text);
    h_fnet = mk("BUTTON", "Network", BS_AUTOCHECKBOX | WS_TABSTOP, 200, 92, 72, 18, IDC_FNET, f_text);
    h_fcard = mk("BUTTON", "Interface card", BS_AUTOCHECKBOX | WS_TABSTOP, 274, 92, 116, 18, IDC_FCARD, f_text);
    SendMessageA(h_fser, BM_SETCHECK, g_cfg.find_serial ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(h_fusb, BM_SETCHECK, g_cfg.find_usb ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(h_fnet, BM_SETCHECK, g_cfg.find_net ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(h_fcard, BM_SETCHECK, g_cfg.find_card ? BST_CHECKED : BST_UNCHECKED, 0);
#endif
    h_start = mk("BUTTON", "Record", BS_PUSHBUTTON | WS_TABSTOP, 10, 92 + k, 190, 48, IDC_START, f_button);
    h_mark = mk("BUTTON", "Mark", BS_PUSHBUTTON | WS_TABSTOP, 208, 92 + k, 88, 48, IDC_MARK, f_button);
    h_sync = mk("BUTTON", "Sync", BS_PUSHBUTTON | WS_TABSTOP, 302, 92 + k, 88, 48, IDC_SYNC, f_button);
    h_notelabel = mk("STATIC", "Note for the next mark (Enter = Mark):", SS_LEFT, 10, 148 + k, 380, 16, -1, f_text);
    h_note = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 10, 165 + k, 380, 22, IDC_NOTE, f_text);
    h_stat1 = mk("STATIC", "", SS_LEFT | SS_NOPREFIX, 10, 194 + k, 380, 16, IDC_STAT1, f_text);
    /* a path is one long word: wrapped, only "Folder:" would be left in the line */
    h_stat2 = mk("STATIC", "", SS_LEFT | SS_NOPREFIX | SS_PATHELLIPSIS, 10, 211 + k, 380, 16, IDC_STAT2, f_text);
    h_stat3 = mk("STATIC", "", SS_LEFT | SS_NOPREFIX, 10, 228 + k, 380, 60, IDC_STAT3, f_text);
    h_settings = mk("BUTTON", "Settings...", BS_PUSHBUTTON | WS_TABSTOP, 290, 230 + STAT3_H + k + PORTS_H, 100, 26, IDC_ADV, f_text);
#ifndef TICK_SCREEN_ONLY
    h_findout = mk("BUTTON", "Find out...", BS_PUSHBUTTON | WS_TABSTOP, 10, 230 + STAT3_H + k + PORTS_H, 120, 26, IDC_FINDOUT, f_text);
#endif
    SendMessageA(h_note, EM_LIMITTEXT, 250, 0);
    note_proc = (WNDPROC)SetWindowLongA(h_note, GWL_WNDPROC, (LONG)(UINT_PTR)note_wndproc);
    layout();
}

#ifndef TICK_SCREEN_ONLY
/* ---------------- the live view ----------------
 * Is anything being recorded? One line says so, one says what to do (or, in red, what was lost), then
 * at most six connections with their counters. Drawn from counters four times a second at most. */
#define ROWS 6

typedef struct {
    char head[400], hint[300];
    int red, wrap, n;       /* wrap: head over several lines, all in red, no table */
    char cell[ROWS][5][70];
} live_view;

static void ports_rect(RECT *r)
{
    r->left = SC(10); r->right = SC(g_w);
    r->top = SC(PORTS_Y); r->bottom = SC(PORTS_Y + PORTS_H - 2);
}

static void counts(char *out, u32 cap, u32 n, u64 bytes)
{
    char t[16];
    if (!n) { copy_str(out, "-", cap); return; }
    conn_num(out, cap, n);
    cat_str(out, " / ", cap);
    conn_bytes(t, sizeof t, bytes);
    cat_str(out, t, cap);
}

static void view_fill(live_view *v)
{
    conn c[ROWS];
    tick_port p[8];
    char peer[64], num[16], quiet[64];
    const char *prog = listener_program();
    u32 total, lost = session_lost();
    int peers, i, n, np, all, run = listener_running(), rec = session_active(), before = 0;
    DWORD now;
    memset(v, 0, sizeof *v);
    if (rec && listener_failed(v->head, sizeof v->head, v->hint, sizeof v->hint)) {
        v->red = v->wrap = 1;
        return;
    }
    if (prog[0]) {
        all = listener_conns(c, ROWS, &total, peer, sizeof peer, &peers);
        now = GetTickCount();
        np = listener_ports(p, 8);
        for (i = 0; i < np; i++) before |= p[i].before;
        if (total) {
            copy_str(v->head, run && rec ? "Recording: " : "Recorded: ", sizeof v->head);
            conn_num(num, sizeof num, total);
            cat_str(v->head, num, sizeof v->head);
            cat_str(v->head, total == 1 ? " message between " : " messages between ", sizeof v->head);
            cat_str(v->head, prog, sizeof v->head);
            cat_str(v->head, " and ", sizeof v->head);
            cat_str(v->head, peer, sizeof v->head);
            if (peers > 1) {
                conn_num(num, sizeof num, (u32)peers - 1);
                cat_str(v->head, " (and ", sizeof v->head);
                cat_str(v->head, num, sizeof v->head);
                cat_str(v->head, " more)", sizeof v->head);
            }
            if (run && rec && now - rec_start_tick >= 120000 && listener_quiet(quiet, sizeof quiet)) {
                v->red = 1;             /* what was counted is something else (broadcasts, other computers) */
                copy_str(v->hint, "NOT RECORDED: ", sizeof v->hint);
                cat_str(v->hint, quiet[0] ? "no data seen on " : "only broadcasts seen, not the instrument", sizeof v->hint);
                cat_str(v->hint, quiet, sizeof v->hint);
                cat_str(v->hint, ". Record the cable or network instead (see README).", sizeof v->hint);
            } else if (run && rec && before) copy_str(v->hint, "Restart the instrument program to record its start-up.", sizeof v->hint);
        } else if (run && rec) {
            copy_str(v->head, "Nothing seen yet from ", sizeof v->head);
            cat_str(v->head, prog, sizeof v->head);
            cat_str(v->head, ".", sizeof v->head);
            /* two minutes without a byte: do not let it look as if all is well */
            if (now - rec_start_tick < 120000)
                copy_str(v->hint, "Measure something in the program. Still nothing? Check that this is the right program.", sizeof v->hint);
            else {
                v->red = 1;
                copy_str(v->hint, "NOT RECORDED: Tick cannot see its data. Record the cable or network instead (see README).", sizeof v->hint);
            }
        }
        v->n = all < ROWS ? all : ROWS;
        for (i = 0; i < v->n; i++) {
            copy_str(v->cell[i][0], c[i].name, 70);
            for (np = np > 8 ? 8 : np, n = 0; n < np; n++)
                if (!lstrcmpA(p[n].name, c[i].name) && p[n].fmt[0]) {
                    cat_str(v->cell[i][0], "  ", 70);
                    cat_str(v->cell[i][0], p[n].fmt, 70);
                }
            counts(v->cell[i][1], 70, c[i].n_out, c[i].b_out);
            counts(v->cell[i][2], 70, c[i].n_in, c[i].b_in);
            conn_ago(v->cell[i][3], 70, now - c[i].t);
            conn_text(v->cell[i][4], 70, &c[i]);
        }
    }
    if (lost) {
        v->red = 1;
        conn_num(num, sizeof num, lost);
        copy_str(v->hint, "LOST: ", sizeof v->hint);
        cat_str(v->hint, num, sizeof v->hint);
        cat_str(v->hint, lost == 1 ? " piece" : " pieces", sizeof v->hint);
        cat_str(v->hint, " of data missing from this recording. Do the last step again.", sizeof v->hint);
    }
}

static live_view shown;

static void cell(HDC m, const char *s, int x0, int x1, int y, int h, UINT how)
{
    RECT t;
    t.left = SC(x0); t.right = SC(x1); t.top = SC(y); t.bottom = SC(y + h);
    DrawTextA(m, s, -1, &t, how | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static void paint_ports(HDC dc)
{
    static const char *head[5] = {"Connection", "Sent", "Received", "Last", "Last request"};
    int cx[6], i, k;
    RECT r, t;
    HDC m;
    HBITMAP bm, ob;
    HFONT of;
    cx[0] = 0; cx[1] = 148; cx[2] = 238; cx[3] = 334; cx[4] = 394; cx[5] = g_w - 20;
    ports_rect(&r);
    m = CreateCompatibleDC(dc);
    bm = CreateCompatibleBitmap(dc, r.right - r.left, r.bottom - r.top);
    ob = SelectObject(m, bm);
    t.left = 0; t.top = 0; t.right = r.right - r.left; t.bottom = r.bottom - r.top;
    FillRect(m, &t, GetSysColorBrush(COLOR_BTNFACE));
    SetBkMode(m, TRANSPARENT);
    SetTextColor(m, GetSysColor(COLOR_BTNTEXT));
    of = SelectObject(m, f_bold);
    if (shown.wrap) {
        int bottom = t.bottom;
        SetTextColor(m, RGB(200, 0, 0));
        t.top += DrawTextA(m, shown.head, -1, &t, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX) + SC(6);
        t.bottom = bottom;
        DrawTextA(m, shown.hint, -1, &t, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    } else {
        cell(m, shown.head, 0, cx[5], 0, 18, DT_LEFT);
        if (!shown.red) SelectObject(m, f_text);
        if (shown.red) SetTextColor(m, RGB(200, 0, 0));
        cell(m, shown.hint, 0, cx[5], 18, 17, DT_LEFT);
    }
    SelectObject(m, f_text);
    if (shown.n) {
        SetTextColor(m, GetSysColor(COLOR_GRAYTEXT));
        for (k = 0; k < 5; k++) cell(m, head[k], cx[k], cx[k + 1] - 6, 38, 16, DT_LEFT);
        SetTextColor(m, GetSysColor(COLOR_BTNTEXT));
        for (i = 0; i < shown.n; i++)
            for (k = 0; k < 5; k++) cell(m, shown.cell[i][k], cx[k], cx[k + 1] - 6, 54 + 16 * i, 16, DT_LEFT);
    }
    SelectObject(m, of);
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, m, 0, 0, SRCCOPY);
    SelectObject(m, ob);
    DeleteObject(bm);
    DeleteDC(m);
}

static void ports_timer(void)
{
    static live_view v;
    static DWORD at;
    if (GetTickCount() - at < 250) return;
    at = GetTickCount();
    view_fill(&v);
    if (memcmp(&v, &shown, sizeof v)) {
        RECT r;
        shown = v;
        ports_rect(&r);
        InvalidateRect(g_hwnd, &r, FALSE);
    }
}
#endif

static void paint_clock(HDC dc)
{
    RECT r, rc;
    HDC m;
    HBITMAP bm, ob;
    HFONT of;
    int rec = session_active(), flash = flash_until && GetTickCount() < flash_until;
    COLORREF bg = flash ? RGB(0, 0, 0) : rec ? RGB(255, 214, 214) : GetSysColor(COLOR_BTNFACE);
    char line[80];
    SYSTEMTIME st;
    int off;
    sbuf b;

    GetClientRect(g_hwnd, &rc);
    r.left = 0; r.top = 0; r.right = rc.right; r.bottom = SC(86);
    m = CreateCompatibleDC(dc);
    bm = CreateCompatibleBitmap(dc, r.right, r.bottom);
    ob = SelectObject(m, bm);
    {
        HBRUSH br = CreateSolidBrush(bg);
        FillRect(m, &r, br);
        DeleteObject(br);
    }
    SetBkMode(m, TRANSPARENT);
    SetTextColor(m, flash ? RGB(255, 255, 255) : RGB(0, 0, 0));
    of = SelectObject(m, f_clock);
    {
        RECT t = r;
        t.top = SC(2); t.bottom = SC(64);
        DrawTextA(m, clock_text, -1, &t, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    SelectObject(m, f_small);
    sb_init(&b, 80);
    if (flash) {
        sb_str(&b, "SYNC ");
        sb_u32(&b, (u32)flash_n);
    } else {
        static const char *wd[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        clock_local(clock_now_us(), &st);
        if (rec) sb_str(&b, "\x95 REC   ");
        sb_str(&b, wd[st.wDayOfWeek % 7]);
        sb_putc(&b, ' ');
        sb_u32w(&b, st.wYear, 4); sb_putc(&b, '-');
        sb_u32w(&b, st.wMonth, 2); sb_putc(&b, '-');
        sb_u32w(&b, st.wDay, 2);
        sb_str(&b, "   UTC");
        off = clock_utc_offset_min();
        sb_putc(&b, off < 0 ? '-' : '+');
        if (off < 0) off = -off;
        sb_u32w(&b, (u32)off / 60, 2); sb_putc(&b, ':'); sb_u32w(&b, (u32)off % 60, 2);
    }
    copy_str(line, b.p, sizeof line);
    sb_free(&b);
    if (rec && !flash) SetTextColor(m, RGB(180, 0, 0));
    {
        RECT t = r;
        t.top = SC(64); t.bottom = SC(84);
        DrawTextA(m, line, -1, &t, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    SelectObject(m, of);
    BitBlt(dc, 0, 0, r.right, r.bottom, m, 0, 0, SRCCOPY);
    SelectObject(m, ob);
    DeleteObject(bm);
    DeleteDC(m);
}

static void tick_clock(void)
{
    SYSTEMTIME st;
    sbuf b;
    clock_local(clock_now_us(), &st);
    sb_init(&b, 16);
    sb_u32w(&b, st.wHour, 2); sb_putc(&b, ':');
    sb_u32w(&b, st.wMinute, 2); sb_putc(&b, ':');
    sb_u32w(&b, st.wSecond, 2); sb_putc(&b, '.');
    sb_u32(&b, st.wMilliseconds / 100);
    if (lstrcmpA(b.p, clock_text)) {
        RECT r;
        copy_str(clock_text, b.p, sizeof clock_text);
        GetClientRect(g_hwnd, &r);
        r.bottom = SC(86);
        InvalidateRect(g_hwnd, &r, FALSE);
    }
    if (flash_until && GetTickCount() >= flash_until + 50) { flash_until = 0; InvalidateRect(g_hwnd, 0, FALSE); }
    sb_free(&b);
}

/* ---------------- dialogs ---------------- */


/* "Pick window": the next other window the operator activates */
void tick_pick_window(int for_program)
{
    pick_for_program = for_program;
    pick_until = GetTickCount() + 20000;
    show_msg("Click the program's window (20 s).");
    update_status();
}

static HWND top_level(HWND w)
{
    HWND p;
    while (w && (p = GetParent(w)) != 0) w = p;
    return w;
}

static void check_pick(void)
{
    static int was_down;
    HWND fg;
    DWORD pid = 0;
    char title[200];
    sbuf b;
    int down;
    if (!pick_until) { was_down = 0; return; }
    if (GetTickCount() > pick_until) {
        pick_until = 0;
        show_msg("No window picked.");
        return;
    }
    /* a click on a window (also one that does not become active), or a window becoming active */
    down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    fg = 0;
    if (down && !was_down) {
        POINT pt;
        GetCursorPos(&pt);
        fg = top_level(WindowFromPoint(pt));
    }
    was_down = down;
    if (!fg) fg = GetForegroundWindow();
    if (!fg || fg == g_hwnd || GetParent(fg) == g_hwnd) return;
    GetWindowThreadProcessId(fg, &pid);
    if (!pid || pid == GetCurrentProcessId()) return;
    pick_until = 0;
    if (pick_for_program) {
        SetForegroundWindow(g_hwnd);
#ifndef TICK_SCREEN_ONLY
        programs_picked(pid);
#endif
        return;
    }
    g_pick_pid = pid;
    title[0] = 0;
    GetWindowTextA(fg, title, sizeof title);
    sb_init(&b, 300);
    sb_str(&b, "Picked: ");
    sb_str(&b, title[0] ? title : "(untitled window)");
    show_msg(b.p);
    sb_free(&b);
    SetForegroundWindow(g_hwnd);
}

static INT_PTR CALLBACK adv_dlg(HWND d, UINT m, WPARAM w, LPARAM l)
{
    (void)l;
    if (m == WM_INITDIALOG) {
        sbuf b;
        SetDlgItemInt(d, IDC_INTERVAL, g_cfg.interval_ms, FALSE);
        SetDlgItemInt(d, IDC_FULLEVERY, g_cfg.full_every, FALSE);
        CheckDlgButton(d, IDC_CURSOR, g_cfg.cursor ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(d, IDC_TITLES, g_cfg.titles ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(d, IDC_MASK, g_cfg.mask_self ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(d, IDC_TOPMOST, g_cfg.topmost ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(d, IDC_PROGONLY, g_cfg.program_only ? BST_CHECKED : BST_UNCHECKED);
#ifndef TICK_SCREEN_ONLY
        CheckDlgButton(d, IDC_COPYSET, g_cfg.copy_settings ? BST_CHECKED : BST_UNCHECKED);
#else
        ShowWindow(GetDlgItem(d, IDC_STARTPROG), SW_HIDE);
        ShowWindow(GetDlgItem(d, IDC_USBREMOVE), SW_HIDE);
        ShowWindow(GetDlgItem(d, IDC_STARTPROGTXT), SW_HIDE);
        ShowWindow(GetDlgItem(d, IDC_COPYSET), SW_HIDE);
#endif
        sb_init(&b, 300);
        sb_str(&b, TICK_NAME ", part of LibreTap. Saved in ");
        sb_str(&b, ini_path);
        sb_str(&b, ". Screenshot settings apply from the next recording.");
        SetDlgItemTextA(d, IDC_INFO, b.p);
        sb_free(&b);
        return TRUE;
    }
    if (m == WM_COMMAND) {
        switch (LOWORD(w)) {
        case IDOK: {
            BOOL ok;
            UINT v = GetDlgItemInt(d, IDC_INTERVAL, &ok, FALSE);
            if (ok) g_cfg.interval_ms = v < 100 ? 100 : v;
            v = GetDlgItemInt(d, IDC_FULLEVERY, &ok, FALSE);
            if (ok) g_cfg.full_every = v < 1 ? 1 : v;
            g_cfg.cursor = IsDlgButtonChecked(d, IDC_CURSOR) == BST_CHECKED;
            g_cfg.titles = IsDlgButtonChecked(d, IDC_TITLES) == BST_CHECKED;
            g_cfg.mask_self = IsDlgButtonChecked(d, IDC_MASK) == BST_CHECKED;
            g_cfg.topmost = IsDlgButtonChecked(d, IDC_TOPMOST) == BST_CHECKED;
#ifndef TICK_SCREEN_ONLY
            g_cfg.copy_settings = IsDlgButtonChecked(d, IDC_COPYSET) == BST_CHECKED;
#endif
            g_cfg.program_only = IsDlgButtonChecked(d, IDC_PROGONLY) == BST_CHECKED;
            SetWindowPos(g_hwnd, g_cfg.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            if (!cfg_save())
                MessageBoxA(d, "Tick.ini could not be written (read-only folder?). The options apply until Tick is closed.",
                            "Tick", MB_OK | MB_ICONINFORMATION);
            EndDialog(d, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(d, IDCANCEL);
            return TRUE;
        case IDC_OPENDIR: {
            sbuf b;
            const char *r = session_root();
            sb_init(&b, 300);
            sb_str(&b, "explorer.exe \"");
            if (r[0]) sb_str(&b, r);
            else { sb_str(&b, g_cfg.dir[0] ? g_cfg.dir : g_exe_dir); }
            sb_putc(&b, '"');
            WinExec(b.p, SW_SHOWNORMAL);
            sb_free(&b);
            return TRUE;
        }
#ifndef TICK_SCREEN_ONLY
        case IDC_USBREMOVE: usb_remove_driver(); return TRUE;
#endif
        case IDC_STARTPROG:         /* the programs dialog opens from the main window, after this one */
            EndDialog(d, IDCANCEL);
            PostMessageA(g_hwnd, WM_COMMAND, MAKEWPARAM(IDC_PROG, BN_CLICKED), 0);
            return TRUE;
        case IDC_PICKWIN:
            g_cfg.program_only = 1;
            EndDialog(d, IDCANCEL);
            tick_pick_window(0);
            return TRUE;
        }
    }
    return FALSE;
}

/* ---------------- main window ---------------- */

static int confirm_close(void)
{
    if (listener_running()) {
        int r = MessageBoxA(g_hwnd, "Close Tick? It stops listening; the program keeps running.",
                            "Tick", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
        return r == IDYES;
    }
    if (session_active())
        return MessageBoxA(g_hwnd, "Stop recording and close Tick?", "Tick", MB_YESNO | MB_ICONQUESTION) == IDYES;
    return 1;
}

static void shutdown_all(void)
{
#ifndef TICK_SCREEN_ONLY
    finder_stop();
#endif
    listener_detach_all();
    stop_recording();
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE:
        g_hwnd = h;
        create_controls();
#ifndef TICK_SCREEN_ONLY
        programs_accept_drops(h);
#endif
        SetTimer(h, 1, 50, 0);
        SetTimer(h, 2, 1000, 0);
        tick_clock();
        update_buttons();
        return 0;
    case WM_GETMINMAXINFO: {   /* wider only: at least MIN_W, the height fixed */
        MINMAXINFO *mm = (MINMAXINFO *)l;
        RECT r;
        r.left = 0; r.top = 0; r.right = SC(MIN_W); r.bottom = SC(CLIENT_H);
        AdjustWindowRectEx(&r, WIN_STYLE, FALSE, 0);
        mm->ptMinTrackSize.x = r.right - r.left;
        mm->ptMinTrackSize.y = mm->ptMaxTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_SIZE:
        if (w != SIZE_MINIMIZED && h_start) {
            int nw = LOWORD(l) * 100 / S100;
            if (nw < MIN_W) nw = MIN_W;
            if (nw != g_w) { g_w = nw; layout(); }
        }
        return 0;
    case WM_TIMER:
        if (w == 1) {
            tick_clock(); check_pick(); programs_timer();
#ifndef TICK_SCREEN_ONLY
            ports_timer();
#endif
        }
        else { update_status(); }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint_clock(dc);
#ifndef TICK_SCREEN_ONLY
        paint_ports(dc);
#endif
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkColor((HDC)w, GetSysColor(COLOR_BTNFACE));
        if ((HWND)l == h_stat1 && msg_until && GetTickCount() < msg_until) SetTextColor((HDC)w, RGB(0, 0, 160));
    if ((HWND)l == h_stat1 && session_active() && session_write_failed()) SetTextColor((HDC)w, RGB(200, 0, 0));
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_START:
            if (session_active()) stop_recording();
            else start_recording(1);
            SetFocus(h_note);
            return 0;
        case IDC_MARK: do_mark(); SetFocus(h_note); return 0;
        case IDC_SYNC: do_sync(); SetFocus(h_note); return 0;
#ifndef TICK_SCREEN_ONLY
        case IDC_PROG: programs_dialog(hinst); update_status(); return 0;   /* from Settings */
        case IDC_FINDOUT: find_out(); return 0;
        case IDC_FSER: case IDC_FUSB: case IDC_FNET: case IDC_FCARD: {
            int on = SendMessageA((HWND)l, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (session_active()) return 0;
            if (LOWORD(w) == IDC_FSER) { g_cfg.find_serial = on; put_int("find_serial", (u32)on); }
            else if (LOWORD(w) == IDC_FUSB) { g_cfg.find_usb = on; put_int("find_usb", (u32)on); }
            else if (LOWORD(w) == IDC_FCARD) { g_cfg.find_card = on; put_int("find_card", (u32)on); }
            else { g_cfg.find_net = on; put_int("find_net", (u32)on); }
            if (on) {                           /* USB is recorded from outside, the others inside the program: one or the other */
                int usb = LOWORD(w) == IDC_FUSB;
                if (usb) g_cfg.find_serial = g_cfg.find_net = g_cfg.find_card = 0;
                else g_cfg.find_usb = 0;
                put_int("find_usb", (u32)g_cfg.find_usb); put_int("find_serial", (u32)g_cfg.find_serial);
                put_int("find_net", (u32)g_cfg.find_net); put_int("find_card", (u32)g_cfg.find_card);
                SendMessageA(h_fusb, BM_SETCHECK, (WPARAM)g_cfg.find_usb, 0); SendMessageA(h_fser, BM_SETCHECK, (WPARAM)g_cfg.find_serial, 0);
                SendMessageA(h_fnet, BM_SETCHECK, (WPARAM)g_cfg.find_net, 0); SendMessageA(h_fcard, BM_SETCHECK, (WPARAM)g_cfg.find_card, 0);
            }
            cfg_sync_kinds();
            update_status();
            return 0;
        }
#endif
        case IDC_ADV: DialogBoxParamA(hinst, MAKEINTRESOURCEA(IDD_ADV), h, adv_dlg, 0); update_status(); return 0;
        }
        break;
    case WM_TICK_LISTENER:
        update_status();
        return 0;
#ifndef TICK_SCREEN_ONLY
    case WM_DROPFILES:
        programs_drop((HANDLE)w);
        update_status();
        return 0;
#endif
#ifndef TICK_SCREEN_ONLY
    case WM_TICK_SURVEY:
        if (w) { update_buttons(); findout_finished(hinst); }
        else update_status();
        return 0;
#endif
    case WM_TICK_ERROR:
        show_msg((const char *)l);
        update_status();
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (w) shutdown_all();
        return 0;
    case WM_CLOSE:
        if (!confirm_close()) return 0;
        shutdown_all();
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

/* ---------------- command line ---------------- */

static const char *skip_arg(const char *p, char *out, u32 cap)
{
    u32 n = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '"') {
        p++;
        while (*p && *p != '"') { if (out && n + 1 < cap) out[n++] = *p; p++; }
        if (*p == '"') p++;
    } else {
        while (*p && *p != ' ' && *p != '\t') { if (out && n + 1 < cap) out[n++] = *p; p++; }
    }
    if (out && cap) out[n] = 0;
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static void handle_cmdline(void)
{
    const char *p = skip_arg(GetCommandLineA(), 0, 0);
    char a[MAX_PATH], err[300];
    (void)err;
    while (*p) {
        p = skip_arg(p, a, sizeof a);
        if (!lstrcmpiA(a, "/start") || !lstrcmpiA(a, "-start")) start_recording(1);
#ifndef TICK_SCREEN_ONLY
        else if (!lstrcmpiA(a, "/findout") || !lstrcmpiA(a, "-findout")) find_out();
        else if (!lstrcmpiA(a, "/run") || !lstrcmpiA(a, "-run")) {
            p = skip_arg(p, a, sizeof a);
            if (a[0] && tick_start_recording() && !launch_program(a, p, 0, err, sizeof err))
                MessageBoxA(g_hwnd, err, "Tick", MB_OK | MB_ICONERROR);
            break;                  /* the rest are the program's arguments */
        }
        else if (a[0] && a[0] != '/' && a[0] != '-') {   /* a file dropped onto Tick.exe's icon */
            programs_open_file(a);
            break;
        }
#endif
    }
}

/* started from inside a zip (Explorer runs a temporary copy) or from the temp folder? */
static int lower_has(const char *s, const char *sub)
{
    int i, j;
    for (i = 0; s[i]; i++) {
        for (j = 0; sub[j]; j++) {
            char c = s[i + j];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (c != sub[j]) break;
        }
        if (!sub[j]) return 1;
    }
    return 0;
}

static int has_prefix_i(const char *s, const char *pre)
{
    char t[MAX_PATH];
    int n = lstrlenA(pre);
    if (n <= 3 || n >= MAX_PATH || lstrlenA(s) < n) return 0;
    copy_str(t, s, (u32)n + 1);
    return !lstrcmpiA(t, pre);
}

static int running_from_temp(void)
{
    typedef DWORD (WINAPI *GLPN)(LPCSTR, LPSTR, DWORD);
    char t[MAX_PATH], l[MAX_PATH];
    GLPN glpn;
    if (lower_has(g_exe_dir, ".zip\\")) return 1;
    if (!GetTempPathA(MAX_PATH, t)) return 0;
    if (has_prefix_i(g_exe_dir, t)) return 1;
    glpn = (GLPN)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetLongPathNameA");
    return glpn && glpn(t, l, MAX_PATH) && has_prefix_i(g_exe_dir, l);
}

static void warn_if_temp(void)
{
    if (!running_from_temp()) return;
    MessageBoxA(g_hwnd, "Tick is running from a temporary copy (inside a zip file, or from the temp folder). "
                "Its recordings would be saved there, not on the USB stick, and Windows may delete them.\n\n"
                "Close Tick, unzip it first (right-click the zip, Extract All...) onto the USB stick, and start "
                "Tick.exe from there.", "Tick", MB_OK | MB_ICONWARNING);
}

/* ---------------- entry point (no C runtime) ---------------- */

/* an error Tick did not expect: say so and leave tick-crash.txt next to Tick.exe (for the developers),
 * instead of vanishing without a word */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *x)
{
    static volatile LONG once;
    char path[TICK_PATH + 32], mod[MAX_PATH];
    sbuf b;
    MEMORY_BASIC_INFORMATION mi;
    UINT_PTR a = (UINT_PTR)x->ExceptionRecord->ExceptionAddress, base = 0;
    HANDLE f;
    DWORD w;
    if (InterlockedExchange((LONG *)&once, 1)) return EXCEPTION_EXECUTE_HANDLER;
    mod[0] = 0;
    if (VirtualQuery((void *)a, &mi, sizeof mi) && mi.AllocationBase) {
        base = (UINT_PTR)mi.AllocationBase;
        if (!GetModuleFileNameA((HMODULE)mi.AllocationBase, mod, MAX_PATH)) mod[0] = 0;
    }
    sb_init(&b, 600);
    sb_str(&b, TICK_NAME " stopped because of an unexpected error.\r\n\r\nerror 0x");
    sb_hex32(&b, (u32)x->ExceptionRecord->ExceptionCode, 8);
    sb_str(&b, " at 0x");
    sb_hex32(&b, (u32)a, 8);
    if (base) {
        sb_str(&b, " (");
        sb_str(&b, mod[0] ? mod : "?");
        sb_str(&b, " + 0x");
        sb_hex32(&b, (u32)(a - base), 1);
        sb_putc(&b, ')');
    }
    if (x->ExceptionRecord->ExceptionCode == 0xC0000005u && x->ExceptionRecord->NumberParameters >= 2) {
        sb_str(&b, x->ExceptionRecord->ExceptionInformation[0] ? ", writing 0x" : ", reading 0x");
        sb_hex32(&b, (u32)x->ExceptionRecord->ExceptionInformation[1], 8);
    }
    sb_str(&b, "\r\nWindows 0x");
    sb_hex32(&b, (u32)g_winver, 8);
    sb_str(&b, "\r\n\r\nThe recording so far is kept. Send tick-crash.txt (next to Tick.exe) to the LibreTap developers.\r\n");
    copy_str(path, g_exe_dir, TICK_PATH);
    lstrcatA(path, "tick-crash.txt");
    /* written through at once: on a USB stick pulled while the message is open the file stayed empty; and with no
     * memory left for the text, at least the error and its place */
    f = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, 0);
    if (f != INVALID_HANDLE_VALUE) {
        if (b.p && b.len) WriteFile(f, b.p, b.len, &w, 0);
        else {
            wsprintfA(mod, "Tick stopped: error 0x%08lX at 0x%08lX, no memory left\r\n", x->ExceptionRecord->ExceptionCode, (DWORD)a);
            WriteFile(f, mod, (DWORD)lstrlenA(mod), &w, 0);
        }
        FlushFileBuffers(f);
        CloseHandle(f);
    }
    MessageBoxA(0, b.p ? b.p : "Tick stopped because of an unexpected error (no memory left).", "Tick", MB_OK | MB_ICONERROR | MB_TASKMODAL | MB_SETFOREGROUND);
    return EXCEPTION_EXECUTE_HANDLER;
}

void __stdcall TickMain(void)
{
    WNDCLASSA wc;
    MSG msg;
    RECT wa, r;
    HDC dc;
    int i;
    DWORD style = WIN_STYLE;

    hinst = GetModuleHandleA(0);
    SetUnhandledExceptionFilter(crash_filter);
    g_winver = GetVersion();
    g_win9x = (g_winver & 0x80000000u) != 0;
#ifndef TICK_SCREEN_ONLY
    {   /* Tick.exe /survey-worker TICKPID SECONDS: Find out's own process (surveyui.c), no window */
        char a[32];
        skip_arg(skip_arg(GetCommandLineA(), 0, 0), a, sizeof a);
        if (!lstrcmpiA(a, "/survey-worker")) ExitProcess(findout_worker());
        if (!lstrcmpiA(a, "/usb-worker")) {
            char *q;
            GetModuleFileNameA(0, g_exe_dir, sizeof g_exe_dir);
            for (q = g_exe_dir + lstrlenA(g_exe_dir); q > g_exe_dir && q[-1] != '\\'; q--) ;
            *q = 0;
            ExitProcess(usb_worker());
        }
    }
#endif
    /* no "insert a disk" boxes if the USB stick is pulled */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    {   /* real pixels on scaled Windows 8-11 screens */
        typedef BOOL (WINAPI *SPDA)(void);
        SPDA f = (SPDA)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDPIAware");
        if (f) f();
    }
    GetModuleFileNameA(0, g_exe_dir, MAX_PATH);
    for (i = lstrlenA(g_exe_dir); i > 0 && g_exe_dir[i - 1] != '\\'; i--) ;
    g_exe_dir[i] = 0;
    clock_init();
    cfg_load();
    dc = GetDC(0);
    S100 = GetDeviceCaps(dc, LOGPIXELSY) * 100 / 96;
    ReleaseDC(0, dc);
    if (S100 < 100) S100 = 100;

    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = hinst;
    wc.hIcon = LoadIconA(hinst, MAKEINTRESOURCEA(IDI_TICK));
    wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "TickRecorder";
    RegisterClassA(&wc);

    r.left = 0; r.top = 0; r.right = SC(MIN_W); r.bottom = SC(CLIENT_H);
    AdjustWindowRectEx(&r, style, FALSE, 0);
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0)) {
        wa.left = wa.top = 0;
        wa.right = GetSystemMetrics(SM_CXSCREEN);
        wa.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    CreateWindowExA(g_cfg.topmost ? WS_EX_TOPMOST : 0, "TickRecorder",
#ifdef TICK_SCREEN_ONLY
                    TICK_NAME " - LibreTap screen recorder (eyes only)",
#else
                    TICK_NAME " - LibreTap recorder",
#endif
                    style,
                    wa.right - (r.right - r.left) - 8, wa.bottom - (r.bottom - r.top) - 8,
                    r.right - r.left, r.bottom - r.top, 0, 0, hinst, 0);
    if (!g_hwnd) ExitProcess(1);
    ShowWindow(g_hwnd, SW_SHOWNORMAL);
    UpdateWindow(g_hwnd);
    SetFocus(h_note);
    warn_if_temp();
    handle_cmdline();

    while (GetMessageA(&msg, 0, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    ExitProcess(0);
}
