#include "net/tls_sock.h"
#include "core/sec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winsock2.h>
#include <wincrypt.h>

#include "net/ca_bundle_data.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/platform_time.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/psa_util.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

/*
 * Win2K-native gmtime_r implementation for mbedTLS.
 * Uses stock msvcrt.dll gmtime() so we never depend on gmtime_s().
 */
struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm_buf) {
    if (!tt || !tm_buf) return NULL;
    struct tm *lt = gmtime(tt);
    if (!lt) return NULL;
    *tm_buf = *lt;
    return tm_buf;
}

/*
 * Win2K-native hardware entropy source for mbedTLS.
 * Uses CryptoAPI (advapi32.dll) which has existed since NT 4.0 / Windows 2000,
 * completely avoiding bcrypt.dll / BCryptGenRandom.
 */
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen) {
    (void)data;
    if (!output || !olen) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *olen = 0;

    HCRYPTPROV prov = 0;
    if (!CryptAcquireContextA(&prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    }

    BOOL ok = CryptGenRandom(prov, (DWORD)len, output);
    CryptReleaseContext(prov, 0);
    if (!ok) {
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    }
    *olen = len;
    return 0;
}

static void fmt_mbedtls_err(int code, char *errbuf, size_t errlen, const char *prefix) {
    if (!errbuf || errlen == 0) return;
    char mb[160];
    mbedtls_strerror(code, mb, sizeof(mb));
    snprintf(errbuf, errlen, "%s: -0x%04x (%s)", prefix, (unsigned)(-code), mb);
}

static int g_wsa_started = 0;

int nt_net_init(void) {
    if (g_wsa_started) return 0;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return -1;
    }
    g_wsa_started = 1;
    return 0;
}

void nt_net_cleanup(void) {
    if (g_wsa_started) {
        WSACleanup();
        g_wsa_started = 0;
    }
}

/* Dynamic getaddrinfo types so ws2_32.dll import table stays Win2K SP4 clean. */
typedef struct NtAddrInfo {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    size_t ai_addrlen;
    char *ai_canonname;
    struct sockaddr *ai_addr;
    struct NtAddrInfo *ai_next;
} NtAddrInfo;

typedef int (WSAAPI *PFN_getaddrinfo)(const char *, const char *,
                                      const NtAddrInfo *, NtAddrInfo **);
typedef void (WSAAPI *PFN_freeaddrinfo)(NtAddrInfo *);

static void apply_socket_timeouts(SOCKET s, uint32_t timeout_ms) {
    DWORD tv = (DWORD)timeout_ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
}

