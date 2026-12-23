/* conn.c - see conn.h */
#include "conn.h"

#define PAUSE_MS 500            /* a serial line quiet for this long: the next bytes are a new message */

static conn tab[CONN_MAX];
static int ntab;
static struct { char port[8]; char name[24]; } dev[64];
static int ndev;
/* sends counted before their outcome was known.  msg: which outgoing message of tab[slot] (its n_out) they are in;
 * end: how far into the send the counted bytes go; kept: that message also holds bytes that did go out;
 * at: where in the message they begin; split: they are not in one piece there */
typedef struct { char port[8]; u16 id; int slot, kept, split; u32 msg, bytes, end, at; } unsure;
#define UNSURE_MAX 4096                 /* the listener itself follows 256 at a time; beyond that the oldest is given up */
static unsure *wait_tab;
static u32 nwait, wait_cap;
static u32 gone_n, gone_local;          /* messages of connections that had to make room */

static char main_name[64];
static int main_seen, far_seen, real_seen;      /* data on: that one; TCP to another computer or a port; anything but broadcasts */
static struct { char port[8]; char name[64]; } far_open[16];    /* TCP connections to other computers now open */

void conn_clear(void) { ntab = 0; nwait = 0; gone_n = gone_local = 0; main_seen = far_seen = real_seen = 0; }
void conn_reset(void) { conn_clear(); ndev = 0; main_name[0] = 0; memset(far_open, 0, sizeof far_open); }
void conn_main(const char *name) { copy_str(main_name, name, sizeof main_name); }

/* the same computer (whatever its port number), or the same serial port */
static int same_peer(const char *a, const char *b)
{
    u32 i = 0;
    if (a[0] == '[') {                              /* IPv6 has colons of its own */
        while (a[i] && a[i] == b[i] && a[i] != ']') i++;
        return a[i] == ']' && b[i] == ']';
    }
    while (a[i] && a[i] == b[i] && a[i] != ':') i++;
    return (!a[i] || a[i] == ':') && (!b[i] || b[i] == ':');
}

static void saw(const char *name, int is_far, int is_real)
{
    if (main_name[0] && same_peer(main_name, name)) main_seen = 1;
    far_seen |= is_far;
    real_seen |= is_real;
}

int conn_quiet(char *name, u32 cap)
{
    int i;
    name[0] = 0;
    if (main_name[0]) { copy_str(name, main_name, cap); return !main_seen; }
    if (far_seen) return 0;
    for (i = 0; i < 16; i++) if (far_open[i].port[0]) { copy_str(name, far_open[i].name, cap); return 1; }
    return ntab && !real_seen;
}

static void put(char *out, u32 cap, const char *s) { cat_str(out, s, cap); }

static void putu(char *out, u32 cap, u32 v)
{
    char d[12];
    int i = 11;
    d[11] = 0;
    do d[--i] = (char)('0' + v % 10), v /= 10; while (v);
    put(out, cap, d + i);
}

static conn *find(const char *name, int local, u32 now)
{
    int i, old = 0;
    u32 k;
    for (i = 0; i < ntab; i++) if (!strcmp(tab[i].name, name)) return &tab[i];
    if (ntab < CONN_MAX) i = ntab++;
    else {                      /* full: the one quiet for the longest time makes room */
        for (i = 1; i < ntab; i++) if (now - tab[i].t > now - tab[old].t) old = i;
        i = old;
        if (tab[i].local) gone_local += tab[i].n_out + tab[i].n_in; else gone_n += tab[i].n_out + tab[i].n_in;
        for (k = 0; k < nwait; k++) if (wait_tab[k].slot == i) wait_tab[k].slot = -1;
    }
    memset(&tab[i], 0, sizeof tab[i]);
    copy_str(tab[i].name, name, sizeof tab[i].name);
    tab[i].local = local;
    tab[i].dir = tab[i].head_out = -1;
    return &tab[i];
}

static void add(conn *c, u32 id, int out, const u8 *p, u32 n, u32 now)
{
    int fresh = c->dir != out || c->id != id || now - c->t > PAUSE_MS;
    if (!n) return;
    if (fresh) {
        if (out) c->n_out++; else c->n_in++;
        if (out || c->head_out != 1) { c->nhead = c->total = 0; c->head_out = out; }
    }
    if (c->head_out == out) {
        u32 k = CONN_HEAD - c->nhead < n ? CONN_HEAD - c->nhead : n;
        if (c->nhead != c->total) k = 0;            /* full, or bytes are missing before these (head_cut) */
        memcpy(c->head + c->nhead, p, k);
        c->nhead += k;
        c->total += n;
    }
    if (out) c->b_out += n; else c->b_in += n;
    c->dir = out;
    c->id = id;
    c->t = now;
}

