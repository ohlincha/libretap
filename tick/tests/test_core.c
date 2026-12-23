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
#include "../hook/pend.h"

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
    ring_reader rd;
    u32 s = 7;
    memset(&rd, 0, sizeof rd);
    ring_init(h, 1 << 16);
    memset(&p, 0, sizeof p);
    memset(&r, 0, sizeof r);
    if (ring_sent(&rd, h, &s) != 0) { puts("sent: empty"); exit(1); }
    r.type = REC_NET_SEND; r.handle = 44; r.b = 0xffffffffu; p.n.pad = 9;
    ring_put(h, &r, &p, sizeof p, 0, 0);
    r.a = 100;
    ring_put(h, &r, &p, sizeof p, 0, 0);
    if (ring_sent(&rd, h, &s) != 2) { puts("sent: not told yet"); exit(1); }
    r.type = REC_NET_SENT; r.a = 200; r.b = 1; r.handle = 45;       /* another socket's */
    ring_put(h, &r, &p.n, sizeof p.n, 0, 0);
    if (ring_sent(&rd, h, &s) != 2) { puts("sent: other socket"); exit(1); }
    r.b = 0xffffffffu; r.handle = 44;                               /* on its way, then the end of it */
    ring_put(h, &r, &p.n, sizeof p.n, 0, 0);
    if (ring_sent(&rd, h, &s) != 1 || s != 0xffffffffu) { puts("sent: pending"); exit(1); }
    r.b = 150;
    ring_put(h, &r, &p.n, sizeof p.n, 0, 0);
    if (ring_sent(&rd, h, &s) != 1 || s != 150) { puts("sent: outcome"); exit(1); }
    ring_get(h, buf, sizeof buf);
    s = 0;
    if (ring_sent(&rd, h, &s) != 1 || s != 150) { puts("sent: second piece"); exit(1); }
    ring_get(h, buf, sizeof buf);
    if (ring_sent(&rd, h, &s) != 0) { puts("sent: not a send"); exit(1); }
    /* another program's ring at the same place, the same socket number, id and position: nothing of the first one */
    memset(&rd, 0, sizeof rd);
    ring_init(h, 1 << 16);
    r.type = REC_NET_SEND; r.a = 0; r.b = 0xffffffffu;
    ring_put(h, &r, &p, sizeof p, 0, 0);
    if (ring_sent(&rd, h, &s) != 2) { puts("sent: outcome of an earlier ring"); exit(1); }
    r.type = REC_NET_SENT; r.a = 100; r.b = 30;
    ring_put(h, &r, &p.n, sizeof p.n, 0, 0);
    if (ring_sent(&rd, h, &s) != 1 || s != 30) { puts("sent: new ring"); exit(1); }
    free(h);
    puts("sent ok");
}

/* one send or its outcome (a, b as in ring.h) on socket n1 to 10.0.0.1:80 */
static u32 send_rec(int type, u16 id, u32 a, u32 b, u32 n, u32 now)
{
    u8 p[600];
    ring_rec r;
    tick_net *ni = (tick_net *)p;
    memset(&r, 0, sizeof r);
    memset(p, 'x', sizeof p);
    memset(p, 0, sizeof *ni);
    r.type = (u16)type; r.a = a; r.b = b; r.dlen = (u32)sizeof *ni + n;
    strcpy(r.port, "n1");
    ni->proto = 6; ni->pad = id; ni->remote[0] = 2; ni->remote[3] = 80; ni->remote[4] = 10; ni->remote[7] = 1;
    return conn_record(&r, p, 0, now);
}

static void sent_is(const char *what, u32 n_out, u32 b_out)
{
    conn c;
    if (conn_rows(&c, 1, 9000) != 1 || c.n_out != n_out || (u32)c.b_out != b_out) {
        printf("counts: %s: %u messages, %u bytes\n", what, c.n_out, (u32)c.b_out);
        exit(1);
    }
}

