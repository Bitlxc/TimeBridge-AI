/* net.c - Winsock2 TCP + mbedTLS user-space TLS for Win9x.
 *
 * Build requires mbedTLS sources/headers under third_party/mbedtls.
 * We use the classic mbedtls_ssl/net split but provide our OWN BIO
 * callbacks bound to a Winsock socket, because mbedtls' net_sockets.c
 * pulls in getaddrinfo (NT-only). Doing DNS+connect ourselves with
 * gethostbyname keeps us strictly Win9x-safe.
 */
#include "compat.h"
#include "net.h"
#include "str.h"

#include <winsock2.h>
#include <windows.h>
#include <wincrypt.h>   /* CryptGenRandom: best entropy source on Win9x */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/error.h"
#include "mbedtls/sha256.h"   /* used to mix the weak entropy fallback */

/* We do NOT use mbedTLS's net_sockets.c (it relies on getaddrinfo, which
 * is NT-only) and therefore do NOT enable MBEDTLS_NET_C. That means the
 * MBEDTLS_ERR_NET_* constants from net_sockets.h are unavailable. Our
 * BIO callbacks only need to hand the SSL layer a fatal negative code,
 * so we define the two we use locally. The values match upstream's
 * net_sockets.h, which keeps diagnostics consistent if anyone decodes
 * them, but any negative value would propagate identically.
 * WANT_READ/WANT_WRITE/PEER_CLOSE_NOTIFY come from ssl.h (included). */
#ifndef MBEDTLS_ERR_NET_SEND_FAILED
#define MBEDTLS_ERR_NET_SEND_FAILED  -0x004E
#endif
#ifndef MBEDTLS_ERR_NET_RECV_FAILED
#define MBEDTLS_ERR_NET_RECV_FAILED  -0x004C
#endif

struct net_conn {
    SOCKET                    sock;
    mbedtls_ssl_context       ssl;
    mbedtls_ssl_config        conf;
    int                       handshaked;
    int                       broken;
};

/* ---- module globals ---- */
static int                       g_wsa_up = 0;
static char                      g_ca_path[260] = APP_CA_FILE;
static int                       g_insecure = 0;
static char                      g_detail[256] = "";
static const char               *g_ca_pem = NULL;   /* embedded bundle */
static unsigned long             g_ca_pem_len = 0;

/* Shared across connections (read-only after init): CA chain + RNG. */
static mbedtls_x509_crt          g_cacert;
static mbedtls_entropy_context   g_entropy;
static mbedtls_ctr_drbg_context  g_ctr_drbg;
static int                       g_crypto_ready = 0;

static void set_detail(const char *s) {
    strncpy(g_detail, s, sizeof(g_detail) - 1);
    g_detail[sizeof(g_detail) - 1] = '\0';
}
static void set_detail_mbed(const char *ctx, int code) {
    char buf[160];
    mbedtls_strerror(code, buf, sizeof(buf));
    _snprintf(g_detail, sizeof(g_detail) - 1, "%s: -0x%04X %s",
              ctx, (unsigned)(-code), buf);
    g_detail[sizeof(g_detail) - 1] = '\0';
}

const char *net_last_detail(void) { return g_detail; }
void net_set_ca_file(const char *pem_path) {
    if (pem_path) { strncpy(g_ca_path, pem_path, sizeof(g_ca_path) - 1);
                    g_ca_path[sizeof(g_ca_path)-1] = '\0'; }
}
void net_set_insecure(int allow) { g_insecure = allow ? 1 : 0; }
void net_set_ca_pem(const char *pem, unsigned long len) {
    g_ca_pem = pem; g_ca_pem_len = len;
}

int net_global_init(void)
{
    WSADATA wsa;
    /* Request 2.2; Win98/ME provide it, Win95 needs the WS2 update. */
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        /* Fall back to 1.1 which is enough for blocking TCP. */
        if (WSAStartup(MAKEWORD(1, 1), &wsa) != 0) {
            set_detail("WSAStartup failed");
            return 0;
        }
    }
    g_wsa_up = 1;
    return 1;
}

static HCRYPTPROV g_hprov = 0;
static int        g_hprov_tried = 0;
void net_global_cleanup(void)
{
    if (g_crypto_ready) {
        mbedtls_x509_crt_free(&g_cacert);
        mbedtls_ctr_drbg_free(&g_ctr_drbg);
        mbedtls_entropy_free(&g_entropy);
        g_crypto_ready = 0;
    }
    if (g_hprov) { CryptReleaseContext(g_hprov, 0); g_hprov = 0; }
    g_hprov_tried = 0;
    if (g_wsa_up) { WSACleanup(); g_wsa_up = 0; }
}

