/* http.c - HTTP/1.1 request builder + response/SSE parser.
 *
 * Keeps an internal receive buffer and parses incrementally so we never
 * need to know the full response length up front. Handles:
 *   - status line + headers
 *   - Content-Length bodies
 *   - chunked transfer-encoding
 *   - text/event-stream (SSE) line framing
 */
#include "compat.h"
#include "http.h"
#include <string.h>
#include <stdlib.h>

#define RECV_CHUNK 4096
#define CONNECT_RW_TIMEOUT 60000UL  /* per-read cap; long enough for slow gen */

/* Case-insensitive header find within a header block. Returns pointer to
 * value (trimmed) copied into out, or 0 if absent. */
static int header_get(const char *headers, const char *name,
                      char *out, size_t outsz)
{
    size_t nlen = strlen(name);
    const char *p = headers;
    while (*p) {
        const char *eol = strstr(p, "\r\n");
        size_t linelen = eol ? (size_t)(eol - p) : strlen(p);
        if (linelen > nlen && p[nlen] == ':' &&
            _strnicmp(p, name, nlen) == 0) {
            const char *v = p + nlen + 1;
            size_t vlen;
            while (*v == ' ' || *v == '\t') v++;
            vlen = linelen - (size_t)(v - p);
            if (vlen >= outsz) vlen = outsz - 1;
            memcpy(out, v, vlen);
            out[vlen] = '\0';
            return 1;
        }
        if (!eol) break;
        p = eol + 2;
    }
    return 0;
}

/* Build and send the request line + headers + body. */
static http_err send_request(net_conn *c, const http_request *req)
{
    str h;
    net_err ne;
    str_init(&h);

    str_append_cstr(&h, "POST ");
    str_append_cstr(&h, req->path);
    str_append_cstr(&h, " HTTP/1.1\r\n");

    str_append_cstr(&h, "Host: ");
    str_append_cstr(&h, req->host);
    str_append_cstr(&h, "\r\n");

    str_append_cstr(&h, "User-Agent: TimeBridge-AI/1.0\r\n");
    str_append_cstr(&h, "Accept: ");
    str_append_cstr(&h, req->want_stream ? "text/event-stream\r\n" : "application/json\r\n");
    str_append_cstr(&h, "Content-Type: application/json\r\n");

    if (req->auth_bearer && req->auth_bearer[0]) {
        str_append_cstr(&h, "Authorization: Bearer ");
        str_append_cstr(&h, req->auth_bearer);
        str_append_cstr(&h, "\r\n");
    }

    str_append_cstr(&h, "Content-Length: ");
    str_append_uint(&h, (unsigned long)req->body_len);
    str_append_cstr(&h, "\r\n");

    /* keep-alive is the default in HTTP/1.1 but we state it explicitly. */
    str_append_cstr(&h, "Connection: keep-alive\r\n");
    str_append_cstr(&h, "\r\n");

    if (req->body_len)
        str_append(&h, req->body, req->body_len);

    ne = net_write(c, h.data, h.len);
    str_free(&h);
    return (ne == NET_OK) ? HTTP_OK : HTTP_E_NET;
}

/* A small incremental reader over net_conn. */
typedef struct {
    net_conn *c;
    str       buf;     /* unconsumed bytes */
    size_t    pos;     /* consume offset into buf */
    int       eof;
} reader;

static void reader_init(reader *r, net_conn *c) {
    r->c = c; str_init(&r->buf); r->pos = 0; r->eof = 0;
}
static void reader_free(reader *r) { str_free(&r->buf); }

/* Pull more bytes from the socket into the buffer. Returns net_err. */
static net_err reader_fill(reader *r)
{
    char tmp[RECV_CHUNK];
    size_t got = 0;
    net_err ne = net_read(r->c, tmp, sizeof(tmp), &got, CONNECT_RW_TIMEOUT);
    if (ne == NET_OK && got > 0) {
        if (!str_append(&r->buf, tmp, got)) return NET_E_OOM;
        return NET_OK;
    }
    if (ne == NET_E_CLOSED) { r->eof = 1; return NET_E_CLOSED; }
    return ne;
}

/* Compact consumed prefix occasionally to bound memory. */
static void reader_compact(reader *r)
{
    if (r->pos > 0 && r->pos >= r->buf.len) {
        str_clear(&r->buf); r->pos = 0;
    } else if (r->pos > RECV_CHUNK * 4) {
        size_t remain = r->buf.len - r->pos;
        memmove(r->buf.data, r->buf.data + r->pos, remain);
        r->buf.len = remain;
        r->buf.data[remain] = '\0';
        r->pos = 0;
    }
}

