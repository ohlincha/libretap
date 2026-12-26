/* syslib.h - Windows' own libraries, always by their full path: never a file of that name beside Tick.exe */
#ifndef SYSLIB_H
#define SYSLIB_H
#include <windows.h>
static __inline HMODULE sys_library(const char *name)
{
    char p[MAX_PATH + 20];
    UINT n = GetSystemDirectoryA(p, MAX_PATH), i;
    if (!n || n >= MAX_PATH || lstrlenA(name) > 17) return 0;
    if (p[n - 1] != '\\') p[n++] = '\\';
    for (i = 0; (p[n + i] = name[i]) != 0; i++) ;
    return LoadLibraryA(p);
}
#endif