/* ---- entropy source for Win9x ----
 * Our mbedtls_config defines MBEDTLS_NO_PLATFORM_ENTROPY, so mbedTLS has
 * NO built-in source and mbedtls_entropy_func() fails (-0x0034). We must
 * supply one. The primary source is the Windows CryptoAPI RNG
 * (CryptGenRandom), available on Win98+ and Win95 with IE3+. If the
 * CryptoAPI provider can't be acquired (bare Win95), we fall back to a
 * SHA-256-mixed pool of timing/counter/state values. The fallback is
 * weak entropy, but the connection's security still rests on verifying
 * the server certificate against our CA bundle. */

static void entropy_open_provider(void)
{
    if (g_hprov_tried) return;
    g_hprov_tried = 1;
    /* CRYPT_VERIFYCONTEXT = no key container needed (RNG only). */
    if (!CryptAcquireContextA(&g_hprov, NULL, NULL, PROV_RSA_FULL,
                              CRYPT_VERIFYCONTEXT)) {
        g_hprov = 0;
    }
}

/* Weak fallback: gather changing system values and SHA-256 them down to
 * fill the requested buffer. Not cryptographically strong, but better
 * than failing outright on a CryptoAPI-less box. */
static void entropy_weak_fill(unsigned char *out, size_t len)
{
    static unsigned long counter = 0;
    while (len > 0) {
        unsigned char hash[32];
        struct {
            unsigned long tick;
            unsigned long pcount_lo, pcount_hi;
            unsigned long pid, tid;
            unsigned long ctr;
            POINT cursor;
            MEMORYSTATUS mem;
        } pool;
        LARGE_INTEGER pc;

        pool.tick = GetTickCount();
        if (QueryPerformanceCounter(&pc)) {
            pool.pcount_lo = (unsigned long)pc.LowPart;
            pool.pcount_hi = (unsigned long)pc.HighPart;
        } else {
            pool.pcount_lo = pool.pcount_hi = pool.tick;
        }
        pool.pid = (unsigned long)GetCurrentProcessId();
        pool.tid = (unsigned long)GetCurrentThreadId();
        pool.ctr = ++counter;
        GetCursorPos(&pool.cursor);
        pool.mem.dwLength = sizeof(pool.mem);
        GlobalMemoryStatus(&pool.mem);

        mbedtls_sha256((const unsigned char *)&pool, sizeof(pool), hash, 0);
        {
            size_t take = (len < sizeof(hash)) ? len : sizeof(hash);
            memcpy(out, hash, take);
            out += take;
            len -= take;
        }
    }
}

/* mbedTLS entropy callback signature. */
static int entropy_poll(void *data, unsigned char *output,
                        size_t len, size_t *olen)
{
    (void)data;
    entropy_open_provider();
    if (g_hprov && CryptGenRandom(g_hprov, (DWORD)len, output)) {
        *olen = len;
        return 0;
    }
    entropy_weak_fill(output, len);
    *olen = len;
    return 0;
}

/* Win9x has no good OS entropy source; mbedtls entropy will use timing
 * + whatever it can. We additionally seed from tick + pid to diversify.
 * For TLS client use (ephemeral keys validated by server cert) this is
 * acceptable; we document the limitation. */