/* 255.255.255.255, 224.x to 239.x, ff00::  A network's own broadcast address (10.0.0.255 or 192.168.1.255) cannot be
 * told without its mask: 192.168.0.255 is an ordinary computer on 192.168.0.0/23 */
static int is_broadcast(const u8 *sa)
{
    u16 fam = (u16)(sa[0] | sa[1] << 8);
    if (fam == 2) return (sa[4] & sa[5] & sa[6] & sa[7]) == 255 || (sa[4] >= 224 && sa[4] < 240);
    return (fam == 23 || fam == 10) && sa[8] == 0xff;
}

/* the request shown (message msg) may hold bytes that did not go out, and which ones is not certain: show none */
static void head_drop(conn *c, u32 msg)
{
    if (c->head_out != 1 || c->n_out != msg) return;
    c->nhead = c->total = 0;
    c->head_out = -1;
}

/* n bytes of the request shown, from 'at', did not go out: what follows moves up */
static void head_cut(conn *c, u32 at, u32 n)
{
    u32 end = at + n;
    if (at < c->nhead) {
        u32 rest = end < c->nhead ? c->nhead - end : 0;
        memmove(c->head + at, c->head + end, rest);
        c->nhead = at + rest;
    }
    c->total -= n;
}

static void unsure_drop(u32 k)
{
    memmove(&wait_tab[k], &wait_tab[k + 1], (--nwait - k) * sizeof *wait_tab);      /* stays in order of age */
}

static u32 unsure_find(const char *port, u16 id)
{
    u32 k;
    for (k = 0; k < nwait; k++) if (wait_tab[k].id == id && !memcmp(wait_tab[k].port, port, 8)) break;
    return k;
}

/* bytes of the message c is in went out for certain */
static void msg_kept(const conn *c, u32 msg)
{
    u32 k;
    for (k = 0; k < nwait; k++) if (wait_tab[k].slot == (int)(c - tab) && wait_tab[k].msg == msg) wait_tab[k].kept = 1;
}

/* a send was just added to c (fresh: it began a message); not_yet: its outcome is still to come */
static void unsure_add(conn *c, const ring_rec *r, u16 id, u32 n, int fresh, int not_yet)
{
    int kept = !fresh, slot = (int)(c - tab);
    u32 k;
    if (id && r->b == 0xffffffffu && r->a && (k = unsure_find(r->port, id)) < nwait) {  /* more of the same send */
        if (c->total - n != wait_tab[k].at + wait_tab[k].bytes) wait_tab[k].split = 1;
        wait_tab[k].bytes += n;
        wait_tab[k].end = r->a + n;
        return;
    }
    /* the rest of the same send may come with its outcome known; else the id is used again */
    if (id && (k = unsure_find(r->port, id)) < nwait && (not_yet || fresh || wait_tab[k].slot != slot || wait_tab[k].msg != c->n_out))
        unsure_drop(k);
    if (!not_yet) { msg_kept(c, c->n_out); return; }
    if (nwait == wait_cap && wait_cap < UNSURE_MAX) {
        u32 cap = wait_cap ? wait_cap * 2 : 64;
        unsure *t = rt_alloc(cap * sizeof *t);
        if (t) {
            if (nwait) memcpy(t, wait_tab, nwait * sizeof *t);
            rt_free(wait_tab);
            wait_tab = t;
            wait_cap = cap;
        }
    }
    if (!wait_cap) { head_drop(c, c->n_out); return; }
    if (nwait == wait_cap) {                        /* given up: how it ended will not be known here */
        if (wait_tab[0].slot >= 0) head_drop(&tab[wait_tab[0].slot], wait_tab[0].msg);
        unsure_drop(0);
    }
    for (k = 0; k < nwait; k++) if (wait_tab[k].slot == slot && wait_tab[k].msg == c->n_out) kept = wait_tab[k].kept;
    memset(&wait_tab[nwait], 0, sizeof *wait_tab);
    memcpy(wait_tab[nwait].port, r->port, 8);
    wait_tab[nwait].id = id; wait_tab[nwait].slot = slot; wait_tab[nwait].kept = kept;
    wait_tab[nwait].msg = c->n_out; wait_tab[nwait].bytes = n;
    wait_tab[nwait].end = r->a + n;
    wait_tab[nwait].at = c->total - n;
    nwait++;
}

