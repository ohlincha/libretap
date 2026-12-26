/* session.c - the session folder: session.json, events.jsonl, frames/, files/
 * (format: docs/FORMAT.md).  Event lines go to a queue in memory; a thread
 * of its own appends them to events.jsonl a few times a second and flushes
 * about once a second, so a crash or a pulled USB stick leaves a readable
 * session, and a slow stick never holds up the threads that make events. */
#include "core.h"

volatile long g_frames_stored, g_mark_n, g_sync_n;

#define MAXSRC 32
static struct { char id[48]; char *json; } srcs[MAXSRC];     /* ids as long as recev.c makes them (usb-vid_0403-pid_6001) */
static int nsrc;

static volatile int active;
static void *hev;
static char root[TICK_PATH], dir[TICK_PATH];
static u64 started_us, ended_us, bytes;
static u32 last_flush;
static volatile int write_failed;

/* the queue: chunks of whole lines, written in order by writer() */
#define CHUNK (64u * 1024)
typedef struct chunk { struct chunk *next; u32 len, cap, lines; } chunk;     /* followed by the text */
static chunk *q_head, *q_tail, *q_spare;
static u32 q_mem, q_max;                /* bytes of the chunks not yet written; the most allowed */
static u32 dropped, lost_total;
static int json_dirty, flush_now;
static volatile int closing;
static void *wake, *writer_thread;
static int broken_line, dirty;          /* the writer's own */
static volatile u32 written;            /* counts the writer's finished writes and flushes */
#define WRITER_STUCK_MS 60000           /* no write finished for so long: the drive does not answer any more */
static char note[256];
static char capture_proc[TICK_PATH];

static void lock(void) { p_lock(); }
static void unlock(void) { p_unlock(); }

