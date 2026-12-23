/* tick.h - shared declarations of Tick.exe (Windows only) */
#ifndef TICK_H
#define TICK_H
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "rt.h"

#include "core.h"

#define TICK_HAS_WIN 1
extern HWND g_hwnd;
extern int g_win9x;
extern DWORD g_winver;                  /* GetVersion() */

/* Windows-only clock helpers (clock.c) */
u64 clock_qpc_to_us(u64 qpc);
u64 clock_ft_to_us(u64 ft);
void clock_local(u64 us, SYSTEMTIME *st);
void process_name(DWORD pid, char *out);         /* exe name of a process, "" if unknown */

/* ---- screen capture (capture.c) ---- */
extern volatile DWORD g_pick_pid;
int capture_start(void);
void capture_stop(void);

/* ---- program listener (launch.c) ---- */
int launch_program(const char *exe, const char *args, const char *workdir, char *err, u32 errcap);   /* workdir NULL: the program's folder */
int attach_process(DWORD pid, const char *name, char *err, u32 errcap);
int listener_running(void);
/* NOLISTEN_* (live.h) when this recording has no listener although a program was to be listened to: head and hint
 * are what the window says; 0: all is well (or no program chosen) */
int listener_failed(char *head, u32 hcap, char *hint, u32 icap);
void listener_session_changed(void);    /* recording started/stopped */
void listener_pause(void);              /* before Stop: the hooks stop recording, the rest is taken over */
void listener_detach_all(void);         /* Tick is closing */
const char *listener_status(void);      /* short text for the window */
DWORD listener_pid(void);               /* process listened to, 0 if none */
const char *listener_program(void);     /* its exe name */
const char *listener_program_path(void);   /* its full path, "" if not known */
int listener_extract(int id, const char *name, char *path);   /* embedded file -> <session>\tick\name */
int listener_extract_to(int id, const char *name, const char *dir, char *path);   /* -> dir\name (dir ends with \) */
void listener_main(const char *name);    /* what the finder found the program talking to: "10.10.0.1:808", "COM1" */
void listener_port_hint(const char *port);
/* the serial ports recorded so far, for the window's list (one per port the program has open) */
typedef struct {
    char name[32];          /* "COM1", or "unknown (handle 0x1C4)" */
    char fmt[24];           /* "19200 8N1", "" until known */
    u32 in, out;            /* bytes received, sent */
    DWORD t_in, t_out;      /* GetTickCount of the last bytes (0: none yet) */
    int before;             /* opened before Tick attached: its start-up was missed */
} tick_port;
int listener_ports(tick_port *out, int max);
/* the newest line of live traffic ("COM1 -> SYST:ID?"), "" if none; returns a number that changes with it */
u32 listener_live(char *out, u32 cap);  /* finder.c, before attach_process: "COM1" or "" */
/* finder.c, before attach_process: the program's open handle to an interface card's device and its
 * name ("\Device\Name"); the hook records that handle's calls (0, "": none) */
void listener_device_hint(u32 handle, const char *name);

/* ---- choosing the program (programs.c) ---- */
void programs_dialog(HINSTANCE hi);     /* "Start a program..." */
void programs_open_file(const char *path);  /* .exe or .lnk from Browse, a drop or the command line */
void programs_picked(DWORD pid);        /* the window picked belongs to pid */
void programs_timer(void);              /* every 50 ms: a restart in progress */
void programs_accept_drops(HWND w);
void programs_drop(HANDLE h);         /* HDROP */

/* ---- tick.c, for programs.c ---- */
int tick_start_recording(void);
void tick_show_msg(const char *m);
void tick_pick_window(int for_program); /* 1: then offer to listen to it; 0: screenshots of it only */

#define WM_TICK_LISTENER (WM_APP + 1)   /* listener state changed */
#define WM_TICK_ERROR    (WM_APP + 2)   /* lParam: static error text */
#define WM_TICK_SURVEY   (WM_APP + 3)   /* Find out: wParam 0 progress, 1 finished */

/* ---- Find out (surveyui.c; the survey itself: survey.c) ---- */
int findout_start(const char *root);    /* root: the TickSessions folder, with a trailing backslash */
int findout_running(void);
const char *findout_status(void);       /* the window's third status field while it runs, "" when idle */
const char *findout_summary(void);      /* the last survey's recommendation, "" if none */
void findout_finished(HINSTANCE hi);    /* WM_TICK_SURVEY wParam 1: show the report */
u32 findout_worker(void);               /* Tick.exe /survey-worker TICKPID SECONDS */


#endif
