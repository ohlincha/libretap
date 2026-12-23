/* recev.h - network and USB records -> events (recev.c) */
#ifndef TICK_RECEV_H
#define TICK_RECEV_H
#include "core.h"
#include "ring.h"

typedef struct {
    u32 net_in, net_out, usb_in, usb_out;
    u32 tls_in, tls_out;    /* decrypted TLS bytes (also sent/received as net_* in encrypted form) */
    u32 dev_calls;          /* interface-card calls (DeviceIoControl) */
    char found[400];        /* plain words: "VENDOR.EXE connected to 192.168.0.20:5000 (TCP)" */
} recev_counts;

/* the listener's share of a loss: records dropped because the ring was full, events dropped because the
 * writer's queue was full. One "error" event a second at most; now: write what is still untold */
void recev_lost(u32 drops, u32 *last_drops, int now);
void recev_reset(void);
/* 1 if the record was a network (or, for recev_usb, a 'u' device) record and was handled */
int recev_net(const ring_rec *r, const u8 *p, u64 t, int posix, const char *prog, recev_counts *c);
int recev_usb(const ring_rec *r, const u8 *p, u64 t, int posix, const char *prog, recev_counts *c);
void recev_addr(sbuf *b, const u8 *sockaddr_bytes);

#endif
