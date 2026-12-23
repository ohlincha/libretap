/* ring.h - lock-free event ring shared by TickHook.dll (writers: any thread
 * of the vendor program) and Tick (one reader).
 *
 * Writers never wait: they reserve space with one compare-and-swap; if the
 * ring is full the record is dropped and 'drops' is counted.  Offsets are
 * free-running u32 counters; the data area size is a power of two.
 * Record layout: u32 header (total length, multiple of 4; bit 31 = done),
 * then the record body.  The reader zeroes what it consumed. */
#ifndef TICK_RING_H
#define TICK_RING_H
#include "rt.h"

#define RING_MAGIC   0x4b434954u    /* "TICK" */
#define RING_VERSION 2              /* 2: the header carries device handles (Tick 0.8) */
#define RING_V1_HDR  64u            /* version 1 (Tick 0.5-0.7): 64-byte header, records otherwise the same.
                                     * A hook loaded by an older Tick stays in the program until it ends and
                                     * keeps writing version-1 records; Tick reads them (launch.c make_ring) */
#define RING_DATA    (4u << 20)     /* 4 MB: over a second at 3 MB/s, and bursts of 1 MB (1 MB until Tick 0.9.6) */
#define RING_SMALL   (1u << 20)     /* when there is no room for that in Tick or in the program; also older Ticks' size.
                                     * The hooks go by ring_hdr.size, never by these */
#define RING_DONE    0x80000000u
#define RING_MAXREC  (64u * 1024)   /* larger payloads are split */

typedef struct {
    u32 magic, version, size;
    volatile u32 active;            /* 1 while Tick reads; writers skip work when 0 */
    volatile u32 reserve;           /* next free offset (writers) */
    volatile u32 tail;              /* next offset to read (reader) */
    volatile u32 drops;             /* records dropped because the ring was full */
    volatile u32 hooked;            /* number of import slots patched (status) */
    u32 tick_pid, target_pid;
    u32 pad[6];                     /* [0] 1 started by Tick, 2 attached; [2] KIND_* left out */
    /* the program's handles to an interface card's device, opened before Tick attached (finder.c):
     * the hook records their calls; it takes new ones whenever dev_seq changes */
    volatile u32 dev_seq;
    u32 dev_handle[4];
    char dev_name[4][60];           /* "\Device\Name" */
    u32 pad2[3];
} ring_hdr;                         /* 336 bytes, followed by 'size' data bytes */

/* Record types (body = ring_rec, then 'dlen' payload bytes) */
enum {
    REC_TEXT = 1,       /* payload: UTF-8 status text */
    REC_OPEN,           /* a = ok, b = GetLastError; payload: UTF-8 path */
    REC_CLOSE,
    REC_READ,           /* a = requested; payload: bytes read */
    REC_WRITE,          /* a = requested, b = written (or ~0 if pending); payload: bytes */
    REC_DCB,            /* a = ok; payload: DCB (28 bytes) */
    REC_TIMEOUTS,       /* a = ok; payload: COMMTIMEOUTS (20 bytes) */
    REC_ESCAPE,         /* a = function, b = ok */
    REC_IOCTL,          /* a = code, b = in length, c = out length; payload: in then out */
    REC_PURGE,          /* a = flags */
    REC_SETUP,          /* a = in queue, b = out queue */
    REC_ERROR,          /* payload: UTF-8 text */
    REC_TERMIOS,        /* Linux: a = ok, c = call (1 tcsetattr, 2 ioctl TCSETS*); payload: tick_termios */
    REC_MODEM,          /* Linux: a = op (1 set, 2 bits on, 3 bits off), b = TIOCM_* bits, c = ok */
    REC_NET_OPEN,       /* a = ok, b = error, c = call; payload: tick_net (port "n<N>" a socket, "t<N>" TLS) */
    REC_NET_SEND,       /* a = bytes asked to send, b = bytes sent (~0 pending), c = call; payload: tick_net + data.
                         * With an id in tick_net: recorded before the call, a = where in the send these bytes are, and a
                         * REC_NET_SENT with the same id follows */
    REC_NET_RECV,       /* a = bytes asked for, c = call; payload: tick_net + data */
    REC_NET_CLOSE,      /* c = call; payload: tick_net */
    REC_USB_CTRL,       /* a = ok, b = bytes transferred, c = call; payload: 8-byte SETUP packet + data */
    REC_USB_XFER,       /* a = ok, b = endpoint (bit 7 = in), c = call; payload: data */
    REC_NET_SENT        /* what became of a send recorded before its call: a = bytes asked, b = bytes sent (~0 on its
                         * way), c = call; payload: tick_net with the send's id */
};

