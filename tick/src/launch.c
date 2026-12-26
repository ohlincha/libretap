/* launch.c - "Start a program...": start the vendor program suspended, load
 * TickHook.dll into it, resume it, and turn the hook's records (ring.h) into
 * api-serial events.  Also "listen to a running program" (NT family only).
 *
 * Loading the DLL: the suspended main thread's instruction pointer is moved
 * to a 60-byte stub in the program's memory that calls
 * LoadLibraryA("...TickHook.dll") and TickInit(), restores all registers and
 * jumps to where the thread was going to start.  Works on Windows 2000..11
 * (also 32-bit programs on 64-bit Windows); on Windows 95/98 the stub lives in
 * shared memory (best effort, untested).
 *
 * Tick never terminates or pauses the program afterwards.  When Tick stops
 * or closes, it sets the ring's 'active' flag to 0 and the hooks pass every
 * call straight through. */
#include "tick.h"
#ifdef TICK_SCREEN_ONLY
/* TickEyes.exe: screen recording only, no listener inside at all */
int launch_program(const char *exe, const char *args, const char *workdir, char *err, u32 errcap)
{ (void)exe; (void)args; (void)workdir; copy_str(err, "TickEyes records the screen only.", errcap); return 0; }
int attach_process(DWORD pid, const char *name, char *err, u32 errcap)
{ (void)pid; (void)name; copy_str(err, "TickEyes records the screen only.", errcap); return 0; }
int listener_running(void) { return 0; }
int listener_failed(char *head, u32 hcap, char *hint, u32 icap) { (void)hcap; (void)icap; head[0] = hint[0] = 0; return 0; }
int listener_extract(int id, const char *name, char *path) { (void)id; (void)name; path[0] = 0; return 0; }
int listener_extract_to(int id, const char *name, const char *dir, char *path) { (void)id; (void)name; (void)dir; path[0] = 0; return 0; }
void listener_port_hint(const char *port) { (void)port; }
void listener_device_hint(u32 handle, const char *name) { (void)handle; (void)name; }
DWORD listener_pid(void) { return 0; }
const char *listener_program(void) { return ""; }
const char *listener_program_path(void) { return ""; }
void listener_session_changed(void) {}
void listener_detach_all(void) {}
const char *listener_status(void) { return ""; }
int listener_ports(tick_port *out, int max) { (void)out; (void)max; return 0; }
u32 listener_live(char *out, u32 cap) { if (cap) out[0] = 0; return 0; }
#else

#include "ring.h"
#include "resource.h"
#include "recev.h"
#include "live.h"
#include "conn.h"
#include "syslib.h"

static CRITICAL_SECTION lcs;
static int lcs_ready;
static HANDLE hproc, hthread_reader, hmap, hstubmap;
static ring_hdr *ring;
static volatile int stop_reader, running;
static char prog_name[MAX_PATH], prog_path[MAX_PATH];
static DWORD target_pid;
static int hook_seen;                            /* the hook in the program has reported */
static DWORD listen_t0;                          /* when it was put there */
static int fail_how, fail_next;                  /* NOLISTEN_*: listening failed in this recording; what a failure now means */
static char fail_name[MAX_PATH], fail_why[300];
static char status_text[200];
static u32 last_drops, bytes_in, bytes_out;
static char ports_seen[128];
static char port_desc[120];
static int npt;                                  /* serial ports seen (pt[] below) */
static recev_counts rc;
static ring_reader rd;                  /* of the ring now read (make_ring) */
static char prog_utf8[MAX_PATH * 2];             /* "COM1: 9600 baud, 8N1, hardware handshake" (last settings seen) */
static u8 *recbuf;

static void lock(void)
{
    if (!lcs_ready) { InitializeCriticalSection(&lcs); lcs_ready = 1; }
    EnterCriticalSection(&lcs);
}
static void unlock(void) { LeaveCriticalSection(&lcs); }

int listener_running(void) { return running; }
const char *listener_status(void) { return status_text; }

static char port_hint[16];              /* finder.c: COM name of the port the program already has open */

void listener_port_hint(const char *port) { copy_str(port_hint, port ? port : "", sizeof port_hint); }

static u32 dev_hint_handle;             /* finder.c: the program's handle to an interface card's device */
static char dev_hint_name[60];

void listener_device_hint(u32 handle, const char *name)
{
    dev_hint_handle = handle;
    copy_str(dev_hint_name, name ? name : "", sizeof dev_hint_name);
}

static void set_status(void)
{
    sbuf b;
    sb_init(&b, 200);
    if (fail_how) {
        sb_str(&b, "Not listening to ");
        sb_str(&b, fail_name);
        sb_str(&b, ": ");
        sb_str(&b, fail_why);
    } else if (running) {
        if (ports_seen[0]) {
            sb_str(&b, prog_name);
            sb_str(&b, " uses ");
            sb_str(&b, npt > 1 || !port_desc[0] ? ports_seen : port_desc);
            if (rc.found[0]) sb_str(&b, "; also network/USB/card");
        } else if (rc.found[0]) sb_str(&b, rc.found);
        else {
            sb_str(&b, prog_name);
            sb_str(&b, ": no traffic seen yet");
        }
        /* always shown, from 0, so the operator sees whether anything is being recorded */
        sb_str(&b, "\r\nListening: ");
        sb_u32(&b, bytes_out + rc.net_out + rc.usb_out);
        sb_str(&b, " bytes sent, ");
        sb_u32(&b, bytes_in + rc.net_in + rc.usb_in);
        sb_str(&b, " received");
        if (rc.dev_calls) { sb_str(&b, ", "); sb_u32(&b, rc.dev_calls); sb_str(&b, " card calls"); }
        if (rc.tls_out || rc.tls_in) {
            sb_str(&b, "; TLS decrypted: ");
            sb_u32(&b, rc.tls_out);
            sb_str(&b, " sent, ");
            sb_u32(&b, rc.tls_in);
            sb_str(&b, " received");
        }
        if (!session_active()) sb_str(&b, " - paused, not recording");
    } else if (prog_name[0]) {
        sb_str(&b, prog_name);
        sb_str(&b, " has ended.");
    }   /* nothing listened to yet: tick.c shows what the finder is doing */
    copy_str(status_text, b.p ? b.p : "", sizeof status_text);
    sb_free(&b);
}

/* ---------------- listening did not work ----------------
 * The window says so for the rest of the recording (tick.c view_fill) and the session gets one "error". */
static void set_failed(int how, const char *name, const char *why)
{
    char head[400], hint[300];
    int same;
    lock();
    same = fail_how == how && !lstrcmpA(fail_name, name) && !lstrcmpA(fail_why, why);
    fail_how = how;
    copy_str(fail_name, name, sizeof fail_name);
    copy_str(fail_why, why, sizeof fail_why);
    if (!same && session_active()) {        /* the finder tries again and again: told once */
        sbuf b;
        sb_init(&b, 600);
        nolisten_text(how, fail_name, fail_why, head, sizeof head, hint, sizeof hint);
        ansi_to_utf8(&b, head);
        sb_str(&b, " Reason: ");
        ansi_to_utf8(&b, fail_why);
        ev_status("error", b.p ? b.p : head);
        sb_free(&b);
    }
    set_status();
    unlock();
    PostMessageA(g_hwnd, WM_TICK_LISTENER, 0, 0);
}

