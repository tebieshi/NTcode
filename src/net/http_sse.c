#include "net/http_sse.h"
#include "core/sec.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "net/tls_sock.h"
#endif

enum {
    HP_HEADERS = 0,
    HP_BODY = 1,
    HP_CHUNK_SIZE = 2,
    HP_CHUNK_DATA = 3,
    HP_CHUNK_CRLF = 4,
    HP_CHUNK_TRAILERS = 5,
    HP_DONE = 6,
    HP_ERR = -1
};

#define DEFAULT_MAX_BODY       (4u * 1024u * 1024u)
#define MAX_ERR_BODY           8192u
#define MAX_CHUNK_SIZE_LINE    1024u
#define MAX_CHUNK_TRAILER_LINE 8192u

void nt_http_parser_init(NtHttpParser *p, int sse_mode, NtSseDataCb on_sse, void *sse_ctx) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->state = HP_HEADERS;
    p->sse_mode = sse_mode;
    p->on_sse = on_sse;
    p->sse_ctx = sse_ctx;
    p->max_body_bytes = DEFAULT_MAX_BODY;
    nt_sb_init(&p->line_buf);
    nt_sb_init(&p->sse_line_buf);
    nt_sb_init(&p->headers_raw);
    nt_sb_init(&p->body);
    nt_sb_init(&p->sse_event);
}

void nt_http_parser_free(NtHttpParser *p) {
    if (!p) return;
    nt_sb_free(&p->line_buf);
    nt_sb_free(&p->sse_line_buf);
    nt_sb_free(&p->headers_raw);
    nt_sb_free(&p->body);
    nt_sb_free(&p->sse_event);
}

static void trim_crlf(NtStrBuf *sb) {
    while (sb->len > 0 && (sb->data[sb->len - 1] == '\r' || sb->data[sb->len - 1] == '\n')) {
        sb->data[--sb->len] = '\0';
    }
}

static void parse_header_line(NtHttpParser *p, const char *line) {
    nt_sb_append_str(&p->headers_raw, line);
    nt_sb_append_str(&p->headers_raw, "\n");

    const char *colon = strchr(line, ':');
    if (!colon) return;
    size_t klen = (size_t)(colon - line);
    const char *val = colon + 1;
    while (*val == ' ' || *val == '\t') ++val;

    if (klen == 17 && nt_strnicmp(line, "Transfer-Encoding", 17) == 0) {
        if (strstr(val, "chunked") || strstr(val, "Chunked") || strstr(val, "CHUNKED")) {
            p->is_chunked = 1;
        }
    } else if (klen == 14 && nt_strnicmp(line, "Content-Length", 14) == 0) {
        while (*val == ' ' || *val == '\t') ++val;
        if (!isdigit((unsigned char)*val)) return;
        uint64_t cl = 0;
        const char *cp = val;
        while (isdigit((unsigned char)*cp)) {
            uint64_t digit = (uint64_t)(*cp - '0');
            if (cl > (UINT64_MAX - digit) / 10u) {
                cl = UINT64_MAX;
                break;
            }
            cl = cl * 10u + digit;
            ++cp;
        }
        p->has_content_length = 1;
        p->content_length = cl;
    } else if (klen == 12 && nt_strnicmp(line, "Content-Type", 12) == 0) {
        size_t vlen = strlen(val);
        if (vlen >= sizeof(p->content_type)) vlen = sizeof(p->content_type) - 1;
        memcpy(p->content_type, val, vlen);
        p->content_type[vlen] = '\0';
    }
}

static int flush_sse_event(NtHttpParser *p) {
    if (p->sse_event.len == 0) return 0;
    const char *d = p->sse_event.data;
    size_t len = p->sse_event.len;
    if (len == 6 && memcmp(d, "[DONE]", 6) == 0) {
        p->sse_done = 1;
        nt_sb_clear(&p->sse_event);
        return 1;
    }
    int rc = 0;
    if (p->on_sse) {
        rc = p->on_sse(d, len, p->sse_ctx);
    }
    nt_sb_clear(&p->sse_event);
    p->sse_event_type[0] = '\0';
    if (rc != 0) {
        p->aborted = 1;
        return -1;
    }
    return 0;
}

