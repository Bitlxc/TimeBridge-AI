/* str.h - dynamic, length-prefixed byte buffer.
 *
 * The whole app uses this instead of raw char* so we never rely on
 * fragile old-CRT string functions (no strcpy overflows). A str owns a
 * heap buffer, tracks length + capacity, and is always NUL-terminated
 * so it can be passed to C APIs that expect a C string.
 */
#ifndef STR_H
#define STR_H

#include <stddef.h>

typedef struct {
    char  *data;   /* always NUL-terminated; never NULL after str_init */
    size_t len;    /* bytes used, excluding the trailing NUL */
    size_t cap;    /* bytes allocated, including room for the NUL */
} str;

void   str_init(str *s);                       /* empty, ready to use */
void   str_free(str *s);                       /* release buffer, reset */
void   str_clear(str *s);                      /* len = 0, keep capacity */
int    str_reserve(str *s, size_t need);       /* ensure cap >= need+1; 1 ok, 0 oom */
int    str_append(str *s, const char *p, size_t n);
int    str_append_cstr(str *s, const char *cstr);
int    str_append_char(str *s, char c);
int    str_append_uint(str *s, unsigned long v);
int    str_printf(str *s, const char *fmt, ...);/* append, like sprintf */
int    str_set(str *s, const char *p, size_t n);/* replace contents */
char  *str_detach(str *s);                      /* hand off buffer, reset str */

#endif /* STR_H */
