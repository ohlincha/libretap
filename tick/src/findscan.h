/* findscan.h - which processes hold an open serial port (or, "Interface card", a device of a vendor
 * driver) right now (Windows NT/2000 and later).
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
 * and that handle is not asked again.
 *
 * Devices (FS_DEVICE): device type FILE_DEVICE_UNKNOWN, CONTROLLER, SCANNER, BUS_EXTENDER or a
 * vendor type (0x8000 and up), named "\Device\Something" that is not one of Windows' own
 * (devnames.h), and held by at most two programs (a device every program has open is not an
 * instrument's card); a vendor type counts even when more programs hold it. */
#ifndef FINDSCAN_H
#define FINDSCAN_H
#include "rt.h"

#define FS_SERIAL 1
#define FS_DEVICE 2     /* "Interface card": a device of a vendor driver (not Windows' own, not serial) */
#define FS_ALL    4     /* "Find out" (survey.c): also note every other device handle (pipes, sockets, devices) */

typedef struct {
    u32 pid;
    u32 kind;           /* FS_SERIAL or FS_DEVICE */
    u32 handle;         /* FS_DEVICE: the handle's value in that process */
    char port[64];      /* FS_SERIAL: "COM1", or "" when the name is unknown; FS_DEVICE: "\Device\Name" */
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
void fs_kinds(u32 kinds);           /* FS_SERIAL | FS_DEVICE: what fs_scan looks for (default FS_SERIAL) */
/* hits: one per process (its first serial port); returns their number, -1 if the scan failed */
int fs_scan(fs_hit *hits, int max, fs_stats *st);
void fs_done(void);

/* "Find out" (survey.c), after fs_scan with FS_ALL among the kinds: every handle the last scan noted.
 * kind: FS_SERIAL (name = "COM1" or ""), FS_DEVICE (an "Interface card" device by the finder's own
 * rules, name = "\Device\Name"), 0 = any other device handle (name = its object name; "" for network
 * handles, device type 0x12, which are never asked for their name).  Returns the number written. */
typedef struct {
    u32 pid;
    u32 handle;
    u16 kind;
    u16 dtype;          /* FILE_DEVICE_* type */
    char name[80];
} fs_any;
int fs_list(fs_any *out, int max);
int fs_skipped(u32 pid);            /* 1: Tick, the helper, Windows' own processes, services, other sessions */
int fs_denied(u32 pid);             /* 1: its process could not be opened (elevated?) */

#endif
