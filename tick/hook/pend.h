/* pend.h - the table of device and serial reads (and DeviceIoControl calls) that are still running.
 * Only the table: no system calls, so that tests/test_core.c can run it anywhere.  The caller holds the lock for every
 * function here except io_over, and never calls into the system while it does.
 *
 * The same status block comes back again and again, so an entry is known by its address AND its number (id): whoever
 * wants to finish one copies it (pend_look), looks at the program's status block without the lock, and takes it only
 * if both are still the same (pend_begin).  The entry stays in the table, busy, while its thread copies the bytes, so that
 * another thread that learns of the same end finds it and can wait; pend_end frees it.  Tick never writes into the
 * status block. */
#pragma once
#include <string.h>
#ifndef _WIN32
typedef unsigned long ULONG_PTR;
#endif

#define IO_PENDING 0x103
#define MAXPEND 64
enum { PEND_CALL, PEND_RUN };       /* its call has not returned yet; the call said "pending" */

typedef struct {
    void *volatile io;              /* the I/O status block; 0: free */
    volatile u32 id;                /* which use of it */
    int state, told;                /* told: the program heard of its end before the call returned; the output is in snap */
    volatile int busy, late;        /* busy: a thread is copying its bytes; late: the program went on before that was ready */
    void *snap; u32 snap_n;         /* Tick's own copy of the output, for the thread that is still in the call */
    void *h, *buf;
    void *ev0;                      /* its event */
    void *ev, *ctx;                 /* the same if it speaks for this one alone; what a completion port hands out for it; 0: none, or not its alone */
    void *used, *used_ctx;          /* io and ctx, also after the end */
    u32 req, code;                  /* code: 0 a read; else a DeviceIoControl whose output arrives later */
    char port[8];
    ULONG_PTR was[2];               /* what the status block held before the call */
} pend_entry;

static pend_entry pend[MAXPEND];
static volatile int npend;
static volatile u32 pend_ids;
static u32 pend_next;

/* v: what the status block holds now.  Finished for certain?  It may still hold the outcome of the use before (was) */
static int io_over(const ULONG_PTR v[2], const ULONG_PTR was[2])
{
    if ((int)v[0] == IO_PENDING) return 0;
    if ((int)was[0] == IO_PENDING) return 1;
    return ((int)v[0] != (int)was[0] || v[1] != was[1]) && (v[1] || (int)v[0] < 0);    /* a count of 0 may be cleared first */
}

/* id was given out at or before 'upto' (the counter may have gone round) */
static int id_upto(u32 id, u32 upto) { return (int)(id - upto) <= 0; }

/* returns the new entry's id, 0 when the table is full */
static u32 pend_put(const pend_entry *n)
{
    u32 k, i;
    void *ev = n->ev, *ctx = n->ctx;
    for (k = 0; k < MAXPEND && pend[(pend_next + k) % MAXPEND].io; k++) ;
    if (k == MAXPEND) return 0;
    for (i = 0; i < MAXPEND; i++) {
        /* one event for several: it says of none that it has ended, however many come later.  Those that have (told, late)
         * do not signal it any more */
        if (n->ev && pend[i].io && pend[i].ev0 == n->ev && !pend[i].told && !pend[i].late) ev = pend[i].ev = 0;
        /* several status blocks behind one context: a completion port's message then does not say which.  Entries that
         * have ended count too, their message may still be in the queue (hence the slots are used in turn) */
        if (n->ctx && pend[i].used_ctx == n->ctx && pend[i].used != n->io) ctx = pend[i].ctx = 0;
    }
    k = (pend_next + k) % MAXPEND;
    pend_next = k + 1;
    while (!++pend_ids) ;
    pend[k] = *n;
    pend[k].ev0 = n->ev; pend[k].ev = ev; pend[k].ctx = ctx;
    pend[k].used = n->io; pend[k].used_ctx = n->ctx;
    pend[k].told = pend[k].busy = pend[k].late = 0;
    pend[k].snap = 0; pend[k].snap_n = 0;
    pend[k].id = pend_ids;
    npend++;
    return pend[k].id;
}

static int pend_look(int i, pend_entry *c)
{
    *c = pend[i];
    return c->io != 0;
}

/* entry i is still the use 'id': 1: the caller copies its bytes now and then calls pend_end; -1: another thread is
 * copying them; 0: it is gone, or told (then it belongs to the thread in the call: own) */
static int pend_begin(int i, u32 id, int own)
{
    if (!pend[i].io || pend[i].id != id) return 0;
    if (pend[i].busy) return -1;
    if (pend[i].told && !own) return 0;
    pend[i].busy = 1;
    return 1;
}

/* the slot is free; returns the snapshot, which the caller gives back */
static void *pend_end(int i)
{
    void *s = pend[i].snap;
    pend[i].snap = 0;
    pend[i].io = 0;
    pend[i].busy = 0;
    npend--;
    return s;
}

/* the output is in Tick's memory (snap; 0: none or lost).  1: the call has not returned, its thread writes the record;
 * 0: the caller does, and then calls pend_end */
static int pend_keep(int i, void *snap, u32 n)
{
    pend[i].snap = snap;
    pend[i].snap_n = snap ? n : 0;
    if (pend[i].state != PEND_CALL || pend[i].late) return 0;
    pend[i].told = 1;
    pend[i].busy = 0;
    return 1;
}

/* the call said "pending".  1: its end was told before: the caller writes the record now, and then calls pend_end */
static int pend_run(int i)
{
    pend[i].state = PEND_RUN;
    if (!pend[i].told || pend[i].busy) return 0;
    pend[i].busy = 1;
    return 1;
}

static int pend_index(u32 id)
{
    int i;
    if (id) for (i = 0; i < MAXPEND; i++) if (pend[i].io && pend[i].id == id) return i;
    return -1;
}

/* the running operation that signals this event, or that has this status block (then also one whose call has not returned);
 * 0: none */
static u32 pend_of(const void *ev, const void *io)
{
    int i;
    for (i = 0; i < MAXPEND; i++)
        if (pend[i].io && !pend[i].told && !pend[i].late &&
            ((ev && pend[i].ev == ev && pend[i].state == PEND_RUN) || (io && pend[i].io == io))) return pend[i].id;
    return 0;
}

/* something else is about to signal this event too: it no longer says that the read is finished */
static void pend_event_shared(const void *ev)
{
    int i;
    for (i = 0; i < MAXPEND; i++) if (ev && pend[i].io && pend[i].ev == ev) pend[i].ev = 0;
}

/* the handle was closed; what was started on a new handle of the same value after 'upto' stays, and what was told
 * before its call returned (that call ends it) */
static void pend_forget(const void *h, u32 upto)
{
    int i;
    for (i = 0; i < MAXPEND; i++)
        if (pend[i].io && pend[i].h == h && id_upto(pend[i].id, upto)) {
            if (pend[i].busy) pend[i].late = 1;
            else if (!pend[i].told) pend_end(i);
        }
}
