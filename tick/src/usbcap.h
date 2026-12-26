/* usbcap.h - an instrument on USB, recorded from outside by the USBPcap driver (Windows 7 and later) */
#ifndef USBCAP_H
#define USBCAP_H
#include "tick.h"
int usb_possible(void);             /* Windows 7 or later */
int usb_installed(void);
int usb_choose(HINSTANCE hi);       /* 1: a device is chosen; else the user has been told why not */
int usb_start(void);                /* after session_start; 0: told why not */
void usb_stop(void);                /* before session_stop */
int usb_recording(void);
const char *usb_status(void);       /* the window's line while recording */
void usb_remove_driver(void);
u32 usb_worker(void);               /* Tick.exe /usb-worker ..., with administrator rights */
#endif