/* Find "\r\n\r\n" header terminator; fill until found. Returns offset of
 * end of headers (start of body) or (size_t)-1 on error. */
static size_t read_headers(reader *r, http_err *err)
{
    for (;;) {
        if (r->buf.len >= 4) {
            char *hit = NULL;
            size_t i;
            for (i = 0; i + 3 < r->buf.len; i++) {
                if (r->buf.data[i] == '\r' && r->buf.data[i+1] == '\n' &&
                    r->buf.data[i+2] == '\r' && r->buf.data[i+3] == '\n') {
                    hit = r->buf.data + i; break;
                }
            }
            if (hit) return (size_t)(hit - r->buf.data) + 4;
        }
        {
            net_err ne = reader_fill(r);
            if (ne != NET_OK) { *err = HTTP_E_PROTOCOL; return (size_t)-1; }
        }
    }
}

/* Read exactly one line (up to and including \n) from buffer, filling as
 * needed. Returns line length (without trailing CRLF) via *linelen and
 * sets *line to point into the buffer. Advances r->pos past the line. */
static int read_line(reader *r, const char **line, size_t *linelen, http_err *err)
{
    for (;;) {
        size_t i;
        for (i = r->pos; i < r->buf.len; i++) {
            if (r->buf.data[i] == '\n') {
                size_t start = r->pos;
                size_t len = i - start;
                if (len > 0 && r->buf.data[start + len - 1] == '\r') len--;
                *line = r->buf.data + start;
                *linelen = len;
                r->pos = i + 1;
                return 1;
            }
        }
        if (r->eof) { *err = HTTP_E_PROTOCOL; return 0; }
        {
            net_err ne = reader_fill(r);
            if (ne == NET_E_CLOSED) { *err = HTTP_E_PROTOCOL; return 0; }
            if (ne != NET_OK)       { *err = HTTP_E_PROTOCOL; return 0; }
        }
    }
}

/* Ensure at least n bytes are available from r->pos; fill as needed. */
static int ensure_avail(reader *r, size_t n, http_err *err)
{
    while (r->buf.len - r->pos < n) {
        net_err ne = reader_fill(r);
        if (ne != NET_OK) { *err = HTTP_E_PROTOCOL; return 0; }
    }
    return 1;
}

/* ---- SSE event dispatch ---- */
/* SSE frames are lines; a data line begins "data:". Blank line ends an
 * event. We dispatch each data payload individually (OpenAI-style APIs
 * send one JSON object per data line). */
static http_err consume_sse(reader *r, http_sse_cb cb, void *user)
{
    http_err err = HTTP_OK;
    for (;;) {
        const char *line; size_t len;
        if (!read_line(r, &line, &len, &err)) {
            /* Stream ended; treat clean EOF as completion. */
            return (err == HTTP_E_PROTOCOL && r->eof) ? HTTP_OK : err;
        }
        if (len == 0) continue;            /* event boundary */
        if (len >= 5 && strncmp(line, "data:", 5) == 0) {
            const char *d = line + 5;
            size_t dl = len - 5;
            while (dl > 0 && (*d == ' ')) { d++; dl--; }
            if (cb) {
                if (cb(d, dl, user) == 0) return HTTP_CANCELLED;
            }
            if (dl == 6 && strncmp(d, "[DONE]", 6) == 0) return HTTP_OK;
        }
        /* ignore other SSE fields (event:, id:, retry:) */
    }
}

/* ---- chunked / content-length body for non-stream ---- */
static http_err consume_chunked(reader *r, str *out)
{
    http_err err = HTTP_OK;
    for (;;) {
        const char *line; size_t len; unsigned long sz; size_t i;
        if (!read_line(r, &line, &len, &err)) return err;
        sz = 0;
        for (i = 0; i < len; i++) {
            char ch = line[i]; int hv;
            if (ch >= '0' && ch <= '9') hv = ch - '0';
            else if (ch >= 'a' && ch <= 'f') hv = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') hv = ch - 'A' + 10;
            else break;  /* stop at ';' or CR */
            sz = (sz << 4) | (unsigned long)hv;
        }
        if (sz == 0) {
            /* trailer: read until blank line */
            for (;;) {
                if (!read_line(r, &line, &len, &err)) return HTTP_OK;
                if (len == 0) return HTTP_OK;
            }
        }
        if (!ensure_avail(r, (size_t)sz + 2, &err)) return err;
        if (!str_append(out, r->buf.data + r->pos, (size_t)sz)) return HTTP_E_OOM;
        r->pos += (size_t)sz;
        /* skip trailing CRLF */
        if (r->pos + 2 <= r->buf.len) r->pos += 2;
        reader_compact(r);
    }
}

