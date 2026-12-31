#include "net/tls_proxy.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/sec.h"
#include "core/strbuf.h"

#ifdef _WIN32
#include <windows.h>
#include <winsock2.h>
#include "net/http_sse.h"
#include "net/tls_sock.h"
#endif

/* --- Portable HTTP proxy request parsing --- */

static int hdr_eq_ci(const char *a, size_t alen, const char *b) {
    size_t blen = strlen(b);
    if (alen != blen) return 0;
    return nt_strnicmp(a, b, alen) == 0;
}

static int slice_contains_ci(const char *hay, size_t hlen, const char *needle) {
    size_t nlen = strlen(needle);
    if (!hay || nlen == 0 || hlen < nlen) return 0;
    for (size_t i = 0; i + nlen <= hlen; ++i) {
        if (nt_strnicmp(hay + i, needle, nlen) == 0) return 1;
    }
    return 0;
}

int nt_proxy_is_hop_by_hop(const char *name, size_t len) {
    if (!name || len == 0) return 1;
    static const char *const SKIP[] = {
        "Connection", "Keep-Alive", "Proxy-Connection", "Proxy-Authorization",
        "TE", "Trailers", "Transfer-Encoding", "Upgrade",
        "Host", "Content-Length", "X-NTcode-Target", "Accept-Encoding",
        NULL
    };
    for (int i = 0; SKIP[i]; ++i) {
        if (hdr_eq_ci(name, len, SKIP[i])) return 1;
    }
    return 0;
}

static int parse_url_host_port(const char *url, char *host_out, size_t host_sz,
                               uint16_t *port_out, int *has_path_out) {
    if (!url || !host_out || !port_out) return -1;
    const char *p = NULL;
    uint16_t def_port = 80;
    if (nt_strnicmp(url, "https://", 8) == 0) {
        p = url + 8;
        def_port = 443;
    } else if (nt_strnicmp(url, "http://", 7) == 0) {
        p = url + 7;
        def_port = 80;
    } else {
        return -1;
    }
    if (!*p) return -1;

    const char *path_start = strpbrk(p, "/?#");
    size_t auth_len = path_start ? (size_t)(path_start - p) : strlen(p);
    if (auth_len == 0) return -1;

    if (has_path_out) {
        if (!path_start || (path_start[0] == '/' && path_start[1] == '\0')) {
            *has_path_out = 0;
        } else {
            *has_path_out = 1;
        }
    }

    const char *colon = NULL;
    if (p[0] == '[') {
        const char *rb = memchr(p, ']', auth_len);
        if (!rb) return -1;
        size_t hl = (size_t)(rb - (p + 1));
        if (hl == 0 || hl >= host_sz) return -1;
        memcpy(host_out, p + 1, hl);
        host_out[hl] = '\0';
        if ((size_t)(rb + 1 - p) < auth_len && rb[1] == ':') {
            colon = rb + 1;
        }
    } else {
        colon = memchr(p, ':', auth_len);
        size_t hl = colon ? (size_t)(colon - p) : auth_len;
        if (hl == 0 || hl >= host_sz) return -1;
        memcpy(host_out, p, hl);
        host_out[hl] = '\0';
    }

    uint16_t port = def_port;
    if (colon) {
        const char *ps = colon + 1;
        const char *pe = p + auth_len;
        if (ps >= pe || !isdigit((unsigned char)*ps)) return -1;
        unsigned long pv = 0;
        for (const char *q = ps; q < pe; ++q) {
            if (!isdigit((unsigned char)*q)) return -1;
            pv = pv * 10ul + (unsigned long)(*q - '0');
            if (pv > 65535ul) return -1;
        }
        if (pv == 0) return -1;
        port = (uint16_t)pv;
    }

    *port_out = port;
    return 0;
}

static int is_blocked_proxy_host_literal(const char *host) {
    if (!host || !host[0]) return 1;
    char low[256];
    size_t i = 0;
    for (; host[i] && i + 1 < sizeof(low); ++i) {
        low[i] = (char)tolower((unsigned char)host[i]);
    }
    low[i] = '\0';
    while (i > 0 && low[i - 1] == '.') low[--i] = '\0';
    if (strcmp(low, "localhost") == 0 ||
        (i >= 10 && strcmp(low + i - 10, ".localhost") == 0) ||
        strcmp(low, "0.0.0.0") == 0 ||
        strncmp(low, "127.", 4) == 0 ||
        strncmp(low, "169.254.", 8) == 0 ||
        strncmp(low, "0.", 2) == 0 ||
        strcmp(low, "::1") == 0 ||
        strcmp(low, "::") == 0 ||
        strncmp(low, "::ffff:", 7) == 0) {
        return 1;
    }
    /* Block obfuscated purely numeric/hex/octal IPv4 literals (e.g. 2130706433, 0x7f000001). */
    if (strncmp(low, "0x", 2) == 0) return 1;
    int all_digits_or_dot = 1;
    int dots = 0;
    for (size_t k = 0; k < i; ++k) {
        if (low[k] == '.') ++dots;
        else if (!isdigit((unsigned char)low[k])) { all_digits_or_dot = 0; break; }
    }
    if (all_digits_or_dot && dots < 3) return 1;
    return 0;
}