/* a socket as the hooks see it: sockaddr_in / sockaddr_in6 bytes (the same
 * layout on Windows and Linux), zero when unknown */
typedef struct {
    u16 proto;          /* 6 TCP, 17 UDP */
    u16 pad;            /* a send's id, else 0 */
    u8 local[28];
    u8 remote[28];
} tick_net;

/* kinds Tick may tell the hooks to leave out: ring_hdr.pad[2] bits */
#define KIND_SERIAL 1
#define KIND_NET    2
#define KIND_USB    4
#define KIND_CARD   8   /* devices of vendor drivers that are not USB (interface cards) */

/* rec.c "call" numbers (names: ring_call_name) */
enum {
    CALL_READ = 1, CALL_WRITE, CALL_GETOVERLAPPED, CALL_READ_LATE, CALL_TRANSMITCHAR, CALL_READV, CALL_WRITEV,
    CALL_CONNECT = 9, CALL_SEND, CALL_RECV, CALL_SENDTO, CALL_RECVFROM, CALL_WSASEND, CALL_WSARECV, CALL_WSASENDTO,
    CALL_WSARECVFROM, CALL_WSAGETOVERLAPPED, CALL_SENDMSG, CALL_RECVMSG, CALL_ACCEPT, CALL_CLOSESOCKET,
    CALL_WINUSB_CONTROL = 30, CALL_WINUSB_READ, CALL_WINUSB_WRITE, CALL_HID_GETFEATURE, CALL_HID_SETFEATURE,
    CALL_HID_GETINPUT, CALL_HID_SETOUTPUT, CALL_USBFS_CONTROL, CALL_USBFS_BULK, CALL_USBFS_SUBMIT, CALL_USBFS_REAP,
    /* TLS plaintext (Tick 0.9): network records whose port is "t<N>" (one per OpenSSL connection) */
    CALL_SSL_READ = 50, CALL_SSL_WRITE, CALL_SSL_CONNECT, CALL_SSL_FREE,
    CALL_AFD_SEND = 60, CALL_AFD_RECV, CALL_AFD_SEEN     /* sockets at the system-call level (.NET; Tick 0.9.8) */
};
const char *ring_call_name(u32 call, int posix);

/* Linux port settings as Tick records them (independent of libc's struct termios) */
typedef struct {
    u32 iflag, oflag, cflag, lflag;
    u32 ispeed, ospeed;     /* baud */
    u8 cc[20];
} tick_termios;

#define RECF_QPC 1      /* t is a QueryPerformanceCounter value, else a FILETIME */
#define RECF_UNIXUS 2   /* t is Unix time in microseconds (Linux) */

typedef struct {
    u32 hdr;
    u16 type, flags;
    u32 tid;
    u32 handle;
    u64 t;
    u32 a, b, c;
    u32 dlen;
    char port[8];       /* "COM1" ... */
} ring_rec;             /* 48 bytes */

/* what the reader keeps about one ring; cleared (memset 0) whenever a ring is made or taken over */
typedef struct {
    struct { u32 at, handle, sent; u16 id; } last;      /* the outcome found last: one long send is many records */
    int held;                                           /* the record at the tail waits for its outcome */
    u32 held_at, held_since;
} ring_reader;

/* writer: copies rec (hdr is filled in) and up to two payload pieces;
 * returns 0 when dropped */
int ring_put(ring_hdr *h, ring_rec *rec, const void *p1, u32 n1, const void *p2, u32 n2);

/* reader: copies the next complete record into buf (cap bytes) and returns
 * its length; 0 when there is nothing (yet).  A record that stays unfinished
 * longer than the caller tolerates can be skipped with ring_skip. */
u32 ring_get(ring_hdr *h, void *buf, u32 cap);
void ring_skip(ring_hdr *h);
/* reader: is the record at the tail a send with an id?  0 no; 1 yes, and *sent is what became of it (~0 on its way);
 * 2 yes, but that is not in the ring yet; 3 yes, and it will not come (looked far enough) */
int ring_sent(ring_reader *rd, ring_hdr *h, u32 *sent);
/* how many of a REC_NET_SEND's n data bytes count as sent: all while its outcome is not known, else those that went
 * out.  The one place that says so, for the session and the live counters alike */
u32 ring_send_bytes(const ring_rec *r, u32 n);
void ring_init(ring_hdr *h, u32 size);
/* the same, for a ring an older hook writes: version 1 keeps its 64-byte header (dev_* fields absent) */
void ring_init_version(ring_hdr *h, u32 size, u32 version);

#endif
