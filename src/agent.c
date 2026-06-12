/* agent.c - session management + OpenAI-compatible chat orchestration. */
#include "compat.h"
#include "agent.h"
#include "net.h"
#include "http.h"
#include "json.h"
#include <stdlib.h>
#include <string.h>

#define CONNECT_TIMEOUT_MS 20000UL

/* ---------------- session ---------------- */
void session_init(chat_session *s)
{
    s->head = s->tail = NULL;
    s->count = 0;
    s->system_prompt = NULL;
}

static void free_msg(chat_msg *m)
{
    if (m->content) free(m->content);
    free(m);
}

void session_free(chat_session *s)
{
    chat_msg *m = s->head;
    while (m) { chat_msg *n = m->next; free_msg(m); m = n; }
    s->head = s->tail = NULL;
    s->count = 0;
    if (s->system_prompt) { free(s->system_prompt); s->system_prompt = NULL; }
}

static char *dup_cstr(const char *src)
{
    size_t n = src ? strlen(src) : 0;
    char *d = (char *)malloc(n + 1);
    if (!d) return NULL;
    if (n) memcpy(d, src, n);
    d[n] = '\0';
    return d;
}

void session_set_system(chat_session *s, const char *prompt)
{
    if (s->system_prompt) free(s->system_prompt);
    s->system_prompt = prompt ? dup_cstr(prompt) : NULL;
}

chat_msg *session_add(chat_session *s, msg_role role, const char *content)
{
    chat_msg *m = (chat_msg *)calloc(1, sizeof(chat_msg));
    if (!m) return NULL;
    m->role = role;
    m->content = dup_cstr(content ? content : "");
    if (!m->content) { free(m); return NULL; }
    m->next = NULL;
    if (s->tail) s->tail->next = m; else s->head = m;
    s->tail = m;
    s->count++;
    return m;
}

void session_trim(chat_session *s, int max_messages)
{
    while (s->count > max_messages && s->head) {
        chat_msg *m = s->head;
        s->head = m->next;
        if (!s->head) s->tail = NULL;
        free_msg(m);
        s->count--;
    }
}

/* ---------------- request body ---------------- */
static const char *role_name(msg_role r)
{
    switch (r) {
        case ROLE_SYSTEM:    return "system";
        case ROLE_USER:      return "user";
        case ROLE_ASSISTANT: return "assistant";
    }
    return "user";
}

/* Build {"model":..,"stream":..,"messages":[..]} */
static int build_body(const chat_session *s, const provider_cfg *prov, str *body)
{
    chat_msg *m;
    int first = 1;
    str_append_char(body, '{');

    str_append_cstr(body, "\"model\":");
    json_write_string(body, prov->model);
    str_append_char(body, ',');

    str_append_cstr(body, "\"stream\":");
    str_append_cstr(body, prov->stream ? "true" : "false");
    str_append_char(body, ',');

    str_append_cstr(body, "\"messages\":[");

    if (s->system_prompt && s->system_prompt[0]) {
        str_append_cstr(body, "{\"role\":\"system\",\"content\":");
        json_write_string(body, s->system_prompt);
        str_append_char(body, '}');
        first = 0;
    }
    for (m = s->head; m; m = m->next) {
        if (!first) str_append_char(body, ',');
        first = 0;
        str_append_cstr(body, "{\"role\":\"");
        str_append_cstr(body, role_name(m->role));
        str_append_cstr(body, "\",\"content\":");
        json_write_string(body, m->content);
        str_append_char(body, '}');
    }
    str_append_cstr(body, "]}");
    return body->data != NULL;
}

/* ---------------- streaming glue ---------------- */
/* State carried through the HTTP SSE callback. We accumulate the
 * assistant's full reply (to store in the session) AND forward each
 * delta to the UI. */
typedef struct {
    const agent_callbacks *cb;
    str                    full;     /* accumulated assistant text */
    int                    cancelled;
    int                    saw_error;
    str                    err;
} stream_ctx;

/* Extract choices[0].delta.content (stream) from one SSE JSON payload. */
static void handle_delta_json(stream_ctx *sc, const char *data, size_t len)
{
    json_value *root = json_parse(data, len);
    json_value *choices, *choice, *delta, *content;
    const char *txt;
    if (!root) return;

    /* error object? {"error":{"message":...}} */
    {
        json_value *e = json_obj_get(root, "error");
        if (e) {
            json_value *msg = json_obj_get(e, "message");
            const char *ms = json_as_string(msg);
            sc->saw_error = 1;
            str_clear(&sc->err);
            str_append_cstr(&sc->err, ms ? ms : "provider returned an error");
            json_free(root);
            return;
        }
    }

    choices = json_obj_get(root, "choices");
    choice  = json_arr_at(choices, 0);
    delta   = json_obj_get(choice, "delta");
    content = json_obj_get(delta, "content");
    txt     = json_as_string(content);
    if (txt && txt[0]) {
        str_append_cstr(&sc->full, txt);
        if (sc->cb && sc->cb->on_token)
            sc->cb->on_token(txt, strlen(txt), sc->cb->user);
    }
    json_free(root);
}