static http_err consume_length(reader *r, size_t clen, str *out)
{
    http_err err = HTTP_OK;
    size_t need = clen;
    /* take whatever is already buffered */
    while (need > 0) {
        size_t avail = r->buf.len - r->pos;
        if (avail > 0) {
            size_t take = (avail < need) ? avail : need;
            if (!str_append(out, r->buf.data + r->pos, take)) return HTTP_E_OOM;
            r->pos += take; need -= take;
            reader_compact(r);
            continue;
        }
        if (reader_fill(r) != NET_OK) {
            (void)err;
            return HTTP_E_PROTOCOL;
        }
    }
    return HTTP_OK;
}

http_err http_send(net_conn *c, const http_request *req,
                   http_sse_cb sse_cb, void *user,
                   int *out_status, str *out_body, int *keep_alive)
{
    reader r;
    http_err err = HTTP_OK;
    size_t hdr_end;
    char *headers;
    char status_line[128];
    char val[128];
    int status = 0;
    int is_chunked = 0, has_clen = 0;
    size_t clen = 0;
    int conn_close = 0;

    if (out_status) *out_status = 0;
    if (keep_alive) *keep_alive = 0;

    err = send_request(c, req);
    if (err != HTTP_OK) return err;

    reader_init(&r, c);

    hdr_end = read_headers(&r, &err);
    if (hdr_end == (size_t)-1) { reader_free(&r); return err; }

    /* NUL-terminate a private copy of the header block for parsing. */
    headers = (char *)malloc(hdr_end + 1);
    if (!headers) { reader_free(&r); return HTTP_E_OOM; }
    memcpy(headers, r.buf.data, hdr_end);
    headers[hdr_end] = '\0';
    r.pos = hdr_end;   /* body begins here */

    /* status line: HTTP/1.1 NNN msg */
    {
        const char *eol = strstr(headers, "\r\n");
        size_t n = eol ? (size_t)(eol - headers) : strlen(headers);
        const char *sp;
        if (n >= sizeof(status_line)) n = sizeof(status_line) - 1;
        memcpy(status_line, headers, n); status_line[n] = '\0';
        sp = strchr(status_line, ' ');
        if (sp) status = atoi(sp + 1);
    }
    if (out_status) *out_status = status;

    if (header_get(headers, "Transfer-Encoding", val, sizeof(val))) {
        if (_strnicmp(val, "chunked", 7) == 0) is_chunked = 1;
    }
    if (header_get(headers, "Content-Length", val, sizeof(val))) {
        has_clen = 1; clen = (size_t)strtoul(val, NULL, 10);
    }
    if (header_get(headers, "Connection", val, sizeof(val))) {
        if (_strnicmp(val, "close", 5) == 0) conn_close = 1;
    }

    free(headers);

    /* Decide how to read the body. Streaming success path = 2xx + SSE. */
    if (status >= 200 && status < 300 && req->want_stream) {
        err = consume_sse(&r, sse_cb, user);
    } else if (is_chunked) {
        err = consume_chunked(&r, out_body);
        if (err == HTTP_OK && (status < 200 || status >= 300)) err = HTTP_E_STATUS;
    } else if (has_clen) {
        err = consume_length(&r, clen, out_body);
        if (err == HTTP_OK && (status < 200 || status >= 300)) err = HTTP_E_STATUS;
    } else {
        /* No length and not chunked: read until close. */
        for (;;) {
            net_err ne = reader_fill(&r);
            if (ne == NET_E_CLOSED) break;
            if (ne != NET_OK) { err = HTTP_E_PROTOCOL; break; }
        }
        if (err == HTTP_OK)
            str_append(out_body, r.buf.data + r.pos, r.buf.len - r.pos);
        conn_close = 1;
        if (status < 200 || status >= 300) err = HTTP_E_STATUS;
    }

    if (keep_alive)
        *keep_alive = (!conn_close && net_is_alive(c) && err == HTTP_OK) ? 1 : 0;

    reader_free(&r);
    return err;
}
