/* conn.h - what the listener has seen, per connection, for the live view in Tick's window: a serial
 * port, a network address, a USB device or an interface card. Counters only; plain C, no Windows calls.
 * The caller locks. */
#pragma once
#include "recev.h"

#define CONN_MAX 32
#define CONN_HEAD 64

typedef struct {
    char name[64];              /* "COM1", "10.0.0.5:80", "USB 0403:6001", "This PC" */
    int local;                  /* traffic inside this PC (127.x): listed last, not in the headline */
    u32 n_out, n_in;            /* messages: bytes one way until the direction or the connection changes, or a pause */
    u64 b_out, b_in;
    u32 t;                      /* ms clock of the last data */
    u8 head[CONN_HEAD];         /* the first bytes of the last request (or, before any request, of the last answer) */
    u32 nhead, total;
    int head_out;               /* 1: head is a request, 0: received, -1: none yet */
    /* the message being gathered */
    int dir;                    /* 1 out, 0 in, -1 none */
    u32 id;                     /* which socket or handle */
} conn;

void conn_reset(void);
void conn_clear(void);         /* a new recording: counters from 0, the open devices keep their names */
/* counts a data record; name: the serial port's name, 0 for others.  A send whose outcome is not known yet counts as
 * sent; when its REC_NET_SENT comes, however late, what did not go out is taken back: returns that many bytes, else 0 */
u32 conn_record(const ring_rec *r, const u8 *p, const char *name, u32 now);
/* what the finder found the program talking to ("10.10.0.1:808", "COM1"); forgotten by conn_reset */
void conn_main(const char *name);
/* 1 when the program's own connection shows no data although other traffic may be counted: the connection the finder
 * found; else a TCP connection to another computer while nothing else carries data; else only broadcasts were seen.
 * name: which one ("" for broadcasts only) */
int conn_quiet(char *name, u32 cap);
/* the rows to show: this PC's own traffic last, the others newest message first (whole seconds, then name,
 * so that rows do not jump about); returns how many there are in all */
int conn_rows(conn *out, int max, u32 now);
/* all messages, without this PC's own unless there is nothing else; peer: the busiest one's name without its
 * port number; peers: how many different ones */
u32 conn_total(char *peer, u32 cap, int *peers);
/* the last request in one line: its first line of text, or its first bytes in hex */
void conn_text(char *out, u32 cap, const conn *c);
/* "1,240", "88 KB", "3 s ago" */
void conn_num(char *out, u32 cap, u32 n);
void conn_bytes(char *out, u32 cap, u64 n);
void conn_ago(char *out, u32 cap, u32 ms);
/* launch.c: a copy of the rows and the headline's numbers, under the listener's lock */
int listener_quiet(char *name, u32 cap);
int listener_conns(conn *out, int max, u32 *total, char *peer, u32 cap, int *peers);