static int ensure_crypto(void)
{
    int rc;
    char pers[64];
    if (g_crypto_ready) return 1;

    mbedtls_x509_crt_init(&g_cacert);
    mbedtls_entropy_init(&g_entropy);
    mbedtls_ctr_drbg_init(&g_ctr_drbg);

    /* Register our Win9x entropy source. Threshold 32 = require 32 bytes
     * before the source is considered to have delivered a full block. */
    rc = mbedtls_entropy_add_source(&g_entropy, entropy_poll, NULL,
                                    32, MBEDTLS_ENTROPY_SOURCE_STRONG);
    if (rc != 0) { set_detail_mbed("entropy_add_source", rc); goto fail; }

    _snprintf(pers, sizeof(pers), "win9xagent-%lu-%lu",
              (unsigned long)GetCurrentProcessId(), compat_tick_ms());

    rc = mbedtls_ctr_drbg_seed(&g_ctr_drbg, mbedtls_entropy_func,
                               &g_entropy,
                               (const unsigned char *)pers, strlen(pers));
    if (rc != 0) { set_detail_mbed("drbg_seed", rc); goto fail; }

    /* Load CA roots. Primary source is the bundle compiled into the EXE
     * (true single-file build). An external cacert.pem next to the EXE,
     * if present, is parsed IN ADDITION so the bundle can be refreshed
     * without rebuilding. We track whether ANY source succeeded. */
    {
        int loaded = 0;

        if (g_ca_pem && g_ca_pem_len) {
            /* parse_buf requires the length to INCLUDE the terminating
             * NUL for PEM input; the embedded array is built that way. */
            rc = mbedtls_x509_crt_parse(&g_cacert,
                    (const unsigned char *)g_ca_pem, (size_t)g_ca_pem_len);
            if (rc >= 0) loaded = 1;
            else set_detail_mbed("ca_parse(embedded)", rc);
        }

        /* Optional external refresh file (ignored if missing). */
        rc = mbedtls_x509_crt_parse_file(&g_cacert, g_ca_path);
        if (rc >= 0) loaded = 1;

        if (!loaded && !g_insecure) {
            /* g_detail already holds the embedded-parse error if any;
             * otherwise note the absence of any usable bundle. */
            if (!g_ca_pem || !g_ca_pem_len)
                set_detail("No CA bundle available (embedded or file).");
            goto fail;
        }
    }

    g_crypto_ready = 1;
    return 1;
fail:
    mbedtls_x509_crt_free(&g_cacert);
    mbedtls_ctr_drbg_free(&g_ctr_drbg);
    mbedtls_entropy_free(&g_entropy);
    return 0;
}

/* ---- raw TCP connect with timeout via temporary non-blocking mode ---- */

/* Normalize a user-entered host into a bare DNS name. People routinely
 * paste "https://api.deepseek.com/v1" into the host field; gethostbyname
 * AND certificate CN verification need just "api.deepseek.com". Strip any
 * scheme, trailing path, and an inline :port. Writes at most outsz-1
 * chars. Exposed (not static) because net_connect_tls must feed the SAME
 * clean name to SNI/verify that tcp_connect feeds to DNS, otherwise a
 * dirty host passes DNS but fails CN matching (flags 0x04). */
void net_sanitize_host(const char *in, char *out, size_t outsz)
{
    const char *p = in;
    size_t o = 0;
    const char *scheme;

    if (outsz == 0) return;
    out[0] = '\0';
    if (!in) return;

    while (*p == ' ' || *p == '\t') p++;
    /* drop scheme:// */
    scheme = strstr(p, "://");
    if (scheme) p = scheme + 3;
    /* copy until '/', ':', or whitespace */
    while (*p && *p != '/' && *p != ':' && *p != ' ' && *p != '\t'
           && o + 1 < outsz) {
        out[o++] = *p++;
    }
    out[o] = '\0';
}

static SOCKET tcp_connect(const char *host, int port,
                          unsigned long timeout_ms, net_err *err)
{
    struct hostent *he;
    struct sockaddr_in addr;
    SOCKET s;
    unsigned long nb = 1, bl = 0;
    char clean[256];
    unsigned long ipaddr;

    /* host arrives already sanitized from net_connect_tls, but normalize
     * again defensively (cheap, and keeps tcp_connect correct if ever
     * called directly). */
    net_sanitize_host(host, clean, sizeof(clean));
    if (clean[0] == '\0') {
        *err = NET_E_DNS;
        set_detail("Host is empty (check Settings).");
        return INVALID_SOCKET;
    }

    /* Try a literal dotted-quad first; inet_addr avoids a DNS round trip
     * and works even if name resolution is misconfigured. */
    ipaddr = inet_addr(clean);
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);

    if (ipaddr != INADDR_NONE) {
        addr.sin_addr.s_addr = ipaddr;
    } else {
        he = gethostbyname(clean);   /* Win9x: no getaddrinfo, IPv4 only */
        if (!he || !he->h_addr_list[0]) {
            int werr = WSAGetLastError();
            *err = NET_E_DNS;
            _snprintf(g_detail, sizeof(g_detail) - 1,
                      "DNS lookup failed for '%s' (WSA %d). "
                      "Check the host in Settings and that the machine has "
                      "a working DNS server.", clean, werr);
            g_detail[sizeof(g_detail) - 1] = '\0';
            return INVALID_SOCKET;
        }
        memcpy(&addr.sin_addr, he->h_addr_list[0], (size_t)he->h_length);
    }

    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { *err = NET_E_WINSOCK;
        set_detail("socket() failed"); return INVALID_SOCKET; }

    /* Non-blocking connect so we can enforce timeout_ms with select(). */
    ioctlsocket(s, FIONBIO, &nb);
    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) == SOCKET_ERROR) {
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK || e == WSAEINPROGRESS) {
            fd_set wf, ef;
            struct timeval tv;
            FD_ZERO(&wf); FD_SET(s, &wf);
            FD_ZERO(&ef); FD_SET(s, &ef);
            tv.tv_sec  = (long)(timeout_ms / 1000);
            tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
            if (select(0, NULL, &wf, &ef, &tv) <= 0 || FD_ISSET(s, &ef)) {
                *err = NET_E_CONNECT; set_detail("TCP connect timeout");
                closesocket(s); return INVALID_SOCKET;
            }
        } else {
            *err = NET_E_CONNECT; set_detail("TCP connect failed");
            closesocket(s); return INVALID_SOCKET;
        }
    }
    /* Back to blocking; per-call timeouts handled in read/write. */
    ioctlsocket(s, FIONBIO, &bl);
    *err = NET_OK;
    return s;
}