static int feed_sse_line(NtHttpParser *p, const char *line, size_t len) {
    if (len == 0) {
        return flush_sse_event(p);
    }
    if (line[0] == ':') {
        return 0; /* SSE keep-alive comment */
    }
    if (len >= 6 && memcmp(line, "event:", 6) == 0) {
        const char *val = line + 6;
        size_t vlen = len - 6;
        if (vlen > 0 && *val == ' ') {
            ++val;
            --vlen;
        }
        if (vlen >= sizeof(p->sse_event_type)) vlen = sizeof(p->sse_event_type) - 1;
        memcpy(p->sse_event_type, val, vlen);
        p->sse_event_type[vlen] = '\0';
        return 0;
    }
    if (len >= 5 && memcmp(line, "data:", 5) == 0) {
        const char *val = line + 5;
        size_t vlen = len - 5;
        if (vlen > 0 && *val == ' ') {
            ++val;
            --vlen;
        }
        if (p->sse_event.len > 0) {
            nt_sb_append_char(&p->sse_event, '\n');
        }
        nt_sb_append(&p->sse_event, val, vlen);
    }
    /* Ignore id:, retry: lines. */
    return 0;
}

static int emit_body_bytes(NtHttpParser *p, const char *data, size_t len) {
    if (len == 0) return 0;

    if (p->sse_mode && p->status_code >= 200 && p->status_code < 300) {
        for (size_t i = 0; i < len; ++i) {
            char c = data[i];
            if (c == '\n') {
                trim_crlf(&p->sse_line_buf);
                const char *ls = p->sse_line_buf.data ? p->sse_line_buf.data : "";
                size_t ll = p->sse_line_buf.len;
                int rc = feed_sse_line(p, ls, ll);
                nt_sb_clear(&p->sse_line_buf);
                if (rc != 0) return rc;
            } else if (c != '\r') {
                if (nt_sb_append_char(&p->sse_line_buf, c) != 0) {
                    snprintf(p->err, sizeof(p->err), "out of memory parsing SSE");
                    p->state = HP_ERR;
                    return -1;
                }
            }
        }
        return 0;
    }

    if (!p->sse_mode && p->on_body) {
        if (p->on_body(data, len, p->body_ctx) != 0) {
            p->aborted = 1;
            p->state = HP_ERR;
            return -1;
        }
        return 0;
    }

    size_t cap = (p->sse_mode && (p->status_code < 200 || p->status_code >= 300))
        ? MAX_ERR_BODY
        : p->max_body_bytes;
    if (p->body.len < cap) {
        size_t take = len;
        if (p->body.len + take > cap) {
            take = cap - p->body.len;
            p->body_truncated = 1;
        }
        nt_sb_append(&p->body, data, take);
    } else {
        p->body_truncated = 1;
    }
    return 0;
}

