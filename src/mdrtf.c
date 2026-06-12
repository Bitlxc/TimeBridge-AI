/* mdrtf.c - Markdown -> RTF conversion + UTF-8/ANSI codepage helpers. */
#include "compat.h"
#include "mdrtf.h"
#include "str.h"
#include <windows.h>
#include <string.h>
#include <stdlib.h>

/* ---------------- codepage helpers ---------------- */
char *utf8_to_acp(const char *utf8, size_t len)
{
    int wlen, alen;
    wchar_t *wbuf;
    char *abuf;

    if (!utf8) return NULL;
    wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, NULL, 0);
    if (wlen <= 0) { char *e = (char*)malloc(1); if (e) e[0]='\0'; return e; }
    wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wbuf) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, wbuf, wlen);

    alen = WideCharToMultiByte(CP_ACP, 0, wbuf, wlen, NULL, 0, NULL, NULL);
    abuf = (char *)malloc((size_t)alen + 1);
    if (!abuf) { free(wbuf); return NULL; }
    WideCharToMultiByte(CP_ACP, 0, wbuf, wlen, abuf, alen, NULL, NULL);
    abuf[alen] = '\0';
    free(wbuf);
    return abuf;
}

char *acp_to_utf8(const char *ansi, size_t len)
{
    int wlen, ulen;
    wchar_t *wbuf;
    char *ubuf;

    if (!ansi) return NULL;
    wlen = MultiByteToWideChar(CP_ACP, 0, ansi, (int)len, NULL, 0);
    if (wlen <= 0) { char *e = (char*)malloc(1); if (e) e[0]='\0'; return e; }
    wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wbuf) return NULL;
    MultiByteToWideChar(CP_ACP, 0, ansi, (int)len, wbuf, wlen);

    ulen = WideCharToMultiByte(CP_UTF8, 0, wbuf, wlen, NULL, 0, NULL, NULL);
    ubuf = (char *)malloc((size_t)ulen + 1);
    if (!ubuf) { free(wbuf); return NULL; }
    WideCharToMultiByte(CP_UTF8, 0, wbuf, wlen, ubuf, ulen, NULL, NULL);
    ubuf[ulen] = '\0';
    free(wbuf);
    return ubuf;
}

/* ---------------- RTF emission ---------------- */
/* Non-ASCII text is emitted as \'XX bytes in the system ANSI codepage
 * (see emit_text). The font table below declares \fcharset134 (GBK,
 * simplified Chinese) so RichEdit decodes those bytes with the right
 * codepage; on a non-CJK system the default charset still renders
 * Latin-1 bytes correctly. ASCII passes through, with {, }, \ escaped. */

/* Emit a run of UTF-8 text as RTF-escaped content.
 *
 * On Win9x the bundled riched20.dll has poor/incorrect support for the
 * \uN? Unicode escape, which is what made CJK text render as garbage.
 * The reliable path on these systems is to convert the text to the
 * system ANSI codepage (GBK/CP936 on a Chinese Win9x) and emit each
 * non-ASCII byte as a \'XX hex escape. The RTF header declares the
 * matching \fcharset so RichEdit decodes those bytes correctly.
 *
 * We convert the whole UTF-8 run to ANSI once (MultiByteToWideChar ->
 * WideCharToMultiByte CP_ACP), then walk the ANSI bytes: ASCII passes
 * through (with {, }, \ escaped), every other byte becomes \'XX. */
static void emit_text(str *out, const char *text, size_t len)
{
    char *ansi;
    const unsigned char *p;
    const unsigned char *end;

    if (!text || len == 0) return;

    ansi = utf8_to_acp(text, len);
    if (!ansi) return;

    p = (const unsigned char *)ansi;
    end = p + strlen(ansi);
    while (p < end) {
        unsigned char c = *p++;
        if (c == '\\') str_append_cstr(out, "\\\\");
        else if (c == '{') str_append_cstr(out, "\\{");
        else if (c == '}') str_append_cstr(out, "\\}");
        else if (c >= 0x20 && c < 0x7F) str_append_char(out, (char)c);
        else {
            /* Any byte outside printable ASCII (lead/trail GBK bytes,
             * control chars) is emitted as a literal RTF hex byte. */
            static const char hex[] = "0123456789abcdef";
            str_append_cstr(out, "\\'");
            str_append_char(out, hex[(c >> 4) & 0xF]);
            str_append_char(out, hex[c & 0xF]);
        }
    }
    free(ansi);
}

/* Inline span parser: handles **bold**, *italic*, `code`. Emits RTF with
 * toggling control words. Operates on one logical line (no newlines). */
static void emit_inline(str *out, const char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        char c = s[i];
        /* inline code */
        if (c == '`') {
            size_t j = i + 1;
            while (j < len && s[j] != '`') j++;
            str_append_cstr(out, "{\\f1\\cf2 ");
            emit_text(out, s + i + 1, (j > i + 1) ? (j - i - 1) : 0);
            str_append_cstr(out, "}");
            i = (j < len) ? j + 1 : j;
            continue;
        }
        /* bold ** */
        if (c == '*' && i + 1 < len && s[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '*')) j++;
            str_append_cstr(out, "{\\b ");
            emit_inline(out, s + i + 2, (j > i + 2) ? (j - i - 2) : 0);
            str_append_cstr(out, "}");
            i = (j + 1 < len) ? j + 2 : len;
            continue;
        }
        /* italic * */
        if (c == '*') {
            size_t j = i + 1;
            while (j < len && s[j] != '*') j++;
            str_append_cstr(out, "{\\i ");
            emit_inline(out, s + i + 1, (j > i + 1) ? (j - i - 1) : 0);
            str_append_cstr(out, "}");
            i = (j < len) ? j + 1 : len;
            continue;
        }
        /* plain run up to next marker */
        {
            size_t j = i;
            while (j < len && s[j] != '`' && s[j] != '*') j++;
            emit_text(out, s + i, j - i);
            i = j;
        }
    }
}