int nt_proxy_find_header_end(const char *buf, size_t len,
                             size_t *hdr_end_out, size_t *content_len_out,
                             int *has_cl_out) {
    if (hdr_end_out) *hdr_end_out = 0;
    if (content_len_out) *content_len_out = 0;
    if (has_cl_out) *has_cl_out = 0;
    if (!buf || len < 4) return 0;

    size_t hdr_end = 0;
    for (size_t i = 0; i + 3 < len; ++i) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            hdr_end = i + 4;
            break;
        }
    }
    if (hdr_end == 0) return 0;
    if (hdr_end_out) *hdr_end_out = hdr_end;

    /* Scan header lines strictly for Content-Length & Transfer-Encoding. */
    size_t pos = 0;
    int seen_cl = 0;
    size_t cl_saved = 0;
    while (pos < hdr_end) {
        const char *nl = memchr(buf + pos, '\n', hdr_end - pos);
        if (!nl) break;
        size_t line_len = (size_t)(nl - (buf + pos));
        if (line_len > 0 && buf[pos + line_len - 1] == '\r') line_len--;
        if (line_len == 0) break;
        const char *colon = memchr(buf + pos, ':', line_len);
        if (colon) {
            size_t klen = (size_t)(colon - (buf + pos));
            const char *v = colon + 1;
            const char *ve = buf + pos + line_len;
            while (v < ve && (*v == ' ' || *v == '\t')) v++;
            while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            if (hdr_eq_ci(buf + pos, klen, "Transfer-Encoding")) {
                if (slice_contains_ci(v, (size_t)(ve - v), "chunked")) {
                    return -3; /* Chunked request bodies unsupported (501) */
                }
            } else if (hdr_eq_ci(buf + pos, klen, "Content-Length")) {
                if (v >= ve) return -2;
                unsigned long cl = 0;
                for (const char *q = v; q < ve; ++q) {
                    if (!isdigit((unsigned char)*q)) return -2;
                    unsigned long digit = (unsigned long)(*q - '0');
                    if (cl > (16ul * 1024ul * 1024ul - digit) / 10ul) return -2;
                    cl = cl * 10ul + digit;
                }
                if (seen_cl && cl != cl_saved) return -2; /* Conflicting duplicate CL */
                seen_cl = 1;
                cl_saved = (size_t)cl;
            }
        }
        pos = (size_t)(nl - buf) + 1;
    }
    if (content_len_out) *content_len_out = cl_saved;
    if (has_cl_out) *has_cl_out = seen_cl;
    return 1;
}

static void trim_ws(const char **ptr, size_t *len) {
    const char *p = *ptr;
    size_t l = *len;
    while (l > 0 && (*p == ' ' || *p == '\t')) { p++; l--; }
    while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\t' || p[l - 1] == '\r')) l--;
    *ptr = p;
    *len = l;
}

