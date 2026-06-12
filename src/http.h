/* http.h - minimal HTTP/1.1 client over net_conn, with SSE streaming.
 *
 * Just enough HTTP for chat APIs: POST a JSON body, read either a
 * single JSON response or a Server-Sent-Events (text/event-stream)
 * stream. We support chunked transfer-encoding and keep-alive reuse.
 *
 * Streaming model: the caller passes a callback that fires once per SSE
 * "data:" payload. The HTTP layer knows nothing about JSON or providers;
 * it just hands raw data lines upward.
 */
#ifndef HTTP_H
#define HTTP_H

#include "net.h"
#include "str.h"

/* Called for each SSE data payload (the text after "data: "). The
 * special line "[DONE]" is passed through unchanged so the provider
 * layer can recognize end-of-stream. Return 0 to request cancellation
 * (the http layer will stop reading and return HTTP_CANCELLED). */
typedef int (*http_sse_cb)(const char *data, size_t len, void *user);

typedef enum {
    HTTP_OK = 0,
    HTTP_E_NET,        /* underlying net error (see detail) */
    HTTP_E_PROTOCOL,   /* malformed response */
    HTTP_E_STATUS,     /* non-2xx; status in out_status, body captured */
    HTTP_CANCELLED,    /* callback asked to stop */
    HTTP_E_OOM
} http_err;

typedef struct {
    const char *host;        /* for Host header + (already used for SNI) */
    const char *path;
    const char *auth_bearer; /* api key; NULL to omit */
    const char *body;        /* request body (JSON) */
    size_t      body_len;
    int         want_stream; /* 1 => expect/parse SSE */
} http_request;

/* Send one request on an established connection. For streaming requests,
 * sse_cb is invoked per event and out_body stays empty. For non-stream,
 * the full response body is appended to out_body. out_status receives
 * the HTTP status code. *keep_alive tells the caller whether the
 * connection may be reused. */
http_err http_send(net_conn *c, const http_request *req,
                   http_sse_cb sse_cb, void *user,
                   int *out_status, str *out_body, int *keep_alive);

#endif /* HTTP_H */