int nt_http_parser_feed(NtHttpParser *p, const char *data, size_t len) {
    if (!p || p->state == HP_ERR) return -1;
    if (p->state == HP_DONE) return 1;

    size_t pos = 0;
    while (pos < len) {
        if (p->state == HP_HEADERS) {
            char c = data[pos++];
            if (c == '\n') {
                trim_crlf(&p->line_buf);
                const char *line = p->line_buf.data ? p->line_buf.data : "";
                if (p->status_code == 0) {
                    int code = 0;
                    if (sscanf(line, "HTTP/%*d.%*d %d", &code) != 1) {
                        snprintf(p->err, sizeof(p->err), "invalid HTTP status line");
                        p->state = HP_ERR;
                        return -1;
                    }
                    p->status_code = code;
                } else if (p->line_buf.len == 0) {
                    if (p->status_code >= 100 && p->status_code < 200) {
                        p->status_code = 0;
                        nt_sb_clear(&p->line_buf);
                        continue;
                    }
                    if (p->on_headers && !p->headers_notified) {
                        p->headers_notified = 1;
                        if (p->on_headers(p->status_code,
                                          p->headers_raw.data ? p->headers_raw.data : "",
                                          p->content_type,
                                          p->has_content_length, p->content_length,
                                          p->headers_ctx) != 0) {
                            p->aborted = 1;
                            p->state = HP_ERR;
                            nt_sb_clear(&p->line_buf);
                            return -1;
                        }
                    }
                    if (p->no_body || p->status_code == 204 || p->status_code == 304) {
                        p->state = HP_DONE;
                    } else if (p->is_chunked) {
                        p->state = HP_CHUNK_SIZE;
                    } else if (p->has_content_length && p->content_length == 0) {
                        p->state = HP_DONE;
                    } else {
                        p->state = HP_BODY;
                    }
                } else {
                    parse_header_line(p, line);
                }
                nt_sb_clear(&p->line_buf);
                if (p->state == HP_DONE) return 1;
            } else {
                if (nt_sb_append_char(&p->line_buf, c) != 0) {
                    snprintf(p->err, sizeof(p->err), "out of memory parsing headers");
                    p->state = HP_ERR;
                    return -1;
                }
            }
        } else if (p->state == HP_BODY) {
            size_t avail = len - pos;
            if (p->has_content_length) {
                uint64_t rem = (p->content_length > p->body_received)
                    ? (p->content_length - p->body_received) : 0u;
                if ((uint64_t)avail > rem) avail = (size_t)rem;
            }
            int rc = emit_body_bytes(p, data + pos, avail);
            pos += avail;
            p->body_received += (uint64_t)avail;
            if (rc > 0) { p->state = HP_DONE; return 1; }
            if (rc < 0) { return -1; }
            if (p->has_content_length && p->body_received >= p->content_length) {
                p->state = HP_DONE;
                return 1;
            }
        } else if (p->state == HP_CHUNK_SIZE) {
            char c = data[pos++];
            if (c == '\n') {
                trim_crlf(&p->line_buf);
                const char *s = p->line_buf.data ? p->line_buf.data : "";
                while (*s == ' ' || *s == '\t') ++s;
                char *endp = NULL;
                unsigned long sz = strtoul(s, &endp, 16);
                if (endp == s) {
                    snprintf(p->err, sizeof(p->err), "invalid HTTP chunk size");
                    p->state = HP_ERR;
                    return -1;
                }
                nt_sb_clear(&p->line_buf);
                if (sz == 0) {
                    p->state = HP_CHUNK_TRAILERS;
                } else {
                    p->chunk_remaining = (size_t)sz;
                    p->state = HP_CHUNK_DATA;
                }
            } else {
                if (p->line_buf.len >= MAX_CHUNK_SIZE_LINE) {
                    snprintf(p->err, sizeof(p->err), "HTTP chunk size line too long");
                    p->state = HP_ERR;
                    return -1;
                }
                if (nt_sb_append_char(&p->line_buf, c) != 0) {
                    snprintf(p->err, sizeof(p->err), "out of memory parsing chunk size");
                    p->state = HP_ERR;
                    return -1;
                }
            }
        } else if (p->state == HP_CHUNK_DATA) {
            size_t avail = len - pos;
            if (avail > p->chunk_remaining) avail = p->chunk_remaining;
            int rc = emit_body_bytes(p, data + pos, avail);
            pos += avail;
            p->chunk_remaining -= avail;
            p->body_received += avail;
            if (rc > 0) { p->state = HP_DONE; return 1; }
            if (rc < 0) { return -1; }
            if (p->chunk_remaining == 0) {
                p->state = HP_CHUNK_CRLF;
            }
        } else if (p->state == HP_CHUNK_CRLF) {
            char c = data[pos++];
            if (c == '\n') {
                p->state = HP_CHUNK_SIZE;
            }
        } else if (p->state == HP_CHUNK_TRAILERS) {
            char c = data[pos++];
            if (c == '\n') {
                trim_crlf(&p->line_buf);
                int done = (p->line_buf.len == 0);
                nt_sb_clear(&p->line_buf);
                if (done) {
                    p->state = HP_DONE;
                    return 1;
                }
            } else {
                if (p->line_buf.len >= MAX_CHUNK_TRAILER_LINE) {
                    snprintf(p->err, sizeof(p->err), "HTTP chunk trailer line too long");
                    p->state = HP_ERR;
                    return -1;
                }
                if (nt_sb_append_char(&p->line_buf, c) != 0) {
                    snprintf(p->err, sizeof(p->err), "out of memory parsing chunk trailers");
                    p->state = HP_ERR;
                    return -1;
                }
            }
        } else {
            break;
        }
    }
    return 0;
}