/* how many bytes of a send count */
static void test_sendcount(void)
{
    const u32 later = 0xffffffffu;
    ring_rec r;
    u32 i;
    memset(&r, 0, sizeof r);
    r.a = 1000; r.b = 100;
    CHECK(ring_send_bytes(&r, 1000) == 100);
    r.b = 0; CHECK(ring_send_bytes(&r, 1000) == 0);
    r.b = later; CHECK(ring_send_bytes(&r, 1000) == 1000);
    conn_reset();
    send_rec(REC_NET_SEND, 0, 500, 100, 500, 1000);                 /* send() that took 100 of 500 */
    sent_is("cut short at once", 1, 100);
    conn_reset();
    send_rec(REC_NET_SEND, 1, 0, later, 200, 1000);                 /* fails, told after 5000 others */
    for (i = 0; i < 5000; i++) send_rec(REC_NET_SEND, 0, 10, 10, 10, 3000);
    sent_is("before the outcome", 2, 50200);
    CHECK(send_rec(REC_NET_SENT, 1, 200, 0, 0, 4000) == 200);
    sent_is("failed late", 1, 50000);
    CHECK(send_rec(REC_NET_SENT, 1, 200, 0, 0, 4000) == 0);         /* once only */
    conn_reset();
    send_rec(REC_NET_SEND, 2, 0, later, 300, 1000);                 /* two pieces, then 350 of 600 went out */
    send_rec(REC_NET_SEND, 2, 300, later, 300, 1000);
    CHECK(send_rec(REC_NET_SENT, 2, 600, later, 0, 1000) == 0);
    CHECK(send_rec(REC_NET_SENT, 2, 600, 350, 0, 1000) == 250);
    sent_is("cut short late", 1, 350);
    conn_reset();
    send_rec(REC_NET_SEND, 3, 0, later, 300, 1000);                 /* the second piece already with its outcome */
    send_rec(REC_NET_SEND, 3, 50, 50, 50, 1000);
    CHECK(send_rec(REC_NET_SENT, 3, 600, 350, 0, 1000) == 0);
    sent_is("half known", 1, 350);
    conn_reset();
    send_rec(REC_NET_SEND, 4, 0, later, 10, 1000);                  /* one message of two sends, both fail */
    send_rec(REC_NET_SEND, 5, 0, later, 20, 1000);
    send_rec(REC_NET_SENT, 5, 20, 0, 0, 1000);
    sent_is("one of two failed", 1, 10);
    send_rec(REC_NET_SENT, 4, 10, 0, 0, 1000);
    sent_is("both failed", 0, 0);
    conn_reset();
    send_rec(REC_NET_SEND, 6, 0, later, 10, 1000);
    conn_clear();                                                   /* a new recording: nothing to take back */
    CHECK(send_rec(REC_NET_SENT, 6, 10, 0, 0, 1000) == 0);
    puts("counts ok");
}

/* a send of the text s (outcome still to come), as send_rec */
static void send_text(u16 id, u32 a, const char *s)
{
    u8 p[600];
    ring_rec r;
    tick_net *ni = (tick_net *)p;
    memset(&r, 0, sizeof r);
    memset(p, 0, sizeof *ni);
    strcpy((char *)p + sizeof *ni, s);
    r.type = REC_NET_SEND; r.a = a; r.b = 0xffffffffu; r.dlen = (u32)(sizeof *ni + strlen(s));
    strcpy(r.port, "n1");
    ni->proto = 6; ni->pad = id; ni->remote[0] = 2; ni->remote[3] = 80; ni->remote[4] = 10; ni->remote[7] = 1;
    conn_record(&r, p, 0, 1000);
}

static void shown_is(const char *what, const char *want)
{
    conn c;
    char t[200];
    conn_rows(&c, 1, 9000);
    conn_text(t, sizeof t, &c);
    if (strcmp(t, want)) { printf("preview: %s: \"%s\", not \"%s\"\n", what, t, want); exit(1); }
}

