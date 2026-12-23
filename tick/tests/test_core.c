/* test_core.c - native (Linux) tests of the portable parts of Tick:
 * deflate/PNG writer, screen diff, event ring, text helpers.
 * Usage: test_core OUTDIR   (then tests/verify_png.py OUTDIR checks the files) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "../src/rt.h"
#include "../src/png.h"
#include "../src/diff.h"
#include "../src/ring.h"
#include "../src/conn.h"
#include "../src/live.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static u32 rng = 12345;
static u32 rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static void save(const char *dir, const char *name, const void *p, size_t n)
{
    char path[512];
    FILE *f;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fwrite(p, 1, n, f);
    fclose(f);
}

/* a fake "screen": window frames, flat areas, text-like noise, a gradient */
static void paint_screen(u8 *img, u32 w, u32 h, u32 seed)
{
    u32 x, y, i;
    rng = seed;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            u8 *p = img + (y * w + x) * 4;
            p[0] = 0x80; p[1] = 0x80; p[2] = 0x00; p[3] = 0;   /* teal desktop */
        }
    for (i = 0; i < 6; i++) {
        u32 x0 = rnd() % w, y0 = rnd() % h, ww = 40 + rnd() % (w / 2), hh = 30 + rnd() % (h / 2);
        u8 c = (u8)(0xc0 + i * 5);
        for (y = y0; y < y0 + hh && y < h; y++)
            for (x = x0; x < x0 + ww && x < w; x++) {
                u8 *p = img + (y * w + x) * 4;
                int title = y < y0 + 18;
                p[0] = title ? 0x80 : c; p[1] = title ? 0 : c; p[2] = title ? 0 : c;
                if (!title && (y - y0) % 14 < 9 && (x - x0) % 7 < 5 && rnd() % 3 == 0) { p[0] = p[1] = p[2] = 0; }
            }
    }
    for (y = h - 40; y < h; y++)            /* gradient strip */
        for (x = 0; x < w; x++) {
            u8 *p = img + (y * w + x) * 4;
            p[0] = (u8)x; p[1] = (u8)(x + y); p[2] = (u8)(y * 3);
        }
}

static void write_rgb(const char *dir, const char *name, const u8 *img, u32 stride, u32 x0, u32 y0, u32 w, u32 h)
{
    u8 *rgb = malloc((size_t)w * h * 3);
    u32 x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            const u8 *s = img + (y0 + y) * stride + (x0 + x) * 4;
            u8 *d = rgb + (y * w + x) * 3;
            d[0] = s[2]; d[1] = s[1]; d[2] = s[0];
        }
    save(dir, name, rgb, (size_t)w * h * 3);
    free(rgb);
}

static void test_zlib(const char *dir)
{
    png_enc *e = png_new(1 << 20);
    u8 *d = malloc(3 << 20);
    u32 sizes[] = {0, 1, 2, 3, 4, 257, 258, 259, 1000, 40000, 100000, 3000000};
    u32 i, k, n;
    char name[64];
    for (k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        n = sizes[k];
        for (i = 0; i < n; i++) {           /* mixture: runs, repeats far back, noise */
            u32 m = (i / 5000) % 4;
            d[i] = m == 0 ? (u8)rnd() : m == 1 ? 'a' : m == 2 ? (u8)(i % 251) : (i > 33000 ? d[i - 32768] : (u8)rnd());
        }
        {
            u32 zs;
            const u8 *z = png_zlib(e, d, n, &zs);
            CHECK(z != 0);
            snprintf(name, sizeof name, "z%02u.bin", k);
            save(dir, name, d, n);
            snprintf(name, sizeof name, "z%02u.zlib", k);
            if (z) save(dir, name, z, zs);
        }
    }
    free(d);
    png_delete(e);
}