/* a REC_NET_SENT: what was counted too much */
static u32 unsure_end(const ring_rec *r, u16 id)
{
    u32 k = unsure_find(r->port, id), back, j;
    unsure u;
    conn *c;
    if (r->b == 0xffffffffu || k == nwait) return 0;
    u = wait_tab[k];
    unsure_drop(k);
    back = r->b < u.end ? u.end - r->b : 0;
    if (back > u.bytes) back = u.bytes;
    if (u.slot < 0) return back;
    c = &tab[u.slot];
    if (back < u.bytes) msg_kept(c, u.msg);
    c->b_out -= back < c->b_out ? back : c->b_out;
    if (back && c->head_out == 1 && u.msg == c->n_out) {    /* the request shown */
        u32 at = u.at + u.bytes - back;
        if (u.split || u.end != u.bytes || at + back > c->total) head_drop(c, u.msg);
        else {
            head_cut(c, at, back);
            for (j = 0; j < nwait; j++)
                if (wait_tab[j].slot == u.slot && wait_tab[j].msg == u.msg && wait_tab[j].at > at) wait_tab[j].at -= back;
        }
    }
    if (back < u.bytes || u.kept || !u.bytes) return back;
    for (j = 0; j < nwait; j++) if (wait_tab[j].slot == u.slot && wait_tab[j].msg == u.msg) return back;
    /* nothing of that message went out: it was none */
    if (u.msg == c->n_out) {
        if (c->head_out == 1) c->head_out = -1;
        if (c->dir == 1) c->dir = -1;
    }
    for (j = 0; j < nwait; j++) if (wait_tab[j].slot == u.slot && wait_tab[j].msg > u.msg) wait_tab[j].msg--;
    if (c->n_out) c->n_out--;
    return back;
}

static int is_loopback(const u8 *sa)
{
    u16 fam = (u16)(sa[0] | sa[1] << 8);
    int i;
    if (fam == 2) return sa[4] == 127;
    if (fam != 23 && fam != 10) return 0;
    for (i = 8; i < 18; i++) if (sa[i]) break;
    if (i == 18 && sa[18] == 0xff && sa[19] == 0xff) return sa[20] == 127;      /* ::ffff:127.x */
    for (i = 8; i < 23; i++) if (sa[i]) return 0;
    return sa[23] == 1;
}

/* "\\?\usb#vid_0403&pid_6001#..." -> "USB 0403:6001"; "\Device\FLIT0" -> "FLIT0" */
static void dev_name(char *out, u32 cap, const u8 *p, u32 n)
{
    u32 i, k = 0, from = 0;
    for (i = 0; i + 17 <= n; i++)
        if ((p[i] | 32) == 'v' && (p[i + 1] | 32) == 'i' && (p[i + 2] | 32) == 'd' && p[i + 3] == '_' && p[i + 8] == '&' &&
            (p[i + 9] | 32) == 'p' && p[i + 12] == '_') {
            copy_str(out, "USB ", cap);
            for (k = 0; k < 4; k++) { out[4 + k] = (char)p[i + 4 + k]; out[9 + k] = (char)p[i + 13 + k]; }
            out[8] = ':';
            out[13] = 0;
            return;
        }
    for (i = 0; i < n && p[i]; i++) if (p[i] == '\\' || p[i] == '/') from = i + 1;
    for (i = from; i < n && p[i] && k + 1 < cap; i++) out[k++] = (char)p[i];
    out[k] = 0;
    if (!k) copy_str(out, "USB device", cap);
}

