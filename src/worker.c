/* worker.c - request worker thread; bridges agent callbacks to the UI. */
#include "compat.h"
#include "worker.h"
#include "str.h"
#include <process.h>   /* _beginthreadex */
#include <stdlib.h>
#include <string.h>

/* Single-flight: this app issues one request at a time, which keeps the
 * concurrency model trivial and bug-free. Globals guarded by simple
 * atomic-ish flags (Win9x has InterlockedExchange). */
static HWND            g_hwnd = NULL;
static chat_session   *g_session = NULL;
static provider_cfg    g_prov;       /* copied snapshot */
static volatile LONG   g_busy = 0;
static volatile LONG   g_cancel = 0;

static char *heap_dup(const char *s, size_t n)
{
    char *d = (char *)malloc(n + 1);
    if (!d) return NULL;
    if (n) memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

/* ---- agent callbacks (run on worker thread) ---- */
static void cb_token(const char *text, size_t len, void *user)
{
    char *copy;
    (void)user;
    if (!g_hwnd) return;
    copy = heap_dup(text, len);
    if (!copy) return;
    /* UI thread takes ownership and frees after appending. */
    if (!PostMessage(g_hwnd, WM_AGENT_TOKEN, 0, (LPARAM)copy))
        free(copy);
}

static void cb_done(int ok, const char *err_msg, void *user)
{
    char *copy = NULL;
    (void)user;
    if (err_msg) copy = heap_dup(err_msg, strlen(err_msg));
    if (g_hwnd) {
        if (!PostMessage(g_hwnd, WM_AGENT_DONE, (WPARAM)(ok ? 1 : 0), (LPARAM)copy))
            free(copy);
    } else {
        free(copy);
    }
}

static int cb_should_cancel(void *user)
{
    (void)user;
    return InterlockedExchangeAdd(&g_cancel, 0) != 0;
}

static unsigned __stdcall thread_main(void *arg)
{
    agent_callbacks cb;
    (void)arg;

    cb.on_token = cb_token;
    cb.on_done = cb_done;
    cb.should_cancel = cb_should_cancel;
    cb.user = NULL;

    agent_send(g_session, &g_prov, &cb);

    InterlockedExchange(&g_busy, 0);
    return 0;
}

int worker_start(HWND notify_hwnd, chat_session *session,
                 const provider_cfg *prov)
{
    HANDLE h;
    unsigned tid;

    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0)
        return 0;  /* already running */

    g_hwnd = notify_hwnd;
    g_session = session;
    memcpy(&g_prov, prov, sizeof(g_prov));
    InterlockedExchange(&g_cancel, 0);

    h = (HANDLE)_beginthreadex(NULL, 0, thread_main, NULL, 0, &tid);
    if (!h) {
        InterlockedExchange(&g_busy, 0);
        return 0;
    }
    /* We don't join; detach by closing the handle. Completion is
     * signaled via WM_AGENT_DONE. */
    CloseHandle(h);
    return 1;
}

void worker_cancel(void)
{
    InterlockedExchange(&g_cancel, 1);
}

int worker_busy(void)
{
    return InterlockedExchangeAdd(&g_busy, 0) != 0;
}