int nt_http_parser_finish(NtHttpParser *p) {
    if (!p) return -1;
    if (p->state == HP_ERR || p->aborted) return -1;
    if (p->sse_mode && p->status_code >= 200 && p->status_code < 300) {
        if (p->sse_line_buf.len > 0) {
            trim_crlf(&p->sse_line_buf);
            if (feed_sse_line(p, p->sse_line_buf.data, p->sse_line_buf.len) < 0) return -1;
            nt_sb_clear(&p->sse_line_buf);
        }
        if (flush_sse_event(p) < 0) return -1;
    }
    if (p->status_code == 0) {
        snprintf(p->err, sizeof(p->err), "empty HTTP response");
        return -1;
    }
    return 0;
}

static int http_split_url_parts(const char *url,
                                char *scheme_out, size_t scheme_cap,
                                char *host_out, size_t host_cap,
                                char *auth_out, size_t auth_cap,
                                int *port_out,
                                const char **path_out) {
    if (!url || !*url) return -1;
    const char *p = NULL;
    int is_tls = 0;
    if (nt_strnicmp(url, "https://", 8) == 0) {
        is_tls = 1;
        p = url + 8;
        if (scheme_out && scheme_cap) snprintf(scheme_out, scheme_cap, "https");
    } else if (nt_strnicmp(url, "http://", 7) == 0) {
        is_tls = 0;
        p = url + 7;
        if (scheme_out && scheme_cap) snprintf(scheme_out, scheme_cap, "http");
    } else {
        return -1;
    }

    const char *auth_end = p;
    while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') ++auth_end;
    if (auth_end == p) return -1;

    size_t auth_len = (size_t)(auth_end - p);
    if (auth_out && auth_cap) {
        if (auth_len >= auth_cap) return -1;
        memcpy(auth_out, p, auth_len);
        auth_out[auth_len] = '\0';
    }

    const char *host_start = p;
    const char *host_end = auth_end;
    int port = is_tls ? 443 : 80;
    if (*p == '[') {
        const char *rb = (const char *)memchr(p, ']', auth_len);
        if (!rb) return -1;
        host_end = rb + 1;
        if (host_end < auth_end) {
            if (*host_end != ':') return -1;
            const char *ps = host_end + 1;
            if (ps >= auth_end) return -1;
            int pv = 0;
            for (const char *c = ps; c < auth_end; ++c) {
                if (*c < '0' || *c > '9') return -1;
                pv = pv * 10 + (*c - '0');
                if (pv > 65535) return -1;
            }
            if (pv < 1) return -1;
            port = pv;
        }
    } else {
        const char *colon = (const char *)memchr(p, ':', auth_len);
        if (colon) {
            host_end = colon;
            const char *ps = colon + 1;
            if (ps >= auth_end) return -1;
            int pv = 0;
            for (const char *c = ps; c < auth_end; ++c) {
                if (*c < '0' || *c > '9') return -1;
                pv = pv * 10 + (*c - '0');
                if (pv > 65535) return -1;
            }
            if (pv < 1) return -1;
            port = pv;
        }
    }
    size_t host_len = (size_t)(host_end - host_start);
    if (host_len == 0) return -1;
    if (host_out && host_cap) {
        if (host_len >= host_cap) return -1;
        memcpy(host_out, host_start, host_len);
        host_out[host_len] = '\0';
    }
    if (port_out) *port_out = port;
    if (path_out) *path_out = auth_end;
    return 0;
}

