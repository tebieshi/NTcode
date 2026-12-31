#ifndef NTCODE_HTTP_SSE_H
#define NTCODE_HTTP_SSE_H

#include <stddef.h>
#include <stdint.h>

#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Called for each complete SSE event payload ("data: ..."). Return non-zero to abort. */
typedef int (*NtSseDataCb)(const char *data, size_t len, void *ctx);

/* Called once final (non-1xx) HTTP response headers are parsed. Return non-zero to abort. */
typedef int (*NtHttpHeadersCb)(int status_code, const char *headers_raw,
                               const char *content_type,
                               int has_content_length, uint64_t content_length,
                               void *ctx);

/* Called for decoded response body chunks when streaming. Return non-zero to abort. */
typedef int (*NtHttpBodyCb)(const char *data, size_t len, void *ctx);

/* Incremental HTTP/1.1 response parser (pure C, zero Win32 deps). */
typedef struct NtHttpParser {
    int state;              /* 0=headers, 1=body, 2=chunk_size, 3=chunk_data, 4=chunk_crlf, 5=chunk_trailers, 6=done, -1=err */
    int status_code;
    int is_chunked;
    int has_content_length;
    int no_body;
    uint64_t content_length;
    uint64_t body_received;
    size_t chunk_remaining;
    int sse_mode;
    int sse_done;
    int aborted;
    int headers_notified;
    int body_truncated;

    NtStrBuf line_buf;      /* header / chunk-size / trailer scratch */
    NtStrBuf sse_line_buf;  /* dedicated SSE line buffer (survives chunk boundaries) */
    NtStrBuf headers_raw;   /* optional raw header lines */
    NtStrBuf body;          /* decoded body (raw mode, or error body on non-2xx) */
    NtStrBuf sse_event;     /* accumulated multi-line SSE data: buffer */
    char sse_event_type[64]; /* last SSE "event:" field (cleared after dispatch) */
    char content_type[128];
    char err[160];

    NtSseDataCb on_sse;
    void *sse_ctx;
    NtHttpHeadersCb on_headers;
    void *headers_ctx;
    NtHttpBodyCb on_body;
    void *body_ctx;
    size_t max_body_bytes;
} NtHttpParser;

void nt_http_parser_init(NtHttpParser *p, int sse_mode, NtSseDataCb on_sse, void *sse_ctx);
void nt_http_parser_free(NtHttpParser *p);

/* Feed raw bytes from socket/TLS. Returns 0=ok, 1=done, -1=error/abort. */
int nt_http_parser_feed(NtHttpParser *p, const char *data, size_t len);
/* Signal EOF on transport. Flushes trailing SSE event if present. Returns 0=ok, -1=error. */
int nt_http_parser_finish(NtHttpParser *p);

/* Extract a response header value (case-insensitive) from raw header lines. Returns 0 if found, -1 otherwise. */
int nt_http_extract_header(const char *headers_raw, const char *name, char *val_out, size_t val_cap);
/* Resolve an HTTP Location redirect target against base_url (http/https only, strips #fragment). Returns 0 on success. */
int nt_http_resolve_redirect_url(const char *base_url, const char *location, char *out, size_t out_cap);
/* Return 1 if url_a and url_b share scheme, host (case-insensitive), and effective port; 0 otherwise. */
int nt_http_same_origin(const char *url_a, const char *url_b);

#ifdef _WIN32
typedef struct NtHttpHeader {
    const char *name;
    const char *value;
} NtHttpHeader;

typedef struct NtHttpResponse {
    int status_code;
    int body_truncated;
    char content_type[128];
    char tls_proto[64];
    char tls_cipher[128];
    NtStrBuf headers;
    NtStrBuf body;
} NtHttpResponse;

typedef struct NtHttpStreamMeta {
    int status_code;
    int has_content_length;
    uint64_t content_length;
    uint64_t body_bytes;
    char content_type[128];
    char tls_proto[64];
    char tls_cipher[128];
    NtStrBuf headers;
} NtHttpStreamMeta;

void nt_http_response_init(NtHttpResponse *r);
void nt_http_response_free(NtHttpResponse *r);
void nt_http_stream_meta_init(NtHttpStreamMeta *m);
void nt_http_stream_meta_free(NtHttpStreamMeta *m);

/* General HTTP/1.1 request (http:// or https://). */
int nt_http_request(const char *method, const char *url,
                    const NtHttpHeader *headers, size_t header_count,
                    const char *body, size_t body_len,
                    uint32_t timeout_ms, int verify_tls,
                    NtHttpResponse *resp_out,
                    char *errbuf, size_t errlen);

/* Streaming HTTP/1.1 request (http:// or https://) with zero RAM body cap. */
int nt_http_request_stream(const char *method, const char *url,
                           const NtHttpHeader *headers, size_t header_count,
                           const char *body, size_t body_len,
                           uint32_t timeout_ms, int verify_tls,
                           NtHttpHeadersCb on_headers, void *headers_ctx,
                           NtHttpBodyCb on_body, void *body_ctx,
                           NtHttpStreamMeta *meta_out,
                           char *errbuf, size_t errlen);

/* Streaming HTTP/1.1 POST expecting text/event-stream (handles chunked & non-2xx error body). */
int nt_http_post_sse(const char *url,
                     const NtHttpHeader *headers, size_t header_count,
                     const char *body, size_t body_len,
                     uint32_t timeout_ms, int verify_tls,
                     NtSseDataCb on_sse, void *sse_ctx,
                     int *status_out, NtStrBuf *err_body_out,
                     char *errbuf, size_t errlen);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_HTTP_SSE_H */