int nt_proxy_parse_request(const char *raw, size_t raw_len, uint16_t listen_port,
                           NtProxyReq *out, char *errbuf, size_t errlen) {
    if (!raw || !out) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid arguments");
        return -1;
    }
    memset(out, 0, sizeof(*out));

    size_t hdr_end = 0, cl_val = 0;
    int has_cl = 0;
    int frc = nt_proxy_find_header_end(raw, raw_len, &hdr_end, &cl_val, &has_cl);
    if (frc == 0) {
        return 1; /* headers incomplete */
    }
    if (frc < 0) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, frc == -3 ? "chunked request encoding unsupported" : "invalid Content-Length header");
        }
        return -1;
    }
    out->has_content_length = has_cl;
    out->content_length = cl_val;
    if (raw_len > hdr_end) {
        out->body = raw + hdr_end;
        out->body_len = raw_len - hdr_end;
    }

    /* Parse request line */
    const char *rl_end = memchr(raw, '\n', hdr_end);
    if (!rl_end) return -1;
    size_t rl_len = (size_t)(rl_end - raw);
    if (rl_len > 0 && raw[rl_len - 1] == '\r') rl_len--;

    const char *sp1 = memchr(raw, ' ', rl_len);
    if (!sp1 || sp1 == raw) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "malformed HTTP request line");
        return -1;
    }
    size_t mlen = (size_t)(sp1 - raw);
    if (mlen == 0 || mlen >= sizeof(out->method)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid HTTP method");
        return -1;
    }
    memcpy(out->method, raw, mlen);
    out->method[mlen] = '\0';
    if (!nt_sec_valid_method(out->method)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid HTTP method characters");
        return -1;
    }

    const char *tstart = sp1 + 1;
    size_t rem = rl_len - (size_t)(tstart - raw);
    const char *sp2 = memchr(tstart, ' ', rem);
    size_t tlen = sp2 ? (size_t)(sp2 - tstart) : rem;
    if (tlen == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing request target");
        return -1;
    }

    char raw_target[1536];
    if (tlen >= sizeof(raw_target)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "request target too long");
        return -1;
    }
    memcpy(raw_target, tstart, tlen);
    raw_target[tlen] = '\0';
    if (nt_sec_has_ctl(raw_target, 0)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "control characters in request target");
        return -1;
    }

    if (nt_stricmp(out->method, "CONNECT") == 0) {
        out->is_connect = 1;
        snprintf(out->target_url, sizeof(out->target_url), "%s", raw_target);
        return 0;
    }

    /* Parse headers */
    const char *x_target = NULL;
    size_t x_target_len = 0;

    size_t pos = (size_t)(rl_end - raw) + 1;
    while (pos < hdr_end) {
        const char *nl = memchr(raw + pos, '\n', hdr_end - pos);
        if (!nl) break;
        size_t ll = (size_t)(nl - (raw + pos));
        if (ll > 0 && raw[pos + ll - 1] == '\r') ll--;
        if (ll == 0) break;

        const char *colon = memchr(raw + pos, ':', ll);
        if (colon && colon > raw + pos) {
            const char *kn = raw + pos;
            size_t klen = (size_t)(colon - kn);
            const char *kv = colon + 1;
            size_t vlen = ll - klen - 1;
            trim_ws(&kn, &klen);
            trim_ws(&kv, &vlen);
            /* Reject CRLF / control chars in forwarded header names and values. */
            if (klen > 0 && klen < 128) {
                char kchk[128];
                memcpy(kchk, kn, klen);
                kchk[klen] = '\0';
                if (!nt_sec_valid_header_name(kchk)) {
                    if (errbuf && errlen) snprintf(errbuf, errlen, "invalid HTTP header name");
                    return -1;
                }
            } else {
                if (errbuf && errlen) snprintf(errbuf, errlen, "invalid HTTP header name length");
                return -1;
            }
            for (size_t vi = 0; vi < vlen; ++vi) {
                unsigned char ch = (unsigned char)kv[vi];
                if (ch == '\r' || ch == '\n' || ch == 0x7Fu || (ch < 0x20u && ch != '\t')) {
                    if (errbuf && errlen) snprintf(errbuf, errlen, "control character in HTTP header value");
                    return -1;
                }
            }

            if (hdr_eq_ci(kn, klen, "Accept") && slice_contains_ci(kv, vlen, "text/html")) {
                out->is_browser = 1;
            } else if (hdr_eq_ci(kn, klen, "User-Agent")) {
                if (slice_contains_ci(kv, vlen, "MSIE")) {
                    out->is_msie = 1;
                    out->is_browser = 1;
                } else if (slice_contains_ci(kv, vlen, "Mozilla/")) {
                    out->is_browser = 1;
                }
            }

            if (hdr_eq_ci(kn, klen, "X-NTcode-Target")) {
                x_target = kv;
                x_target_len = vlen;
            } else if (!nt_proxy_is_hop_by_hop(kn, klen)) {
                if (out->header_count < NT_PROXY_MAX_HEADERS) {
                    out->headers[out->header_count].name = kn;
                    out->headers[out->header_count].name_len = klen;
                    out->headers[out->header_count].value = kv;
                    out->headers[out->header_count].value_len = vlen;
                    out->header_count++;
                }
            }
        }
        pos = (size_t)(nl - raw) + 1;
    }

    /* Resolve target_url in priority order (HTTPS-only upstream). */
    if (nt_strnicmp(raw_target, "/https://", 9) == 0) {
        size_t need = strlen(raw_target + 1);
        if (need >= sizeof(out->target_url)) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "target URL too long");
            return -1;
        }
        memcpy(out->target_url, raw_target + 1, need + 1);
    } else if (nt_strnicmp(raw_target, "/http://", 8) == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "plain http:// proxy targets are disabled (use https://)");
        return -1;
    } else if (x_target && x_target_len > 0) {
        char xt[1536];
        if (x_target_len >= sizeof(xt)) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "X-NTcode-Target URL too long");
            return -1;
        }
        memcpy(xt, x_target, x_target_len);
        xt[x_target_len] = '\0';
        if (nt_strnicmp(xt, "https://", 8) != 0) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "X-NTcode-Target must use https://");
            return -1;
        }

        char thost[256];
        uint16_t tport = 0;
        int has_path = 0;
        if (parse_url_host_port(xt, thost, sizeof(thost), &tport, &has_path) != 0) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "invalid X-NTcode-Target URL");
            return -1;
        }
        if (!has_path && raw_target[0] == '/' && strcmp(raw_target, "/") != 0) {
            size_t xl = strlen(xt);
            if (xl > 0 && xt[xl - 1] == '/') xt[xl - 1] = '\0';
            int w = snprintf(out->target_url, sizeof(out->target_url), "%s%s", xt, raw_target);
            if (w <= 0 || (size_t)w >= sizeof(out->target_url)) {
                if (errbuf && errlen) snprintf(errbuf, errlen, "target URL too long");
                return -1;
            }
        } else {
            size_t need = strlen(xt);
            if (need >= sizeof(out->target_url)) {
                if (errbuf && errlen) snprintf(errbuf, errlen, "target URL too long");
                return -1;
            }
            memcpy(out->target_url, xt, need + 1);
        }
    } else if (nt_strnicmp(raw_target, "https://", 8) == 0) {
        size_t need = strlen(raw_target);
        if (need >= sizeof(out->target_url)) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "target URL too long");
            return -1;
        }
        memcpy(out->target_url, raw_target, need + 1);
    } else if (nt_strnicmp(raw_target, "http://", 7) == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "plain http:// proxy targets are disabled (use https://)");
        return -1;
    } else if (strcmp(raw_target, "/") == 0 || strcmp(raw_target, "/_ntcode/status") == 0) {
        if (nt_stricmp(out->method, "OPTIONS") == 0) {
            out->is_options_local = 1;
        } else {
            out->is_status_req = (strcmp(raw_target, "/") == 0) ? 1 : 2;
        }
        return 0;
    } else {
        if (nt_stricmp(out->method, "OPTIONS") == 0) {
            out->is_options_local = 1;
            return 0;
        }
        if (errbuf && errlen) {
            snprintf(errbuf, errlen,
                     "use /https://example.com/path or X-NTcode-Target: https://example.com/path");
        }
        return -1;
    }

    /* SSRF / self-loop guard: block loopback, unspecified, link-local, and obfuscated IPs. */
    char host[256];
    uint16_t port = 0;
    if (parse_url_host_port(out->target_url, host, sizeof(host), &port, NULL) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid target URL (expected https://)");
        return -1;
    }
    (void)listen_port;
    if (is_blocked_proxy_host_literal(host)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "refusing to proxy to loopback/link-local host");
        return -1;
    }

    return 0;
}

