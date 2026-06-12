/* worker.h - background request thread + UI message bridge.
 *
 * The network/TLS/agent work is blocking and slow (handshake can take
 * seconds on a Pentium). It MUST run off the UI thread or the window
 * freezes. This module owns a worker thread per in-flight request and
 * marshals all progress back to the UI thread with PostMessage.
 *
 * GDI/USER rule: the worker NEVER calls any GUI function. It only
 * PostMessages; the window proc does the drawing. This is the single
 * most important rule for stability on Win9x.
 */
#ifndef WORKER_H
#define WORKER_H

#include <windows.h>
#include "agent.h"

/* Custom window messages posted from worker -> UI thread.
 * WM_APP is safe app-private message space. */
#define WM_AGENT_TOKEN  (WM_APP + 1)  /* wParam=0, lParam=char* (heap, UI frees) */
#define WM_AGENT_DONE   (WM_APP + 2)  /* wParam=ok(1/0), lParam=char* err or NULL */
#define WM_AGENT_OPENED (WM_APP + 3)  /* connection opened (for UI status) */

/* Start a request. Copies what it needs; session pointer must stay
 * valid until WM_AGENT_DONE arrives (UI owns it and won't mutate during
 * the request). Returns 1 if the thread was launched. */
int worker_start(HWND notify_hwnd, chat_session *session,
                 const provider_cfg *prov);

/* Request cancellation of the in-flight job (if any). Safe to call from
 * the UI thread; the worker observes it and unwinds. */
void worker_cancel(void);

/* True if a request is currently running. */
int worker_busy(void);

#endif /* WORKER_H */