u32 conn_record(const ring_rec *r, const u8 *p, const char *name, u32 now)
{
    char nm[64];
    int i;
    nm[0] = 0;
    /* a call that failed sent nothing (its record keeps the bytes; ~0: still under way) */
    if (r->type == REC_WRITE && !r->b && r->a) return 0;
    if (r->type == REC_NET_SENT) return r->dlen < sizeof(tick_net) ? 0 : unsure_end(r, ((const tick_net *)p)->pad);
    if (r->type >= REC_NET_OPEN && r->type <= REC_NET_CLOSE) {
        const tick_net *ni = (const tick_net *)p;
        u32 id = 0, n, before;
        conn *c;
        int out = r->type == REC_NET_SEND, local, tls = r->port[0] == 't';
        sbuf b;
        if (r->dlen < sizeof *ni) return 0;
        if (r->type == REC_NET_OPEN || r->type == REC_NET_CLOSE) {
            int at = -1;
            for (i = 0; i < 16; i++) {
                if (!memcmp(far_open[i].port, r->port, 8)) { at = i; break; }
                if (at < 0 && !far_open[i].port[0]) at = i;
            }
            if (at < 0) return 0;
            far_open[at].port[0] = 0;
            if (r->type == REC_NET_CLOSE || !r->a || tls || ni->proto != 6 || !(ni->remote[0] || ni->remote[1]) ||
                is_loopback(ni->remote)) return 0;
            sb_init(&b, 64);
            recev_addr(&b, ni->remote);
            copy_str(far_open[at].name, b.p ? b.p : "?", sizeof far_open[at].name);
            sb_free(&b);
            memcpy(far_open[at].port, r->port, 8);
            return 0;
        }
        if (r->type != REC_NET_SEND && r->type != REC_NET_RECV) return 0;
        for (i = 1; i < 8 && r->port[i]; i++) id = id * 10 + (u32)(r->port[i] - '0');
        local = is_loopback(ni->remote);
        if (local && ni->proto == 17) copy_str(nm, "This PC", sizeof nm);  /* a program waking itself: any port */
        else if (ni->remote[0] || ni->remote[1]) {
            sb_init(&b, 64);
            recev_addr(&b, ni->remote);
            if (local) copy_str(nm, "This PC ", sizeof nm);
            put(nm, sizeof nm, b.p ? b.p : "?");
            sb_free(&b);
        } else copy_str(nm, "Network", sizeof nm);
        n = r->dlen - (u32)sizeof *ni;
        if (out) n = ring_send_bytes(r, n);
        if (!n) return 0;
        saw(nm, ni->proto == 6 && !local, ni->proto == 6 || (!local && !is_broadcast(ni->remote)));
        if (tls) put(nm, sizeof nm, " (TLS)");
        c = find(nm, local, now);
        before = c->n_out;
        add(c, id * 2 + (u32)tls, out, p + sizeof *ni, n, now);
        if (out) unsure_add(c, r, ni->pad, n, c->n_out != before, r->b == 0xffffffffu && ni->pad);
        return 0;
    }
    if (r->port[0] == 'u') {
        int known;
        for (i = 0; i < ndev; i++) if (!memcmp(dev[i].port, r->port, 8)) break;
        known = i < ndev;
        if (r->type == REC_OPEN) {
            if (!known && ndev < 64) memcpy(dev[i = ndev++].port, r->port, 8);
            if (i < 64) dev_name(dev[i].name, sizeof dev[i].name, p, r->dlen);
            return 0;
        }
        name = known ? dev[i].name : "USB device";
        if (r->type == REC_USB_XFER) {
            if (r->dlen) saw(name, 1, 1);
            add(find(name, 0, now), r->handle, !(r->b & 0x80), p, r->dlen, now);
            return 0;
        }
        if (r->type == REC_USB_CTRL) {
            int in;
            if (r->dlen < 8) return 0;
            in = (p[0] & 0x80) != 0;
            saw(name, 1, 1);
            if (in || r->dlen == 8) add(find(name, 0, now), r->handle, 1, p, 8, now);   /* the request itself */
            if (r->dlen > 8) add(find(name, 0, now), r->handle, !in, p + 8, r->dlen - 8, now);
            return 0;
        }
        if (r->type == REC_IOCTL) {
            if (r->b > r->dlen || r->c > r->dlen - r->b) return 0;
            if (r->b + r->c) saw(name, 1, 1);
            add(find(name, 0, now), r->handle, 1, p, r->b, now);
            add(find(name, 0, now), r->handle, 0, p + r->b, r->c, now);
            return 0;
        }
    }
    if (name && (r->type == REC_READ || r->type == REC_WRITE)) {
        if (r->dlen) saw(name, 1, 1);
        add(find(name, 0, now), r->handle, r->type == REC_WRITE, p, r->dlen, now);
    }
    return 0;
}

static int before(const conn *a, const conn *b, u32 now)
{
    u32 x = (now - a->t) / 1000, y = (now - b->t) / 1000;
    if (a->local != b->local) return !a->local;
    if (x != y) return x < y;
    return strcmp(a->name, b->name) < 0;
}