/* --- Win32 Loopback HTTP->TLS 1.3 Proxy Server --- */

#ifdef _WIN32

#define PROXY_MAX_HEADER_BYTES (64u * 1024u)
#define PROXY_MAX_BODY_BYTES   (4u * 1024u * 1024u)
#define PROXY_MAX_WORKERS      8L
#define PROXY_SOCK_TIMEOUT_MS  15000

struct NtTlsProxy {
    CRITICAL_SECTION cs;
    SOCKET listen_sock;
    HANDLE h_thread;
    volatile LONG stop_flag;
    volatile LONG active_workers;
    volatile LONG refcount;
    uint16_t port;
    uint32_t timeout_ms;
    int verify_tls;
    unsigned long req_count;
    unsigned long err_count;
};

typedef struct ProxyWorkerArg {
    NtTlsProxy *proxy;
    SOCKET client;
} ProxyWorkerArg;

static const char *http_reason_phrase(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 202: return "Accepted";
        case 204: return "No Content";
        case 206: return "Partial Content";
        case 301: return "Moved Permanently";
        case 302: return "Found";
        case 304: return "Not Modified";
        case 307: return "Temporary Redirect";
        case 308: return "Permanent Redirect";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        default:  return "Status";
    }
}

static int send_all(SOCKET s, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int chunk = (int)((len - sent > 32768u) ? 32768u : (len - sent));
        int n = send(s, buf + sent, chunk, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static void send_simple_response(SOCKET s, int code, const char *content_type,
                                 const char *body, size_t body_len) {
    NtStrBuf hdr;
    nt_sb_init(&hdr);
    nt_sb_appendf(&hdr,
                  "HTTP/1.1 %d %s\r\n"
                  "Content-Type: %s\r\n"
                  "Content-Length: %lu\r\n"
                  "X-Content-Type-Options: nosniff\r\n"
                  "Connection: close\r\n\r\n",
                  code, http_reason_phrase(code),
                  content_type ? content_type : "text/plain",
                  (unsigned long)body_len);
    send_all(s, hdr.data ? hdr.data : "", hdr.len);
    nt_sb_free(&hdr);
    if (body && body_len > 0) send_all(s, body, body_len);
}

static void send_json_error(SOCKET s, int code, const char *msg) {
    NtStrBuf body;
    nt_sb_init(&body);
    nt_sb_append_str(&body, "{\"ok\":false,\"error\":\"");
    for (const char *p = msg ? msg : "error"; *p; ++p) {
        if (*p == '"' || *p == '\\') { nt_sb_append_char(&body, '\\'); nt_sb_append_char(&body, *p); }
        else if ((unsigned char)*p < 0x20) nt_sb_append_char(&body, ' ');
        else nt_sb_append_char(&body, *p);
    }
    nt_sb_append_str(&body, "\"}");
    send_simple_response(s, code, "application/json", body.data, body.len);
    nt_sb_free(&body);
}

static int is_upstream_skip_header(const char *name, size_t len);

typedef struct ProxyStreamCtx {
    SOCKET client;
    int is_head;
    int headers_sent;
    const NtHttpStreamMeta *meta;
} ProxyStreamCtx;

static int proxy_on_headers(int status_code, const char *headers_raw,
                            const char *content_type,
                            int has_content_length, uint64_t content_length,
                            void *ctx) {
    (void)content_type;
    ProxyStreamCtx *sc = (ProxyStreamCtx *)ctx;
    if (!sc) return -1;

    NtStrBuf out_hdr;
    nt_sb_init(&out_hdr);
    nt_sb_appendf(&out_hdr, "HTTP/1.1 %d %s\r\n",
                  status_code, http_reason_phrase(status_code));

    int is_chunked = 0;
    if (headers_raw && headers_raw[0]) {
        const char *hp = headers_raw;
        const char *he = hp + strlen(headers_raw);
        while (hp < he) {
            const char *nl = memchr(hp, '\n', (size_t)(he - hp));
            size_t ll = nl ? (size_t)(nl - hp) : (size_t)(he - hp);
            if (ll > 0 && hp[ll - 1] == '\r') ll--;
            if (ll > 0) {
                const char *col = memchr(hp, ':', ll);
                if (col && col > hp) {
                    size_t klen = (size_t)(col - hp);
                    if (hdr_eq_ci(hp, klen, "Transfer-Encoding")) {
                        const char *val = col + 1;
                        size_t vlen = ll - klen - 1;
                        while (vlen > 0 && (*val == ' ' || *val == '\t')) { val++; vlen--; }
                        char tbuf[64];
                        size_t cpy = vlen < sizeof(tbuf) - 1 ? vlen : sizeof(tbuf) - 1;
                        memcpy(tbuf, val, cpy);
                        tbuf[cpy] = '\0';
                        if (strstr(tbuf, "chunked") || strstr(tbuf, "Chunked") || strstr(tbuf, "CHUNKED")) {
                            is_chunked = 1;
                        }
                    }
                    if (!is_upstream_skip_header(hp, klen) &&
                        !hdr_eq_ci(hp, klen, "Access-Control-Allow-Origin")) {
                        nt_sb_append(&out_hdr, hp, ll);
                        nt_sb_append(&out_hdr, "\r\n", 2);
                    }
                }
            }
            if (!nl) break;
            hp = nl + 1;
        }
    }

    if (sc->meta && sc->meta->tls_proto[0]) {
        nt_sb_appendf(&out_hdr, "X-NTcode-TLS-Protocol: %s\r\n", sc->meta->tls_proto);
    }
    if (sc->meta && sc->meta->tls_cipher[0]) {
        nt_sb_appendf(&out_hdr, "X-NTcode-TLS-Cipher: %s\r\n", sc->meta->tls_cipher);
    }
    if (has_content_length && !is_chunked) {
        nt_sb_appendf(&out_hdr, "Content-Length: %llu\r\n", (unsigned long long)content_length);
    }
    nt_sb_append_str(&out_hdr, "Connection: close\r\n\r\n");

    int src = send_all(sc->client, out_hdr.data ? out_hdr.data : "", out_hdr.len);
    nt_sb_free(&out_hdr);
    sc->headers_sent = 1;
    return (src == 0) ? 0 : -1;
}

static int proxy_on_body(const char *data, size_t len, void *ctx) {
    ProxyStreamCtx *sc = (ProxyStreamCtx *)ctx;
    if (!sc) return -1;
    if (sc->is_head || len == 0) return 0;
    return (send_all(sc->client, data, len) == 0) ? 0 : -1;
}

static int is_upstream_skip_header(const char *name, size_t len) {
    static const char *const SKIP[] = {
        "Transfer-Encoding", "Content-Length", "Connection",
        "Keep-Alive", "Proxy-Connection", "Upgrade", NULL
    };
    for (int i = 0; SKIP[i]; ++i) {
        if (hdr_eq_ci(name, len, SKIP[i])) return 1;
    }
    return 0;
}

static void handle_client_socket(NtTlsProxy *p, SOCKET c) {
    DWORD tv = PROXY_SOCK_TIMEOUT_MS;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));

    NtStrBuf raw;
    nt_sb_init(&raw);
    char chunk[4096];
    size_t hdr_end = 0, cl_val = 0;
    int has_cl = 0;

    for (;;) {
        int n = recv(c, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        nt_sb_append(&raw, chunk, (size_t)n);
        if (!hdr_end) {
            int frc = nt_proxy_find_header_end(raw.data, raw.len, &hdr_end, &cl_val, &has_cl);
            if (frc == -3) {
                send_json_error(c, 501, "chunked request encoding is not supported");
                nt_sb_free(&raw);
                return;
            } else if (frc < 0) {
                send_json_error(c, 400, "invalid Content-Length header");
                nt_sb_free(&raw);
                return;
            } else if (frc > 0) {
                if (has_cl && cl_val > PROXY_MAX_BODY_BYTES) {
                    send_json_error(c, 413, "request body exceeds 4 MB limit");
                    nt_sb_free(&raw);
                    return;
                }
            } else if (raw.len > PROXY_MAX_HEADER_BYTES) {
                send_json_error(c, 400, "request headers too large");
                nt_sb_free(&raw);
                return;
            }
        }
        if (hdr_end) {
            size_t body_got = (raw.len > hdr_end) ? (raw.len - hdr_end) : 0;
            if (!has_cl || body_got >= cl_val) break;
        }
    }

    if (!hdr_end) {
        nt_sb_free(&raw);
        return;
    }

    NtProxyReq req;
    char perr[256] = {0};
    int prc = nt_proxy_parse_request(raw.data, raw.len, p->port, &req, perr, sizeof(perr));
    if (prc != 0) {
        EnterCriticalSection(&p->cs);
        p->err_count++;
        LeaveCriticalSection(&p->cs);
        send_json_error(c, 400, perr[0] ? perr : "invalid proxy request");
        nt_sb_free(&raw);
        return;
    }

    if (req.is_connect) {
        send_json_error(c, 501,
            "CONNECT tunneling is not enabled in Phase 1. Use http://127.0.0.1:<port>/https://example.com/path or X-NTcode-Target.");
        nt_sb_free(&raw);
        return;
    }

    if (req.is_options_local) {
        send_simple_response(c, 204, "text/plain", "", 0);
        nt_sb_free(&raw);
        return;
    }

    if (req.is_status_req) {
        unsigned long rc = 0, ec = 0;
        int vt = 1;
        uint16_t port = p->port;
        EnterCriticalSection(&p->cs);
        rc = p->req_count;
        ec = p->err_count;
        vt = p->verify_tls;
        LeaveCriticalSection(&p->cs);
        if (req.is_status_req == 1 && req.is_browser) {
            char hbuf[1600];
            snprintf(hbuf, sizeof(hbuf),
                     "<!DOCTYPE HTML PUBLIC \"-//W3C//DTD HTML 4.01 Transitional//EN\">\r\n"
                     "<html><head><title>NTcode TLS 1.3 Proxy Bridge</title>\r\n"
                     "<style type=\"text/css\">"
                     "body{font-family:Tahoma,Arial,sans-serif;font-size:12px;background:#D4D0C8;color:#000;margin:20px;}"
                     ".box{background:#ECE9D8;border:2px outset #FFF;padding:14px 18px;max-width:560px;}"
                     "h2{margin:0 0 8px 0;font-size:15px;color:#000080;}"
                     "table{border-collapse:collapse;margin:8px 0;width:100%%;}"
                     "td{padding:3px 8px;border:1px solid #ACA899;background:#FFF;}"
                     "td.k{font-weight:bold;background:#F4F2EC;width:140px;}"
                     "code{background:#F0ECE4;padding:1px 3px;}"
                     "ul{margin:6px 0 0 18px;padding:0;}"
                     "</style></head><body><div class=\"box\">\r\n"
                     "<h2>NTcode TLS 1.3 Proxy Bridge v1.12.1</h2>\r\n"
                     "<table>\r\n"
                     "<tr><td class=\"k\">Listening</td><td><code>http://127.0.0.1:%u/</code> (loopback only)</td></tr>\r\n"
                     "<tr><td class=\"k\">Proxied Requests</td><td>%lu</td></tr>\r\n"
                     "<tr><td class=\"k\">Errors</td><td>%lu</td></tr>\r\n"
                     "<tr><td class=\"k\">Verify TLS Certs</td><td>%s</td></tr>\r\n"
                     "</table>\r\n"
                     "<p><b>Usage:</b> <code>http://127.0.0.1:%u/https://example.com/path</code> "
                     "or send header <code>X-NTcode-Target: https://example.com/path</code>.</p>\r\n"
                     "<p><b>Quick Tests:</b></p><ul>\r\n"
                     "<li><a href=\"/https://example.com/\">https://example.com/</a></li>\r\n"
                     "<li><a href=\"/https://api.github.com/zen\">https://api.github.com/zen</a></li>\r\n"
                     "<li><a href=\"/_ntcode/status\">/_ntcode/status</a> (raw JSON status)</li>\r\n"
                     "</ul></div></body></html>\r\n",
                     (unsigned)port, rc, ec, vt ? "Yes (embedded root CAs)" : "No", (unsigned)port);
            send_simple_response(c, 200, "text/html; charset=utf-8", hbuf, strlen(hbuf));
            nt_sb_free(&raw);
            return;
        }
        char jbuf[512];
        snprintf(jbuf, sizeof(jbuf),
                 "{\"ok\":true,\"service\":\"ntcode-tls-proxy\",\"version\":\"1.12.1\","
                 "\"port\":%u,\"requests\":%lu,\"errors\":%lu,\"verify_tls\":%s,"
                 "\"usage\":\"http://127.0.0.1:%u/https://example.com/path\"}",
                 (unsigned)port, rc, ec, vt ? "true" : "false", (unsigned)port);
        send_simple_response(c, 200,
                             req.is_msie ? "text/plain; charset=utf-8" : "application/json",
                             jbuf, strlen(jbuf));
        nt_sb_free(&raw);
        return;
    }

    /* Snapshot proxy options. */
    uint32_t timeout_ms = 60000u;
    int verify_tls = 1;
    EnterCriticalSection(&p->cs);
    p->req_count++;
    timeout_ms = p->timeout_ms;
    verify_tls = p->verify_tls;
    LeaveCriticalSection(&p->cs);

    /* Copy request headers into NUL-terminated arrays + force identity encoding. */
    NtHttpHeader fwd_hdrs[NT_PROXY_MAX_HEADERS + 1];
    char *owned[NT_PROXY_MAX_HEADERS * 2];
    size_t n_owned = 0;
    size_t n_hdr = 0;
    for (size_t i = 0; i < req.header_count; ++i) {
        char *nk = nt_strndup(req.headers[i].name, req.headers[i].name_len);
        char *nv = nt_strndup(req.headers[i].value, req.headers[i].value_len);
        if (!nk || !nv) {
            free(nk); free(nv);
            break;
        }
        owned[n_owned++] = nk;
        owned[n_owned++] = nv;
        fwd_hdrs[n_hdr].name = nk;
        fwd_hdrs[n_hdr].value = nv;
        n_hdr++;
    }
    fwd_hdrs[n_hdr].name = "Accept-Encoding";
    fwd_hdrs[n_hdr].value = "identity";
    n_hdr++;

    /* DNS-based SSRF check: block resolved loopback, unspecified, and link-local metadata IPs. */
    {
        char rhost[256];
        uint16_t rport = 0;
        if (parse_url_host_port(req.target_url, rhost, sizeof(rhost), &rport, NULL) == 0) {
            unsigned long ip = inet_addr(rhost);
            if (ip == INADDR_NONE) {
                struct hostent *he = gethostbyname(rhost);
                if (he && he->h_addrtype == AF_INET && he->h_addr_list && he->h_addr_list[0]) {
                    memcpy(&ip, he->h_addr_list[0], 4);
                }
            }
            if (ip != INADDR_NONE) {
                unsigned long host_ip = ntohl(ip);
                unsigned int o0 = (unsigned int)((host_ip >> 24) & 0xFFu);
                unsigned int o1 = (unsigned int)((host_ip >> 16) & 0xFFu);
                if (o0 == 127u || o0 == 0u || (o0 == 169u && o1 == 254u)) {
                    nt_sb_free(&raw);
                    send_json_error(c, 403, "refusing to proxy to loopback/unspecified/link-local address");
                    return;
                }
            }
        }
    }

    NtHttpStreamMeta meta;
    ProxyStreamCtx sctx;
    memset(&sctx, 0, sizeof(sctx));
    sctx.client = c;
    sctx.is_head = (nt_stricmp(req.method, "HEAD") == 0) ? 1 : 0;
    sctx.meta = &meta;
    char uerr[256] = {0};
    int hrc = nt_http_request_stream(req.method, req.target_url, fwd_hdrs, n_hdr,
                                     req.body, req.body_len, timeout_ms, verify_tls,
                                     proxy_on_headers, &sctx,
                                     proxy_on_body, &sctx,
                                     &meta, uerr, sizeof(uerr));
    for (size_t i = 0; i < n_owned; ++i) free(owned[i]);
    nt_sb_free(&raw);
    nt_http_stream_meta_free(&meta);

    if (hrc != 0 && !sctx.headers_sent) {
        EnterCriticalSection(&p->cs);
        p->err_count++;
        LeaveCriticalSection(&p->cs);
        send_json_error(c, 502, uerr[0] ? uerr : "upstream request failed");
        return;
    }
}

static void proxy_release(NtTlsProxy *p) {
    if (InterlockedDecrement(&p->refcount) == 0) {
        DeleteCriticalSection(&p->cs);
        free(p);
    }
}

static DWORD WINAPI proxy_worker_thread(LPVOID param) {
    ProxyWorkerArg *arg = (ProxyWorkerArg *)param;
    NtTlsProxy *p = arg->proxy;
    SOCKET c = arg->client;
    free(arg);
    handle_client_socket(p, c);
    closesocket(c);
    InterlockedDecrement(&p->active_workers);
    proxy_release(p);
    return 0;
}

static DWORD WINAPI proxy_listen_thread(LPVOID param) {
    NtTlsProxy *p = (NtTlsProxy *)param;
    while (InterlockedCompareExchange(&p->stop_flag, 0, 0) == 0) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(p->listen_sock, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 150000;
        int sr = select(0, &rfds, NULL, NULL, &tv);
        if (sr <= 0) {
            if (sr < 0 && InterlockedCompareExchange(&p->stop_flag, 0, 0) != 0) break;
            if (sr < 0) Sleep(50);
            continue;
        }
        SOCKET client = accept(p->listen_sock, NULL, NULL);
        if (client == INVALID_SOCKET) {
            if (InterlockedCompareExchange(&p->stop_flag, 0, 0) != 0) break;
            continue;
        }
        if (InterlockedIncrement(&p->active_workers) > PROXY_MAX_WORKERS) {
            InterlockedDecrement(&p->active_workers);
            send_json_error(client, 503, "proxy busy (max 8 concurrent requests)");
            closesocket(client);
            continue;
        }
        ProxyWorkerArg *arg = (ProxyWorkerArg *)malloc(sizeof(ProxyWorkerArg));
        if (!arg) {
            InterlockedDecrement(&p->active_workers);
            closesocket(client);
            continue;
        }
        arg->proxy = p;
        arg->client = client;
        InterlockedIncrement(&p->refcount);
        HANDLE ht = CreateThread(NULL, 0, proxy_worker_thread, arg, 0, NULL);
        if (!ht) {
            free(arg);
            InterlockedDecrement(&p->active_workers);
            proxy_release(p);
            closesocket(client);
        } else {
            CloseHandle(ht);
        }
    }
    return 0;
}

NtTlsProxy *nt_tls_proxy_start(uint16_t port, uint32_t timeout_ms, int verify_tls,
                               char *errbuf, size_t errlen) {
    if (port < 1024u) port = (uint16_t)NT_PROXY_DEFAULT_PORT;
    if (timeout_ms < 1000u) timeout_ms = 60000u;
    if (nt_net_init() != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "Winsock2 initialization failed");
        return NULL;
    }

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "socket() failed (%d)", WSAGetLastError());
        return NULL;
    }