int listener_failed(char *head, u32 hcap, char *hint, u32 icap)
{
    int how;
    head[0] = hint[0] = 0;
    if (!fail_how) return 0;
    lock();
    how = fail_how;
    nolisten_text(how, fail_name, fail_why, head, hcap, hint, icap);
    unlock();
    return how;
}

/* reader(), locked: has the hook reported? A late one takes the message back. */
static void check_reported(int ended)
{
    if (!hook_seen && ring && ring->hooked) hook_seen = 1;
    if (hook_seen) {
        if (fail_how == NOLISTEN_SILENT) {
            fail_how = 0;
            if (session_active()) ev_status("status", "The listener has started late; what the program sent before is missing.");
            PostMessageA(g_hwnd, WM_TICK_LISTENER, 0, 0);
        }
    } else if (!fail_how && session_active() && nolisten_due(0, GetTickCount() - listen_t0, ended))
        set_failed(NOLISTEN_SILENT, prog_name, ended ? "the program ended before the listener reported."
                                                     : "the listener has not reported from the program.");
}

/* ---------------- records -> events ---------------- */

/* ---------------- the serial ports seen, one per handle ----------------
 * A port opened while Tick listens has its COM name from the call that opened it.  A port the program
 * had open before Tick attached is recorded by the hook as "COM?" with its handle; its open record
 * carries the device's name ("\Device\Serial0"), which the registry turns into "COM1".  When that
 * name cannot be found out, the port is "unknown (handle 0x1C4)": never another port's name. */
#define MAXPT 16
static struct {
    u32 handle;
    char name[32];          /* "COM1" or "unknown (handle 0x1C4)" */
    char id[24];            /* the session source: "com1", "com-h1c4" */
    char fmt[24];           /* "19200 8N1" */
    u32 in, out;
    DWORD t_in, t_out;      /* GetTickCount of the last bytes */
    int before;             /* opened before Tick attached */
    live_acc live;          /* bytes gathered for the live line */
} pt[MAXPT];

#define LIVE_QUIET_MS 150
static char live_text[100];     /* the newest live line: "COM1 -> SYST:ID?" */
static u32 live_seq;            /* changes with each new line */

static void live_set(const char *line)
{
    copy_str(live_text, line, sizeof live_text);
    live_seq++;
}

u32 listener_live(char *out, u32 cap)
{
    u32 seq;
    lock();
    copy_str(out, live_text, cap);
    seq = live_seq;
    unlock();
    return seq;
}

