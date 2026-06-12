/* net.h - TCP + TLS transport for Win9x.
 *
 * THE critical layer. Win9x's own HTTPS stack (WinInet/SChannel) tops
 * out at SSL3/TLS1.0 with no modern cipher suites, so every modern AI
 * endpoint rejects it. We therefore do TLS ourselves in user space via
 * mbedTLS, on top of a raw Winsock2 TCP socket. Nothing here touches
 * the system TLS provider.
 *
 * Design choices for robustness on old machines:
 *  - Blocking sockets with explicit timeouts (no overlapped I/O).
 *  - One connection object per request thread; never shared.
 *  - keep-alive supported so repeated turns skip the costly handshake
 *    (ECDHE on a Pentium is ~1-2s; we only want to pay it once).
 *  - A clean tls_backend seam so the TLS library can be swapped
 *    (mbedTLS now, wolfSSL later) without touching HTTP code.
 */
#ifndef NET_H
#define NET_H

#include <stddef.h>

typedef enum {
    NET_OK = 0,
    NET_E_WINSOCK,     /* WSAStartup / socket creation failed */
    NET_E_DNS,         /* gethostbyname failed */
    NET_E_CONNECT,     /* TCP connect failed/timed out */
    NET_E_TLS,         /* TLS handshake failed (often: cert/cipher) */
    NET_E_CERT,        /* certificate verification failed specifically */
    NET_E_IO,          /* read/write error after connect */
    NET_E_TIMEOUT,     /* operation exceeded deadline */
    NET_E_CLOSED,      /* peer closed connection */
    NET_E_PARAM,
    NET_E_OOM
} net_err;

typedef struct net_conn net_conn;  /* opaque */

/* Process-wide init/teardown of Winsock. Call once at startup/exit. */
int  net_global_init(void);
void net_global_cleanup(void);

/* Path to the CA bundle (PEM). Loaded lazily on first connect and
 * cached. Returning an updatable file path (not hardcoded certs) is
 * deliberate: CA roots expire and must be replaceable by the user.
 *
 * For the single-file EXE build the primary CA source is compiled into
 * the binary (see net_set_ca_pem). This optional external file, if it
 * exists next to the EXE, is loaded IN ADDITION so the bundle can be
 * refreshed in the field without recompiling. Either source is enough. */
void net_set_ca_file(const char *pem_path);

/* Provide CA roots as an in-memory PEM blob compiled into the EXE. The
 * pointer must stay valid for the process lifetime (a static array is
 * ideal). This is what makes the app a true single file: no cacert.pem
 * needs to ship alongside it. Call before the first connect. */
void net_set_ca_pem(const char *pem, unsigned long len);

/* If verification keeps failing in the field (expired bundle), the user
 * can opt out. Off by default; we warn loudly in the UI when enabled. */
void net_set_insecure(int allow_insecure);

/* Open a TLS connection to host:port, sending SNI=host. timeout_ms caps
 * the whole connect+handshake. On failure returns NULL and sets *err. */
net_conn *net_connect_tls(const char *host, int port,
                          unsigned long timeout_ms, net_err *err);

/* Blocking write of exactly n bytes (loops internally). */
net_err net_write(net_conn *c, const void *buf, size_t n);

/* Read up to n bytes; *got receives the count (>0). Returns NET_E_CLOSED
 * when the peer has closed and no more data is available. timeout_ms
 * bounds this single read. */
net_err net_read(net_conn *c, void *buf, size_t n, size_t *got,
                 unsigned long timeout_ms);

/* True if the underlying socket/TLS session still looks usable for a
 * keep-alive reuse. */
int  net_is_alive(net_conn *c);

void net_close(net_conn *c);

/* Human-readable last error detail (e.g. mbedTLS code), for the UI. */
const char *net_last_detail(void);

#endif /* NET_H */
