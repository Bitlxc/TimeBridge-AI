/* compat.h - Win9x compatibility shims and build-wide settings.
 *
 * Win9x notes baked in here:
 *  - Target Windows 95/98/ME. We deliberately avoid APIs introduced
 *    after Win98 (no GetTickCount64, no getaddrinfo, no uxtheme).
 *  - Strings are ANSI (the codebase is ANSI/MBCS, not UNICODE), because
 *    the W-API surface on Win9x is incomplete without unicows.
 *  - vsnprintf naming differs across old toolchains; normalize it.
 */
#ifndef COMPAT_H
#define COMPAT_H

/* Pin the SDK to a Win9x-era baseline so we don't accidentally pull in
 * NT-only declarations. 0x0400 == Windows 95/NT4. */
#ifndef WINVER
#define WINVER 0x0400
#endif
#ifndef _WIN32_WINDOWS
#define _WIN32_WINDOWS 0x0410   /* Windows 98 */
#endif
#ifndef _WIN32_WINNT
#undef _WIN32_WINNT             /* must NOT be set; would enable NT-only APIs */
#endif

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

/* Old MSVC names vsnprintf as _vsnprintf and may lack the C99 return
 * semantics. We provide a normalized macro; the str_printf code copes
 * with negative returns (truncation) defensively. */
#if defined(_MSC_VER) && _MSC_VER < 1900
#  define vsnprintf _vsnprintf
#  define snprintf  _snprintf
#endif

/* Single point of truth for app identity / files. */
#define APP_NAME        "TimeBridge-AI"
#define APP_CLASS       "TimeBridgeAIWnd"
#define APP_CONFIG_FILE "agent.ini"
#define APP_CA_FILE     "cacert.pem"

/* A monotonic-ish millisecond tick that works on Win9x.
 * GetTickCount wraps every ~49 days; fine for timeouts. */
unsigned long compat_tick_ms(void);

/* Detect the OS so we can warn if launched somewhere unexpected and so
 * the net layer can pick its fallback path. Returns 1 if Win9x family. */
int compat_is_win9x(void);

#endif /* COMPAT_H */
