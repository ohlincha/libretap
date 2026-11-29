/* finder.h - while recording, find the program that uses a serial port (or USB device) and listen to it.
 * The user only chooses what to record (serial / USB / network) and presses Record; Tick does the rest.
 * Implemented in finder.c; called from tick.c (Windows only, not in TickEyes). */
#ifndef FINDER_H
#define FINDER_H

#define FIND_SERIAL 1
#define FIND_USB    2
#define FIND_NET    4

/* Recording started: look several times a second for a process (not Tick, not the system) that holds a
 * handle of one of the chosen kinds, and attach_process() to it.  When that program exits, look again.
 * Windows 9x or no kinds chosen: does nothing but set a status text.  Returns 0 if it cannot run at all. */
int finder_start(int kinds);

/* Recording stopped or Tick closing: stop looking (does not detach a listener already in place). */
void finder_stop(void);

/* One short line for the window, e.g. "Waiting for a program to open a serial port..." or
 * "Listening to UVWINLAB.EXE on COM1".  Never NULL; "" when the finder is not running. */
const char *finder_status(void);

#endif
