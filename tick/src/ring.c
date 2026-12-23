/* ring.c - see ring.h */
#include "ring.h"

#define DATA(h) ((h)->version == 1 ? (u8 *)(h) + RING_V1_HDR : (u8 *)((h) + 1))

void ring_init(ring_hdr *h, u32 size) { ring_init_version(h, size, RING_VERSION); }

void ring_init_version(ring_hdr *h, u32 size, u32 version)
{
    memset(h, 0, (version == 1 ? RING_V1_HDR : (u32)sizeof *h) + size);
    h->magic = RING_MAGIC;
    h->version = version;
    h->size = size;
}

static void copy_in(ring_hdr *h, u32 off, const void *src, u32 n)
{
    u32 m = h->size - 1, o = off & m, first = h->size - o;
    if (!n) return;
    if (first >= n) memcpy(DATA(h) + o, src, n);
    else {
        memcpy(DATA(h) + o, src, first);
        memcpy(DATA(h), (const u8 *)src + first, n - first);
    }
}

static void copy_out(ring_hdr *h, u32 off, void *dst, u32 n)
{
    u32 m = h->size - 1, o = off & m, first = h->size - o;
    if (first >= n) memcpy(dst, DATA(h) + o, n);
    else {
        memcpy(dst, DATA(h) + o, first);
        memcpy((u8 *)dst + first, DATA(h), n - first);
    }
}

static void zero(ring_hdr *h, u32 off, u32 n)
{
    u32 m = h->size - 1, o = off & m, first = h->size - o;
    if (first >= n) memset(DATA(h) + o, 0, n);
    else {
        memset(DATA(h) + o, 0, first);
        memset(DATA(h), 0, n - first);
    }
}

int ring_put(ring_hdr *h, ring_rec *rec, const void *p1, u32 n1, const void *p2, u32 n2)
{
    u32 len = ((u32)sizeof(ring_rec) + n1 + n2 + 3) & ~3u, r;
    if (len > h->size / 4) { __sync_fetch_and_add(&h->drops, 1); return 0; }
    for (;;) {
        u32 t;
        r = h->reserve;
        t = h->tail;
        if (r - t + len > h->size) { __sync_fetch_and_add(&h->drops, 1); return 0; }
        if (__sync_bool_compare_and_swap(&h->reserve, r, r + len)) break;
    }
    rec->dlen = n1 + n2;
    *(volatile u32 *)(DATA(h) + (r & (h->size - 1))) = len;     /* length known, not done */
    copy_in(h, r + 4, (const u8 *)rec + 4, (u32)sizeof(ring_rec) - 4);
    copy_in(h, r + (u32)sizeof(ring_rec), p1, n1);
    copy_in(h, r + (u32)sizeof(ring_rec) + n1, p2, n2);
    __sync_synchronize();
    *(volatile u32 *)(DATA(h) + (r & (h->size - 1))) = len | RING_DONE;
    return 1;
}

u32 ring_get(ring_hdr *h, void *buf, u32 cap)
{
    u32 t = h->tail, hdr, len;
    if (t == h->reserve) return 0;
    hdr = *(volatile u32 *)(DATA(h) + (t & (h->size - 1)));
    if (!(hdr & RING_DONE)) return 0;
    __sync_synchronize();
    len = hdr & ~RING_DONE;
    if (len < sizeof(ring_rec) || len > h->size / 4 || (len & 3)) {   /* corrupt: resync */
        ring_skip(h);
        return 0;
    }
    copy_out(h, t, buf, len < cap ? len : cap);
    zero(h, t, len);
    __sync_synchronize();
    h->tail = t + len;
    return len < cap ? len : cap;
}

void ring_skip(ring_hdr *h)
{
    u32 t = h->tail, r = h->reserve, len;
    if (t == r) return;
    len = *(volatile u32 *)(DATA(h) + (t & (h->size - 1))) & ~RING_DONE;
    if (len < sizeof(ring_rec) || len > r - t || (len & 3)) len = r - t;   /* lost track: drop all */
    zero(h, t, len);
    __sync_synchronize();
    h->tail = t + len;
    __sync_fetch_and_add(&h->drops, 1);
}

typedef struct { ring_rec r; tick_net n; } sent_rec;