static SOCKET tcp_connect_win2k_safe(const char *host, uint16_t port,
                                     uint32_t timeout_ms,
                                     char *errbuf, size_t errlen) {
    HMODULE ws2 = GetModuleHandleA("ws2_32.dll");
    PFN_getaddrinfo pGetAddrInfo = ws2
        ? (PFN_getaddrinfo)(void *)GetProcAddress(ws2, "getaddrinfo")
        : NULL;
    PFN_freeaddrinfo pFreeAddrInfo = ws2
        ? (PFN_freeaddrinfo)(void *)GetProcAddress(ws2, "freeaddrinfo")
        : NULL;

    if (pGetAddrInfo && pFreeAddrInfo) {
        char port_str[16];
        snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);

        NtAddrInfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        NtAddrInfo *res = NULL;
        int rc = pGetAddrInfo(host, port_str, &hints, &res);
        if (rc != 0 || !res) {
            if (errbuf && errlen) {
                snprintf(errbuf, errlen, "getaddrinfo(%s) failed: %d", host, rc);
            }
            return INVALID_SOCKET;
        }

        SOCKET sock = INVALID_SOCKET;
        for (NtAddrInfo *p = res; p != NULL; p = p->ai_next) {
            sock = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (sock == INVALID_SOCKET) continue;
            apply_socket_timeouts(sock, timeout_ms);
            if (connect(sock, p->ai_addr, (int)p->ai_addrlen) == 0) {
                break;
            }
            closesocket(sock);
            sock = INVALID_SOCKET;
        }
        pFreeAddrInfo(res);
        if (sock == INVALID_SOCKET && errbuf && errlen) {
            snprintf(errbuf, errlen, "TCP connect(%s:%u) failed (WSA %d)",
                     host, (unsigned)port, WSAGetLastError());
        }
        return sock;
    }

    /* Fallback path for stock Windows 2000 SP4 (no getaddrinfo in ws2_32.dll). */
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);

    unsigned long addr = inet_addr(host);
    if (addr != INADDR_NONE) {
        sa.sin_addr.s_addr = addr;
    } else {
        struct hostent *he = gethostbyname(host);
        if (!he || !he->h_addr_list || !he->h_addr_list[0]) {
            if (errbuf && errlen) {
                snprintf(errbuf, errlen, "gethostbyname(%s) failed (WSA %d)",
                         host, WSAGetLastError());
            }
            return INVALID_SOCKET;
        }
        memcpy(&sa.sin_addr, he->h_addr_list[0], (size_t)he->h_length);
    }

    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "socket() failed (WSA %d)", WSAGetLastError());
        }
        return INVALID_SOCKET;
    }
    apply_socket_timeouts(sock, timeout_ms);
    if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "TCP connect(%s:%u) failed (WSA %d)",
                     host, (unsigned)port, WSAGetLastError());
        }
        closesocket(sock);
        return INVALID_SOCKET;
    }
    return sock;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    SOCKET s = *(SOCKET *)ctx;
    int ret = send(s, (const char *)buf, (int)len, 0);
    if (ret < 0) {
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return ret;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    SOCKET s = *(SOCKET *)ctx;
    int ret = recv(s, (char *)buf, (int)len, 0);
    if (ret < 0) {
        int e = WSAGetLastError();
        if (e == WSAETIMEDOUT) return MBEDTLS_ERR_SSL_TIMEOUT;
        if (e == WSAEWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return ret;
}

struct NtTlsConn {
    SOCKET sock;
    uint32_t timeout_ms;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cacert;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context entropy;
};

int nt_tls_probe_local(size_t *cert_count_out, unsigned char sample_out[16],
                       char *errbuf, size_t errlen) {
    if (cert_count_out) *cert_count_out = 0;

    psa_status_t pst = psa_crypto_init();
    if (pst != PSA_SUCCESS) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "psa_crypto_init failed: %d", (int)pst);
        }
        return -1;
    }

    size_t got = 0;
    int rc = mbedtls_hardware_poll(NULL, sample_out, 16, &got);
    if (rc != 0 || got != 16) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "mbedtls_hardware_poll failed (rc=%d, got=%lu)",
                     rc, (unsigned long)got);
        }
        return -1;
    }

    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    rc = mbedtls_x509_crt_parse(&crt, ntcode_ca_bundle, ntcode_ca_bundle_len);
    mbedtls_x509_crt_free(&crt);

    if (rc < 0) {
        fmt_mbedtls_err(rc, errbuf, errlen, "mbedtls_x509_crt_parse");
        return -1;
    }
    /* rc >= 0 is the number of individual certs that failed to parse (usually 0). */
    if ((size_t)rc >= ntcode_ca_cert_count) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "all %lu embedded certs failed to parse",
                     (unsigned long)ntcode_ca_cert_count);
        }
        return -1;
    }

    if (cert_count_out) {
        *cert_count_out = ntcode_ca_cert_count - (size_t)rc;
    }
    return 0;
}