void copy_str(char *d, const char *s, u32 cap)
{
    u32 i = 0;
    if (!cap) return;
    while (s && s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}

void cat_str(char *d, const char *s, u32 cap)
{
    u32 n = (u32)strlen(d);
    if (n < cap) copy_str(d + n, s, cap - n);
}

int session_active(void) { return active; }
int session_stuck(void) { return writer_thread && !active; }
const char *session_dir(void) { return dir; }
const char *session_root(void) { return root; }
u32 session_bytes_kb(void) { return (u32)(bytes >> 10); }


static void render_session_json(sbuf *out)
{
    sbuf b;
    char host[64];
    int i;

    sb_init(&b, 2048);
    sb_str(&b, "{\n  \"format\": \"libretap-session\",\n  \"version\": 1,\n  \"recorder\": \"" TICK_NAME "\",\n  \"host\": ");
    p_hostname(host, sizeof host);
    {
        sbuf u;
        sb_init(&u, 64);
        ansi_to_utf8(&u, host);
        sb_json(&b, u.p, u.len);
        sb_free(&u);
    }
    sb_str(&b, ",\n  \"os\": \"");
    p_os(&b);
    sb_str(&b, "\",\n  \"started\": \"");
    clock_iso(&b, started_us);
    sb_str(&b, "\",\n");
    if (ended_us) {
        sb_str(&b, "  \"ended\": \"");
        clock_iso(&b, ended_us);
        sb_str(&b, "\",\n");
    }
    sb_str(&b, "  \"clock\": \"Recorder's own wall clock; event t = seconds since 1970-01-01 UTC by that clock\",\n"
               "  \"utc_offset_min\": ");
    sb_i32(&b, clock_utc_offset_min());
    sb_str(&b, ",\n  \"sources\": [");
    for (i = 0; i < nsrc; i++) {
        sb_str(&b, i ? ",\n    " : "\n    ");
        sb_str(&b, srcs[i].json);
    }
    sb_str(&b, "\n  ],\n  \"tick\": {\"interval_ms\": ");
    sb_u32(&b, g_cfg.interval_ms);
    sb_str(&b, ", \"full_every\": ");
    sb_u32(&b, g_cfg.full_every);
    sb_str(&b, ", \"tile\": ");
    sb_u32(&b, g_cfg.tile);
    sb_str(&b, g_cfg.cursor ? ", \"cursor\": true" : ", \"cursor\": false");
    sb_str(&b, g_cfg.mask_self ? ", \"tick_window_masked\": true" : ", \"tick_window_masked\": false");
    sb_str(&b, g_cfg.program_only ? ", \"capture\": \"program-windows\"" : ", \"capture\": \"screen\"");
    if (g_cfg.program_only) {
        sbuf u;
        sb_init(&u, 64);
        ansi_to_utf8(&u, capture_proc);
        sb_str(&b, ", \"capture_process\": ");
        sb_json(&b, u.p ? u.p : "", u.len);
        sb_free(&u);
    }
    sb_putc(&b, '}');
    sb_str(&b, ",\n  \"note\": ");
    {
        sbuf u;
        sb_init(&u, 64);
        ansi_to_utf8(&u, note);
        sb_json(&b, u.p, u.len);
        sb_free(&u);
    }
    if (lost_total) { sb_str(&b, ",\n  \"lost\": "); sb_u32(&b, lost_total); }
    sb_str(&b, "\n}\n");
    *out = b;
}

static void write_session_json(const sbuf *b)
{
    char path[TICK_PATH];
    void *h;
    if (b->oom) return;
    copy_str(path, dir, TICK_PATH);
    cat_str(path, "session.json", TICK_PATH);
    h = pf_create(path, 0);
    if (h) {
        if (!pf_write(h, b->p, b->len)) write_failed = 1;
        pf_flush(h);
        pf_close(h);
    } else write_failed = 1;
}

/* writes what is queued; 1 if there was anything */
static int write_pass(void)
{
    chunk *c, *next;
    sbuf j;
    int js, urgent, did;
    lock();
    c = q_head;
    q_head = q_tail = 0;
    js = json_dirty;
    json_dirty = 0;
    urgent = flush_now;
    flush_now = 0;
    if (js) render_session_json(&j);
    unlock();
    did = c || js;
    for (; c; c = next) {
        next = c->next;
        /* a write that failed may have left half a line: end it, or the next one would be unreadable too */
        if ((broken_line && !pf_write(hev, "\n", 1)) || !pf_write(hev, c + 1, c->len)) {
            write_failed = 1;
            broken_line = 1;
            lock();
            dropped += c->lines;
            lost_total += c->lines;
            unlock();
        } else { broken_line = 0; dirty = 1; }
        written++;
        lock();
        q_mem -= c->cap;
        if (!q_spare && c->cap == CHUNK) { q_spare = c; c = 0; }
        unlock();
        rt_free(c);
    }
    if (js) { write_session_json(&j); sb_free(&j); }
    if (dirty && (urgent || p_ms() - last_flush >= 1000)) {
        pf_flush(hev);
        written++;
        dirty = 0;
        last_flush = p_ms();            /* after the flush: a slow stick is not flushed without a pause */
    }
    return did;
}

static void writer(void)
{
    for (;;) {
        int end = closing;              /* read before the pass: nothing is queued once it is set */
        if (!write_pass() && end) return;
        if (!end) p_event_wait(wake, 250);
    }
}

/* under the lock; keep: a mark, a status or an error still fits when data no longer does */
static int enqueue(const char *p, u32 n, int keep)
{
    chunk *c = q_tail;
    if (!c || c->cap - c->len < n) {
        u32 cap = n > CHUNK ? n : CHUNK;
        if (q_mem + cap > q_max + (keep ? 1u << 20 : 0)) return 0;
        if (cap == CHUNK && q_spare) { c = q_spare; q_spare = 0; }
        else if (!(c = rt_alloc((u32)sizeof *c + cap))) return 0;
        c->next = 0;
        c->len = c->lines = 0;
        c->cap = cap;
        q_mem += cap;
        if (q_tail) q_tail->next = c; else q_head = c;
        q_tail = c;
    }
    memcpy((char *)(c + 1) + c->len, p, n);
    c->len += n;
    c->lines++;
    return 1;
}

/* try to create <base>\<name> with an events.jsonl in it */
static int try_root(const char *base)
{
    tick_tm st;
    char host[64], name[80], path[TICK_PATH];
    sbuf b;
    int k, i, r;

    if (!base[0]) return 0;
    copy_str(root, base, TICK_PATH);
    if (root[strlen(root) - 1] != PSEP[0]) cat_str(root, PSEP, TICK_PATH);
    if (!p_mkdir(root)) return 0;

    clock_tm(started_us, &st);
    p_hostname(host, sizeof host);
    sb_init(&b, 64);
    sb_u32w(&b, (u32)st.year, 4); sb_u32w(&b, (u32)st.mon, 2); sb_u32w(&b, (u32)st.day, 2);
    sb_putc(&b, '-');
    sb_u32w(&b, (u32)st.hour, 2); sb_u32w(&b, (u32)st.min, 2); sb_u32w(&b, (u32)st.sec, 2);
    if (host[0]) {
        sb_putc(&b, '-');
        for (i = 0; host[i] && i < 24; i++) {
            char c = host[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) c = '_';
            sb_putc(&b, c);
        }
    }
    copy_str(name, b.p, sizeof name);
    sb_free(&b);
    for (k = 1; k < 20; k++) {
        copy_str(dir, root, TICK_PATH);
        cat_str(dir, name, TICK_PATH);
        if (k > 1) {
            char s[4];
            s[0] = '-'; s[1] = (char)('0' + k / 10); s[2] = (char)('0' + k % 10); s[3] = 0;
            if (k < 10) { s[1] = (char)('0' + k); s[2] = 0; }
            cat_str(dir, s, TICK_PATH);
        }
        r = p_mkdir_new(dir);
        if (r == 1) break;
        if (r < 0) return 0;
    }
    if (k == 20) return 0;
    cat_str(dir, PSEP, TICK_PATH);
    copy_str(path, dir, TICK_PATH);
    cat_str(path, "events.jsonl", TICK_PATH);
    hev = pf_create(path, 1);
    if (!hev) {
        p_rmdir(dir);
        return 0;
    }
    return 1;
}

static void finish(void);

int session_start(char *err, u32 errcap)
{
    char base[TICK_PATH];
    int ok = 0;
    sbuf b;

    if (active) return 1;
    if (writer_thread) {                /* the last recording's drive did not answer (session_stop) */
        if (!p_join(writer_thread, 0)) {
            copy_str(err, "The drive of the last recording does not answer. Close Tick and start it again.", errcap);
            return 0;
        }
        writer_thread = 0;
        finish();
    }
    lock();
    started_us = clock_now_us();
    dropped = lost_total = 0;
    ended_us = 0;
    capture_proc[0] = 0;
    bytes = 0;
    write_failed = 0;
    nsrc = 0;
    g_frames_stored = 0;
    g_mark_n = 0;
    g_sync_n = 0;
    if (g_cfg.dir[0]) ok = try_root(g_cfg.dir);
    if (!ok) {
        copy_str(base, g_exe_dir, TICK_PATH);
        cat_str(base, "TickSessions", TICK_PATH);
        ok = try_root(base);
    }
#ifndef _WIN32       /* Windows: Tick asks instead (tick.c); Linux: home, then the temp folder */
    if (!ok && p_documents(base, TICK_PATH)) {
        cat_str(base, PSEP "TickSessions", TICK_PATH);
        ok = try_root(base);
    }
    if (!ok && p_temp(base, TICK_PATH)) {
        if (base[0] && base[strlen(base) - 1] != PSEP[0]) cat_str(base, PSEP, TICK_PATH);
        cat_str(base, "TickSessions", TICK_PATH);
        ok = try_root(base);
    }
#endif
    if (!ok) {
        unlock();
        copy_str(err, "Could not create a session folder.", errcap);
        return 0;
    }
    session_mkdir("frames");
    {
        sbuf j;
        render_session_json(&j);
        write_session_json(&j);
        sb_free(&j);
    }
    last_flush = p_ms();
    q_max = p_ram_mb() / 4;             /* a quarter of the memory, 16 to 64 MB */
    q_max = (q_max < 16 ? 16 : q_max > 64 ? 64 : q_max) << 20;
    json_dirty = flush_now = closing = broken_line = dirty = 0;
    if (!wake) wake = p_event();
    writer_thread = 0;
    if (wake) p_thread(writer, &writer_thread);     /* not started: ev_end writes itself */
    active = 1;
    unlock();

    sb_init(&b, 256);
    sb_str(&b, "Tick started recording into ");
    ansi_to_utf8(&b, dir);
    ev_status("status", b.p);
    sb_free(&b);
    return 1;
}

int session_stop(void)
{
    if (!active) return 1;
    ev_status("status", "Tick stopped recording");
    lock();
    active = 0;
    ended_us = clock_now_us();
    unlock();
    closing = 1;
    if (writer_thread) {
        u32 seen = written, t0 = p_ms();
        p_event_set(wake);
        /* a slow stick gets all the time it needs, as long as it takes something */
        while (!p_join(writer_thread, 500)) {
            if (written != seen) { seen = written; t0 = p_ms(); }
            else if (p_ms() - t0 >= WRITER_STUCK_MS) return 0;
        }
        writer_thread = 0;
    } else write_pass();
    finish();
    return 1;
}

/* everything is written: close the files */
static void finish(void)
{
    lock();
    pf_flush(hev);
    pf_close(hev);
    hev = 0;
    {                                   /* last, so that it tells every loss */
        sbuf j;
        render_session_json(&j);
        write_session_json(&j);
        sb_free(&j);
    }
    rt_free(q_spare);
    q_spare = 0;
    {
        int i;
        for (i = 0; i < nsrc; i++) { rt_free(srcs[i].json); srcs[i].json = 0; }
        nsrc = 0;
    }
    unlock();
}

/* something is queued: wake the writer, or write here when it could not be started */
static void kick(void)
{
    if (writer_thread) p_event_set(wake);
    else { lock(); if (active) write_pass(); unlock(); }
}

static void changed(void) { if (active) json_dirty = 1; }       /* session.json, at the writer's next pass */

void session_set_note(const char *n)
{
    lock();
    copy_str(note, n, sizeof note);
    changed();
    unlock();
}

void ev_begin(sbuf *b, u64 t, const char *kind)
{
    sb_reset(b);
    sb_str(b, "{\"t\":");
    sb_time(b, t);
    sb_str(b, ",\"kind\":\"");
    sb_str(b, kind);
    sb_putc(b, '"');
}

/* is this the line of an event of the given kind? (ev_begin's layout) */
static int has_kind(const sbuf *b, const char *kind)
{
    u32 i, n = (u32)strlen(kind);
    for (i = 0; i + 9 + n < b->len && i < 40; i++)
        if (memcmp(b->p + i, ",\"kind\":\"", 9) == 0)
            return memcmp(b->p + i + 9, kind, n) == 0 && b->p[i + 9 + n] == '"';
    return 0;
}

void ev_end(sbuf *b)
{
    int keep, go = 0;
    sb_str(b, "}\n");
    /* marks, syncs and errors are written and flushed at once, everything else at most about 1 s later */
    keep = !b->oom && (has_kind(b, "mark") || has_kind(b, "sync") || has_kind(b, "error"));
    lock();
    if (active) {
        if (!b->oom && enqueue(b->p, b->len, keep || has_kind(b, "status"))) {
            bytes += b->len;
            if (keep) flush_now = 1;
            go = keep || q_mem > CHUNK || !writer_thread;
        } else { dropped++; lost_total++; }
    }
    unlock();
    if (go) kick();
}

void ev_status(const char *kind, const char *text)
{
    sbuf b;
    sb_init(&b, 128);
    ev_begin(&b, clock_now_us(), kind);
    sb_str(&b, ",\"text\":");
    sb_jsonz(&b, text);
    ev_end(&b);
    sb_free(&b);
}

int session_has_source(const char *id)
{
    int i, r = 0;
    lock();
    for (i = 0; i < nsrc; i++) if (strcmp(srcs[i].id, id) == 0) r = 1;
    unlock();
    return r;
}

void session_add_source(const char *id, const char *json)
{
    int i, wakeup = 0;
    lock();
    for (i = 0; i < nsrc; i++) if (strcmp(srcs[i].id, id) == 0) break;
    if (i == nsrc && nsrc < MAXSRC && active) {
        u32 n = (u32)strlen(json);
        srcs[nsrc].json = rt_alloc(n + 1);
        if (srcs[nsrc].json) {
            memcpy(srcs[nsrc].json, json, n);
            copy_str(srcs[nsrc].id, id, sizeof srcs[nsrc].id);
            nsrc++;
            json_dirty = 1;
            wakeup = 1;
        }
    }
    unlock();
    if (wakeup) kick();
}

/* a source that is there already gets a new entry */
void session_set_source(const char *id, const char *json)
{
    u32 n = (u32)strlen(json);
    int i;
    char *j;
    lock();
    for (i = 0; i < nsrc; i++) if (strcmp(srcs[i].id, id) == 0) break;
    if (i < nsrc && active && (j = rt_alloc(n + 1)) != 0) {
        memcpy(j, json, n);
        rt_free(srcs[i].json);
        srcs[i].json = j;
        json_dirty = 1;
    }
    unlock();
}

void session_mkdir(const char *rel)
{
    char path[TICK_PATH];
    copy_str(path, dir, TICK_PATH);
    cat_str(path, rel, TICK_PATH);
    p_mkdir(path);
}

int session_write_file(const char *rel, const void *p, u32 n)
{
    char path[TICK_PATH];
    void *h;
    int ok;
    copy_str(path, dir, TICK_PATH);
    cat_str(path, rel, TICK_PATH);
    h = pf_create(path, 0);
    if (!h) return 0;
    ok = pf_write(h, p, n);
    pf_close(h);
    if (!ok) { p_unlink(path); return 0; }
    lock();
    bytes += n;
    unlock();
    return 1;
}

u32 session_pending_kb(void) { return q_mem >> 10; }

u32 session_take_dropped(void)
{
    u32 n;
    lock();
    n = dropped;
    dropped = 0;
    unlock();
    return n;
}

void session_add_lost(u32 n)
{
    lock();
    lost_total += n;
    unlock();
}

u32 session_lost(void) { return lost_total; }
int session_write_failed(void) { return write_failed; }

void session_set_capture(const char *process)
{
    lock();
    copy_str(capture_proc, process, sizeof capture_proc);
    changed();
    unlock();
}