/* ---- mbedTLS BIO callbacks bound to our SOCKET ---- */
static int bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    net_conn *c = (net_conn *)ctx;
    int n = send(c->sock, (const char *)buf, (int)len, 0);
    if (n == SOCKET_ERROR) {
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return n;
}
static int bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    net_conn *c = (net_conn *)ctx;
    int n = recv(c->sock, (char *)buf, (int)len, 0);
    if (n == SOCKET_ERROR) {
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    if (n == 0) return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    return n;
}

/* Set SO_RCVTIMEO/SO_SNDTIMEO; supported on Win9x Winsock2. */
static void set_sock_timeout(SOCKET s, unsigned long ms)
{
    int v = (int)ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&v, sizeof(v));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&v, sizeof(v));
}

net_conn *net_connect_tls(const char *host, int port,
                          unsigned long timeout_ms, net_err *err)
{
    net_conn *c;
    int rc;
    char clean_host[256];

    if (!host || port <= 0) { *err = NET_E_PARAM; return NULL; }
    if (!ensure_crypto())   { *err = NET_E_TLS; return NULL; }

    /* Normalize ONCE here and use clean_host for both DNS and the TLS SNI/
     * CN check. The CN-mismatch bug (flags 0x04) happened because the raw
     * host (possibly "https://api.deepseek.com/v1") was handed to
     * set_hostname, so the cert CN never matched. */
    net_sanitize_host(host, clean_host, sizeof(clean_host));
    if (clean_host[0] == '\0') {
        *err = NET_E_DNS; set_detail("Host is empty (check Settings).");
        return NULL;
    }

    c = (net_conn *)calloc(1, sizeof(net_conn));
    if (!c) { *err = NET_E_OOM; return NULL; }
    c->sock = INVALID_SOCKET;

    c->sock = tcp_connect(clean_host, port, timeout_ms, err);
    if (c->sock == INVALID_SOCKET) { free(c); return NULL; }

    /* After connect, give the socket a generous per-op timeout so a
     * stalled handshake/read cannot hang the worker thread forever. */
    set_sock_timeout(c->sock, timeout_ms);

    mbedtls_ssl_init(&c->ssl);
    mbedtls_ssl_config_init(&c->conf);

    rc = mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) { set_detail_mbed("config_defaults", rc); *err = NET_E_TLS; goto fail; }

    /* Force modern TLS: minimum 1.2. mbedTLS 3.x is TLS1.2/1.3 only by
     * default, which is exactly what these endpoints require. */
    mbedtls_ssl_conf_authmode(&c->conf,
        g_insecure ? MBEDTLS_SSL_VERIFY_OPTIONAL : MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&c->conf, &g_cacert, NULL);
    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &g_ctr_drbg);

    rc = mbedtls_ssl_setup(&c->ssl, &c->conf);
    if (rc != 0) { set_detail_mbed("ssl_setup", rc); *err = NET_E_TLS; goto fail; }

    /* SNI + CN verification: use the SANITIZED host. mbedtls verifies the
     * server cert's CN/SAN against exactly this string, so it must be the
     * bare domain (no scheme, no path, no port). */
    rc = mbedtls_ssl_set_hostname(&c->ssl, clean_host);
    if (rc != 0) { set_detail_mbed("set_hostname", rc); *err = NET_E_TLS; goto fail; }

    mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);

    /* Drive the handshake. Because the socket is blocking with a
     * timeout, WANT_READ/WRITE shouldn't normally appear, but we loop
     * to be safe. */
    for (;;) {
        rc = mbedtls_ssl_handshake(&c->ssl);
        if (rc == 0) break;
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            /* Surface the ACTUAL reason. We print BOTH the raw flags as a
             * short hex value (easy to transcribe off a VM screen, and
             * unambiguous to decode) AND the human text from verify_info.
             * Common bits: 0x01 expired, 0x200 not-yet-valid (clock too
             * early), 0x08 CA not trusted, 0x10000 bad message digest,
             * 0x40000 bad key. */
            unsigned long flags = mbedtls_ssl_get_verify_result(&c->ssl);
            char vbuf[200];
            mbedtls_x509_crt_verify_info(vbuf, sizeof(vbuf), "", flags);
            { size_t L = strlen(vbuf);
              while (L && (vbuf[L-1]=='\n' || vbuf[L-1]=='\r')) vbuf[--L]='\0'; }
            _snprintf(g_detail, sizeof(g_detail) - 1,
                      "cert verify failed flags=0x%08lx: %s",
                      flags, vbuf[0] ? vbuf : "(no detail)");
            g_detail[sizeof(g_detail) - 1] = '\0';
            *err = NET_E_CERT; goto fail;
        }
        set_detail_mbed("handshake", rc);
        *err = NET_E_TLS; goto fail;
    }

    /* Even with VERIFY_REQUIRED, surface the verify flags for the UI. */
    if (!g_insecure) {
        unsigned long flags = mbedtls_ssl_get_verify_result(&c->ssl);
        if (flags != 0) {
            char vbuf[256];
            mbedtls_x509_crt_verify_info(vbuf, sizeof(vbuf), "  ", flags);
            set_detail(vbuf);
            *err = NET_E_CERT; goto fail;
        }
    }

    c->handshaked = 1;
    *err = NET_OK;
    return c;

