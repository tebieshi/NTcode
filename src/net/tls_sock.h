#ifndef NTCODE_TLS_SOCK_H
#define NTCODE_TLS_SOCK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtTlsConn NtTlsConn;
typedef struct NtConn NtConn;

typedef struct NtUrl {
    int is_tls;
    char host[256];
    uint16_t port;
    char path[1024];
} NtUrl;

/* Parse http:// or https:// URL into host, port, and path. Returns 0 on success. */
int nt_url_parse(const char *url, NtUrl *out);

/* Initialize/cleanup Winsock2 (safe to call once at startup/exit). */
int nt_net_init(void);
void nt_net_cleanup(void);

/* Unified http:// (plain TCP) and https:// (mbedTLS 1.2/1.3) transport. */
NtConn *nt_conn_open(const NtUrl *url, uint32_t timeout_ms, int verify_cert,
                     char *errbuf, size_t errlen);
int nt_conn_write(NtConn *conn, const void *buf, size_t len);
int nt_conn_read(NtConn *conn, void *buf, size_t len);
void nt_conn_tls_info(const NtConn *conn,
                      char *proto_out, size_t proto_len,
                      char *cipher_out, size_t cipher_len);
void nt_conn_close(NtConn *conn);

/* Load embedded Mozilla/system root CA bundle and verify CSPRNG readiness. */
int nt_tls_probe_local(size_t *cert_count_out, unsigned char sample_out[16],
                       char *errbuf, size_t errlen);

/* Open a TLS 1.2/1.3 client connection over Winsock2. */
NtTlsConn *nt_tls_connect(const char *host, uint16_t port, uint32_t timeout_ms,
                          int verify_cert, char *errbuf, size_t errlen);

int nt_tls_write(NtTlsConn *conn, const void *buf, size_t len);
int nt_tls_read(NtTlsConn *conn, void *buf, size_t len);
const char *nt_tls_protocol_version(const NtTlsConn *conn);
const char *nt_tls_ciphersuite(const NtTlsConn *conn);
void nt_tls_close(NtTlsConn *conn);

/* Perform a minimal HTTPS GET / and report HTTP status, TLS version, and cipher. */
int nt_http_get_probe(const char *host, uint16_t port, const char *path,
                      int *status_out,
                      char *proto_out, size_t proto_len,
                      char *cipher_out, size_t cipher_len,
                      char *errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_TLS_SOCK_H */