static int sse_callback(const char *data, size_t len, void *user)
{
    stream_ctx *sc = (stream_ctx *)user;

    if (len == 6 && strncmp(data, "[DONE]", 6) == 0) return 1;

    /* honor cancellation between events */
    if (sc->cb && sc->cb->should_cancel && sc->cb->should_cancel(sc->cb->user)) {
        sc->cancelled = 1;
        return 0;
    }
    handle_delta_json(sc, data, len);
    return 1;
}

/* Non-stream path: pull choices[0].message.content from a full body. */
static int parse_full_response(const char *body, size_t len, str *out, str *err)
{
    json_value *root = json_parse(body, len);
    json_value *choices, *choice, *message, *content, *eobj;
    const char *txt;
    if (!root) { str_append_cstr(err, "could not parse response JSON"); return 0; }

    eobj = json_obj_get(root, "error");
    if (eobj) {
        const char *ms = json_as_string(json_obj_get(eobj, "message"));
        str_append_cstr(err, ms ? ms : "provider returned an error");
        json_free(root);
        return 0;
    }

    choices = json_obj_get(root, "choices");
    choice  = json_arr_at(choices, 0);
    message = json_obj_get(choice, "message");
    content = json_obj_get(message, "content");
    txt     = json_as_string(content);
    if (!txt) { str_append_cstr(err, "response missing message content");
                json_free(root); return 0; }
    str_append_cstr(out, txt);
    json_free(root);
    return 1;
}

/* ---------------- main entry ---------------- */
int agent_send(chat_session *s, const provider_cfg *prov,
               const agent_callbacks *cb)
{
    net_conn *conn = NULL;
    net_err  nerr;
    http_err herr;
    http_request req;
    str body, respbody;
    int status = 0, keep_alive = 0;
    stream_ctx sc;
    int success = 0;

    str_init(&body);
    str_init(&respbody);
    memset(&sc, 0, sizeof(sc));
    sc.cb = cb;
    str_init(&sc.full);
    str_init(&sc.err);

    if (!prov || !prov->host[0]) {
        if (cb && cb->on_done) cb->on_done(0, "No provider configured.", cb->user);
        goto cleanup;
    }
    if (!prov->api_key[0]) {
        if (cb && cb->on_done) cb->on_done(0, "API key is empty. Set it in Settings.", cb->user);
        goto cleanup;
    }

    if (!build_body(s, prov, &body)) {
        if (cb && cb->on_done) cb->on_done(0, "Out of memory building request.", cb->user);
        goto cleanup;
    }

    conn = net_connect_tls(prov->host, prov->port, CONNECT_TIMEOUT_MS, &nerr);
    if (!conn) {
        str e; str_init(&e);
        str_append_cstr(&e, "Connection failed: ");
        str_append_cstr(&e, net_last_detail());
        if (cb && cb->on_done) cb->on_done(0, e.data, cb->user);
        str_free(&e);
        goto cleanup;
    }

    memset(&req, 0, sizeof(req));
    req.host = prov->host;
    req.path = prov->path;
    req.auth_bearer = prov->api_key;
    req.body = body.data;
    req.body_len = body.len;
    req.want_stream = prov->stream;

    herr = http_send(conn, &req, sse_callback, &sc,
                     &status, &respbody, &keep_alive);

    if (herr == HTTP_CANCELLED || sc.cancelled) {
        if (cb && cb->on_done) cb->on_done(0, "Cancelled.", cb->user);
        goto cleanup;
    }

    if (prov->stream) {
        if (herr != HTTP_OK) {
            str e; str_init(&e);
            str_printf(&e, "Stream error (HTTP %d): %s", status, net_last_detail());
            if (cb && cb->on_done) cb->on_done(0, e.data, cb->user);
            str_free(&e);
            goto cleanup;
        }
        if (sc.saw_error) {
            if (cb && cb->on_done) cb->on_done(0, sc.err.data, cb->user);
            goto cleanup;
        }
        /* persist assistant reply */
        session_add(s, ROLE_ASSISTANT, sc.full.data ? sc.full.data : "");
        if (cb && cb->on_done) cb->on_done(1, NULL, cb->user);
        success = 1;
    } else {
        if (herr == HTTP_E_STATUS) {
            str e; str_init(&e);
            str_printf(&e, "Provider error (HTTP %d): %.*s", status,
                       (int)(respbody.len > 200 ? 200 : respbody.len),
                       respbody.data ? respbody.data : "");
            if (cb && cb->on_done) cb->on_done(0, e.data, cb->user);
            str_free(&e);
            goto cleanup;
        }
        if (herr != HTTP_OK) {
            if (cb && cb->on_done) cb->on_done(0, net_last_detail(), cb->user);
            goto cleanup;
        }
        {
            str out, err;
            str_init(&out); str_init(&err);
            if (parse_full_response(respbody.data, respbody.len, &out, &err)) {
                if (cb && cb->on_token) cb->on_token(out.data, out.len, cb->user);
                session_add(s, ROLE_ASSISTANT, out.data ? out.data : "");
                if (cb && cb->on_done) cb->on_done(1, NULL, cb->user);
                success = 1;
            } else {
                if (cb && cb->on_done) cb->on_done(0, err.data, cb->user);
            }
            str_free(&out); str_free(&err);
        }
    }

cleanup:
    if (conn) net_close(conn);
    str_free(&body);
    str_free(&respbody);
    str_free(&sc.full);
    str_free(&sc.err);
    return success;
}