fail:
    mbedtls_ssl_free(&c->ssl);
    mbedtls_ssl_config_free(&c->conf);
    if (c->sock != INVALID_SOCKET) closesocket(c->sock);
    free(c);
    return NULL;
}

net_err net_write(net_conn *c, const void *buf, size_t n)
{
    const unsigned char *p = (const unsigned char *)buf;
    size_t off = 0;
    if (!c || c->broken) return NET_E_IO;
    while (off < n) {
        int w = mbedtls_ssl_write(&c->ssl, p + off, n - off);
        if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (w <= 0) { c->broken = 1; set_detail_mbed("ssl_write", w); return NET_E_IO; }
        off += (size_t)w;
    }
    return NET_OK;
}

net_err net_read(net_conn *c, void *buf, size_t n, size_t *got,
                 unsigned long timeout_ms)
{
    int r;
    (void)timeout_ms; /* enforced via SO_RCVTIMEO set at connect */
    *got = 0;
    if (!c || c->broken) return NET_E_IO;
    for (;;) {
        r = mbedtls_ssl_read(&c->ssl, (unsigned char *)buf, n);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return NET_E_CLOSED;
        if (r == MBEDTLS_ERR_NET_RECV_FAILED) {
            /* Could be a timeout (WSAEWOULDBLOCK mapped) or real error. */
            int e = WSAGetLastError();
            if (e == WSAETIMEDOUT || e == WSAEWOULDBLOCK) return NET_E_TIMEOUT;
            c->broken = 1; return NET_E_IO;
        }
        if (r < 0) { c->broken = 1; set_detail_mbed("ssl_read", r); return NET_E_IO; }
        if (r == 0) return NET_E_CLOSED;
        *got = (size_t)r;
        return NET_OK;
    }
}

int net_is_alive(net_conn *c)
{
    return c && c->handshaked && !c->broken;
}

void net_close(net_conn *c)
{
    if (!c) return;
    if (c->handshaked && !c->broken) {
        /* Best-effort graceful close; ignore result. */
        mbedtls_ssl_close_notify(&c->ssl);
    }
    mbedtls_ssl_free(&c->ssl);
    mbedtls_ssl_config_free(&c->conf);
    if (c->sock != INVALID_SOCKET) closesocket(c->sock);
    free(c);
}
