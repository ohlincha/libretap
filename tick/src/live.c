/* The live traffic line (live.h). */
#include "live.h"

#define TEXT_MAX 60             /* characters of text shown */
#define HEX_MAX 10              /* bytes shown as hex */

static void put(char *line, u32 cap, u32 *k, char c)
{
    if (*k + 1 < cap) line[(*k)++] = c;
}

static void puts_(char *line, u32 cap, u32 *k, const char *s)
{
    while (*s) put(line, cap, k, *s++);
}

static void putu(char *line, u32 cap, u32 *k, u32 v)
{
    char d[12];
    int i = 0;
    do d[i++] = (char)('0' + v % 10), v /= 10; while (v);
    while (i) put(line, cap, k, d[--i]);
}

void live_format(char *line, u32 cap, const char *port, int out_dir, const u8 *p, u32 kept, u32 total)
{
    static const char hx[] = "0123456789ABCDEF";
    u32 i, k = 0, printable = 0;
    int text = kept > 0;
    if (!cap) return;
    for (i = 0; i < kept; i++) {
        if (p[i] >= 0x20 && p[i] < 0x7F) printable++;
        else if (p[i] != '\r' && p[i] != '\n' && p[i] != '\t') text = 0;
    }
    if (!printable) text = 0;
    puts_(line, cap, &k, port);
    puts_(line, cap, &k, out_dir ? " -> " : " <- ");
    if (text) {
        u32 shown = 0, space = 0;
        for (i = 0; i < kept && shown < TEXT_MAX; i++) {
            if (p[i] < 0x20) { space = shown > 0; continue; }     /* CR, LF, tab: one space between words */
            if (space) put(line, cap, &k, ' '), shown++, space = 0;
            put(line, cap, &k, (char)p[i]);
            shown++;
        }
        if (i < kept || total > kept) puts_(line, cap, &k, " ...");
    } else {
        for (i = 0; i < kept && i < HEX_MAX; i++) {
            if (i) put(line, cap, &k, ' ');
            put(line, cap, &k, hx[p[i] >> 4]);
            put(line, cap, &k, hx[p[i] & 15]);
        }
        if (total > HEX_MAX) {
            puts_(line, cap, &k, " ... (");
            putu(line, cap, &k, total);
            puts_(line, cap, &k, " bytes)");
        }
    }
    line[k] = 0;
}

void live_init(live_acc *a)
{
    a->kept = a->total = 0;
    a->t = 0;
    a->dir = -1;
}

static int is_text(const live_acc *a);

static int flush(live_acc *a, const char *port, char *line, u32 cap)
{
    u32 i, words = 0;
    if (a->dir < 0 || !a->total) return 0;
    for (i = 0; i < a->kept; i++) words += a->buf[i] > 0x20;
    if (!words && a->total == a->kept && is_text(a)) {    /* only CR, LF, spaces: no line */
        live_init(a);
        return 0;
    }
    live_format(line, cap, port, a->dir, a->buf, a->kept, a->total);
    live_init(a);
    return 1;
}

static int is_text(const live_acc *a)
{
    u32 i;
    for (i = 0; i < a->kept; i++)
        if ((a->buf[i] < 0x20 || a->buf[i] >= 0x7F) && a->buf[i] != '\r' && a->buf[i] != '\n' && a->buf[i] != '\t') return 0;
    return 1;
}

int live_add(live_acc *a, const char *port, int out_dir, const u8 *p, u32 n, u32 now, char *line, u32 cap)
{
    int ready = 0;
    u32 i;
    out_dir = out_dir != 0;
    if (a->dir >= 0 && a->dir != out_dir) ready = flush(a, port, line, cap);
    for (i = 0; i < n; i++) {
        if (a->kept < LIVE_KEEP) a->buf[a->kept++] = p[i];
        a->total++;
        a->dir = out_dir;
        /* text: a line ends at LF or a lone CR, or when the gatherer is full; binary waits for a pause or
         * the other direction, so a frame stays one line (the newest line wins) */
        if (is_text(a) && (p[i] == '\n' || (p[i] == '\r' && (i + 1 >= n || p[i + 1] != '\n')) || a->kept == LIVE_KEEP))
            ready |= flush(a, port, line, cap);
    }
    a->t = now;
    return ready;
}

int live_idle(live_acc *a, const char *port, u32 now, u32 quiet_ms, char *line, u32 cap)
{
    if (a->dir < 0 || now - a->t < quiet_ms) return 0;
    return flush(a, port, line, cap);
}

static void add(char *d, u32 cap, const char *s)
{
    u32 k = 0;
    while (k < cap && d[k]) k++;
    if (k >= cap) return;
    puts_(d, cap, &k, s);
    d[k] = 0;
}

void nolisten_text(int how, const char *name, const char *why, char *head, u32 hcap, char *hint, u32 icap)
{
    head[0] = hint[0] = 0;
    if (how == NOLISTEN_NO) return;
    add(head, hcap, how == NOLISTEN_SILENT ? "NOT RECORDED: Tick's listener did not start in " : "NOT RECORDED: Tick could not listen to ");
    add(head, hcap, name);
    add(head, hcap, ". ");
    if (how != NOLISTEN_KIND) add(head, hcap, "A protection program on this PC may have refused it. ");
    add(head, hcap, "The screen is still recorded.");
    add(hint, icap, how == NOLISTEN_KIND ? why : "Record outside the PC (serial tap, network switch), or ask IT for an exception.");
}

int nolisten_due(int reported, u32 age, int ended) { return !reported && (ended || age >= NOLISTEN_WAIT); }