#ifndef SO_EXCLUSIVEADDRUSE
#define SO_EXCLUSIVEADDRUSE ((int)(~SO_REUSEADDR))
#endif
    BOOL excl = TRUE;
    setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof(excl));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (bind(ls, (struct sockaddr *)&addr, sizeof(addr)) == SOCKET_ERROR) {
        int e = WSAGetLastError();
        closesocket(ls);
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "cannot bind 127.0.0.1:%u (err %d — port in use?)", (unsigned)port, e);
        }
        return NULL;
    }

    if (listen(ls, 16) == SOCKET_ERROR) {
        int e = WSAGetLastError();
        closesocket(ls);
        if (errbuf && errlen) snprintf(errbuf, errlen, "listen() failed (%d)", e);
        return NULL;
    }

    NtTlsProxy *p = (NtTlsProxy *)calloc(1, sizeof(NtTlsProxy));
    if (!p) {
        closesocket(ls);
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
        return NULL;
    }
    InitializeCriticalSection(&p->cs);
    p->listen_sock = ls;
    p->port = port;
    p->timeout_ms = timeout_ms;
    p->verify_tls = verify_tls ? 1 : 0;
    p->refcount = 1;

    p->h_thread = CreateThread(NULL, 0, proxy_listen_thread, p, 0, NULL);
    if (!p->h_thread) {
        closesocket(ls);
        DeleteCriticalSection(&p->cs);
        free(p);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CreateThread failed for TLS proxy");
        return NULL;
    }
    return p;
}