NtTlsConn *nt_tls_connect(const char *host, uint16_t port, uint32_t timeout_ms,
                          int verify_cert, char *errbuf, size_t errlen) {
    if (nt_net_init() != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "WSAStartup failed");
        return NULL;
    }

    psa_status_t pst = psa_crypto_init();
    if (pst != PSA_SUCCESS) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "psa_crypto_init failed: %d", (int)pst);
        return NULL;
    }

    NtTlsConn *c = (NtTlsConn *)calloc(1, sizeof(*c));
    if (!c) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
        return NULL;
    }
    c->sock = INVALID_SOCKET;
    c->timeout_ms = timeout_ms;
    mbedtls_ssl_init(&c->ssl);
    mbedtls_ssl_config_init(&c->conf);
    mbedtls_x509_crt_init(&c->cacert);
    mbedtls_ctr_drbg_init(&c->drbg);
    mbedtls_entropy_init(&c->entropy);

    static const unsigned char pers[] = "ntcode-tls-client";
    int rc = mbedtls_ctr_drbg_seed(&c->drbg, mbedtls_entropy_func, &c->entropy,
                                   pers, sizeof(pers) - 1);
    if (rc != 0) {
        fmt_mbedtls_err(rc, errbuf, errlen, "ctr_drbg_seed");
        goto fail;
    }

    if (verify_cert) {
        rc = mbedtls_x509_crt_parse(&c->cacert, ntcode_ca_bundle, ntcode_ca_bundle_len);
        if (rc < 0 || (size_t)rc >= ntcode_ca_cert_count) {
            if (rc >= 0) {
                if (errbuf && errlen) snprintf(errbuf, errlen, "all embedded root CA certificates failed to parse");
            } else {
                fmt_mbedtls_err(rc, errbuf, errlen, "x509_crt_parse");
            }
            goto fail;
        }
    }

    c->sock = tcp_connect_win2k_safe(host, port, timeout_ms, errbuf, errlen);
    if (c->sock == INVALID_SOCKET) {
        goto fail;
    }

    rc = mbedtls_ssl_config_defaults(&c->conf,
                                     MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        fmt_mbedtls_err(rc, errbuf, errlen, "ssl_config_defaults");
        goto fail;
    }

    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &c->drbg);
    mbedtls_ssl_conf_min_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    if (verify_cert) {
        mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&c->conf, &c->cacert, NULL);
    } else {
        mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_NONE);
    }

    rc = mbedtls_ssl_setup(&c->ssl, &c->conf);
    if (rc != 0) {
        fmt_mbedtls_err(rc, errbuf, errlen, "ssl_setup");
        goto fail;
    }

    rc = mbedtls_ssl_set_hostname(&c->ssl, host);
    if (rc != 0) {
        fmt_mbedtls_err(rc, errbuf, errlen, "ssl_set_hostname");
        goto fail;
    }

    mbedtls_ssl_set_bio(&c->ssl, &c->sock, bio_send, bio_recv, NULL);

    DWORD start = GetTickCount();
    while ((rc = mbedtls_ssl_handshake(&c->ssl)) != 0) {
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
                uint32_t flags = mbedtls_ssl_get_verify_result(&c->ssl);
                char vbuf[256];
                mbedtls_x509_crt_verify_info(vbuf, sizeof(vbuf), "", flags);
                if (errbuf && errlen) {
                    snprintf(errbuf, errlen, "cert verify failed: %s", vbuf);
                }
            } else {
                fmt_mbedtls_err(rc, errbuf, errlen, "ssl_handshake");
            }
            goto fail;
        }
        if (c->timeout_ms > 0 && (DWORD)(GetTickCount() - start) >= c->timeout_ms) {
            if (errbuf && errlen) {
                snprintf(errbuf, errlen, "ssl_handshake: timed out after %u ms",
                         (unsigned)c->timeout_ms);
            }
            goto fail;
        }
    }

    return c;

fail:
    nt_tls_close(c);
    return NULL;
}

int nt_tls_write(NtTlsConn *conn, const void *buf, size_t len) {
    if (!conn) return -1;
    const unsigned char *p = (const unsigned char *)buf;
    size_t sent = 0;
    DWORD start = GetTickCount();
    while (sent < len) {
        int rc = mbedtls_ssl_write(&conn->ssl, p + sent, len - sent);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (conn->timeout_ms > 0 && (DWORD)(GetTickCount() - start) >= conn->timeout_ms) {
                return MBEDTLS_ERR_SSL_TIMEOUT;
            }
            continue;
        }
        if (rc <= 0) return rc;
        sent += (size_t)rc;
    }
    return (int)sent;
}

