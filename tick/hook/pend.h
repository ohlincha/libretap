/* pend.h - the table of device and serial reads (and DeviceIoControl calls) that are still running.
 * Only the table: no system calls, so that tests/test_core.c can run it anywhere.  The caller holds the lock for every
 * function here except io_over, and never calls into the system while it does.
 *
 * The same status block comes back again and again, so an entry is known by its address AND its number (id): whoever
 * wants to finish one copies it (pend_look), looks at the program's status block without the lock, and takes it only
 * if both are still the same (pend_claim).  Tick never writes into the status block. */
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
    int state, told;                /* told: the program heard of its end before the call returned */
    void *h, *buf;
    void *ev, *ctx;                 /* its event; what a completion port hands out for it; 0: none, or not its alone */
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
        if (ev && pend[i].io && pend[i].ev == n->ev) ev = pend[i].ev = 0;
        /* several status blocks behind one context: a completion port's message then does not say which.  Entries that
         * have ended count too, their message may still be in the queue (hence the slots are used in turn) */
        if (n->ctx && pend[i].used_ctx == n->ctx && pend[i].used != n->io) ctx = pend[i].ctx = 0;
    }
    k = (pend_next + k) % MAXPEND;
    pend_next = k + 1;
    while (!++pend_ids) ;
    pend[k] = *n;
    pend[k].ev = ev; pend[k].ctx = ctx;
    pend[k].used = n->io; pend[k].used_ctx = n->ctx;
    pend[k].told = 0;
    pend[k].id = pend_ids;
    npend++;
    return pend[k].id;
}

static int pend_look(int i, pend_entry *c)
{
    *c = pend[i];
    return c->io != 0;
}

/* entry i is still what was copied: it is the caller's now, and the slot is free */
static int pend_claim(int i, const pend_entry *c)
{
    if (!pend[i].io || pend[i].io != c->io || pend[i].id != c->id) return 0;
    pend[i].io = 0;
    npend--;
    return 1;
}

static int pend_index(u32 id)
{
    int i;
    if (id) for (i = 0; i < MAXPEND; i++) if (pend[i].io && pend[i].id == id) return i;
    return -1;
}

/* the running operation that signals this event, or that has this status block; 0: none */
static u32 pend_of(const void *ev, const void *io)
{
    int i;
    for (i = 0; i < MAXPEND; i++)
        if (pend[i].io && pend[i].state == PEND_RUN && ((ev && pend[i].ev == ev) || (io && pend[i].io == io))) return pend[i].id;
    return 0;
}

/* something else is about to signal this event too: it no longer says that the read is finished */
static void pend_event_shared(const void *ev)
{
    int i;
    for (i = 0; i < MAXPEND; i++) if (ev && pend[i].io && pend[i].ev == ev) pend[i].ev = 0;
}

/* the handle was closed; what was started on a new handle of the same value after 'upto' stays */
static void pend_forget(const void *h, u32 upto)
{
    int i;
    for (i = 0; i < MAXPEND; i++)
        if (pend[i].io && pend[i].h == h && id_upto(pend[i].id, upto)) { pend[i].io = 0; npend--; }
}