static void test_png(const char *dir)
{
    u32 w = 1024, h = 768, size, i;
    u8 *img = malloc(w * h * 4);
    png_enc *e = png_new(w * h);
    const u8 *p;
    char name[64];
    struct { u32 x, y, w, h; } regions[] = {{0, 0, 1024, 768}, {10, 20, 300, 40}, {1023, 767, 1, 1}, {0, 700, 1024, 68}, {500, 0, 1, 768}};
    paint_screen(img, w, h, 7);
    for (i = 0; i < sizeof regions / sizeof regions[0]; i++) {
        p = png_encode_bgrx(e, img, w * 4, regions[i].x, regions[i].y, regions[i].w, regions[i].h, &size);
        CHECK(p != 0);
        snprintf(name, sizeof name, "img%u.png", i);
        if (p) save(dir, name, p, size);
        snprintf(name, sizeof name, "img%u.rgb", i);
        write_rgb(dir, name, img, w * 4, regions[i].x, regions[i].y, regions[i].w, regions[i].h);
        if (i == 0) printf("full 1024x768 screen-like frame: %u bytes PNG\n", size);
    }
    CHECK(png_encode_bgrx(e, img, w * 4, 0, 0, 1025, 768, &size) == 0);
    free(img);
    png_delete(e);
}

static void test_diff(void)
{
    u32 w = 1000, h = 700, tile = 32, tx = (w + 31) / 32, ty = (h + 31) / 32;
    u8 *a = malloc(w * h * 4), *b = malloc(w * h * 4), *c = malloc(w * h * 4), *map = malloc(tx * ty);
    trect r[64];
    u32 n, px, i, y, round;
    paint_screen(a, w, h, 1);
    memcpy(b, a, w * h * 4);
    n = diff_rects(b, a, w * 4, w, h, tile, map, r, 64, &px);
    CHECK(n == 0 && px == 0);
    for (round = 0; round < 50; round++) {
        u32 nchanges = 1 + rnd() % (round < 25 ? 5 : 400);
        memcpy(b, a, w * h * 4);
        for (i = 0; i < nchanges; i++) {
            u32 x = rnd() % w, yy = rnd() % h, k, len = 1 + rnd() % 60;
            for (k = 0; k < len && x + k < w; k++) b[(yy * w + x + k) * 4 + (k % 3)] ^= 0x55;
        }
        n = diff_rects(b, a, w * 4, w, h, tile, map, r, 64, &px);
        CHECK(n > 0);
        /* painting the regions of b onto a must give b */
        memcpy(c, a, w * h * 4);
        for (i = 0; i < n; i++) {
            CHECK(r[i].x + r[i].w <= w && r[i].y + r[i].h <= h && r[i].w && r[i].h);
            for (y = r[i].y; y < r[i].y + r[i].h; y++)
                memcpy(c + (y * w + r[i].x) * 4, b + (y * w + r[i].x) * 4, r[i].w * 4);
        }
        CHECK(memcmp(c, b, w * h * 4) == 0);
        if (round < 25) CHECK(px <= nchanges * 3 * 32 * 32 * 2);
    }
    /* edge tile at the bottom right corner */
    memcpy(b, a, w * h * 4);
    b[((h - 1) * w + w - 1) * 4] ^= 1;
    n = diff_rects(b, a, w * 4, w, h, tile, map, r, 64, &px);
    CHECK(n == 1 && r[0].x == 992 && r[0].y == 672 && r[0].w == 8 && r[0].h == 28);
    free(a); free(b); free(c); free(map);
}

/* ring: 4 writer threads, 1 reader, payload checked */
static ring_hdr *R;
static volatile int writers_done;
#define PER_THREAD 200000

