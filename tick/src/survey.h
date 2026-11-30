/* survey.h - "Find out": how does the vendor program talk to its instrument?  A read-only look at what
 * every program in this session (not Windows' own, not services) holds: serial ports, devices of
 * drivers (with the driver's file and maker), USB devices, TCP/UDP endpoints, named pipes, and loaded
 * modules that hint at I/O (name and version only).  Looked at several times over about 20 s so short
 * connections are seen too, then summed up in plain words with a recommendation ("tick Interface card
 * and press Record").
 *
 * Read-only: nothing is loaded into any program, nothing is hooked, nothing is sent anywhere, no
 * port or device is opened (handles are duplicated without access rights and asked for their device
 * type and name, as the finder does; see findscan.h).
 *
 * It runs in a process of its own, so a handle query that never comes back (a pipe with a read
 * pending) cannot hold up Tick and ends with that process:
 *   32-bit Windows:  Tick.exe /survey-worker TICKPID SECONDS
 *   64-bit Windows:  TickHelper64.exe survey TICKPID SECONDS  (a 32-bit process cannot see 64-bit
 *                    programs' modules or the drivers' addresses)
 * Both write "progress DONE TOTAL" lines on stdout, then a line "report", then the report text.
 * Compiled into Tick.exe and TickHelper64.exe (not TickEyes). */
#ifndef SURVEY_H
#define SURVEY_H
#include "rt.h"

#define SURVEY_SECONDS 20

/* run the survey in this process and write it to stdout (see above); returns the exit code */
u32 survey_worker_main(u32 tick_pid, u32 seconds);

#endif
