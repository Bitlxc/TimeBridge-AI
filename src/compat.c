/* compat.c - implementation of the Win9x shims. */
#include "compat.h"
#include <windows.h>

unsigned long compat_tick_ms(void)
{
    /* GetTickCount is available on all Win9x; 32-bit wrap is acceptable
     * because we only ever use it for relative timeout deltas. */
    return (unsigned long)GetTickCount();
}

int compat_is_win9x(void)
{
    OSVERSIONINFOA ovi;
    ZeroMemory(&ovi, sizeof(ovi));
    ovi.dwOSVersionInfoSize = sizeof(ovi);
    if (!GetVersionExA(&ovi)) return 0;
    return (ovi.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS) ? 1 : 0;
}

/* ---- CRT shims for Win9x msvcrt.dll ----
 * Win9x's msvcrt.dll predates the _s (secure) CRT functions added
 * in VS2005+. Modern MinGW-w64 may emit calls to these; provide
 * thin wrappers that delegate to the unsafe originals. */

#include <stdio.h>
#include <stdarg.h>

int _vsnprintf_s(char *buf, size_t bufSize, size_t count, const char *fmt, va_list args)
{
    (void)bufSize;
    if (buf == NULL || fmt == NULL) return -1;
    return _vsnprintf(buf, count, fmt, args);
}

int vsnprintf_s(char *buf, size_t bufSize, size_t count, const char *fmt, va_list args)
{
    (void)bufSize;
    if (buf == NULL || fmt == NULL) return -1;
    return _vsnprintf(buf, count, fmt, args);
}