static void *writer(void *arg)
{
    u32 id = (u32)(size_t)arg, i;
    u8 pay[300];
    for (i = 0; i < PER_THREAD; i++) {
        ring_rec rec;
        u32 n = (i * 7 + id) % 300, k;
        memset(&rec, 0, sizeof rec);
        rec.type = REC_WRITE;
        rec.tid = id;
        rec.a = i;
        for (k = 0; k < n; k++) pay[k] = (u8)(i + k + id);
        ring_put(R, &rec, pay, n / 2, pay + n / 2, n - n / 2);
    }
    __sync_fetch_and_add(&writers_done, 1);
    return 0;
}

static void test_ring(void)
{
    pthread_t th[4];
    u32 got = 0, i, last[4] = {0, 0, 0, 0}, bad = 0;
    int t;
    static u8 buf[RING_MAXREC + 64];
    R = calloc(1, sizeof(ring_hdr) + (1 << 16));
    ring_init(R, 1 << 16);
    for (t = 0; t < 4; t++) pthread_create(&th[t], 0, writer, (void *)(size_t)t);
    for (;;) {
        u32 n = ring_get(R, buf, sizeof buf);
        if (!n) {
            if (writers_done == 4 && R->tail == R->reserve) break;
            continue;
        }
        {
            ring_rec *rec = (ring_rec *)buf;
            u32 k, len = rec->dlen;
            const u8 *p = buf + sizeof(ring_rec);
            if (rec->tid >= 4 || len != (rec->a * 7 + rec->tid) % 300) bad++;
            else {
                for (k = 0; k < len; k++) if (p[k] != (u8)(rec->a + k + rec->tid)) { bad++; break; }
                if (last[rec->tid] && rec->a <= last[rec->tid] - 1) bad++;   /* order per thread */
                last[rec->tid] = rec->a + 1;
            }
            got++;
        }
    }
    for (t = 0; t < 4; t++) pthread_join(th[t], 0);
    printf("ring: %u records read, %u dropped, %u bad\n", got, R->drops, bad);
    CHECK(bad == 0);
    CHECK(got + R->drops == 4 * PER_THREAD);
    for (i = 0; i < (1u << 16) / 4; i++)
        if (((u32 *)(R + 1))[i]) { bad++; break; }
    CHECK(bad == 0);
    free(R);
}

static void test_text(void)
{
    sbuf b;
    u64 q, r;
    sb_init(&b, 4);
    sb_time(&b, 1796031300123456ull);
    CHECK(strcmp(b.p, "1796031300.123456") == 0);
    sb_reset(&b);
    sb_time(&b, 5);
    CHECK(strcmp(b.p, "0.000005") == 0);
    sb_reset(&b);
    sb_jsonz(&b, "a\"b\\c\n\x01 \xc3\xa9 \xff \xe2\x82\xac");
    CHECK(strcmp(b.p, "\"a\\\"b\\\\c\\n\\u0001 \xc3\xa9 \xef\xbf\xbd \xe2\x82\xac\"") == 0);
    sb_reset(&b);
    {
        u16 w[] = {'C', 0xe9, 0x20ac, 0xd83d, 0xde00, 0};
        sb_utf16(&b, w, 0xffffffffu);
        CHECK(strcmp(b.p, "C\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80") == 0);
    }
    sb_reset(&b);
    {
        u8 x[] = {0x00, 0x0f, 0xab, 0xff};
        sb_hexbytes(&b, x, 4);
        CHECK(strcmp(b.p, "000fabff") == 0);
    }
    sb_reset(&b);
    sb_i32(&b, -2147483647 - 1);
    CHECK(strcmp(b.p, "-2147483648") == 0);
    sb_free(&b);
    for (r = 0; r < 100000; r++) {
        u64 n = ((u64)rnd() << 40) ^ ((u64)rnd() << 16) ^ rnd(), d = r % 3 ? (rnd() | 1) : (((u64)rnd() << 24) | 1), rem;
        q = rt_udiv64(n, d, &rem);
        if (q != n / d || rem != n % d) { CHECK(0); break; }
    }
}

