#ifndef NTCODE_TLS_PROXY_H
#define NTCODE_TLS_PROXY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NT_PROXY_DEFAULT_PORT 8088u
#define NT_PROXY_MAX_HEADERS  64u

typedef struct NtProxyHeader {
    const char *name;
    size_t name_len;
    const char *value;
    size_t value_len;
} NtProxyHeader;

typedef struct NtProxyReq {
    char method[16];
    char target_url[1536];
    int is_status_req;    /* 1=GET /, 2=GET /_ntcode/status */
    int is_browser;
    int is_msie;
    int is_connect;
    int is_options_local;
    NtProxyHeader headers[NT_PROXY_MAX_HEADERS];
    size_t header_count;
    const char *body;
    size_t body_len;
    size_t content_length;
    int has_content_length;
} NtProxyReq;

/* Portable request parser helpers (unit-tested on host & Win32). */
int nt_proxy_is_hop_by_hop(const char *name, size_t len);
int nt_proxy_find_header_end(const char *buf, size_t len,
                             size_t *hdr_end_out, size_t *content_len_out,
                             int *has_cl_out);
/* Returns 0=ok, 1=incomplete headers, -1=invalid request/loop blocked. */
int nt_proxy_parse_request(const char *raw, size_t raw_len, uint16_t listen_port,
                           NtProxyReq *out, char *errbuf, size_t errlen);

/* Win32 loopback HTTP->TLS 1.3 proxy server (127.0.0.1:<port>, zero cert-store touch). */
typedef struct NtTlsProxy NtTlsProxy;

NtTlsProxy *nt_tls_proxy_start(uint16_t port, uint32_t timeout_ms, int verify_tls,
                               char *errbuf, size_t errlen);
void        nt_tls_proxy_stop(NtTlsProxy *p);
int         nt_tls_proxy_is_running(const NtTlsProxy *p);
uint16_t    nt_tls_proxy_port(const NtTlsProxy *p);
void        nt_tls_proxy_set_options(NtTlsProxy *p, uint32_t timeout_ms, int verify_tls);
void        nt_tls_proxy_stats(const NtTlsProxy *p, unsigned long *reqs_out,
                               unsigned long *errs_out);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_TLS_PROXY_H */