int nt_tls_read(NtTlsConn *conn, void *buf, size_t len) {
    if (!conn) return -1;
    DWORD start = GetTickCount();
    for (;;) {
        int rc = mbedtls_ssl_read(&conn->ssl, (unsigned char *)buf, len);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (conn->timeout_ms > 0 && (DWORD)(GetTickCount() - start) >= conn->timeout_ms) {
                return MBEDTLS_ERR_SSL_TIMEOUT;
            }
            continue;
        }
        return rc;
    }
}

const char *nt_tls_protocol_version(const NtTlsConn *conn) {
    if (!conn) return "unknown";
    return mbedtls_ssl_get_version(&conn->ssl);
}

const char *nt_tls_ciphersuite(const NtTlsConn *conn) {
    if (!conn) return "unknown";
    return mbedtls_ssl_get_ciphersuite(&conn->ssl);
}

void nt_tls_close(NtTlsConn *conn) {
    if (!conn) return;
    if (conn->sock != INVALID_SOCKET) {
        mbedtls_ssl_close_notify(&conn->ssl);
        closesocket(conn->sock);
        conn->sock = INVALID_SOCKET;
    }
    mbedtls_x509_crt_free(&conn->cacert);
    mbedtls_ssl_free(&conn->ssl);
    mbedtls_ssl_config_free(&conn->conf);
    mbedtls_ctr_drbg_free(&conn->drbg);
    mbedtls_entropy_free(&conn->entropy);
    free(conn);
}

int nt_http_get_probe(const char *host, uint16_t port, const char *path,
                      int *status_out,
                      char *proto_out, size_t proto_len,
                      char *cipher_out, size_t cipher_len,
                      char *errbuf, size_t errlen) {
    NtTlsConn *c = nt_tls_connect(host, port, 10000, 1, errbuf, errlen);
    if (!c) return -1;

    if (proto_out && proto_len) {
        snprintf(proto_out, proto_len, "%s", nt_tls_protocol_version(c));
    }
    if (cipher_out && cipher_len) {
        snprintf(cipher_out, cipher_len, "%s", nt_tls_ciphersuite(c));
    }

    char req[512];
    int req_len = snprintf(req, sizeof(req),
                           "GET %s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "User-Agent: NTcode/1.11.1\r\n"
                           "Connection: close\r\n\r\n",
                           path ? path : "/", host);
    if (req_len <= 0 || req_len >= (int)sizeof(req)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "request too long");
        nt_tls_close(c);
        return -1;
    }

    if (nt_tls_write(c, req, (size_t)req_len) < 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "TLS write failed");
        nt_tls_close(c);
        return -1;
    }

    char resp[512];
    memset(resp, 0, sizeof(resp));
    int n = nt_tls_read(c, resp, sizeof(resp) - 1);
    nt_tls_close(c);

    if (n <= 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "TLS read failed: %d", n);
        return -1;
    }

    int status = 0;
    if (sscanf(resp, "HTTP/%*d.%*d %d", &status) != 1) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid HTTP status line");
        return -1;
    }
    if (status_out) *status_out = status;
    return 0;
}

/* --- URL parser & unified plain-TCP / TLS transport --- */