void nt_tls_proxy_stop(NtTlsProxy *p) {
    if (!p) return;
    InterlockedExchange(&p->stop_flag, 1);
    if (p->listen_sock != INVALID_SOCKET) {
        closesocket(p->listen_sock);
        p->listen_sock = INVALID_SOCKET;
    }
    if (p->h_thread) {
        WaitForSingleObject(p->h_thread, 3000);
        CloseHandle(p->h_thread);
        p->h_thread = NULL;
    }
    DWORD deadline = GetTickCount() + 3000u;
    while (InterlockedCompareExchange(&p->active_workers, 0, 0) > 0 &&
           (int32_t)(deadline - GetTickCount()) > 0) {
        Sleep(25);
    }
    proxy_release(p);
}

int nt_tls_proxy_is_running(const NtTlsProxy *p) {
    return (p && p->h_thread != NULL &&
            InterlockedCompareExchange((LONG *)&p->stop_flag, 0, 0) == 0) ? 1 : 0;
}

uint16_t nt_tls_proxy_port(const NtTlsProxy *p) {
    return p ? p->port : 0;
}

void nt_tls_proxy_set_options(NtTlsProxy *p, uint32_t timeout_ms, int verify_tls) {
    if (!p) return;
    EnterCriticalSection(&p->cs);
    if (timeout_ms >= 1000u) p->timeout_ms = timeout_ms;
    p->verify_tls = verify_tls ? 1 : 0;
    LeaveCriticalSection(&p->cs);
}

