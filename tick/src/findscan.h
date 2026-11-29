/* findscan.h - which processes hold an open serial port right now (Windows NT/2000 and later).
 *
 * Shared by Tick.exe (32-bit Windows: scans itself) and TickHelper64.exe (64-bit Windows: a 32-bit
 * process cannot read the handle table reliably, so Tick asks the helper; "find" mode).
 *
 * How: NtQuerySystemInformation lists every handle in the system; for File handles of other
 * processes (new ones only: verdicts are cached per object/process/handle) the handle is duplicated
 * into this process (no access rights), NtQueryVolumeInformationFile(FileFsDeviceInformation) gives
 * the device type, and the duplicate is closed at once.  FILE_DEVICE_SERIAL_PORT = serial; other
 * device types that a USB-serial driver might use are matched by the device's name against
 * HKLM\HARDWARE\DEVICEMAP\SERIALCOMM, which also turns "\Device\Serial0" into "COM1".  Never opens a
 * port, never sends anything to one.  Queries run in a worker thread with a watchdog: a query that
 * does not come back within a second (a synchronous handle with a read pending) is left behind
 * and that handle is not asked again. */
#ifndef FINDSCAN_H
#define FINDSCAN_H
#include "rt.h"

#define FS_SERIAL 1

typedef struct {
    u32 pid;
    u32 kind;           /* FS_SERIAL */
    char port[24];      /* "COM1", or "" when the name is unknown */
} fs_hit;

typedef struct {
    u32 handles;        /* handles in the system */
    u32 files;          /* File handles of other processes looked at */
    u32 queried;        /* of those, asked about now (the rest came from the cache) */
    u32 us;             /* time the scan took, microseconds */
    u32 stuck;          /* queries left behind so far (watchdog) */
    u32 denied[8];      /* processes in this session that could not be opened (elevated?) */
    u32 ndenied;
} fs_stats;

/* 0: not possible here (Windows 9x, ntdll functions missing, handle table unreadable) */
int fs_init(void);
void fs_exclude(u32 pid);           /* never report this process (Tick, the helper) */
/* hits: one per process (its first serial port); returns their number, -1 if the scan failed */
int fs_scan(fs_hit *hits, int max, fs_stats *st);
void fs_done(void);

#endif