static void test_live(void)
{
    live_acc a;
    char line[128];
    static const u8 bin[23] = {0x10, 0x02, 0x0f, 0x00, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 0x10, 0x03};
    live_init(&a);
    /* a text command in two pieces, ended by LF */
    CHECK(!live_add(&a, "COM1", 1, (const u8 *)"SYST:", 5, 0, line, sizeof line));
    CHECK(live_add(&a, "COM1", 1, (const u8 *)"ID?\r\n", 5, 10, line, sizeof line));
    CHECK(strcmp(line, "COM1 -> SYST:ID?") == 0);
    /* the answer without a line end: made when the port goes quiet */
    CHECK(!live_add(&a, "COM1", 0, (const u8 *)"Lambda 900 UV/VIS/NIR", 21, 20, line, sizeof line));
    CHECK(!live_idle(&a, "COM1", 50, 100, line, sizeof line));
    CHECK(live_idle(&a, "COM1", 200, 100, line, sizeof line));
    CHECK(strcmp(line, "COM1 <- Lambda 900 UV/VIS/NIR") == 0);
    /* binary: short hex with the byte count, one line for the frame even in pieces */
    CHECK(!live_add(&a, "COM3", 1, bin, 7, 300, line, sizeof line));
    CHECK(!live_add(&a, "COM3", 1, bin + 7, 16, 301, line, sizeof line));
    CHECK(live_add(&a, "COM3", 0, (const u8 *)"\x10\x06", 2, 302, line, sizeof line));   /* the answer starts */
    CHECK(strcmp(line, "COM3 -> 10 02 0F 00 01 02 03 04 05 06 ... (23 bytes)") == 0);
    CHECK(live_idle(&a, "COM3", 500, 100, line, sizeof line));
    CHECK(strcmp(line, "COM3 <- 10 06") == 0);
    /* a lone LF after a CR line is no line of its own */
    CHECK(live_add(&a, "COM2", 1, (const u8 *)";0STT;\r", 7, 600, line, sizeof line));
    CHECK(strcmp(line, "COM2 -> ;0STT;") == 0);
    CHECK(!live_add(&a, "COM2", 1, (const u8 *)"\n", 1, 601, line, sizeof line));
    CHECK(!live_idle(&a, "COM2", 900, 100, line, sizeof line));
    /* long text is cut */
    live_format(line, sizeof line, "COM1", 0, (const u8 *)"0123456789012345678901234567890123456789012345678901234567890123", 64, 80);
    CHECK(strstr(line, " ...") != NULL && strlen(line) < 80);
}

/* the live view's counters */
void copy_str(char *d, const char *s, u32 cap) { u32 i = 0; while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; } d[i] = 0; }
void cat_str(char *d, const char *s, u32 cap) { u32 n = (u32)strlen(d); copy_str(d + n, s, cap - n); }
void recev_addr(sbuf *b, const u8 *a) { char t[40]; sprintf(t, "%d.%d.%d.%d:%d", a[4], a[5], a[6], a[7], a[2] << 8 | a[3]); sb_str(b, t); }

static void net_rec(int out, int sock, int first, int port, const char *data, u32 now)
{
    u8 p[600];
    ring_rec r;
    tick_net *ni = (tick_net *)p;
    u32 n = (u32)strlen(data);
    memset(&r, 0, sizeof r);
    memset(p, 0, sizeof *ni);
    r.type = out ? REC_NET_SEND : REC_NET_RECV;
    r.port[0] = 'n'; r.port[1] = (char)('0' + sock);
    ni->proto = 6;
    ni->remote[0] = 2; ni->remote[2] = (u8)(port >> 8); ni->remote[3] = (u8)port;
    ni->remote[4] = (u8)first; ni->remote[7] = 1;
    memcpy(p + sizeof *ni, data, n);
    r.dlen = (u32)sizeof *ni + n;
    conn_record(&r, p, 0, now);
}