void nt_tls_proxy_stats(const NtTlsProxy *p, unsigned long *reqs_out, unsigned long *errs_out) {
    if (!p) {
        if (reqs_out) *reqs_out = 0;
        if (errs_out) *errs_out = 0;
        return;
    }
    EnterCriticalSection((CRITICAL_SECTION *)&p->cs);
    if (reqs_out) *reqs_out = p->req_count;
    if (errs_out) *errs_out = p->err_count;
    LeaveCriticalSection((CRITICAL_SECTION *)&p->cs);
}

#else /* Non-Windows host stubs for unit testing parser */

NtTlsProxy *nt_tls_proxy_start(uint16_t port, uint32_t timeout_ms, int verify_tls,
                               char *errbuf, size_t errlen) {
    (void)port; (void)timeout_ms; (void)verify_tls;
    if (errbuf && errlen) snprintf(errbuf, errlen, "not supported on host");
    return NULL;
}
void nt_tls_proxy_stop(NtTlsProxy *p) { (void)p; }
int nt_tls_proxy_is_running(const NtTlsProxy *p) { (void)p; return 0; }
uint16_t nt_tls_proxy_port(const NtTlsProxy *p) { (void)p; return 0; }
void nt_tls_proxy_set_options(NtTlsProxy *p, uint32_t timeout_ms, int verify_tls) {
    (void)p; (void)timeout_ms; (void)verify_tls;
}
void nt_tls_proxy_stats(const NtTlsProxy *p, unsigned long *reqs_out, unsigned long *errs_out) {
    (void)p;
    if (reqs_out) *reqs_out = 0;
    if (errs_out) *errs_out = 0;
}

#endif /* _WIN32 */