int nt_http_extract_header(const char *headers_raw, const char *name, char *val_out, size_t val_cap) {
    if (!headers_raw || !name || !*name || !val_out || val_cap == 0) return -1;
    val_out[0] = '\0';
    size_t name_len = strlen(name);
    const char *p = headers_raw;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t line_len = eol ? (size_t)(eol - p) : strlen(p);
        while (line_len > 0 && p[line_len - 1] == '\r') --line_len;
        if (line_len > name_len && p[name_len] == ':' && nt_strnicmp(p, name, name_len) == 0) {
            const char *v = p + name_len + 1;
            const char *ve = p + line_len;
            while (v < ve && (*v == ' ' || *v == '\t')) ++v;
            while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) --ve;
            size_t vlen = (size_t)(ve - v);
            if (vlen == 0 || vlen >= val_cap) return -1;
            memcpy(val_out, v, vlen);
            val_out[vlen] = '\0';
            if (nt_sec_has_ctl(val_out, 1)) {
                val_out[0] = '\0';
                return -1;
            }
            return 0;
        }
        if (!eol) break;
        p = eol + 1;
    }
    return -1;
}

int nt_http_resolve_redirect_url(const char *base_url, const char *location, char *out, size_t out_cap) {
    if (!base_url || !location || !out || out_cap == 0) return -1;
    out[0] = '\0';
    if (nt_sec_has_ctl(location, 0)) return -1;

    const char *ls = location;
    while (*ls == ' ' || *ls == '\t') ++ls;
    size_t llen = strlen(ls);
    while (llen > 0 && (ls[llen - 1] == ' ' || ls[llen - 1] == '\t')) --llen;
    if (llen == 0) return -1;

    /* Strip #fragment */
    const char *hash = (const char *)memchr(ls, '#', llen);
    if (hash) llen = (size_t)(hash - ls);
    if (llen == 0) return -1;

    char loc_clean[2048];
    if (llen >= sizeof(loc_clean)) return -1;
    memcpy(loc_clean, ls, llen);
    loc_clean[llen] = '\0';

    char bscheme[16], bhost[256], bauth[280];
    int bport = 0;
    const char *bpath = NULL;
    if (http_split_url_parts(base_url, bscheme, sizeof(bscheme), bhost, sizeof(bhost),
                             bauth, sizeof(bauth), &bport, &bpath) != 0) {
        return -1;
    }

    /* 1. Absolute http:// or https:// */
    if (nt_strnicmp(loc_clean, "http://", 7) == 0 || nt_strnicmp(loc_clean, "https://", 8) == 0) {
        if (http_split_url_parts(loc_clean, NULL, 0, NULL, 0, NULL, 0, NULL, NULL) != 0) return -1;
        if (llen >= out_cap) return -1;
        memcpy(out, loc_clean, llen + 1);
        return 0;
    }

    /* 2. Reject any other explicit scheme (file:, ftp:, javascript:, etc.) */
    for (size_t i = 0; i < llen; ++i) {
        char c = loc_clean[i];
        if (c == ':') return -1;
        if (c == '/' || c == '?' || c == '#') break;
    }

    /* 3. Scheme-relative //host[:port]/... */
    if (llen >= 2 && loc_clean[0] == '/' && loc_clean[1] == '/') {
        int n = snprintf(out, out_cap, "%s:%s", bscheme, loc_clean);
        if (n <= 0 || (size_t)n >= out_cap) return -1;
        if (http_split_url_parts(out, NULL, 0, NULL, 0, NULL, 0, NULL, NULL) != 0) return -1;
        return 0;
    }

    /* 4. Root-relative /... */
    if (loc_clean[0] == '/') {
        int n = snprintf(out, out_cap, "%s://%s%s", bscheme, bauth, loc_clean);
        return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
    }

    /* 5. Query-only ?... */
    if (loc_clean[0] == '?') {
        size_t plen = 0;
        const char *q = strchr(bpath, '?');
        const char *h = strchr(bpath, '#');
        const char *end = bpath + strlen(bpath);
        if (q && q < end) end = q;
        if (h && h < end) end = h;
        plen = (size_t)(end - bpath);
        if (plen == 0) {
            int n = snprintf(out, out_cap, "%s://%s/%s", bscheme, bauth, loc_clean);
            return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
        }
        int n = snprintf(out, out_cap, "%s://%s%.*s%s", bscheme, bauth, (int)plen, bpath, loc_clean);
        return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
    }

    /* 6. Directory-relative */
    const char *q = strchr(bpath, '?');
    const char *h = strchr(bpath, '#');
    const char *end = bpath + strlen(bpath);
    if (q && q < end) end = q;
    if (h && h < end) end = h;
    const char *last_slash = NULL;
    for (const char *s = bpath; s < end; ++s) {
        if (*s == '/') last_slash = s;
    }
    if (last_slash) {
        int dir_len = (int)(last_slash - bpath + 1);
        int n = snprintf(out, out_cap, "%s://%s%.*s%s", bscheme, bauth, dir_len, bpath, loc_clean);
        return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
    }
    int n = snprintf(out, out_cap, "%s://%s/%s", bscheme, bauth, loc_clean);
    return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

int nt_http_same_origin(const char *url_a, const char *url_b) {
    char sa[16], sb[16], ha[256], hb[256];
    int pa = 0, pb = 0;
    if (http_split_url_parts(url_a, sa, sizeof(sa), ha, sizeof(ha), NULL, 0, &pa, NULL) != 0) return 0;
    if (http_split_url_parts(url_b, sb, sizeof(sb), hb, sizeof(hb), NULL, 0, &pb, NULL) != 0) return 0;
    return (pa == pb && nt_stricmp(sa, sb) == 0 && nt_stricmp(ha, hb) == 0) ? 1 : 0;
}

#ifdef _WIN32

void nt_http_response_init(NtHttpResponse *r) {
    if (!r) return;
    memset(r, 0, sizeof(*r));
    nt_sb_init(&r->headers);
    nt_sb_init(&r->body);
}

void nt_http_response_free(NtHttpResponse *r) {
    if (!r) return;
    nt_sb_free(&r->headers);
    nt_sb_free(&r->body);
}

void nt_http_stream_meta_init(NtHttpStreamMeta *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    nt_sb_init(&m->headers);
}

void nt_http_stream_meta_free(NtHttpStreamMeta *m) {
    if (!m) return;
    nt_sb_free(&m->headers);
}

static int run_http_exchange(const char *method, const char *url_str,
                             const NtHttpHeader *headers, size_t header_count,
                             const char *body, size_t body_len,
                             uint32_t timeout_ms, int verify_tls,
                             int sse_mode, NtSseDataCb on_sse, void *sse_ctx,
                             NtHttpHeadersCb on_headers, void *headers_ctx,
                             NtHttpBodyCb on_body, void *body_ctx,
                             NtHttpParser *parser_out,
                             char *tls_proto_out, size_t tls_proto_len,
                             char *tls_cipher_out, size_t tls_cipher_len,
                             char *errbuf, size_t errlen) {
    nt_http_parser_init(parser_out, sse_mode, on_sse, sse_ctx);
    parser_out->on_headers = on_headers;
    parser_out->headers_ctx = headers_ctx;
    parser_out->on_body = on_body;
    parser_out->body_ctx = body_ctx;
    parser_out->no_body = (method && nt_stricmp(method, "HEAD") == 0) ? 1 : 0;

    NtUrl u;
    if (nt_url_parse(url_str, &u) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid URL: %s", url_str ? url_str : "(null)");
        return -1;
    }

    NtConn *conn = nt_conn_open(&u, timeout_ms, verify_tls, errbuf, errlen);
    if (!conn) return -1;

    if (tls_proto_out || tls_cipher_out) {
        nt_conn_tls_info(conn, tls_proto_out, tls_proto_len, tls_cipher_out, tls_cipher_len);
    }

    if (!nt_sec_valid_method(method) || nt_sec_has_ctl(u.host, 0) || nt_sec_has_ctl(u.path, 0)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid characters in HTTP request line");
        nt_conn_close(conn);
        return -1;
    }
    NtStrBuf req;
    nt_sb_init(&req);
    int is_default_port = (!u.is_tls && u.port == 80) || (u.is_tls && u.port == 443);
    if (is_default_port) {
        nt_sb_appendf(&req, "%s %s HTTP/1.1\r\nHost: %s\r\n", method, u.path, u.host);
    } else {
        nt_sb_appendf(&req, "%s %s HTTP/1.1\r\nHost: %s:%u\r\n", method, u.path, u.host, (unsigned)u.port);
    }

    int has_ua = 0, has_cl = 0, has_conn = 0;
    for (size_t i = 0; i < header_count; ++i) {
        if (!headers[i].name || !headers[i].value) continue;
        if (!nt_sec_valid_header_name(headers[i].name) || nt_sec_has_ctl(headers[i].value, 1)) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "invalid characters in HTTP header");
            nt_sb_free(&req);
            nt_conn_close(conn);
            return -1;
        }
        if (nt_stricmp(headers[i].name, "User-Agent") == 0) has_ua = 1;
        if (nt_stricmp(headers[i].name, "Content-Length") == 0) has_cl = 1;
        if (nt_stricmp(headers[i].name, "Connection") == 0) has_conn = 1;
        nt_sb_appendf(&req, "%s: %s\r\n", headers[i].name, headers[i].value);
    }
    if (!has_ua) nt_sb_append_str(&req, "User-Agent: NTcode/1.12.1\r\n");
    if (body && body_len > 0 && !has_cl) {
        nt_sb_appendf(&req, "Content-Length: %lu\r\n", (unsigned long)body_len);
    }
    if (!has_conn) nt_sb_append_str(&req, "Connection: close\r\n");
    nt_sb_append_str(&req, "\r\n");

    int wrc = nt_conn_write(conn, req.data, req.len);
    nt_sb_free(&req);
    if (wrc < 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to send HTTP headers");
        nt_conn_close(conn);
        return -1;
    }

    if (body && body_len > 0) {
        if (nt_conn_write(conn, body, body_len) < 0) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "failed to send HTTP body");
            nt_conn_close(conn);
            return -1;
        }
    }

    char buf[16384];
    for (;;) {
        int n = nt_conn_read(conn, buf, sizeof(buf));
        if (n > 0) {
            int frc = nt_http_parser_feed(parser_out, buf, (size_t)n);
            if (frc == 1) break;
            if (frc < 0) {
                if (errbuf && errlen) {
                    if (parser_out->aborted) snprintf(errbuf, errlen, "aborted by caller");
                    else snprintf(errbuf, errlen, "%s", parser_out->err[0] ? parser_out->err : "HTTP parse error");
                }
                nt_conn_close(conn);
                return -1;
            }
        } else if (n == 0) {
            break;
        } else {
            /* Graceful peer close on TLS can return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY (-0x7880). */
            if (n == -0x7880) break;
            if (parser_out->status_code > 0 && parser_out->sse_done) break;
            if (errbuf && errlen) {
                if (n == -0x6800) {
                    unsigned secs = (timeout_ms >= 500u) ? (unsigned)((timeout_ms + 500u) / 1000u) : 1u;
                    snprintf(errbuf, errlen, "request timed out after %u s", secs);
                } else {
                    snprintf(errbuf, errlen, "transport read error: %d", n);
                }
            }
            nt_conn_close(conn);
            return -1;
        }
    }

    nt_conn_close(conn);
    if (nt_http_parser_finish(parser_out) != 0) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "%s", parser_out->err[0] ? parser_out->err : "incomplete HTTP response");
        }
        return -1;
    }
    return 0;
}

