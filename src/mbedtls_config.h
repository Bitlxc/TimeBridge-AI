/* mbedtls_config.h - trimmed mbedTLS configuration for Win9x.
 *
 * Goals:
 *  - TLS 1.2 client ONLY (what DeepSeek/OpenAI/etc. require; TLS 1.3 is
 *    optional and heavier, left off to keep the binary small and fast on
 *    old CPUs, but can be enabled if a provider mandates it).
 *  - Cipher suites modern servers actually negotiate: ECDHE key exchange
 *    with RSA/ECDSA auth and AES-GCM. Without these the handshake fails,
 *    which is the whole reason we ship our own TLS instead of SChannel.
 *  - No filesystem/threading features we don't use; we DO need
 *    x509_crt_parse_file to load the updatable cacert.pem bundle.
 *  - Self-contained PRNG (CTR_DRBG + entropy) since Win9x lacks a modern
 *    OS RNG.
 *
 * Point the build at this file via:
 *   -DMBEDTLS_CONFIG_FILE="<mbedtls_config.h>"
 */
#ifndef MBEDTLS_CONFIG_WIN9X_H
#define MBEDTLS_CONFIG_WIN9X_H

/* ---- platform ---- */
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PLATFORM_MEMORY            /* use our malloc/free */
#define MBEDTLS_HAVE_ASM                   /* allow inline asm where useful */
/* Win9x is little-endian x86; no special endianness defines needed. */

/* ---- RNG / entropy (no OS RNG on Win9x) ---- */
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_CTR_DRBG_C
/* mbedtls' default entropy sources include a timing-based fallback;
 * combined with our pid+tick personalization in net.c this is adequate
 * for a TLS client whose security rests on verifying the server cert. */
#define MBEDTLS_NO_PLATFORM_ENTROPY        /* don't expect /dev/urandom etc. */

/* ---- big numbers / public key ---- */
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_OID_C
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_RSA_C
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_PKCS1_V21

/* ---- elliptic curve (ECDHE is mandatory for modern servers) ---- */
#define MBEDTLS_ECP_C
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED

/* ---- symmetric crypto ---- */
#define MBEDTLS_AES_C
#define MBEDTLS_GCM_C
#define MBEDTLS_CCM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CIPHER_MODE_CBC            /* fallback for older endpoints */

/* ---- hashes ---- */
#define MBEDTLS_MD_C
#define MBEDTLS_MD5_C                      /* needed by some cert chains */
#define MBEDTLS_SHA1_C                     /* legacy cert support */
#define MBEDTLS_SHA224_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA384_C
#define MBEDTLS_SHA512_C

/* ---- X.509 (verify server certs against cacert.pem) ---- */
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_PEM_PARSE_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_FS_IO                      /* x509_crt_parse_file */

/* ---- TLS core ---- */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_SERVER_NAME_INDICATION /* SNI: required by virtual hosts */
#define MBEDTLS_SSL_ENCRYPT_THEN_MAC
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE
#define MBEDTLS_SSL_MAX_FRAGMENT_LENGTH

/* Key exchanges we want offered, in rough server-preference order. */
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_RSA_ENABLED   /* last-resort compatibility */

/* ---- error strings (so the UI can show real diagnostics) ---- */
#define MBEDTLS_ERROR_C
#define MBEDTLS_VERSION_C

/* ---- memory footprint tuning for old machines ----
 * Cap the incoming record buffer; chat payloads are modest. Keeps RAM
 * use low on 32-64MB machines. 16KB is the TLS max record anyway. */
#define MBEDTLS_SSL_IN_CONTENT_LEN   16384
#define MBEDTLS_SSL_OUT_CONTENT_LEN  16384


#endif /* MBEDTLS_CONFIG_WIN9X_H */

/* ---- Explicitly disable features we don't need (mbedTLS 3.x enables many by default) ---- */
#undef MBEDTLS_DEBUG_C
#undef MBEDTLS_DES_C
#undef MBEDTLS_CHACHA20_C
#undef MBEDTLS_CHACHAPOLY_C
#undef MBEDTLS_NIST_KW_C
#undef MBEDTLS_DHM_C
#undef MBEDTLS_PADLOCK_C