int conn_rows(conn *out, int max, u32 now)
{
    int i, j, n = 0;
    for (i = 0; i < ntab; i++) {
        for (j = n; j > 0 && before(&tab[i], &out[j - 1], now); j--) if (j < max) out[j] = out[j - 1];
        if (j < max) { out[j] = tab[i]; if (n < max) n++; }
    }
    return ntab;
}

static void peer_of(char *out, u32 cap, const char *name)
{
    int i, last = -1, dots = 0;
    copy_str(out, name, cap);
    for (i = 0; out[i]; i++) { if (out[i] == ':') last = i; dots += out[i] == '.' || out[i] == ']'; }
    if (last > 0 && dots) out[last] = 0;        /* an address: without its port number */
}

u32 conn_total(char *peer, u32 cap, int *peers)
{
    int i, j, best = -1, real = gone_n != 0;
    u32 sum = 0;
    char a[64], b[64];
    peer[0] = 0;
    *peers = 0;
    for (i = 0; i < ntab; i++) real |= !tab[i].local;
    for (i = 0; i < ntab; i++) {
        if (tab[i].local && real) continue;
        sum += tab[i].n_out + tab[i].n_in;
        if (best < 0 || tab[i].n_out + tab[i].n_in > tab[best].n_out + tab[best].n_in) best = i;
        peer_of(a, sizeof a, tab[i].name);
        for (j = 0; j < i; j++) {
            if (tab[j].local && real) continue;
            peer_of(b, sizeof b, tab[j].name);
            if (!strcmp(a, b)) break;
        }
        if (j == i) ++*peers;
    }
    sum += gone_n + (real ? 0 : gone_local);
    if (best >= 0) peer_of(peer, cap, tab[best].name);
    return sum;
}

void conn_text(char *out, u32 cap, const conn *c)
{
    static const char hx[] = "0123456789ABCDEF";
    u32 i, end, k = 0, first = 0;
    int text;
    out[0] = 0;
    if (c->head_out < 0 || !c->nhead) return;
    if (!c->head_out) copy_str(out, "received: ", cap);
    k = (u32)strlen(out);
    while (first < c->nhead && (c->head[first] == '\r' || c->head[first] == '\n')) first++;
    for (end = first; end < c->nhead && c->head[end] != '\r' && c->head[end] != '\n'; end++) ;
    text = end > first;
    for (i = first; i < end; i++) if ((c->head[i] < 0x20 || c->head[i] > 0x7e) && c->head[i] != '\t') text = 0;
    if (text) {
        for (i = first; i < end && k + 4 < cap; i++) out[k++] = c->head[i] == '\t' ? ' ' : (char)c->head[i];
        out[k] = 0;
        if (i < end || (end == c->nhead && c->total > end)) put(out, cap, "...");
        return;
    }
    for (i = 0; i < c->nhead && i < 12 && k + 7 < cap; i++) {
        if (i) out[k++] = ' ';
        out[k++] = hx[c->head[i] >> 4];
        out[k++] = hx[c->head[i] & 15];
    }
    out[k] = 0;
    if (c->total > i) put(out, cap, "...");
}

void conn_num(char *out, u32 cap, u32 n)
{
    char d[12];
    u32 i, len, k = 0;
    d[0] = 0;
    putu(d, sizeof d, n);
    len = (u32)strlen(d);
    for (i = 0; i < len && k + 2 < cap; i++) {
        if (i && (len - i) % 3 == 0) out[k++] = ',';
        out[k++] = d[i];
    }
    out[k] = 0;
}

void conn_bytes(char *out, u32 cap, u64 n)
{
    u32 kb = n >> 42 ? 0xffffffffu : (u32)(n >> 10);
    out[0] = 0;
    if (n < 10240) { putu(out, cap, (u32)n); put(out, cap, " B"); }
    else if (kb < 10240) { putu(out, cap, kb); put(out, cap, " KB"); }
    else { putu(out, cap, kb >> 10); put(out, cap, " MB"); }
}

void conn_ago(char *out, u32 cap, u32 ms)
{
    out[0] = 0;
    if (ms < 1000) { put(out, cap, "now"); return; }
    ms /= 1000;
    putu(out, cap, ms < 60 ? ms : ms < 3600 ? ms / 60 : ms / 3600);
    put(out, cap, ms < 60 ? " s ago" : ms < 3600 ? " min ago" : " h ago");
}