typedef LONG (WINAPI *REGOPENA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
typedef LONG (WINAPI *REGQUERYA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LONG (WINAPI *REGCLOSE)(HKEY);

/* "\Device\Serial0" -> "COM1" from HKLM\HARDWARE\DEVICEMAP\SERIALCOMM; 0 if not listed */
static int serialcomm_name(const char *dev, char *com, u32 cap)
{
    HMODULE adv;
    REGOPENA ro;
    REGQUERYA rq;
    REGCLOSE rc_;
    HKEY k;
    char v[32];
    DWORD type = 0, n = sizeof v - 1;
    int ok = 0;
    if (!dev[0] || !(adv = sys_library("advapi32.dll"))) return 0;
    ro = (REGOPENA)(void *)GetProcAddress(adv, "RegOpenKeyExA");
    rq = (REGQUERYA)(void *)GetProcAddress(adv, "RegQueryValueExA");
    rc_ = (REGCLOSE)(void *)GetProcAddress(adv, "RegCloseKey");
    if (ro && rq && rc_ && ro(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &k) == 0) {
        if (rq(k, dev, 0, &type, (LPBYTE)v, &n) == 0 && type == REG_SZ && n > 3) {
            v[n < sizeof v ? n : sizeof v - 1] = 0;
            if ((v[0] | 32) == 'c' && (v[1] | 32) == 'o' && (v[2] | 32) == 'm') { copy_str(com, v, cap); ok = 1; }
        }
        rc_(k);
    }
    return ok;
}

static void hex_upper(char *out, u32 v)
{
    static const char d[] = "0123456789ABCDEF";
    char t[9];
    int n = 0, i = 0;
    do { t[n++] = d[v & 15]; v >>= 4; } while (v && n < 8);
    while (n) out[i++] = t[--n];
    out[i] = 0;
}

static int port_slot(u32 handle, const char *name, int before)
{
    int i, j;
    char hx[12];
    for (i = 0; i < npt; i++)
        if (pt[i].handle == handle && !lstrcmpA(pt[i].name, name)) return i;
    for (i = 0; i < npt; i++)                       /* the same port opened again: same source */
        if (!lstrcmpA(pt[i].name, name) && name[0] == 'C') { pt[i].handle = handle; pt[i].before = before; return i; }
    if (npt >= MAXPT) return -1;
    i = npt++;
    memset(&pt[i], 0, sizeof pt[i]);
    live_init(&pt[i].live);
    pt[i].handle = handle;
    pt[i].before = before;
    copy_str(pt[i].name, name, sizeof pt[i].name);
    if (name[0] == 'C') {
        for (j = 0; name[j] && j < (int)sizeof pt[i].id - 1; j++)
            pt[i].id[j] = (char)(name[j] >= 'A' && name[j] <= 'Z' ? name[j] + 32 : name[j]);
        pt[i].id[j] = 0;
    } else {
        hex_upper(hx, handle);
        copy_str(pt[i].id, "com-h", sizeof pt[i].id);
        for (j = 0; hx[j]; j++) hx[j] = (char)(hx[j] >= 'A' ? hx[j] + 32 : hx[j]);
        lstrcatA(pt[i].id, hx);
    }
    return i;
}

/* the port a record belongs to; open records of ports opened before Tick attached name it */
static int port_of_record(const ring_rec *r, const u8 *p)
{
    int i;
    if (lstrcmpA(r->port, "COM?")) return port_slot(r->handle, r->port, 0);
    if (r->type != REC_OPEN)
        for (i = npt - 1; i >= 0; i--)
            if (pt[i].handle == r->handle) return i;
    {
        char dev[100], name[32], hx[12];
        u32 k = 0, j = 0;
        int before = 0;
        dev[0] = 0;
        if (r->type == REC_OPEN) {
            while (k < r->dlen && p[k]) k++;
            before = k >= 14 && !memcmp(p, "(opened before", 14);
            for (k++; k < r->dlen && p[k] && j < sizeof dev - 1; k++) dev[j++] = (char)p[k];
            dev[j] = 0;
        }
        if (!serialcomm_name(dev, name, sizeof name)) {
            hex_upper(hx, r->handle);
            copy_str(name, "unknown (handle 0x", sizeof name);
            lstrcatA(name, hx);
            lstrcatA(name, ")");
        }
        return port_slot(r->handle, name, before);
    }
}

/* what the finder found the program talking to: "10.10.0.1:808", "COM1" */
void listener_main(const char *name)
{
    lock();
    conn_main(name);
    unlock();
}

int listener_quiet(char *name, u32 cap)
{
    int q;
    lock();
    q = conn_quiet(name, cap);
    unlock();
    return q;
}

int listener_conns(conn *out, int max, u32 *total, char *peer, u32 cap, int *peers)
{
    int n;
    lock();
    n = conn_rows(out, max, GetTickCount());
    *total = conn_total(peer, cap, peers);
    unlock();
    return n;
}

int listener_ports(tick_port *out, int max)
{
    int i, n = 0;
    lock();
    for (i = 0; i < npt && n < max; i++, n++) {
        copy_str(out[n].name, pt[i].name, sizeof out[n].name);
        copy_str(out[n].fmt, pt[i].fmt, sizeof out[n].fmt);
        out[n].in = pt[i].in;
        out[n].out = pt[i].out;
        out[n].t_in = pt[i].t_in;
        out[n].t_out = pt[i].t_out;
        out[n].before = pt[i].before;
    }
    unlock();
    return n;
}

static void ensure_source(int slot)
{
    const char *id = pt[slot].id, *port = pt[slot].name;
    sbuf b, u;
    if (session_has_source(id)) return;
    sb_init(&b, 200);
    sb_init(&u, 64);
    ansi_to_utf8(&u, prog_name);
    sb_str(&b, "{\"id\": \"");
    sb_str(&b, id);
    sb_str(&b, "\", \"kind\": \"api-serial\", \"label\": ");
    {
        sbuf l;
        sb_init(&l, 64);
        sb_str(&l, port);
        sb_str(&l, " (");
        sb_mem(&l, u.p, u.len);
        sb_putc(&l, ')');
        sb_json(&b, l.p, l.len);
        sb_free(&l);
    }
    sb_str(&b, ", \"port\": ");
    sb_jsonz(&b, port);
    sb_str(&b, ", \"process\": ");
    sb_json(&b, u.p ? u.p : "", u.len);
    sb_putc(&b, '}');
    session_add_source(id, b.p);
    sb_free(&b);
    sb_free(&u);
    if (lstrlenA(ports_seen) + lstrlenA(port) + 3 < (int)sizeof ports_seen) {
        int i, n = lstrlenA(ports_seen), found = 0;
        for (i = 0; i + lstrlenA(port) <= n; i++)
            if (!memcmp(ports_seen + i, port, (u32)lstrlenA(port))) found = 1;
        if (!found) {
            if (n) lstrcatA(ports_seen, ", ");
            lstrcatA(ports_seen, port);
        }
    }
}

/* ,"src":"com1","port":"COM1","handle":"0x1C4   (the caller closes the string) */
static void put_src(sbuf *b, const char *id, const char *port, const char *hx)
{
    sb_str(b, ",\"src\":\"");
    sb_str(b, id);
    sb_str(b, "\",\"port\":\"");
    sb_str(b, port);
    sb_str(b, "\",\"handle\":\"0x");
    sb_str(b, hx);
}

static const char *call_name(u32 type, u32 c)
{
    if (type == REC_READ) return c == 3 ? "GetOverlappedResult" : c == 4 ? "ReadFile (overlapped, seen late)" : "ReadFile";
    if (type == REC_WRITE) return c == 5 ? "TransmitCommChar" : "WriteFile";
    return "";
}

static void put_onoff(sbuf *b, const char *key, int on)
{
    sb_str(b, ",\"");
    sb_str(b, key);
    sb_str(b, on ? "\":\"on\"" : "\":\"off\"");
}

/* how many of these bytes really went out; outcome: of the whole send (r->a: where in it they are) */
static void book_send(ring_rec *r, u32 outcome)
{
    u32 n = r->dlen - (u32)sizeof(tick_net), left = outcome > r->a ? outcome - r->a : 0;
    if (outcome == 0xffffffffu) return;                     /* still on its way: "pending" */
    if (n > left) n = left;
    r->dlen = (u32)sizeof(tick_net) + n;
    r->a = r->b = n;
}

static void record_to_event(const ring_rec *r, const u8 *p)
{
    const char *port;
    sbuf b;
    char id[24], hx[12];
    int slot;
    u64 t = (r->flags & RECF_QPC) ? clock_qpc_to_us(r->t) : clock_ft_to_us(r->t);
    if (recev_net(r, p, t, 0, prog_utf8, &rc) || recev_usb(r, p, t, 0, prog_utf8, &rc)) {
        u32 back = conn_record(r, p, 0, GetTickCount());   /* counted as sent before, but did not go out */
        rc.net_out -= back < rc.net_out ? back : rc.net_out;
        return;
    }
    sb_init(&b, 256 + r->dlen * 2);
    if (r->type == REC_TEXT || r->type == REC_ERROR) {
        ev_begin(&b, t, r->type == REC_TEXT ? "status" : "error");
        sb_str(&b, ",\"text\":");
        sb_json(&b, (const char *)p, r->dlen);
        ev_end(&b);
        sb_free(&b);
        return;
    }
    if (!r->port[0]) { sb_free(&b); return; }
    if ((slot = port_of_record(r, p)) < 0) { sb_free(&b); return; }
    port = pt[slot].name;
    ensure_source(slot);
    copy_str(id, pt[slot].id, sizeof id);
    hex_upper(hx, r->handle);
    switch (r->type) {
    case REC_OPEN:
        ev_begin(&b, t, "open");
        put_src(&b, id, port, hx);
        sb_str(&b, "\",\"path\":");
        {
            u32 k = 0;
            while (k < r->dlen && p[k]) k++;
            sb_json(&b, (const char *)p, k);
            if (k + 1 < r->dlen) { sb_str(&b, ",\"device\":"); sb_json(&b, (const char *)p + k + 1, r->dlen - k - 1); }
        }
        sb_str(&b, r->a ? ",\"ok\":true" : ",\"ok\":false");
        if (!r->a) { sb_str(&b, ",\"error\":"); sb_u32(&b, r->b); }
        if (r->c & FILE_FLAG_OVERLAPPED) sb_str(&b, ",\"overlapped\":true");
        break;
    case REC_CLOSE:
        ev_begin(&b, t, "close");
        put_src(&b, id, port, hx); sb_putc(&b, '"');
        break;
    case REC_READ:
    case REC_WRITE:
        conn_record(r, p, port, GetTickCount());
        ev_begin(&b, t, "data");
        put_src(&b, id, port, hx);
        sb_str(&b, r->type == REC_READ ? "\",\"dir\":\"in\",\"hex\":\"" : "\",\"dir\":\"out\",\"hex\":\"");
        sb_hexbytes(&b, p, r->dlen);
        sb_str(&b, "\",\"call\":\"");
        sb_str(&b, call_name(r->type, r->c));
        sb_str(&b, "\",\"n\":");
        sb_u32(&b, r->dlen);
        {
            char line[100];
            if (live_add(&pt[slot].live, pt[slot].name, r->type == REC_WRITE, p, r->dlen, GetTickCount(), line, sizeof line))
                live_set(line);
        }
        if (r->type == REC_READ) {
            sb_str(&b, ",\"req\":"); sb_u32(&b, r->a);
            bytes_in += r->dlen;
            pt[slot].in += r->dlen;
            pt[slot].t_in = GetTickCount();
        } else {
            bytes_out += r->dlen;
            pt[slot].out += r->dlen;
            pt[slot].t_out = GetTickCount();
            if (r->b == 0xffffffffu) sb_str(&b, ",\"pending\":true");
            else if (r->b != r->dlen) { sb_str(&b, ",\"written\":"); sb_u32(&b, r->b); }
        }
        break;
    case REC_DCB:
        if (r->dlen >= sizeof(DCB)) {
            const DCB *d = (const DCB *)p;
            static const char *rts[4] = {"off", "on", "handshake", "toggle"};
            static const char *dtr[4] = {"off", "on", "handshake", "?"};
            static const char par[5] = {'N', 'O', 'E', 'M', 'S'};
            ev_begin(&b, t, "config");
            put_src(&b, id, port, hx);
            sb_str(&b, "\",\"call\":\"SetCommState\",\"baud\":"); sb_u32(&b, d->BaudRate);
            sb_str(&b, ",\"bits\":"); sb_u32(&b, d->ByteSize);
            sb_str(&b, ",\"parity\":\""); sb_putc(&b, d->Parity < 5 ? par[d->Parity] : '?');
            sb_str(&b, "\",\"stop\":"); sb_str(&b, d->StopBits == 0 ? "1" : d->StopBits == 1 ? "1.5" : "2");
            sb_str(&b, ",\"rts\":\""); sb_str(&b, rts[d->fRtsControl & 3]);
            sb_str(&b, "\",\"dtr\":\""); sb_str(&b, dtr[d->fDtrControl & 3]);
            sb_putc(&b, '"');
            if (d->fOutxCtsFlow) sb_str(&b, ",\"cts_flow\":true");
            if (d->fOutxDsrFlow) sb_str(&b, ",\"dsr_flow\":true");
            if (d->fOutX || d->fInX) {
                sb_str(&b, ",\"xonxoff\":\"");
                sb_str(&b, d->fOutX && d->fInX ? "both" : d->fOutX ? "out" : "in");
                sb_str(&b, "\",\"xon\":"); sb_u32(&b, (u8)d->XonChar);
                sb_str(&b, ",\"xoff\":"); sb_u32(&b, (u8)d->XoffChar);
            }
            if (r->c) sb_str(&b, ",\"current\":true");     /* read from the port when attaching */
            if (r->a) {                                     /* plain words for the window */
                sbuf w;
                sb_init(&w, 120);
                sb_str(&w, port);
                sb_str(&w, ": ");
                {
                    sbuf f;
                    sb_init(&f, 24);
                    sb_u32(&f, d->BaudRate);
                    sb_putc(&f, ' ');
                    sb_u32(&f, d->ByteSize);
                    sb_putc(&f, d->Parity < 5 ? par[d->Parity] : '?');
                    sb_str(&f, d->StopBits == 0 ? "1" : d->StopBits == 1 ? "1.5" : "2");
                    copy_str(pt[slot].fmt, f.p ? f.p : "", sizeof pt[slot].fmt);
                    sb_free(&f);
                }
                sb_u32(&w, d->BaudRate);
                sb_str(&w, " baud, ");
                sb_u32(&w, d->ByteSize);
                sb_putc(&w, d->Parity < 5 ? par[d->Parity] : '?');
                sb_str(&w, d->StopBits == 0 ? "1" : d->StopBits == 1 ? "1.5" : "2");
                if ((d->fRtsControl & 3) == 2 || d->fOutxCtsFlow) sb_str(&w, ", hardware handshake (RTS/CTS)");
                else if ((d->fDtrControl & 3) == 2 || d->fOutxDsrFlow) sb_str(&w, ", hardware handshake (DTR/DSR)");
                else if (d->fOutX || d->fInX) sb_str(&w, ", XON/XOFF handshake");
                else sb_str(&w, ", no handshake");
                copy_str(port_desc, w.p ? w.p : "", sizeof port_desc);
                sb_free(&w);
            }
            if (!r->a) sb_str(&b, ",\"ok\":false");
        } else { sb_free(&b); return; }
        break;
    case REC_TIMEOUTS:
        if (r->dlen >= sizeof(COMMTIMEOUTS)) {
            const COMMTIMEOUTS *c = (const COMMTIMEOUTS *)p;
            ev_begin(&b, t, "config");
            put_src(&b, id, port, hx);
            sb_str(&b, "\",\"call\":\"SetCommTimeouts\",\"timeouts\":{\"read_interval\":");
            sb_u32(&b, c->ReadIntervalTimeout);
            sb_str(&b, ",\"read_total_multiplier\":"); sb_u32(&b, c->ReadTotalTimeoutMultiplier);
            sb_str(&b, ",\"read_total_constant\":"); sb_u32(&b, c->ReadTotalTimeoutConstant);
            sb_str(&b, ",\"write_total_multiplier\":"); sb_u32(&b, c->WriteTotalTimeoutMultiplier);
            sb_str(&b, ",\"write_total_constant\":"); sb_u32(&b, c->WriteTotalTimeoutConstant);
            sb_putc(&b, '}');
        } else { sb_free(&b); return; }
        break;
    case REC_ESCAPE:
        ev_begin(&b, t, "config");
        put_src(&b, id, port, hx);
        sb_str(&b, r->a == SETBREAK || r->a == CLRBREAK ? "\",\"call\":\"SetCommBreak\"" : "\",\"call\":\"EscapeCommFunction\"");
        switch (r->a) {
        case SETDTR: put_onoff(&b, "dtr", 1); break;
        case CLRDTR: put_onoff(&b, "dtr", 0); break;
        case SETRTS: put_onoff(&b, "rts", 1); break;
        case CLRRTS: put_onoff(&b, "rts", 0); break;
        case SETXOFF: sb_str(&b, ",\"xoff_sent\":true"); break;
        case SETXON: sb_str(&b, ",\"xon_sent\":true"); break;
        case SETBREAK: put_onoff(&b, "break", 1); break;
        case CLRBREAK: put_onoff(&b, "break", 0); break;
        default: sb_str(&b, ",\"function\":"); sb_u32(&b, r->a);
        }
        if (!r->b) sb_str(&b, ",\"ok\":false");
        break;
    case REC_PURGE:
        ev_begin(&b, t, "call");
        put_src(&b, id, port, hx);
        sb_str(&b, "\",\"call\":\"PurgeComm\",\"flags\":\"0x"); sb_hex32(&b, r->a, 2); sb_putc(&b, '"');
        break;
    case REC_SETUP:
        ev_begin(&b, t, "call");
        put_src(&b, id, port, hx);
        sb_str(&b, "\",\"call\":\"SetupComm\",\"in_queue\":"); sb_u32(&b, r->a);
        sb_str(&b, ",\"out_queue\":"); sb_u32(&b, r->b);
        break;
    case REC_IOCTL:
        ev_begin(&b, t, "call");
        put_src(&b, id, port, hx);
        sb_str(&b, "\",\"call\":\"DeviceIoControl\",\"code\":\"0x"); sb_hex32(&b, r->a, 8);
        sb_str(&b, "\",\"in\":\"");
        sb_hexbytes(&b, p, r->b <= r->dlen ? r->b : 0);
        sb_str(&b, "\",\"out\":\"");
        if (r->b + r->c <= r->dlen) sb_hexbytes(&b, p + r->b, r->c);
        sb_putc(&b, '"');
        break;
    default:
        sb_free(&b);
        return;
    }
    ev_end(&b);
    sb_free(&b);
}

/* empties the ring; with 'most' bytes at one go, so that the window's look at the counters is not kept waiting:
 * 1 if there may be more */
static int drain(u32 most)
{
    u32 n, sum = 0;
    if (!ring) return 0;
    while (sum < most) {
        ring_rec *r = (ring_rec *)recbuf;
        u32 outcome = 0xffffffffu;
        int k = ring_sent(&rd, ring, &outcome);
        /* a send recorded before its call: the call says in a moment how much went out (not when the ring fills up) */
        if (k == 2 && most != 0xffffffffu && ring->reserve - ring->tail < ring->size / 4) {
            if (!rd.held || rd.held_at != ring->tail) { rd.held = 1; rd.held_at = ring->tail; rd.held_since = GetTickCount(); }
            if (GetTickCount() - rd.held_since < 60) return 0;
        }
        rd.held = 0;
        if ((n = ring_get(ring, recbuf, RING_MAXREC + 256)) == 0) break;
        hook_seen = 1;
        sum += n;
        if (n >= sizeof(ring_rec) && session_active() && r->dlen <= n - sizeof(ring_rec)) {
            if (k == 1 && r->type == REC_NET_SEND && r->dlen >= sizeof(tick_net)) book_send(r, outcome);
            if (r->type != REC_NET_SEND || r->dlen != sizeof(tick_net)) record_to_event(r, recbuf + sizeof(ring_rec));
        }
    }
    recev_lost(ring->drops, &last_drops, 0);
    return sum >= most;
}

static void cleanup(void)
{
    if (ring) {
        ring->active = 0;
        recev_lost(ring->drops, &last_drops, 1);
        UnmapViewOfFile(ring);
        ring = 0;
    }
    if (hmap) { CloseHandle(hmap); hmap = 0; }
    if (hstubmap) { CloseHandle(hstubmap); hstubmap = 0; }
    if (hproc) { CloseHandle(hproc); hproc = 0; }
}

static DWORD WINAPI reader(LPVOID arg)
{
    DWORD unfinished_since = 0;
    int more = 0;
    (void)arg;
    for (;;) {
        DWORD w = WaitForSingleObject(hproc, more ? 0 : 25);
        u32 tail;
        lock();
        tail = ring ? ring->tail : 0;
        more = drain(w == WAIT_OBJECT_0 || stop_reader ? 0xffffffffu : 1u << 20);
        if (w == WAIT_OBJECT_0)             /* a thread was ended inside a record: what came after it still counts */
            while (ring && ring->tail != ring->reserve) { ring_skip(ring); drain(0xffffffffu); }
        {
            char line[100];
            int k;
            for (k = 0; k < npt; k++)
                if (live_idle(&pt[k].live, pt[k].name, GetTickCount(), LIVE_QUIET_MS, line, sizeof line)) live_set(line);
        }
        /* a record reserved but never finished (writer thread killed): skip it after 2 s */
        if (ring && ring->tail == tail && ring->tail != ring->reserve) {
            if (!unfinished_since) unfinished_since = GetTickCount();
            else if (GetTickCount() - unfinished_since > 2000) { ring_skip(ring); unfinished_since = 0; }
        } else unfinished_since = 0;
        if (!stop_reader) check_reported(w == WAIT_OBJECT_0);
        if (w == WAIT_OBJECT_0 || stop_reader) {
            if (w == WAIT_OBJECT_0) {
                DWORD code = 0;
                sbuf b;
                GetExitCodeProcess(hproc, &code);
                sb_init(&b, 300);
                sb_str(&b, prog_name);
                sb_str(&b, " ended (exit code ");
                sb_u32(&b, code);
                sb_putc(&b, ')');
                if (session_active()) ev_status("status", b.p);
                sb_free(&b);
            } else if (session_active()) {
                sbuf b;
                sb_init(&b, 300);
                sb_str(&b, "Tick stopped listening to ");
                sb_str(&b, prog_name);
                sb_str(&b, " (the program keeps running)");
                ev_status("status", b.p);
                sb_free(&b);
            }
            cleanup();
            running = 0;
            set_status();
            unlock();
            PostMessageA(g_hwnd, WM_TICK_LISTENER, 0, 0);
            return 0;
        }
        set_status();
        unlock();
    }
}

void listener_session_changed(void)
{
    lock();
    if (session_active()) conn_clear();
    fail_how = 0;                       /* a new recording */
    if (ring) ring->active = session_active() ? 1 : 0;
    set_status();
    unlock();
}

void listener_pause(void)
{
    lock();
    if (ring) {
        DWORD t0 = GetTickCount();
        ring->active = 0;
        drain(0xffffffffu);
        while (ring->tail != ring->reserve && GetTickCount() - t0 < 200) {      /* a hook is just finishing one */
            Sleep(1);
            drain(0xffffffffu);
        }
        recev_lost(ring->drops, &last_drops, 1);
    }
    set_status();
    unlock();
}

void listener_detach_all(void)
{
    HANDLE t;
    if (!hthread_reader) return;
    lock();
    if (ring) ring->active = 0;
    stop_reader = 1;
    t = hthread_reader;
    unlock();
    WaitForSingleObject(t, 10000);
    CloseHandle(t);
    hthread_reader = 0;
}

/* ---------------- injection ---------------- */

/* write one of Tick's embedded files (TickHook.dll, TickHook64.dll,
 * TickHelper64.exe) into <session>\tick\ */
static int extract_res_to(int id, const char *name, const char *dir, char *path)
{
    HRSRC r = FindResourceA(0, MAKEINTRESOURCEA(id), (LPCSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(0, r) : 0;
    void *p = g ? LockResource(g) : 0;
    DWORD n = r ? SizeofResource(0, r) : 0;
    HANDLE h;
    DWORD w;
    if (!p || !n || lstrlenA(dir) + lstrlenA(name) + 2 >= MAX_PATH) return 0;
    copy_str(path, dir, MAX_PATH);
    lstrcatA(path, name);
    /* already there, the same bytes: leave it (rewriting it makes a virus scanner check it again, and
     * Windows refuses to start it meanwhile: seen on Windows 11, "access denied") */
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (h != INVALID_HANDLE_VALUE) {
        int same = 0;
        if (GetFileSize(h, 0) == n) {
            u8 *buf = rt_alloc(n);
            if (buf) {
                DWORD got = 0;
                same = ReadFile(h, buf, n, &got, 0) && got == n && !memcmp(buf, p, n);
                rt_free(buf);
            }
        }
        CloseHandle(h);
        if (same) return 1;
    }
    h = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        /* still in use by an earlier program of this session: fine if it is there */
        return GetFileAttributesA(path) != 0xffffffffu;
    }
    if (!WriteFile(h, p, n, &w, 0) || w != n) { CloseHandle(h); return 0; }
    CloseHandle(h);
    return 1;
}

static int extract_res(int id, const char *name, char *path)
{
    char dir[MAX_PATH];
    session_mkdir("tick");
    copy_str(dir, session_dir(), MAX_PATH);
    if (lstrlenA(dir) + 6 >= MAX_PATH) return 0;
    lstrcatA(dir, "tick\\");
    return extract_res_to(id, name, dir, path);
}

static int extract_dll(char *path) { return extract_res(IDR_HOOKDLL, "TickHook.dll", path); }

/* surveyui.c: TickHelper64.exe into a folder of its own (dir ends with a backslash) */
int listener_extract_to(int id, const char *name, const char *dir, char *path) { return extract_res_to(id, name, dir, path); }

/* for finder.c: TickHelper64.exe into <session>\tick\ */
int listener_extract(int id, const char *name, char *path) { return extract_res(id, name, path); }

/* ---------------- 64-bit Windows ---------------- */

typedef BOOL (WINAPI *ISWOW64)(HANDLE, PBOOL);

/* is this process (proc) a 32-bit one on 64-bit Windows? -1 = cannot tell */
static int wow64(HANDLE proc)
{
    ISWOW64 f = (ISWOW64)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "IsWow64Process");
    BOOL w = FALSE;
    if (!f) return 0;               /* before XP SP2: no 64-bit Windows */
    if (!f(proc, &w)) return -1;
    return w != 0;
}

/* 64-bit programs: TickHelper64.exe does what Tick cannot do from 32 bits */
static int run_helper64(const char *args, char *dll)
{
    char helper[MAX_PATH];
    sbuf cmd;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD code = 99;
    if (!extract_res(IDR_HOOK64, "TickHook64.dll", dll) || !extract_res(IDR_HELPER64, "TickHelper64.exe", helper))
        return 0;
    sb_init(&cmd, 600);
    sb_putc(&cmd, '"'); sb_str(&cmd, helper); sb_str(&cmd, "\" ");
    sb_str(&cmd, args);
    sb_str(&cmd, " \""); sb_str(&cmd, dll); sb_putc(&cmd, '"');
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(0, cmd.p, 0, 0, FALSE, 0x08000000 /* CREATE_NO_WINDOW */, 0, 0, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    sb_free(&cmd);
    return code == 0;
}

static void put32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

/* code at 0, data at 96: LoadLibraryA, GetProcAddress, return EIP, "TickInit", path */
static u32 build_stub(u8 *s, u32 remote, const char *dll, u32 ret_eip, int thread_proc)
{
    u32 d = remote + 96, i = 0;
    HMODULE k = GetModuleHandleA("kernel32.dll");
    s[i++] = 0x9c;                                  /* pushfd */
    s[i++] = 0x60;                                  /* pushad */
    s[i++] = 0x68; put32(s + i, d + 24); i += 4;    /* push path */
    s[i++] = 0xff; s[i++] = 0x15; put32(s + i, d); i += 4;          /* call [LoadLibraryA] */
    s[i++] = 0x85; s[i++] = 0xc0;                   /* test eax,eax */
    s[i++] = 0x74; s[i++] = 0x12;                   /* jz skip */
    s[i++] = 0x68; put32(s + i, d + 12); i += 4;    /* push "TickInit" */
    s[i++] = 0x50;                                  /* push eax */
    s[i++] = 0xff; s[i++] = 0x15; put32(s + i, d + 4); i += 4;      /* call [GetProcAddress] */
    s[i++] = 0x85; s[i++] = 0xc0;                   /* test eax,eax */
    s[i++] = 0x74; s[i++] = 0x02;                   /* jz skip */
    s[i++] = 0xff; s[i++] = 0xd0;                   /* call eax (TickInit) */
    s[i++] = 0x61;                                  /* skip: popad */
    s[i++] = 0x9d;                                  /* popfd */
    if (thread_proc) {
        s[i++] = 0x31; s[i++] = 0xc0;               /* xor eax,eax */
        s[i++] = 0xc2; s[i++] = 0x04; s[i++] = 0x00; /* ret 4 */
    } else {
        s[i++] = 0xff; s[i++] = 0x25; put32(s + i, d + 8); i += 4;  /* jmp [return EIP] */
    }
    put32(s + 96, (u32)(UINT_PTR)GetProcAddress(k, "LoadLibraryA"));
    put32(s + 100, (u32)(UINT_PTR)GetProcAddress(k, "GetProcAddress"));
    put32(s + 104, ret_eip);
    memcpy(s + 108, "TickInit", 9);
    copy_str((char *)s + 120, dll, MAX_PATH);
    return 120 + (u32)lstrlenA(dll) + 1;
}

typedef LPVOID (WINAPI *VALLOCEX)(HANDLE, LPVOID, SIZE_T, DWORD, DWORD);
typedef HANDLE (WINAPI *CREMOTETHREAD)(HANDLE, LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);

/* memory for the stub inside the target: VirtualAllocEx on NT, shared
 * memory (visible in every process) on Windows 9x */
static u32 remote_mem(HANDLE proc, u32 size, u8 **local9x)
{
    VALLOCEX va = (VALLOCEX)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "VirtualAllocEx");
    *local9x = 0;
    if (va) return (u32)(UINT_PTR)va(proc, 0, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    hstubmap = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0, size, 0);
    if (!hstubmap) return 0;
    *local9x = MapViewOfFile(hstubmap, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    return (u32)(UINT_PTR)*local9x;
}

static int write_remote(HANDLE proc, u32 addr, u8 *local9x, const void *p, u32 n)
{
    DWORD w = 0;
    if (local9x) { memcpy(local9x, p, n); return 1; }
    return WriteProcessMemory(proc, (LPVOID)(UINT_PTR)addr, p, n, &w) && w == n;
}

static char ring_note[200];             /* about a hook left from an older Tick (make_ring) */

static int make_ring(DWORD pid, int mode)
{
    sbuf b;
    int existed;
    u32 old, size = RING_DATA;
    sb_init(&b, 32);
    sb_str(&b, "TickRing_");
    sb_u32(&b, pid);
    for (;;) {
        hmap = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0, sizeof(ring_hdr) + size, b.p);
        existed = hmap && GetLastError() == ERROR_ALREADY_EXISTS;
        ring = hmap ? MapViewOfFile(hmap, FILE_MAP_ALL_ACCESS, 0, 0, 0) : 0;
        if (ring || size == RING_SMALL) break;
        if (hmap) CloseHandle(hmap);
        size = RING_SMALL;                  /* a PC short of memory */
    }
    sb_free(&b);
    if (!ring) {
        if (hmap) { CloseHandle(hmap); hmap = 0; }
        return 0;
    }
    if (existed) {      /* made by an earlier Tick, perhaps smaller: what it holds, not what was asked for */
        MEMORY_BASIC_INFORMATION mi;
        if (VirtualQuery(ring, &mi, sizeof mi) != sizeof mi || mi.RegionSize < sizeof(ring_hdr) + RING_SMALL) size = 0;
        else if (ring->magic == RING_MAGIC && ring->size >= RING_SMALL && !(ring->size & (ring->size - 1)) &&
                 ring->size <= mi.RegionSize - sizeof(ring_hdr)) size = ring->size;    /* the hook may see only this much */
        else size = RING_SMALL;
        if (!size) { UnmapViewOfFile(ring); ring = 0; CloseHandle(hmap); hmap = 0; return 0; }
    }
    /* Tick listened to this program before: that Tick's hook is still loaded and writes into this ring in its
     * own layout (the hook of this Tick then stays out of the way). Keep that layout, or nothing is readable. */
    old = existed && ring->magic == RING_MAGIC ? ring->version : 0;
    if (old && old != 1 && old != RING_VERSION) {
        copy_str(ring_note, "A listener from a different Tick version is still loaded in this program and cannot be read: "
                 "close and restart the program (on a DOS program: NTVDM, or restart the PC).", sizeof ring_note);
        old = RING_VERSION;
    } else if (old == 1)
        copy_str(ring_note, "The listener from an older Tick (0.5-0.7) is still loaded in this program: reading its records.",
                 sizeof ring_note);
    else ring_note[0] = 0;
    if (!recbuf && !(recbuf = rt_alloc(RING_MAXREC + 256))) return 0;
    if (old && (old == 1 || old == RING_VERSION) && ring->size == size) {
        /* a hook in the program may be writing a record this moment: leave the ring's bookkeeping as it is and
         * only take out what an earlier recording left */
        DWORD t0 = GetTickCount();
        ring->active = 0;
        while (ring->tail != ring->reserve && GetTickCount() - t0 < 2000)
            if (!ring_get(ring, recbuf, RING_MAXREC + 256)) Sleep(1);
        while (ring->tail != ring->reserve) ring_skip(ring);     /* its thread was ended: as in reader() */
        if (old == RING_VERSION) {
            memset(ring->dev_handle, 0, sizeof ring->dev_handle);
            memset(ring->dev_name, 0, sizeof ring->dev_name);
        }
    } else ring_init_version(ring, size, old == 1 ? 1 : RING_VERSION);
    hook_seen = old != 0;               /* an earlier Tick's hook is in the program already */
    ring->tick_pid = GetCurrentProcessId();
    ring->target_pid = pid;
    target_pid = pid;
    ring->pad[0] = (u32)mode;             /* 1 started by Tick, 2 attached */
    ring->pad[2] = (g_cfg.rec_serial ? 0 : KIND_SERIAL) | (g_cfg.rec_net ? 0 : KIND_NET) | (g_cfg.rec_usb ? 0 : KIND_USB) |
                   (g_cfg.rec_card ? 0 : KIND_CARD);
    if (mode == 2 && dev_hint_handle && ring->version == RING_VERSION) {   /* attached: the card's device the finder saw open */
        ring->dev_handle[0] = dev_hint_handle;
        copy_str(ring->dev_name[0], dev_hint_name, sizeof ring->dev_name[0]);
        ring->dev_seq = GetTickCount() | 1;     /* new each time: a hook left from an earlier listen sees it too */
    }
    recev_reset();
    conn_reset();
    memset(&rc, 0, sizeof rc);
    memset(&rd, 0, sizeof rd);
    {
        sbuf u;
        sb_init(&u, 100);
        ansi_to_utf8(&u, prog_name);
        copy_str(prog_utf8, u.p ? u.p : "", sizeof prog_utf8);
        sb_free(&u);
    }
    last_drops = ring->drops;
    ring->active = session_active() ? 1 : 0;
    bytes_in = bytes_out = 0;
    ports_seen[0] = 0;
    port_desc[0] = 0;
    npt = 0;
    live_text[0] = 0;
    live_seq++;
    if (!recbuf) recbuf = rt_alloc(RING_MAXREC + 256);
    return recbuf != 0;
}

static void start_reader(void)
{
    DWORD id;
    if (hthread_reader) CloseHandle(hthread_reader);   /* the previous program's reader, ended */
    stop_reader = 0;
    running = 1;
    fail_how = 0;
    listen_t0 = GetTickCount();
    set_status();
    hthread_reader = CreateThread(0, 0, reader, 0, 0, &id);
    PostMessageA(g_hwnd, WM_TICK_LISTENER, 0, 0);
}

static void base_name(char *out, const char *path)
{
    const char *b = path, *p;
    for (p = path; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    copy_str(out, b, MAX_PATH);
}

/* copy the program's small settings files (*.ini, *.cfg, ...) into files/ */
static void copy_settings(const char *exe)
{
    static const char *pat[] = {"*.ini", "*.cfg", "*.cnf", "*.conf", "*.set", "*.par", "*.prm"};
    char dir[MAX_PATH], src[MAX_PATH], dst[MAX_PATH];
    int i, k, n = 0;
    copy_str(dir, exe, MAX_PATH);
    for (k = lstrlenA(dir); k > 0 && dir[k - 1] != '\\'; k--) ;
    dir[k] = 0;
    if (!k) return;
    for (i = 0; i < (int)(sizeof pat / sizeof pat[0]); i++) {
        WIN32_FIND_DATAA fd;
        HANDLE f;
        copy_str(src, dir, MAX_PATH);
        lstrcatA(src, pat[i]);
        f = FindFirstFileA(src, &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.nFileSizeHigh || fd.nFileSizeLow > (1u << 20)) continue;
            if (n == 0) session_mkdir("files");
            copy_str(src, dir, MAX_PATH);
            lstrcatA(src, fd.cFileName);
            copy_str(dst, session_dir(), MAX_PATH);
            lstrcatA(dst, "files\\");
            lstrcatA(dst, fd.cFileName);
            if (CopyFileA(src, dst, TRUE)) n++;
        } while (n < 100 && FindNextFileA(f, &fd));
        FindClose(f);
    }
    if (n) {
        sbuf b;
        sb_init(&b, 100);
        sb_str(&b, "Copied ");
        sb_u32(&b, (u32)n);
        sb_str(&b, " settings file(s) of the program into files/ (before it started)");
        ev_status("status", b.p);
        sb_free(&b);
    }
}

/* machine of a Windows program: 0x14c (32-bit x86), 0x8664 (x64), 0 (not a PE program) */
static u32 exe_machine(const char *exe)
{
    u8 h[1024];
    DWORD n = 0;
    u32 off;
    HANDLE f = CreateFileA(exe, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return 0;
    ReadFile(f, h, sizeof h, &n, 0);
    CloseHandle(f);
    if (n < 64 || h[0] != 'M' || h[1] != 'Z') return 0;
    off = h[60] | h[61] << 8 | h[62] << 16 | (u32)h[63] << 24;
    if (off + 6 > n) return 0;
    if (h[off] != 'P' || h[off + 1] != 'E' || h[off + 2] || h[off + 3]) return 0;
    return h[off + 4] | (u32)h[off + 5] << 8;
}

/* Tick itself (another copy, or TickEyes): never started or listened to by Tick.  Its listener would hook
 * that Tick's own calls, and an injection from there would hand the next program addresses that are not
 * valid in it (seen on Windows 10: the program crashed). */
static int is_tick(const char *path)
{
    const char *b = path, *p;
    char me[MAX_PATH];
    for (p = path; *p; p++) if (*p == '\\' || *p == '/') b = p + 1;
    if (!lstrcmpiA(b, "Tick.exe") || !lstrcmpiA(b, "TickEyes.exe") || !lstrcmpiA(b, "TickHelper64.exe")) return 1;
    if (GetModuleFileNameA(0, me, sizeof me)) {
        const char *m = me;
        for (p = me; *p; p++) if (*p == '\\' || *p == '/') m = p + 1;
        if (!lstrcmpiA(b, m)) return 1;
    }
    return 0;
}

static int start_listening(const char *exe, const char *args, const char *workdir, char *err, u32 errcap)
{
    char dll[MAX_PATH], dir[MAX_PATH];
    sbuf cmd;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    CONTEXT ctx;
    u8 stub[512], *local9x;
    u32 remote, n;
    int k, x64;
    u32 machine = exe_machine(exe);

    if (running) { fail_next = NOLISTEN_NO; copy_str(err, "Tick is already listening to a program.", errcap); return 0; }
    if (is_tick(exe)) { fail_next = NOLISTEN_NO; copy_str(err, "That is Tick itself.", errcap); return 0; }
    port_hint[0] = 0;                   /* started by Tick: the hook sees the port being opened */
    x64 = machine == 0x8664;
    if (x64 && wow64(GetCurrentProcess()) != 1) {
        fail_next = NOLISTEN_KIND;
        copy_str(err, "This is a 64-bit program, but this Windows is not 64-bit.", errcap);
        return 0;
    }
    if (machine != 0x14c && !x64) {
        fail_next = NOLISTEN_KIND;
        copy_str(err, "This is not a Windows program Tick can listen to (DOS, 16-bit or another processor?). "
                 "Start it normally; Tick still records the screen.", errcap);
        return 0;
    }
    lock();
    cleanup();
    copy_str(prog_path, exe, MAX_PATH);
    base_name(prog_name, exe);
    if (g_cfg.copy_settings) copy_settings(exe);
    if (!x64 && !extract_dll(dll)) {
        unlock();
        copy_str(err, "Could not write TickHook.dll into the session folder.", errcap);
        return 0;
    }
    if (workdir && *workdir) copy_str(dir, workdir, MAX_PATH);     /* the shortcut's "Start in" */
    else {
        copy_str(dir, exe, MAX_PATH);
        for (k = lstrlenA(dir); k > 0 && dir[k - 1] != '\\'; k--) ;
        dir[k > 0 ? k - 1 : 0] = 0;
        if (k == 3) { dir[2] = '\\'; dir[3] = 0; }  /* "C:\" */
    }
    sb_init(&cmd, 512);
    sb_putc(&cmd, '"');
    sb_str(&cmd, exe);
    sb_putc(&cmd, '"');
    if (args && *args) { sb_putc(&cmd, ' '); sb_str(&cmd, args); }
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessA(0, cmd.p, 0, 0, FALSE, CREATE_SUSPENDED, 0, dir[0] ? dir : 0, &si, &pi)) {
        sb_free(&cmd);
        unlock();
        copy_str(err, "Could not start the program.", errcap);
        return 0;
    }
    sb_free(&cmd);
    hproc = pi.hProcess;
    /* an "Any CPU" .NET program has a 32-bit file but runs as a 64-bit process on
     * 64-bit Windows: ask the process, not the file */
    if (!x64 && wow64(GetCurrentProcess()) == 1 && wow64(pi.hProcess) == 0) x64 = 1;
    if (x64) {
        sbuf a;
        int ok;
        sb_init(&a, 64);
        sb_str(&a, "inject ");
        sb_u32(&a, pi.dwProcessId);
        sb_putc(&a, ' ');
        sb_u32(&a, pi.dwThreadId);
        ok = make_ring(pi.dwProcessId, 1) && run_helper64(a.p, dll);
        sb_free(&a);
        if (!ok) {
            ResumeThread(pi.hThread);       /* run it anyway, just without listening */
            CloseHandle(pi.hThread);
            cleanup();
            unlock();
            copy_str(err, "The 64-bit program was started, but Tick could not listen to it.", errcap);
            return 0;
        }
        goto started;
    }
    memset(&ctx, 0, sizeof ctx);
    ctx.ContextFlags = CONTEXT_CONTROL;
    if (!make_ring(pi.dwProcessId, 1) || !GetThreadContext(pi.hThread, &ctx) ||
        !(remote = remote_mem(pi.hProcess, 512, &local9x))) {
        ResumeThread(pi.hThread);           /* run it anyway, just without listening */
        CloseHandle(pi.hThread);
        cleanup();
        unlock();
        copy_str(err, "The program was started, but Tick could not listen to it.", errcap);
        return 0;
    }
    memset(stub, 0, sizeof stub);
    n = build_stub(stub, remote, dll, ctx.Eip, 0);
    if (!write_remote(pi.hProcess, remote, local9x, stub, n)) {
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        cleanup();
        unlock();
        copy_str(err, "The program was started, but Tick could not listen to it.", errcap);
        return 0;
    }
    ctx.Eip = remote;
    ctx.ContextFlags = CONTEXT_CONTROL;
    if (!SetThreadContext(pi.hThread, &ctx)) {
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        cleanup();
        unlock();
        copy_str(err, "The program was started, but Tick could not listen to it.", errcap);
        return 0;
    }
started:
    {
        sbuf b, u;
        sb_init(&b, 300);
        sb_init(&u, 300);
        ansi_to_utf8(&u, exe);
        sb_str(&b, "Started ");
        sb_mem(&b, u.p, u.len);
        sb_str(&b, " (process ");
        sb_u32(&b, pi.dwProcessId);
        sb_str(&b, x64 ? ", 64-bit) and listening to its ports (serial, network, USB)" : ") and listening to its ports (serial, network, USB)");
        ev_status("status", b.p);
        sb_free(&b);
        sb_free(&u);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    unlock();
    start_reader();
    return 1;
}

static int join_listening(DWORD pid, const char *name, char *err, u32 errcap)
{
    CREMOTETHREAD crt = (CREMOTETHREAD)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateRemoteThread");
    char dll[MAX_PATH];
    u8 stub[512], *local9x;
    u32 remote, n;
    HANDLE t;
    if (g_win9x || !crt) { fail_next = NOLISTEN_KIND; copy_str(err, "Listening to a running program needs Windows NT, 2000 or later.", errcap); return 0; }
    if (running) { fail_next = NOLISTEN_NO; copy_str(err, "Tick is already listening to a program.", errcap); return 0; }
    if (pid == GetCurrentProcessId() || is_tick(name)) { fail_next = NOLISTEN_NO; copy_str(err, "That is Tick itself.", errcap); return 0; }
    lock();
    cleanup();
    copy_str(prog_name, name, MAX_PATH);
    prog_path[0] = 0;
    hproc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                        PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE, FALSE, pid);
    if (!hproc) { unlock(); copy_str(err, "Could not open that program (not allowed?).", errcap); return 0; }
    if (wow64(GetCurrentProcess()) == 1 && wow64(hproc) == 0) {     /* 64-bit program */
        sbuf a;
        int ok;
        sb_init(&a, 64);
        sb_str(&a, "attach ");
        sb_u32(&a, pid);
        ok = make_ring(pid, 2) && run_helper64(a.p, dll);
        sb_free(&a);
        if (!ok) {
            cleanup();
            unlock();
            copy_str(err, "Could not load the listener into that 64-bit program.", errcap);
            return 0;
        }
        goto attached;
    }
    if (!extract_dll(dll) || !make_ring(pid, 2) || !(remote = remote_mem(hproc, 512, &local9x))) {
        cleanup();
        unlock();
        copy_str(err, "Could not prepare listening to that program.", errcap);
        return 0;
    }
    memset(stub, 0, sizeof stub);
    n = build_stub(stub, remote, dll, 0, 1);
    if (!write_remote(hproc, remote, local9x, stub, n) ||
        !(t = crt(hproc, 0, 0, (LPTHREAD_START_ROUTINE)(UINT_PTR)remote, 0, 0, 0))) {
        cleanup();
        unlock();
        copy_str(err, "Could not load the listener into that program (64-bit program?).", errcap);
        return 0;
    }
    CloseHandle(t);
attached:
    {
        sbuf b;
        sb_init(&b, 300);
        sb_str(&b, "Listening to running program ");
        sb_str(&b, name);
        sb_str(&b, " (process ");
        sb_u32(&b, pid);
        sb_str(&b, ")");
        ev_status("status", b.p);
        sb_free(&b);
        if (ring_note[0]) ev_status("status", ring_note);
    }
    unlock();
    start_reader();
    return 1;
}

int launch_program(const char *exe, const char *args, const char *workdir, char *err, u32 errcap)
{
    char name[MAX_PATH];
    fail_next = NOLISTEN_REFUSED;
    if (start_listening(exe, args, workdir, err, errcap)) return 1;
    base_name(name, exe);
    if (fail_next) set_failed(fail_next, name, err);
    return 0;
}

int attach_process(DWORD pid, const char *name, char *err, u32 errcap)
{
    HANDLE h;
    int gone;
    fail_next = NOLISTEN_REFUSED;
    if (join_listening(pid, name, err, errcap)) return 1;
    if (!fail_next) return 0;
    h = OpenProcess(SYNCHRONIZE, FALSE, pid);       /* the program ended meanwhile: nobody refused anything */
    gone = h ? WaitForSingleObject(h, 0) == WAIT_OBJECT_0 : GetLastError() == ERROR_INVALID_PARAMETER;
    if (h) CloseHandle(h);
    if (gone) copy_str(err, "The program has ended.", errcap);
    else set_failed(fail_next, name, err);
    return 0;
}

DWORD listener_pid(void) { return running ? target_pid : 0; }
const char *listener_program(void) { return prog_name; }
const char *listener_program_path(void) { return prog_path; }
#endif