/* the live preview never shows bytes that did not go out */
static void test_preview(void)
{
    char big[101];
    u32 i;
    conn_reset();
    send_text(1, 0, "ABC"); send_text(2, 0, "DEF"); send_text(3, 0, "GHI");
    shown_is("all", "ABCDEFGHI");
    send_rec(REC_NET_SENT, 1, 3, 0, 0, 1000);
    shown_is("first failed", "DEFGHI");
    send_rec(REC_NET_SENT, 2, 3, 1, 0, 1000);
    shown_is("second cut short", "DGHI");
    send_text(4, 0, "JK");
    send_rec(REC_NET_SENT, 3, 3, 0, 0, 1000);
    shown_is("third failed", "DJK");
    send_rec(REC_NET_SENT, 4, 2, 2, 0, 1000);
    shown_is("last went out", "DJK");
    conn_reset();                                       /* the shown part is full: what would follow is not known any more */
    memset(big, 'x', 100); big[100] = 0;
    send_text(1, 0, "ABC"); send_text(2, 0, big);
    send_rec(REC_NET_SENT, 1, 3, 0, 0, 1000);
    send_text(3, 0, "END");
    big[61] = 0; strcat(big, "...");
    shown_is("full", big);
    conn_reset();                                       /* pieces of two sends mixed */
    send_text(1, 0, "ABC"); send_text(2, 0, "123"); send_text(1, 3, "DEF");
    send_rec(REC_NET_SENT, 1, 6, 0, 0, 1000);
    shown_is("mixed", "");
    conn_reset();                                       /* a piece was lost on the way to Tick */
    send_text(1, 0, "ABC"); send_text(2, 3, "DEF");
    send_rec(REC_NET_SENT, 2, 6, 4, 0, 1000);
    shown_is("incomplete", "");
    conn_reset();                                       /* too many unknown ones: the first is given up */
    for (i = 1; i <= 4097; i++) send_text((u16)i, 0, "Q");
    shown_is("given up", "");
    puts("preview ok");
}

static u32 pend_new(void *io, void *h, void *ev, void *ctx, int state)
{
    pend_entry e;
    memset(&e, 0, sizeof e);
    e.io = io; e.h = h; e.ev = ev; e.ctx = ctx; e.state = state;
    return pend_put(&e);
}

