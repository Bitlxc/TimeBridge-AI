/* str.c - implementation of the dynamic byte buffer. */
#include "str.h"
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>

#define STR_MIN_CAP 16

void str_init(str *s)
{
    s->data = (char *)malloc(STR_MIN_CAP);
    if (s->data) {
        s->data[0] = '\0';
        s->cap = STR_MIN_CAP;
    } else {
        s->cap = 0;
    }
    s->len = 0;
}

void str_free(str *s)
{
    if (s->data) free(s->data);
    s->data = NULL;
    s->len = 0;
    s->cap = 0;
}

void str_clear(str *s)
{
    s->len = 0;
    if (s->data) s->data[0] = '\0';
}

/* Grow so that cap >= need + 1 (room for NUL). Doubles to amortize. */
int str_reserve(str *s, size_t need)
{
    size_t want = need + 1;
    size_t ncap;
    char *nd;

    if (s->cap >= want) return 1;

    ncap = (s->cap < STR_MIN_CAP) ? STR_MIN_CAP : s->cap;
    while (ncap < want) {
        size_t doubled = ncap * 2;
        if (doubled < ncap) return 0;   /* overflow guard */
        ncap = doubled;
    }
    nd = (char *)realloc(s->data, ncap);
    if (!nd) return 0;
    s->data = nd;
    s->cap = ncap;
    return 1;
}

int str_append(str *s, const char *p, size_t n)
{
    if (n == 0) return 1;
    if (!str_reserve(s, s->len + n)) return 0;
    memcpy(s->data + s->len, p, n);
    s->len += n;
    s->data[s->len] = '\0';
    return 1;
}

int str_append_cstr(str *s, const char *cstr)
{
    return str_append(s, cstr, strlen(cstr));
}

int str_append_char(str *s, char c)
{
    if (!str_reserve(s, s->len + 1)) return 0;
    s->data[s->len++] = c;
    s->data[s->len] = '\0';
    return 1;
}

int str_append_uint(str *s, unsigned long v)
{
    char tmp[24];
    int i = 0, j;
    if (v == 0) return str_append_char(s, '0');
    while (v > 0) { tmp[i++] = (char)('0' + (v % 10)); v /= 10; }
    for (j = i - 1; j >= 0; j--) {
        if (!str_append_char(s, tmp[j])) return 0;
    }
    return 1;
}

int str_printf(str *s, const char *fmt, ...)
{
    char stackbuf[512];
    va_list ap;
    int n;

    va_start(ap, fmt);
    /* vsnprintf exists in Watcom/modern; old VC6 has _vsnprintf.
       We assume a wrapper or C99 vsnprintf is available. */
    n = vsnprintf(stackbuf, sizeof(stackbuf), fmt, ap);
    va_end(ap);

    if (n >= 0 && (size_t)n < sizeof(stackbuf)) {
        return str_append(s, stackbuf, (size_t)n);
    }

    /* Need a bigger buffer. */
    {
        size_t bufsz = (n > 0) ? (size_t)n + 1 : sizeof(stackbuf) * 4;
        char *big = (char *)malloc(bufsz);
        int ok;
        if (!big) return 0;
        va_start(ap, fmt);
        n = vsnprintf(big, bufsz, fmt, ap);
        va_end(ap);
        ok = (n >= 0) ? str_append(s, big, (size_t)n) : 0;
        free(big);
        return ok;
    }
}

int str_set(str *s, const char *p, size_t n)
{
    str_clear(s);
    return str_append(s, p, n);
}

char *str_detach(str *s)
{
    char *d = s->data;
    s->data = NULL;
    s->len = 0;
    s->cap = 0;
    return d;
}
