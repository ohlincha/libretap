/* devnames.h - which device objects belong to Windows itself (never an instrument's interface card).
 * Shared by findscan.c (Tick.exe, TickHelper64.exe: the "Interface card" finder) and the hook (devices
 * a program opens by their \Device\ name).  'n' is the name after "\Device\" (or after "\\.\"),
 * compared case-insensitively up to the next '\'. */
#ifndef TICK_DEVNAMES_H
#define TICK_DEVNAMES_H

static int devname_prefix(const char *n, const char *p)
{
    for (; *p; n++, p++) {
        char a = *n, b = *p;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

/* 1: a Windows device (networking, consoles, crypto, graphics, storage, input, ...) */
static int devname_windows(const char *n)
{
    /* whole names (the next character must end the name: '\0' or '\') */
    static const char *const exact[] = {
        "afd", "ksecdd", "cng", "condrv", "deviceapi", "dxgkrnl", "dxg", "nsi", "tcp", "tcp6", "udp", "udp6",
        "ip", "ip6", "rawip", "rawip6", "ipmulticast", "namedpipe", "mailslot", "mup", "null", "beep",
        "mountpointmanager", "wmidatadevice", "wmiadmindevice", "lanmanredirector", "lanmandatagramreceiver",
        "lanmanserver", "rasacd", "peauth", "termdd", "rdpdr", "webdavredirector", "dfsclient", "dfs",
        "volmgrcontrol", "clfs", "wfp", "tdx", "ndmp", "netbios", "nwlinkipx", "nwlinkspx", "nwlinknb",
        "tunnel", "srv", "srv2", "srvnet", "ksecpkg", "fips", "fsfilterdeviceobject", "win32k", "lxss",
        "ahcache", "bam", "cdfs", "fat", "fastfat", "ntfs", "udfs", "rdpbus", "rdpvideominiport",
        "rdpcdd", "basicdisplay", "basicrender", "vga", "videoprt", "keyboardclass0",
        "pointerclass0", "mpsdevice", "nxtfdevice", "ipsec", "tcpip_wanarp", "wanarp", "ndisuio",
        "ndisprot", "ndiswan", "pptp", "l2tp", "raspppoe", "rassstp", "netbt", "smb", "mrxsmb", "mrxsmb10",
        "mrxsmb20", "rdbss", "msfs", "npfs", "aswsp", "fltmgr", "fltmgrmsg", "harddiskdmvolumes",
        "dmconfig", "dmio", "dmload", "partmgr", "volsnap", "spaceport", "storvsp", "vhdmp", "ramdisk",
        "scdeviceenum", "tpm", "wscvreg", "secdrv", "cdrom0", "floppy0", "parallel0", "lpt1", "printer",
        "vdrvroot", "acpi", "acpi_hal", "pnpmanager", "pcw", "efs", "ksthunk", "mmcss", "wanarpv6",
        "http", "netiohelper", "vmbus", "nsiproxy", 0};
    /* families (any name starting with these) */
    static const char *const pre[] = {
        "harddisk", "cdrom", "floppy", "tape", "volume", "physicaldrive", "keyboard", "pointer", "netbt_",
        "tcpip_", "ndis", "video", "dxg", "rdp", "lanman", "mrx", "kbd", "mou", "hid", "termdd", "wmi",
        "namedpipe", "mailslot", "dfs", "nwlink", "ipsec", "storage", "scsi", "ide", "usbpdo", "usbfdo",
        "serial", 0};
    int i;
    for (i = 0; exact[i]; i++) {
        const char *p = exact[i];
        int k = 0;
        while (p[k]) k++;
        if (devname_prefix(n, p) && (n[k] == 0 || n[k] == '\\')) return 1;
    }
    for (i = 0; pre[i]; i++) if (devname_prefix(n, pre[i])) return 1;
    return 0;
}

/* 1: a USB device as Windows names it (it belongs to "USB", not to "Interface card") */
static int devname_usb(const char *n)
{
    for (; *n; n++)
        if (devname_prefix(n, "usb#") || devname_prefix(n, "hid#") || devname_prefix(n, "vid_")) return 1;
    return 0;
}

#endif
