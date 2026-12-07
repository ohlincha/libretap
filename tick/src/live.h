/* The live traffic line in Tick's window: "COM1 -> SYST:ID?", "COM1 <- 10 02 0F 00 ... (23 bytes)".
 * Bytes of one port and direction are gathered until the direction changes, a text line ends, the
 * gatherer is full or the port goes quiet; then they make one line. Plain C, no Windows calls. */
#pragma once
#include "rt.h"

#define LIVE_KEEP 64            /* bytes kept for the line; the count goes on */

typedef struct {
    u8 buf[LIVE_KEEP];
    u32 kept, total;            /* bytes kept, bytes in all */
    u32 t;                      /* ms clock of the last bytes */
    int dir;                    /* 1 sent (out), 0 received (in); -1 nothing gathered */
} live_acc;

void live_init(live_acc *a);
/* adds bytes; returns 1 when a line is ready (written to out) */
int live_add(live_acc *a, const char *port, int out_dir, const u8 *p, u32 n, u32 now, char *line, u32 cap);
/* a line from bytes gathered and quiet for quiet_ms; 1 if written */
int live_idle(live_acc *a, const char *port, u32 now, u32 quiet_ms, char *line, u32 cap);
/* the line for bytes as they are: text if printable ASCII (CR, LF, tab allowed), else short hex */
void live_format(char *line, u32 cap, const char *port, int out_dir, const u8 *p, u32 kept, u32 total);