int nt_url_parse(const char *url, NtUrl *out) {
    if (!url || !out || nt_sec_has_ctl(url, 0)) return -1;
    memset(out, 0, sizeof(*out));

    const char *p = url;
    if (strncmp(p, "https://", 8) == 0) {
        out->is_tls = 1;
        out->port = 443;
        p += 8;
    } else if (strncmp(p, "http://", 7) == 0) {
        out->is_tls = 0;
        out->port = 80;
        p += 7;
    } else {
        return -1;
    }

    if (!*p) return -1;

    const char *slash = strchr(p, '/');
    const char *qmark = strchr(p, '?');
    const char *host_end = slash ? slash : p + strlen(p);
    if (qmark && qmark < host_end) host_end = qmark;

    const char *host_start = p;
    const char *port_sep = NULL;
    if (*host_start == '[') {
        const char *rb = memchr(host_start, ']', (size_t)(host_end - host_start));
        if (!rb) return -1;
        size_t hlen = (size_t)(rb - (host_start + 1));
        if (hlen == 0 || hlen >= sizeof(out->host)) return -1;
        memcpy(out->host, host_start + 1, hlen);
        out->host[hlen] = '\0';
        if (rb + 1 < host_end && rb[1] == ':') port_sep = rb + 1;
    } else {
        const char *colon = memchr(host_start, ':', (size_t)(host_end - host_start));
        size_t hlen = colon ? (size_t)(colon - host_start) : (size_t)(host_end - host_start);
        if (hlen == 0 || hlen >= sizeof(out->host)) return -1;
        memcpy(out->host, host_start, hlen);
        out->host[hlen] = '\0';
        if (colon) port_sep = colon;
    }

    if (port_sep) {
        const char *ps = port_sep + 1;
        if (ps >= host_end) return -1;
        unsigned long pv = 0;
        for (const char *c = ps; c < host_end; ++c) {
            if (*c < '0' || *c > '9') return -1;
            pv = pv * 10ul + (unsigned long)(*c - '0');
            if (pv > 65535ul) return -1;
        }
        if (pv == 0) return -1;
        out->port = (uint16_t)pv;
    }

    if (*host_end == '/') {
        snprintf(out->path, sizeof(out->path), "%s", host_end);
    } else if (*host_end == '?') {
        snprintf(out->path, sizeof(out->path), "/%s", host_end);
    } else {
        strcpy(out->path, "/");
    }
    return 0;
}

struct NtConn {
    int is_tls;
    SOCKET sock;
    NtTlsConn *tls;
    uint32_t timeout_ms;
};

NtConn *nt_conn_open(const NtUrl *url, uint32_t timeout_ms, int verify_cert,
                     char *errbuf, size_t errlen) {
    if (!url || !url->host[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "empty URL host");
        return NULL;
    }
    if (nt_net_init() != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "WSAStartup failed");
        return NULL;
    }

    NtConn *c = (NtConn *)calloc(1, sizeof(*c));
    if (!c) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
        return NULL;
    }
    c->is_tls = url->is_tls;
    c->sock = INVALID_SOCKET;
    c->timeout_ms = timeout_ms;

    if (url->is_tls) {
        c->tls = nt_tls_connect(url->host, url->port, timeout_ms, verify_cert, errbuf, errlen);
        if (!c->tls) {
            free(c);
            return NULL;
        }
    } else {
        c->sock = tcp_connect_win2k_safe(url->host, url->port, timeout_ms, errbuf, errlen);
        if (c->sock == INVALID_SOCKET) {
            free(c);
            return NULL;
        }
    }
    return c;
}

int nt_conn_write(NtConn *conn, const void *buf, size_t len) {
    if (!conn) return -1;
    if (conn->is_tls) return nt_tls_write(conn->tls, buf, len);
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        int n = send(conn->sock, p + sent, (int)(len - sent), 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return (int)sent;
}

int nt_conn_read(NtConn *conn, void *buf, size_t len) {
    if (!conn) return -1;
    if (conn->is_tls) return nt_tls_read(conn->tls, buf, len);
    int n = recv(conn->sock, (char *)buf, (int)len, 0);
    if (n < 0) {
        if (WSAGetLastError() == WSAETIMEDOUT) return MBEDTLS_ERR_SSL_TIMEOUT;
        return -1;
    }
    return n;
}

void nt_conn_tls_info(const NtConn *conn,
                      char *proto_out, size_t proto_len,
                      char *cipher_out, size_t cipher_len) {
    if (proto_out && proto_len) {
        snprintf(proto_out, proto_len, "%s",
                 (conn && conn->is_tls && conn->tls) ? nt_tls_protocol_version(conn->tls) : "plain");
    }
    if (cipher_out && cipher_len) {
        snprintf(cipher_out, cipher_len, "%s",
                 (conn && conn->is_tls && conn->tls) ? nt_tls_ciphersuite(conn->tls) : "none");
    }
}

void nt_conn_close(NtConn *conn) {
    if (!conn) return;
    if (conn->is_tls) {
        nt_tls_close(conn->tls);
        conn->tls = NULL;
    } else if (conn->sock != INVALID_SOCKET) {
        closesocket(conn->sock);
        conn->sock = INVALID_SOCKET;
    }
    free(conn);
}