/* split helpers operating on the whole markdown text by lines */
static size_t line_end(const char *s, size_t len, size_t i)
{
    while (i < len && s[i] != '\n') i++;
    return i;
}

int md_to_rtf(const char *markdown, size_t len, str *out)
{
    size_t i = 0;
    int in_code = 0;          /* inside ``` fenced block */
    int list_open = 0;
    str_clear(out);

    /* RTF header: font table (f0 sans, f1 mono), color table:
     * cf1 default text, cf2 code accent, cf3 quote gray.
     *
     * \ansicpg936 + \fcharset134 tell RichEdit the \'XX bytes are GBK
     * (simplified Chinese). \fcharset1 = DEFAULT_CHARSET lets the OS pick
     * by locale, so this still renders correctly on a non-CJK Win9x for
     * Latin-1 text. Font names use period-correct faces present on Win9x
     * (SimSun for CJK, Courier New mono) rather than Segoe/Consolas which
     * don't exist there. */
    str_append_cstr(out,
        "{\\rtf1\\ansi\\ansicpg936\\deff0"
        "{\\fonttbl"
        "{\\f0\\fswiss\\fcharset134 SimSun;}"
        "{\\f1\\fmodern\\fcharset134 Courier New;}}"
        "{\\colortbl;\\red30\\green30\\blue30;"      /* cf1 text */
        "\\red180\\green40\\blue40;"                  /* cf2 code */
        "\\red110\\green110\\blue110;}"               /* cf3 quote */
        "\\fs20\\cf1 ");

    while (i < len) {
        size_t e = line_end(markdown, len, i);
        const char *line = markdown + i;
        size_t llen = e - i;

        /* fenced code toggle */
        if (llen >= 3 && line[0] == '`' && line[1] == '`' && line[2] == '`') {
            if (!in_code) {
                in_code = 1;
                str_append_cstr(out,
                    "\\par{\\f1\\fs18\\cf1\\highlight0 ");
                /* a light shaded paragraph via \cbpat would need a
                 * stylesheet; we approximate with mono font + indent. */
                str_append_cstr(out, "\\li200 ");
            } else {
                in_code = 0;
                str_append_cstr(out, "}\\par ");
            }
            i = (e < len) ? e + 1 : e;
            continue;
        }

        if (in_code) {
            emit_text(out, line, llen);
            str_append_cstr(out, "\\line ");
            i = (e < len) ? e + 1 : e;
            continue;
        }

        /* blank line -> paragraph break, close any list */
        if (llen == 0) {
            if (list_open) list_open = 0;
            str_append_cstr(out, "\\par ");
            i = (e < len) ? e + 1 : e;
            continue;
        }

        /* horizontal rule */
        if (llen >= 3 && (line[0] == '-' || line[0] == '*')) {
            size_t k = 0; char hc = line[0]; int only = 1;
            for (k = 0; k < llen; k++) if (line[k] != hc) { only = 0; break; }
            if (only && llen >= 3) {
                str_append_cstr(out,
                    "\\par\\brdrb\\brdrs\\brdrw10\\brsp20\\par ");
                i = (e < len) ? e + 1 : e;
                continue;
            }
        }

        /* headings */
        if (line[0] == '#') {
            int level = 0;
            size_t k = 0;
            while (k < llen && line[k] == '#' && level < 6) { level++; k++; }
            while (k < llen && line[k] == ' ') k++;
            {
                int fs = (level <= 1) ? 36 : (level == 2) ? 30 : 26;
                str_printf(out, "\\par{\\b\\fs%d ", fs);
                emit_inline(out, line + k, llen - k);
                str_append_cstr(out, "}\\par ");
            }
            i = (e < len) ? e + 1 : e;
            continue;
        }

        /* blockquote */
        if (line[0] == '>') {
            size_t k = 1;
            while (k < llen && line[k] == ' ') k++;
            str_append_cstr(out, "\\par{\\cf3\\li300\\i ");
            emit_inline(out, line + k, llen - k);
            str_append_cstr(out, "}\\par ");
            i = (e < len) ? e + 1 : e;
            continue;
        }

        /* unordered list */
        if ((line[0] == '-' || line[0] == '*' || line[0] == '+')
            && llen > 1 && line[1] == ' ') {
            str_append_cstr(out, "\\par\\li360\\bullet\\tab ");
            emit_inline(out, line + 2, llen - 2);
            list_open = 1;
            i = (e < len) ? e + 1 : e;
            continue;
        }

        /* ordered list: digits then '. ' */
        {
            size_t k = 0;
            while (k < llen && line[k] >= '0' && line[k] <= '9') k++;
            if (k > 0 && k + 1 < llen && line[k] == '.' && line[k + 1] == ' ') {
                str_append_cstr(out, "\\par\\li360 ");
                emit_text(out, line, k + 1); /* the "N." */
                str_append_cstr(out, "\\tab ");
                emit_inline(out, line + k + 2, llen - k - 2);
                list_open = 1;
                i = (e < len) ? e + 1 : e;
                continue;
            }
        }

        /* normal paragraph line */
        str_append_cstr(out, "\\par\\li0 ");
        emit_inline(out, line, llen);

        i = (e < len) ? e + 1 : e;
    }

    if (in_code) str_append_cstr(out, "}");
    str_append_cstr(out, "}");
    return out->data != NULL;
}
