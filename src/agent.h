/* agent.h - chat session model + provider request/response orchestration.
 *
 * Sits above http/net. Owns the conversation (a list of messages),
 * builds the OpenAI-compatible request body, drives the streaming
 * request, and parses the per-chunk JSON deltas into plain token text
 * that it forwards to a UI callback.
 *
 * Threading contract: agent_send() is meant to run on a WORKER thread.
 * It must never touch GUI objects. It reports progress only through the
 * supplied callbacks, which are expected to marshal to the UI thread
 * (e.g. via PostMessage) themselves.
 */
#ifndef AGENT_H
#define AGENT_H

#include "config.h"
#include "str.h"

typedef enum { ROLE_SYSTEM, ROLE_USER, ROLE_ASSISTANT } msg_role;

typedef struct chat_msg {
    msg_role         role;
    char            *content;   /* owned, UTF-8 */
    struct chat_msg *next;
} chat_msg;

typedef struct {
    chat_msg *head;
    chat_msg *tail;
    int       count;
    char     *system_prompt;    /* optional; owned */
} chat_session;

void  session_init(chat_session *s);
void  session_free(chat_session *s);
void  session_set_system(chat_session *s, const char *prompt);
/* Append a message; content is copied. Returns the new node or NULL. */
chat_msg *session_add(chat_session *s, msg_role role, const char *content);
/* Drop oldest non-system messages until count <= max (memory bound for
 * long chats on low-RAM machines). */
void  session_trim(chat_session *s, int max_messages);

/* ---- callbacks fired during a send (on the worker thread) ---- */
typedef struct {
    /* one decoded token/delta of assistant text */
    void (*on_token)(const char *text, size_t len, void *user);
    /* terminal: ok==1 success, else error with a message for the UI */
    void (*on_done)(int ok, const char *err_msg, void *user);
    /* polled for cancellation; return 1 to abort the request */
    int  (*should_cancel)(void *user);
    void *user;
} agent_callbacks;

/* Perform one full request/response turn for the active provider.
 * Adds the assistant reply to the session on success. Blocking; run on
 * a worker thread. Returns 1 on success, 0 on failure (on_done already
 * fired with details in both cases). */
int agent_send(chat_session *s, const provider_cfg *prov,
               const agent_callbacks *cb);

#endif /* AGENT_H */