/* a send recorded before its call, and the record that tells its outcome */
static void test_sent(void)
{
    static u8 buf[70000];
    ring_hdr *h = calloc(1, sizeof(ring_hdr) + (1 << 16));
    struct { tick_net n; u8 d[100]; } p;
    ring_rec r;
    u32 s = 7;
    ring_init(h, 1 << 16);
    memset(&p, 0, sizeof p);
    memset(&r, 0, sizeof r);
    if (ring_sent(h, &s) != 0) { puts("sent: empty"); exit(1); }
    r.type = REC_NET_SEND; r.handle = 44; r.b = 0xffffffffu; p.n.pad = 9;
    ring_put(h, &r, &p, sizeof p, 0, 0);
    r.a = 100;
    ring_put(h, &r, &p, sizeof p, 0, 0);
    if (ring_sent(h, &s) != 2) { puts("sent: not told yet"); exit(1); }
    r.type = REC_NET_SENT; r.a = 200; r.b = 1; r.handle = 45;       /* another socket's */
    ring_put(h, &r, &p.n, sizeof p.n, 0, 0);
    if (ring_sent(h, &s) != 2) { puts("sent: other socket"); exit(1); }
    r.b = 0xffffffffu; r.handle = 44;                               /* on its way, then the end of it */
    ring_put(h, &r, &p.n, sizeof p.n, 0, 0);
    if (ring_sent(h, &s) != 1 || s != 0xffffffffu) { puts("sent: pending"); exit(1); }
    r.b = 150;
    ring_put(h, &r, &p.n, sizeof p.n, 0, 0);
    if (ring_sent(h, &s) != 1 || s != 150) { puts("sent: outcome"); exit(1); }
    ring_get(h, buf, sizeof buf);
    s = 0;
    if (ring_sent(h, &s) != 1 || s != 150) { puts("sent: second piece"); exit(1); }
    ring_get(h, buf, sizeof buf);
    if (ring_sent(h, &s) != 0) { puts("sent: not a send"); exit(1); }
    free(h);
    puts("sent ok");
}

/* the program's own connection is silent although other traffic is counted */
static void test_quiet(void)
{
    char q[64];
    u8 p[sizeof(tick_net)];
    tick_net *ni = (tick_net *)p;
    ring_rec r;
    conn_reset();
    if (conn_quiet(q, 64)) { puts("quiet: nothing at all"); exit(1); }
    net_rec(1, 1, 255, 138, "x", 1000);
    if (conn_quiet(q, 64)) { puts("quiet: TCP data"); exit(1); }
    conn_main("10.0.0.1:808");
    if (!conn_quiet(q, 64) || strcmp(q, "10.0.0.1:808")) { puts("quiet: main"); exit(1); }
    net_rec(1, 1, 10, 80, "x", 1000);
    if (conn_quiet(q, 64)) { puts("quiet: main seen"); exit(1); }
    conn_reset();
    memset(&r, 0, sizeof r); memset(p, 0, sizeof p);
    r.type = REC_NET_OPEN; r.a = 1; strcpy(r.port, "n1"); r.dlen = sizeof p;
    ni->proto = 6; ni->remote[0] = 2; ni->remote[3] = 80; ni->remote[4] = 10; ni->remote[7] = 1;
    conn_record(&r, p, 0, 1000);
    if (!conn_quiet(q, 64) || strcmp(q, "10.0.0.1:80")) { puts("quiet: open"); exit(1); }
    r.type = REC_NET_CLOSE;
    conn_record(&r, p, 0, 1000);
    if (conn_quiet(q, 64)) { puts("quiet: closed"); exit(1); }
    puts("quiet ok");
}