int nt_http_request(const char *method, const char *url,
                    const NtHttpHeader *headers, size_t header_count,
                    const char *body, size_t body_len,
                    uint32_t timeout_ms, int verify_tls,
                    NtHttpResponse *resp_out,
                    char *errbuf, size_t errlen) {
    if (!resp_out) return -1;
    nt_http_response_init(resp_out);
    NtHttpParser parser;
    memset(&parser, 0, sizeof(parser));
    int rc = run_http_exchange(method ? method : "GET", url,
                               headers, header_count, body, body_len,
                               timeout_ms, verify_tls,
                               0, NULL, NULL,
                               NULL, NULL, NULL, NULL,
                               &parser,
                               resp_out->tls_proto, sizeof(resp_out->tls_proto),
                               resp_out->tls_cipher, sizeof(resp_out->tls_cipher),
                               errbuf, errlen);
    if (rc == 0) {
        resp_out->status_code = parser.status_code;
        resp_out->body_truncated = parser.body_truncated;
        memcpy(resp_out->content_type, parser.content_type, sizeof(resp_out->content_type));
        resp_out->headers = parser.headers_raw;
        resp_out->body = parser.body;
        nt_sb_init(&parser.headers_raw);
        nt_sb_init(&parser.body);
    }
    nt_http_parser_free(&parser);
    return rc;
}