/* the listener's table of running reads */
static void test_pend(void)
{
    char snap[8];
    char io[80], h1, h2, ev, ev2, ctx;
    ULONG_PTR was[2] = {0, 16}, v[2] = {0, 16};
    pend_entry c, d;
    u32 a, b;
    int i;
    CHECK(!io_over(v, was));
    v[1] = 15; CHECK(io_over(v, was));
    v[0] = IO_PENDING; CHECK(!io_over(v, was));
    was[0] = IO_PENDING; v[0] = 0; CHECK(io_over(v, was));
    /* looked at, taken by another, the same block and slot used again: the old copy takes nothing */
    a = pend_new(io, &h1, &ev, io, PEND_RUN);
    i = pend_index(a);
    CHECK(i >= 0 && pend_look(i, &c) && pend_begin(i, c.id, 0) == 1 && pend_begin(i, c.id, 0) == -1 && !pend_end(i) && !pend_begin(i, c.id, 0) && !npend);
    for (b = 0; b < MAXPEND; b++) { a = pend_new(io, &h1, &ev, io, PEND_RUN); if (pend_index(a) == i) break; pend_look(pend_index(a), &d); pend_end(pend_index(a)); }
    CHECK(pend_index(a) == i && pend[i].io == c.io && !pend_begin(i, c.id, 0) && npend == 1);
    CHECK(pend[i].ctx == io && pend_of(&ev, 0) == a && pend_of(0, io) == a && !pend_of(&ev2, 0));
    /* closed: only what was started before */
    b = pend_new(io + 1, &h1, 0, 0, PEND_RUN);
    pend_forget(&h1, a);
    CHECK(pend_index(a) < 0 && pend_index(b) >= 0 && npend == 1);
    pend_forget(&h2, pend_ids); CHECK(npend == 1);
    pend_forget(&h1, pend_ids); CHECK(npend == 0);
    /* one event for two operations, or for something else too, says nothing; nor before the call has returned */
    a = pend_new(io, &h1, &ev, 0, PEND_RUN);
    b = pend_new(io + 1, &h1, &ev, 0, PEND_RUN);
    CHECK(a && b && !pend_of(&ev, 0));
    a = pend_new(io + 2, &h1, &ev2, 0, PEND_CALL);
    CHECK(!pend_of(&ev2, 0));
    pend[pend_index(a)].state = PEND_RUN; CHECK(pend_of(&ev2, 0) == a);
    pend_event_shared(&ev2); CHECK(!pend_of(&ev2, 0));
    pend_forget(&h1, pend_ids);
    /* a third one with the same event, after the second and after a use Tick does not follow; alone again once all are over */
    for (b = 0; b < 4; b++) { CHECK(pend_new(io + b, &h1, &ev, 0, PEND_RUN)); CHECK(b ? !pend_of(&ev, 0) : pend_of(&ev, 0) != 0); }
    pend_end(pend_index(pend_of(0, io + 1))); CHECK(!pend_of(&ev, 0));
    CHECK(pend_new(io + 1, &h1, &ev, 0, PEND_RUN) && !pend_of(&ev, 0));
    pend_forget(&h1, pend_ids);
    a = pend_new(io, &h1, &ev, 0, PEND_RUN); CHECK(pend_of(&ev, 0) == a);
    pend_event_shared(&ev); CHECK(pend_new(io + 1, &h1, &ev, 0, PEND_RUN) && !pend_of(&ev, 0));
    pend_forget(&h1, pend_ids); CHECK(!npend);
    /* an entry being copied is still found; closing the handle leaves it to its thread, which learns that it is late */
    a = pend_new(io, &h1, &ev, 0, PEND_RUN); i = pend_index(a);
    CHECK(pend_begin(i, a, 0) == 1 && pend_of(&ev, 0) == a && pend_of(0, io) == a && pend_begin(i, a, 1) == -1);
    pend_forget(&h1, pend_ids); CHECK(npend == 1 && pend[i].late && !pend_of(&ev, 0));
    b = pend_new(io, &h1, &ev, 0, PEND_RUN); CHECK(pend_of(&ev, 0) == b && pend_of(0, io) == b);
    pend_end(i); CHECK(npend == 1 && pend_index(b) >= 0);
    pend_forget(&h1, pend_ids); CHECK(!npend);
    /* told before its call returned: the copy waits for the thread in the call, nobody else takes the entry */
    a = pend_new(io, &h1, 0, &ctx, PEND_CALL); i = pend_index(a);
    CHECK(pend_of(0, io) == a && pend_begin(i, a, 0) == 1 && pend_keep(i, snap, 5) == 1 && pend[i].told && !pend[i].busy);
    CHECK(!pend_begin(i, a, 0) && !pend_of(0, io));
    pend_forget(&h1, pend_ids); CHECK(npend == 1);
    CHECK(pend_run(i) && pend[i].busy && pend[i].snap_n == 5 && pend_end(i) == (void *)snap && !npend);
    a = pend_new(io, &h1, 0, &ctx, PEND_CALL); i = pend_index(a);          /* or it finished at once */
    CHECK(pend_begin(i, a, 0) == 1 && pend_keep(i, snap, 5) && pend_begin(i, a, 1) == 1 && pend[i].told && pend_end(i) == (void *)snap);
    a = pend_new(io, &h1, 0, &ctx, PEND_CALL); i = pend_index(a);          /* the call returned while it was being copied */
    CHECK(pend_begin(i, a, 0) == 1 && !pend_run(i) && !pend_keep(i, snap, 5) && pend[i].busy && pend_end(i) == (void *)snap);
    a = pend_new(io, &h1, 0, &ctx, PEND_CALL); i = pend_index(a);          /* the thread in the call did not wait longer */
    CHECK(pend_begin(i, a, 0) == 1); pend[i].late = 1;
    CHECK(!pend_keep(i, 0, 5) && !pend[i].snap_n && !pend_end(i) && !npend);
    /* one context for two blocks, also when the first has ended */
    a = pend_new(io, &h1, 0, &ctx, PEND_RUN); CHECK(pend[pend_index(a)].ctx == &ctx);
    pend_forget(&h1, pend_ids);
    a = pend_new(io, &h1, 0, &ctx, PEND_RUN); CHECK(pend[pend_index(a)].ctx == &ctx);
    pend_forget(&h1, pend_ids);
    a = pend_new(io + 1, &h1, 0, &ctx, PEND_RUN); CHECK(!pend[pend_index(a)].ctx);
    pend_forget(&h1, pend_ids);
    /* full; the counter goes round */
    pend_ids = 0xfffffff0u;
    for (b = 0; b < MAXPEND; b++) CHECK(pend_new(io + b, &h1, 0, 0, PEND_RUN));
    CHECK(!pend_new(io + 70, &h1, 0, 0, PEND_RUN) && npend == MAXPEND);
    pend_forget(&h1, 0xfffffff8u); CHECK(npend == MAXPEND - 8);
    pend_forget(&h1, pend_ids); CHECK(!npend);
    puts("pending table ok");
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
    /* only broadcasts; opening and closing a USB device brings no data */
    conn_reset();
    ni->proto = 17; ni->remote[4] = ni->remote[5] = ni->remote[6] = ni->remote[7] = 255;
    r.type = REC_NET_SEND; r.a = r.b = 4; r.dlen = sizeof p + 4;
    {
        u8 d[sizeof p + 4];
        memset(d, 'x', sizeof d);
        memcpy(d, p, sizeof p);
        conn_record(&r, d, 0, 1000);
        if (!conn_quiet(q, 64)) { puts("quiet: broadcasts"); exit(1); }
        memset(&r, 0, sizeof r);
        strcpy(r.port, "u1"); r.type = REC_OPEN; r.a = 1; r.dlen = 7;
        conn_record(&r, (const u8 *)"\\\\.\\CAR", 0, 1000);
        r.type = REC_CLOSE; r.dlen = 0;
        conn_record(&r, d, 0, 1000);
        r.type = REC_USB_XFER; r.b = 0x81;                      /* a read that failed */
        conn_record(&r, d, 0, 1000);
        if (!conn_quiet(q, 64)) { puts("quiet: USB without data"); exit(1); }
        r.dlen = 2;
        conn_record(&r, d, 0, 1000);
        if (conn_quiet(q, 64)) { puts("quiet: USB data"); exit(1); }
        /* 192.168.0.255 is an ordinary computer on 192.168.0.0/23 */
        conn_reset();
        ni = (tick_net *)d;
        ni->remote[4] = 192; ni->remote[5] = 168; ni->remote[6] = 0; ni->remote[7] = 255;
        memset(&r, 0, sizeof r);
        strcpy(r.port, "n1"); r.type = REC_NET_RECV; r.a = 4; r.dlen = sizeof d;
        conn_record(&r, d, 0, 1000);
        if (conn_quiet(q, 64)) { puts("quiet: a computer at .255"); exit(1); }
        conn_reset();
        ni->remote[4] = 239; ni->remote[7] = 250;               /* multicast */
        conn_record(&r, d, 0, 1000);
        if (!conn_quiet(q, 64)) { puts("quiet: multicast"); exit(1); }
    }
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
    test_sendcount();
    test_preview();
    test_pend();
    test_quiet();
    test_ring();
    test_zlib(dir);
    test_png(dir);
    printf(fails ? "%d FAILED\n" : "all native tests passed\n", fails);
    return fails != 0;
}
