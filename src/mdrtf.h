/* mdrtf.h - Markdown -> RTF converter for display in a RichEdit control.
 *
 * Why RTF: on Win9x there is no modern HTML engine, and self-drawing a
 * full markdown layout is a lot of code. RichEdit (riched20.dll, present
 * on Win9x with the redistributable) already does wrapping, scrolling,
 * fonts and colors. We translate a practical subset of markdown into RTF
 * and stuff it into the control.
 *
 * Supported subset (covers ~all chat output):
 *   # / ## / ###      headings
 *   **bold** *italic* `inline code`
 *   ```fenced code```  (monospace block, shaded)
 *   - / * bullets, 1. numbered lists
 *   > blockquote
 *   --- horizontal rule
 *   paragraphs / line breaks
 *
 * Streaming note: callers re-convert the whole in-progress message each
 * time new tokens arrive (see UI layer). We deliberately do NOT attempt
 * incremental parsing of half-open syntax; whole-message reconvert is
 * simpler and bug-free.
 *
 * Encoding: input is UTF-8 (from the API). RTF carries non-ASCII as
 * \uN escapes, so this converter is codepage-independent on output.
 */
#ifndef MDRTF_H
#define MDRTF_H

#include "str.h"

/* Convert UTF-8 markdown to a complete RTF document into out (cleared
 * first). Always succeeds for valid input; returns 1, or 0 on OOM. */
int md_to_rtf(const char *markdown, size_t len, str *out);

/* Convert a UTF-8 buffer to the system ANSI codepage (e.g. GBK/CP936 on
 * a Chinese Win9x) for places that need plain ANSI text. Caller frees.
 * Returns NULL on failure. Used for clipboard / plain widgets. */
char *utf8_to_acp(const char *utf8, size_t len);

/* Reverse: ANSI (system codepage) -> UTF-8, for user input typed into
 * ANSI controls before sending to the API. Caller frees. */
char *acp_to_utf8(const char *ansi, size_t len);

#endif /* MDRTF_H */