int nt_http_request_stream(const char *method, const char *url,
                           const NtHttpHeader *headers, size_t header_count,
                           const char *body, size_t body_len,
                           uint32_t timeout_ms, int verify_tls,
                           NtHttpHeadersCb on_headers, void *headers_ctx,
                           NtHttpBodyCb on_body, void *body_ctx,
                           NtHttpStreamMeta *meta_out,
                           char *errbuf, size_t errlen) {
    NtHttpStreamMeta local_meta;
    NtHttpStreamMeta *mp = meta_out ? meta_out : &local_meta;
    nt_http_stream_meta_init(mp);
    NtHttpParser parser;
    memset(&parser, 0, sizeof(parser));
    int rc = run_http_exchange(method ? method : "GET", url,
                               headers, header_count, body, body_len,
                               timeout_ms, verify_tls,
                               0, NULL, NULL,
                               on_headers, headers_ctx,
                               on_body, body_ctx,
                               &parser,
                               mp->tls_proto, sizeof(mp->tls_proto),
                               mp->tls_cipher, sizeof(mp->tls_cipher),
                               errbuf, errlen);
    if (rc == 0) {
        mp->status_code = parser.status_code;
        mp->has_content_length = parser.has_content_length;
        mp->content_length = parser.content_length;
        mp->body_bytes = parser.body_received;
        memcpy(mp->content_type, parser.content_type, sizeof(mp->content_type));
        mp->headers = parser.headers_raw;
        nt_sb_init(&parser.headers_raw);
    } else if (!meta_out) {
        nt_http_stream_meta_free(mp);
    }
    if (!meta_out && rc == 0) {
        nt_http_stream_meta_free(mp);
    }
    nt_http_parser_free(&parser);
    return rc;
}

int nt_http_post_sse(const char *url,
                     const NtHttpHeader *headers, size_t header_count,
                     const char *body, size_t body_len,
                     uint32_t timeout_ms, int verify_tls,
                     NtSseDataCb on_sse, void *sse_ctx,
                     int *status_out, NtStrBuf *err_body_out,
                     char *errbuf, size_t errlen) {
    NtHttpParser parser;
    memset(&parser, 0, sizeof(parser));
    int rc = run_http_exchange("POST", url,
                               headers, header_count, body, body_len,
                               timeout_ms, verify_tls,
                               1, on_sse, sse_ctx,
                               NULL, NULL, NULL, NULL,
                               &parser,
                               NULL, 0, NULL, 0,
                               errbuf, errlen);
    if (status_out) *status_out = parser.status_code;
    if (err_body_out && parser.body.len > 0) {
        nt_sb_append(err_body_out, parser.body.data, parser.body.len);
    }
    nt_http_parser_free(&parser);
    return rc;
}

#endif /* _WIN32 */