static void test_conn(void)
{
    conn c[6];
    char s[70], peer[64];
    int peers, i;
    ring_rec r;
    conn_reset();
    if (conn_total(peer, 64, &peers) || peers) { puts("conn: not empty"); exit(1); }
    net_rec(1, 1, 10, 80, "GET /stat.htm HTTP/1.0\r\nHost: x\r\n", 1000);
    net_rec(0, 1, 10, 80, "HTTP/1.0 200 OK\r\n", 1010);
    net_rec(0, 1, 10, 80, "body", 1020);                /* the same answer */
    net_rec(1, 2, 127, 5000, "wake", 1030);             /* this PC: not in the headline */
    memset(&r, 0, sizeof r);
    r.type = REC_WRITE; r.dlen = 1; strcpy(r.port, "COM1");
    for (i = 0; i < 3; i++) conn_record(&r, (const u8 *)"\x02\x10\xff" + i, "COM1", 1040 + (u32)i);
    if (conn_total(peer, 64, &peers) != 3 || peers != 2 || strcmp(peer, "10.0.0.1")) { printf("conn: headline %s %d\n", peer, peers); exit(1); }
    if (conn_rows(c, 6, 1100) != 3 || strcmp(c[0].name, "10.0.0.1:80") || strcmp(c[1].name, "COM1") || !c[2].local) { puts("conn: rows"); exit(1); }
    conn_text(s, sizeof s, &c[0]);
    if (strcmp(s, "GET /stat.htm HTTP/1.0") || c[0].n_in != 1 || c[0].b_in != 21) { printf("conn: text %s\n", s); exit(1); }
    conn_text(s, sizeof s, &c[1]);
    if (strcmp(s, "02 10 FF") || c[1].n_out != 1) { printf("conn: hex %s\n", s); exit(1); }
    for (i = 0; i < 100; i++) net_rec(1, 1, 11, 1000 + i, "x", 2000 + (u32)i);     /* more than fit */
    if (conn_rows(c, 6, 2100) != CONN_MAX) { puts("conn: full"); exit(1); }
    conn_num(s, sizeof s, 1234567); if (strcmp(s, "1,234,567")) { puts("conn: num"); exit(1); }
    conn_bytes(s, sizeof s, 5ull << 32); if (strcmp(s, "20480 MB")) { puts("conn: bytes"); exit(1); }
    puts("conn ok");
}

static void test_nolisten(void)
{
    char h[400], i[200];
    nolisten_text(NOLISTEN_REFUSED, "GBC.EXE", "x", h, sizeof h, i, sizeof i);
    CHECK(!strcmp(h, "NOT RECORDED: Tick could not listen to GBC.EXE. A protection program on this PC may have refused it. "
                     "The screen is still recorded."));
    CHECK(!strcmp(i, "Record outside the PC (serial tap, network switch), or ask IT for an exception."));
    nolisten_text(NOLISTEN_SILENT, "GBC.EXE", "x", h, sizeof h, i, sizeof i);
    CHECK(strstr(h, "listener did not start in GBC.EXE. A protection program") != 0);
    nolisten_text(NOLISTEN_KIND, "OLD.COM", "A DOS program.", h, sizeof h, i, sizeof i);
    CHECK(!strstr(h, "protection") && !strcmp(i, "A DOS program."));
    nolisten_text(NOLISTEN_REFUSED, "GBC.EXE", "x", h, 20, i, 1);
    CHECK(strlen(h) == 19 && !i[0]);
    nolisten_text(NOLISTEN_NO, "GBC.EXE", "x", h, sizeof h, i, sizeof i);
    CHECK(!h[0] && !i[0]);
    CHECK(!nolisten_due(0, 9999, 0) && nolisten_due(0, 10000, 0) && nolisten_due(0, 50, 1));
    CHECK(!nolisten_due(1, 60000, 0) && !nolisten_due(1, 50, 1));
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    test_text();
    test_live();
    test_nolisten();
    test_diff();
    test_conn();
    test_sent();
    test_quiet();
    test_ring();
    test_zlib(dir);
    test_png(dir);
    printf(fails ? "%d FAILED\n" : "all native tests passed\n", fails);
    return fails != 0;
}