static int ring_look(ring_hdr *h, u32 t, sent_rec *s, u32 *len)
{
    u32 hdr;
    if (t == h->reserve) return 0;
    hdr = *(volatile u32 *)(DATA(h) + (t & (h->size - 1)));
    *len = hdr & ~RING_DONE;
    if (!(hdr & RING_DONE) || *len < sizeof(ring_rec) || *len > h->size / 4 || (*len & 3)) return 0;
    __sync_synchronize();
    copy_out(h, t, &s->r, (u32)sizeof s->r);
    if (*len < sizeof s->r + sizeof s->n || s->r.dlen < sizeof s->n) s->n.pad = 0;
    else copy_out(h, t + (u32)sizeof s->r, &s->n, (u32)sizeof s->n);
    return 1;
}

u32 ring_send_bytes(const ring_rec *r, u32 n)
{
    if (r->b == 0xffffffffu) return n;
    if (!r->b && r->a) return 0;
    return r->a == n && r->b < n ? r->b : n;
}

int ring_sent(ring_reader *rd, ring_hdr *h, u32 *sent)
{
    sent_rec a, b;
    u32 t = h->tail, len, i, end = 1024;
    int told = 0;
    if (!ring_look(h, t, &a, &len) || a.r.type != REC_NET_SEND || a.r.b != 0xffffffffu || !a.n.pad) return 0;
    if (rd->last.id == a.n.pad && rd->last.sent != 0xffffffffu && rd->last.handle == a.r.handle && rd->last.at - t <= h->size) {
        *sent = rd->last.sent;
        return 1;
    }
    for (i = 0, t += len; i < end; i++, t += len) {
        if (!ring_look(h, t, &b, &len)) return told ? 1 : 2;
        if (b.r.type == REC_NET_SENT && b.n.pad == a.n.pad && b.r.handle == a.r.handle) {
            rd->last.at = t; rd->last.handle = a.r.handle; rd->last.id = a.n.pad;
            *sent = rd->last.sent = b.r.b;
            if (b.r.b != 0xffffffffu) return 1;
            told = 1;                       /* on its way: is the end of it here too? */
            end = i + 64;
        }
    }
    return told ? 1 : 3;
}

const char *ring_call_name(u32 c, int posix)
{
    switch (c) {
    case CALL_READ: return posix ? "read" : "ReadFile";
    case CALL_WRITE: return posix ? "write" : "WriteFile";
    case CALL_GETOVERLAPPED: return "GetOverlappedResult";
    case CALL_READ_LATE: return "ReadFile (overlapped, seen late)";
    case CALL_TRANSMITCHAR: return "TransmitCommChar";
    case CALL_READV: return "readv";
    case CALL_WRITEV: return "writev";
    case CALL_CONNECT: return "connect";
    case CALL_SEND: return "send";
    case CALL_RECV: return "recv";
    case CALL_SENDTO: return "sendto";
    case CALL_RECVFROM: return "recvfrom";
    case CALL_WSASEND: return "WSASend";
    case CALL_WSARECV: return "WSARecv";
    case CALL_WSASENDTO: return "WSASendTo";
    case CALL_WSARECVFROM: return "WSARecvFrom";
    case CALL_WSAGETOVERLAPPED: return "WSAGetOverlappedResult";
    case CALL_SENDMSG: return "sendmsg";
    case CALL_RECVMSG: return "recvmsg";
    case CALL_ACCEPT: return "accept";
    case CALL_CLOSESOCKET: return posix ? "close" : "closesocket";
    case CALL_WINUSB_CONTROL: return "WinUsb_ControlTransfer";
    case CALL_WINUSB_READ: return "WinUsb_ReadPipe";
    case CALL_WINUSB_WRITE: return "WinUsb_WritePipe";
    case CALL_HID_GETFEATURE: return "HidD_GetFeature";
    case CALL_HID_SETFEATURE: return "HidD_SetFeature";
    case CALL_HID_GETINPUT: return "HidD_GetInputReport";
    case CALL_HID_SETOUTPUT: return "HidD_SetOutputReport";
    case CALL_USBFS_CONTROL: return "ioctl USBDEVFS_CONTROL";
    case CALL_USBFS_BULK: return "ioctl USBDEVFS_BULK";
    case CALL_USBFS_SUBMIT: return "ioctl USBDEVFS_SUBMITURB";
    case CALL_USBFS_REAP: return "ioctl USBDEVFS_REAPURB";
    case CALL_AFD_SEND: return "send (system call)";
    case CALL_AFD_RECV: return "receive (system call)";
    case CALL_AFD_SEEN: return "(already open)";
    case CALL_SSL_READ: return "SSL_read";
    case CALL_SSL_WRITE: return "SSL_write";
    case CALL_SSL_CONNECT: return "SSL_connect";
    case CALL_SSL_FREE: return "SSL_free";
    }
    return "?";
}
