#include "core/embed.h"
#include "core/strbuf.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

#ifdef _WIN32
#include <windows.h>
#include "net/http_sse.h"
#include "platform/utf.h"
#endif

#define NTE1_MAGIC_0 'N'
#define NTE1_MAGIC_1 'T'
#define NTE1_MAGIC_2 'E'
#define NTE1_MAGIC_3 '1'
#define NTE1_VERSION 1u
#define NTE1_MAX_VOCAB 1000000u
#define NTE1_MAX_DIMS 4096u
#define NTE1_MAX_TOK_LEN 1024u
#define NTE1_MAX_POOL_BYTES (256u * 1024u * 1024u)

typedef struct NtStaticEntry {
    uint32_t tok_off;
    uint16_t tok_len;
    float scale;
} NtStaticEntry;

struct NtStaticEmbedModel {
    uint32_t vocab_count;
    uint32_t dims;
    NtStaticEntry *entries;
    char *tok_pool;
    size_t tok_pool_len;
    int8_t *vec_pool;
    char path[512];
};

static void set_err(char *errbuf, size_t errlen, const char *msg) {
    if (errbuf && errlen > 0) {
        snprintf(errbuf, errlen, "%s", msg ? msg : "error");
    }
}

/* Pure scalar Newton-Raphson sqrt on double (avoids SSE and libm quirks). */
static double scalar_sqrt(double x) {
    if (x <= 0.0) return 0.0;
    double scale = 1.0;
    double m = x;
    while (m < 0.25) {
        m *= 4.0;
        scale *= 0.5;
    }
    while (m >= 1.0) {
        m *= 0.25;
        scale *= 2.0;
    }
    double g = 0.5 * (m + 1.0);
    for (int i = 0; i < 16; ++i) {
        double next = 0.5 * (g + m / g);
        double diff = next - g;
        if (diff < 0.0) diff = -diff;
        g = next;
        if (diff <= 1e-15 * g) break;
    }
    return g * scale;
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static float read_f32_le(const uint8_t *p) {
    uint32_t bits = read_u32_le(p);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static int is_finite_f32(float f) {
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}

void nt_embed_vec_free(NtEmbedVec *v) {
    if (!v) return;
    free(v->data);
    v->data = NULL;
    v->dims = 0;
    v->scale = 0.0f;
}

int nt_vec_quantize_i8(const float *src, size_t dims, NtEmbedVec *out) {
    if (!out) return -1;
    out->dims = 0;
    out->scale = 0.0f;
    out->data = NULL;

    if (!src || dims == 0 || dims > NTE1_MAX_DIMS * 16u) return -1;

    int8_t *q = (int8_t *)calloc(dims, sizeof(int8_t));
    if (!q) return -1;

    double norm_sq = 0.0;
    for (size_t i = 0; i < dims; ++i) {
        double v = (double)src[i];
        norm_sq += v * v;
    }

    double norm = scalar_sqrt(norm_sq);
    if (norm <= 1e-12) {
        out->dims = dims;
        out->scale = 0.0f;
        out->data = q;
        return 0;
    }

    double inv_norm = 1.0 / norm;
    double max_abs = 0.0;
    for (size_t i = 0; i < dims; ++i) {
        double a = (double)src[i] * inv_norm;
        if (a < 0.0) a = -a;
        if (a > max_abs) max_abs = a;
    }

    if (max_abs <= 1e-12) {
        out->dims = dims;
        out->scale = 0.0f;
        out->data = q;
        return 0;
    }

    float scale = (float)(max_abs / 127.0);
    if (scale <= 0.0f || !is_finite_f32(scale)) {
        out->dims = dims;
        out->scale = 0.0f;
        out->data = q;
        return 0;
    }

    double inv_scale = 1.0 / (double)scale;
    for (size_t i = 0; i < dims; ++i) {
        double scaled = ((double)src[i] * inv_norm) * inv_scale;
        int qi = (int)(scaled >= 0.0 ? (scaled + 0.5) : (scaled - 0.5));
        if (qi > 127) qi = 127;
        if (qi < -127) qi = -127;
        q[i] = (int8_t)qi;
    }

    out->dims = dims;
    out->scale = scale;
    out->data = q;
    return 0;
}

float nt_vec_dot_i8(const int8_t *a, float scale_a, const int8_t *b, float scale_b, size_t dims) {
    if (!a || !b || dims == 0 || scale_a == 0.0f || scale_b == 0.0f) return 0.0f;
    int32_t acc = 0;
    for (size_t i = 0; i < dims; ++i) {
        acc += (int32_t)a[i] * (int32_t)b[i];
    }
    return (float)acc * scale_a * scale_b;
}

static FILE *portable_fopen_rb(const char *path, char *resolved_out, size_t resolved_cap) {
    if (resolved_out && resolved_cap > 0) snprintf(resolved_out, resolved_cap, "%s", path ? path : "");
    if (!path || !path[0]) return NULL;
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return NULL;
    wchar_t *wopen = wp;
    wchar_t *wexp = NULL;
    DWORD need = ExpandEnvironmentStringsW(wp, NULL, 0);
    if (need > 0 && need < 4096u) {
        wexp = (wchar_t *)malloc((size_t)(need + 1) * sizeof(wchar_t));
        if (wexp) {
            DWORD got = ExpandEnvironmentStringsW(wp, wexp, need + 1);
            if (got > 0 && got <= need + 1) {
                wopen = wexp;
                if (resolved_out && resolved_cap > 0) {
                    char *uexp = nt_utf16_to_utf8(wexp);
                    if (uexp) {
                        snprintf(resolved_out, resolved_cap, "%s", uexp);
                        free(uexp);
                    }
                }
            }
        }
    }
    FILE *fp = _wfopen(wopen, L"rb");
    free(wexp);
    free(wp);
    return fp;
#else
    return fopen(path, "rb");
#endif
}

void nt_static_embed_free(NtStaticEmbedModel *m) {
    if (!m) return;
    free(m->entries);
    free(m->tok_pool);
    free(m->vec_pool);
    free(m);
}

size_t nt_static_embed_dims(const NtStaticEmbedModel *m) {
    return m ? (size_t)m->dims : 0;
}

NtStaticEmbedModel *nt_static_embed_load(const char *path, char *errbuf, size_t errlen) {
    if (!path || !path[0]) {
        set_err(errbuf, errlen, "missing static embedding model path");
        return NULL;
    }

    char resolved_path[1024];
    FILE *fp = portable_fopen_rb(path, resolved_path, sizeof(resolved_path));
    if (!fp) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot open static model: %.200s", resolved_path);
        return NULL;
    }

    uint8_t hdr[16];
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) {
        fclose(fp);
        set_err(errbuf, errlen, "truncated NTE1 header");
        return NULL;
    }

    if (hdr[0] != NTE1_MAGIC_0 || hdr[1] != NTE1_MAGIC_1 ||
        hdr[2] != NTE1_MAGIC_2 || hdr[3] != NTE1_MAGIC_3) {
        fclose(fp);
        set_err(errbuf, errlen, "invalid NTE1 magic");
        return NULL;
    }

    uint32_t version = read_u32_le(hdr + 4);
    uint32_t vocab_count = read_u32_le(hdr + 8);
    uint32_t dims = read_u32_le(hdr + 12);

    if (version != NTE1_VERSION) {
        fclose(fp);
        if (errbuf && errlen) snprintf(errbuf, errlen, "unsupported NTE1 version: %u", (unsigned)version);
        return NULL;
    }
    if (vocab_count == 0 || vocab_count > NTE1_MAX_VOCAB) {
        fclose(fp);
        set_err(errbuf, errlen, "NTE1 vocab_count out of range");
        return NULL;
    }
    if (dims == 0 || dims > NTE1_MAX_DIMS) {
        fclose(fp);
        set_err(errbuf, errlen, "NTE1 dims out of range");
        return NULL;
    }
    if ((size_t)vocab_count > NTE1_MAX_POOL_BYTES / (size_t)dims) {
        fclose(fp);
        set_err(errbuf, errlen, "NTE1 embedding matrix exceeds memory limit");
        return NULL;
    }

    size_t vec_pool_bytes = (size_t)vocab_count * (size_t)dims;
    NtStaticEmbedModel *m = (NtStaticEmbedModel *)calloc(1, sizeof(*m));
    if (!m) {
        fclose(fp);
        set_err(errbuf, errlen, "out of memory");
        return NULL;
    }
    m->vocab_count = vocab_count;
    m->dims = dims;
    snprintf(m->path, sizeof(m->path), "%s", path);

    m->entries = (NtStaticEntry *)calloc(vocab_count, sizeof(NtStaticEntry));
    m->vec_pool = (int8_t *)malloc(vec_pool_bytes);
    size_t tok_cap = (size_t)vocab_count * 12u;
    if (tok_cap < 256u) tok_cap = 256u;
    if (tok_cap > NTE1_MAX_POOL_BYTES) tok_cap = NTE1_MAX_POOL_BYTES;
    m->tok_pool = (char *)malloc(tok_cap);

    if (!m->entries || !m->vec_pool || !m->tok_pool) {
        fclose(fp);
        nt_static_embed_free(m);
        set_err(errbuf, errlen, "out of memory allocating NTE1 tables");
        return NULL;
    }

    size_t tok_used = 0;
    for (uint32_t i = 0; i < vocab_count; ++i) {
        uint8_t len_buf[2];
        if (fread(len_buf, 1, 2, fp) != 2) {
            fclose(fp);
            nt_static_embed_free(m);
            set_err(errbuf, errlen, "truncated NTE1 token length");
            return NULL;
        }
        uint16_t tok_len = read_u16_le(len_buf);
        if (tok_len == 0 || tok_len > NTE1_MAX_TOK_LEN) {
            fclose(fp);
            nt_static_embed_free(m);
            set_err(errbuf, errlen, "invalid NTE1 token length");
            return NULL;
        }

        if (tok_len > SIZE_MAX - tok_used || tok_used + tok_len > NTE1_MAX_POOL_BYTES) {
            fclose(fp);
            nt_static_embed_free(m);
            set_err(errbuf, errlen, "NTE1 token pool exceeds limit");
            return NULL;
        }
        if (tok_used + tok_len > tok_cap) {
            size_t nc = tok_cap;
            while (nc < tok_used + tok_len) {
                if (nc > NTE1_MAX_POOL_BYTES / 2u) {
                    nc = NTE1_MAX_POOL_BYTES;
                    break;
                }
                nc *= 2u;
            }
            char *np = (char *)realloc(m->tok_pool, nc);
            if (!np) {
                fclose(fp);
                nt_static_embed_free(m);
                set_err(errbuf, errlen, "out of memory growing token pool");
                return NULL;
            }
            m->tok_pool = np;
            tok_cap = nc;
        }

        if (fread(m->tok_pool + tok_used, 1, tok_len, fp) != tok_len) {
            fclose(fp);
            nt_static_embed_free(m);
            set_err(errbuf, errlen, "truncated NTE1 token bytes");
            return NULL;
        }

        uint8_t scale_buf[4];
        if (fread(scale_buf, 1, 4, fp) != 4) {
            fclose(fp);
            nt_static_embed_free(m);
            set_err(errbuf, errlen, "truncated NTE1 scale");
            return NULL;
        }
        float scale = read_f32_le(scale_buf);
        if (!is_finite_f32(scale) || scale < 0.0f) {
            fclose(fp);
            nt_static_embed_free(m);
            set_err(errbuf, errlen, "invalid NTE1 scale value");
            return NULL;
        }

        int8_t *dst_vec = m->vec_pool + (size_t)i * (size_t)dims;
        if (fread(dst_vec, 1, dims, fp) != dims) {
            fclose(fp);
            nt_static_embed_free(m);
            set_err(errbuf, errlen, "truncated NTE1 vector data");
            return NULL;
        }

        m->entries[i].tok_off = (uint32_t)tok_used;
        m->entries[i].tok_len = tok_len;
        m->entries[i].scale = scale;
        tok_used += tok_len;
    }

    m->tok_pool_len = tok_used;
    fclose(fp);
    return m;
}

static int cmp_tok_bytes(const char *a, size_t alen, const char *b, size_t blen) {
    size_t min_len = alen < blen ? alen : blen;
    for (size_t i = 0; i < min_len; ++i) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca != cb) return (ca < cb) ? -1 : 1;
    }
    if (alen == blen) return 0;
    return (alen < blen) ? -1 : 1;
}

static int32_t static_find_token(const NtStaticEmbedModel *m, const char *tok, size_t tok_len) {
    size_t lo = 0;
    size_t hi = (size_t)m->vocab_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        const NtStaticEntry *e = &m->entries[mid];
        int c = cmp_tok_bytes(tok, tok_len, m->tok_pool + e->tok_off, (size_t)e->tok_len);
        if (c == 0) return (int32_t)mid;
        if (c < 0) hi = mid;
        else lo = mid + 1u;
    }
    return -1;
}

static int is_tok_char(unsigned char c) {
    if (c >= 0x80) return 1;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static int is_ascii_upper(unsigned char c) {
    return (c >= 'A' && c <= 'Z');
}

static int is_ascii_lower(unsigned char c) {
    return (c >= 'a' && c <= 'z');
}

static int is_ascii_digit(unsigned char c) {
    return (c >= '0' && c <= '9');
}

static unsigned char to_ascii_lower(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (unsigned char)(c + ('a' - 'A'));
    return c;
}

static void accumulate_token(const NtStaticEmbedModel *m, const char *tok, size_t tok_len,
                             float *acc, size_t *matched_io) {
    if (tok_len == 0 || tok_len > NTE1_MAX_TOK_LEN) return;
    int32_t idx = static_find_token(m, tok, tok_len);
    if (idx < 0) return;

    float scale = m->entries[idx].scale;
    const int8_t *vec = m->vec_pool + (size_t)idx * (size_t)m->dims;
    for (uint32_t j = 0; j < m->dims; ++j) {
        acc[j] += (float)vec[j] * scale;
    }
    *matched_io += 1u;
}

int nt_static_embed_text(const NtStaticEmbedModel *m, const char *text, NtEmbedVec *out) {
    if (!out) return -1;
    out->dims = 0;
    out->scale = 0.0f;
    out->data = NULL;

    if (!m || !text || !text[0] || m->dims == 0 || m->vocab_count == 0) return -1;

    float *acc = (float *)calloc(m->dims, sizeof(float));
    if (!acc) return -1;

    size_t matched = 0;
    char tok[256];
    size_t tlen = 0;
    const unsigned char *p = (const unsigned char *)text;

    while (*p) {
        unsigned char c = *p;
        if (!is_tok_char(c)) {
            if (tlen > 0) {
                accumulate_token(m, tok, tlen, acc, &matched);
                tlen = 0;
            }
            ++p;
            continue;
        }

        if (tlen > 0) {
            unsigned char prev = p[-1];
            unsigned char next = p[1];
            int split_camel = 0;
            if ((is_ascii_lower(prev) || is_ascii_digit(prev)) && is_ascii_upper(c)) {
                split_camel = 1;
            } else if (is_ascii_upper(prev) && is_ascii_upper(c) && next && is_ascii_lower(next)) {
                split_camel = 1;
            }
            if (split_camel) {
                accumulate_token(m, tok, tlen, acc, &matched);
                tlen = 0;
            }
        }

        if (tlen + 1 < sizeof(tok)) {
            tok[tlen++] = (char)to_ascii_lower(c);
        }
        ++p;
    }

    if (tlen > 0) {
        accumulate_token(m, tok, tlen, acc, &matched);
    }

    if (matched == 0) {
        free(acc);
        return -1;
    }

    float inv_n = 1.0f / (float)matched;
    for (uint32_t j = 0; j < m->dims; ++j) {
        acc[j] *= inv_n;
    }

    int rc = nt_vec_quantize_i8(acc, (size_t)m->dims, out);
    free(acc);
    return rc;
}

static const char *path_basename(const char *path) {
    if (!path) return "";
    const char *b = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') b = p + 1;
    }
    return b;
}

#ifdef _WIN32
static int build_embeddings_url(const char *base_url, char *out, size_t out_cap) {
    if (!base_url || !base_url[0] || !out || out_cap == 0) return -1;
    size_t len = strlen(base_url);
    while (len > 0 && base_url[len - 1] == '/') --len;
    if (len == 0) return -1;

    const char *suffix = "/embeddings";
    size_t slen = strlen(suffix);
    if (len >= slen && nt_strnicmp(base_url + len - slen, suffix, slen) == 0) {
        if (len + 1 > out_cap) return -1;
        memcpy(out, base_url, len);
        out[len] = '\0';
        return 0;
    }

    if (len + slen + 1 > out_cap) return -1;
    memcpy(out, base_url, len);
    memcpy(out + len, suffix, slen);
    out[len + slen] = '\0';
    return 0;
}

static int embed_via_api(const NtConfig *cfg, const char *text, NtEmbedVec *out,
                         char *model_sig_out, size_t sig_cap,
                         char *errbuf, size_t errlen) {
    const char *base_url = cfg->base_url;
    const char *api_key = cfg->api_key;
    if (cfg->embed_provider[0]) {
        int found = 0;
        for (size_t i = 0; i < cfg->provider_count; ++i) {
            if (nt_stricmp(cfg->providers[i].name, cfg->embed_provider) == 0) {
                if (cfg->providers[i].base_url[0]) base_url = cfg->providers[i].base_url;
                if (cfg->providers[i].api_key[0]) api_key = cfg->providers[i].api_key;
                found = 1;
                break;
            }
        }
        if (!found) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "embed_provider not found: %s", cfg->embed_provider);
            return -1;
        }
    }

    char url[768];
    if (build_embeddings_url(base_url, url, sizeof(url)) != 0) {
        set_err(errbuf, errlen, "invalid embeddings base URL");
        return -1;
    }

    const char *model = cfg->embed_model[0] ? cfg->embed_model : "text-embedding-3-small";

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    if (!mdoc) {
        set_err(errbuf, errlen, "out of memory");
        return -1;
    }
    yyjson_mut_val *root = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, root);
    yyjson_mut_obj_add_str(mdoc, root, "model", model);
    yyjson_mut_obj_add_str(mdoc, root, "input", text);

    size_t body_len = 0;
    char *body = yyjson_mut_write(mdoc, 0, &body_len);
    yyjson_mut_doc_free(mdoc);
    if (!body) {
        set_err(errbuf, errlen, "failed to serialize embedding request");
        return -1;
    }

    char auth_hdr[640];
    NtHttpHeader hdrs[2];
    size_t nh = 0;
    hdrs[nh].name = "Content-Type";
    hdrs[nh].value = "application/json";
    ++nh;
    if (api_key && api_key[0]) {
        snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", api_key);
        hdrs[nh].name = "Authorization";
        hdrs[nh].value = auth_hdr;
        ++nh;
    }

    NtHttpResponse resp;
    nt_http_response_init(&resp);
    uint32_t timeout_ms = cfg->timeout_ms > 0 ? cfg->timeout_ms : 30000u;
    int rc = nt_http_request("POST", url, hdrs, nh, body, body_len,
                             timeout_ms, cfg->verify_tls, &resp, errbuf, errlen);
    free(body);
    if (rc != 0) {
        nt_http_response_free(&resp);
        return -1;
    }
    if (resp.status_code < 200 || resp.status_code >= 300) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "embeddings HTTP %d", resp.status_code);
        nt_http_response_free(&resp);
        return -1;
    }

    yyjson_doc *doc = resp.body.data ? yyjson_read(resp.body.data, resp.body.len, 0) : NULL;
    nt_http_response_free(&resp);
    if (!doc) {
        set_err(errbuf, errlen, "invalid embeddings JSON response");
        return -1;
    }

    yyjson_val *droot = yyjson_doc_get_root(doc);
    yyjson_val *data_arr = yyjson_obj_get(droot, "data");
    yyjson_val *first = yyjson_is_arr(data_arr) ? yyjson_arr_get_first(data_arr) : NULL;
    yyjson_val *emb_arr = yyjson_is_obj(first) ? yyjson_obj_get(first, "embedding") : NULL;
    if (!yyjson_is_arr(emb_arr)) {
        yyjson_doc_free(doc);
        set_err(errbuf, errlen, "missing data[0].embedding in response");
        return -1;
    }

    size_t dims = yyjson_arr_size(emb_arr);
    if (dims == 0 || dims > NTE1_MAX_DIMS * 4u) {
        yyjson_doc_free(doc);
        set_err(errbuf, errlen, "embedding vector dims out of range");
        return -1;
    }

    float *fvec = (float *)malloc(dims * sizeof(float));
    if (!fvec) {
        yyjson_doc_free(doc);
        set_err(errbuf, errlen, "out of memory");
        return -1;
    }

    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(emb_arr, idx, max, item) {
        if (!yyjson_is_num(item)) {
            free(fvec);
            yyjson_doc_free(doc);
            set_err(errbuf, errlen, "non-numeric element in embedding vector");
            return -1;
        }
        fvec[idx] = (float)yyjson_get_num(item);
    }
    yyjson_doc_free(doc);

    rc = nt_vec_quantize_i8(fvec, dims, out);
    free(fvec);
    if (rc != 0) {
        set_err(errbuf, errlen, "failed to quantize embedding vector");
        return -1;
    }

    if (model_sig_out && sig_cap > 0) {
        snprintf(model_sig_out, sig_cap, "api:%s", model);
    }
    return 0;
}
#endif

int nt_embed_expected_sig(const NtConfig *cfg, char *sig_out, size_t sig_cap) {
    if (sig_out && sig_cap > 0) sig_out[0] = '\0';
    if (!cfg || !cfg->embed_mode[0] || nt_stricmp(cfg->embed_mode, "none") == 0) {
        return 1;
    }
    if (nt_stricmp(cfg->embed_mode, "static") == 0) {
        if (!cfg->embed_static_path[0]) return -1;
        if (sig_out && sig_cap > 0) {
            snprintf(sig_out, sig_cap, "static:%s", path_basename(cfg->embed_static_path));
        }
        return 0;
    }
    if (nt_stricmp(cfg->embed_mode, "api") == 0) {
        const char *model = cfg->embed_model[0] ? cfg->embed_model : "text-embedding-3-small";
        if (sig_out && sig_cap > 0) {
            snprintf(sig_out, sig_cap, "api:%s", model);
        }
        return 0;
    }
    return -1;
}

int nt_embed_text(const NtConfig *cfg, NtStaticEmbedModel **static_cache,
                  const char *text, NtEmbedVec *out,
                  char *model_sig_out, size_t sig_cap,
                  char *errbuf, size_t errlen) {
    if (out) {
        out->dims = 0;
        out->scale = 0.0f;
        out->data = NULL;
    }
    if (model_sig_out && sig_cap > 0) model_sig_out[0] = '\0';

    if (!cfg || !out) {
        set_err(errbuf, errlen, "invalid embed arguments");
        return -1;
    }

    if (!cfg->embed_mode[0] || nt_stricmp(cfg->embed_mode, "none") == 0) {
        return 1;
    }

    if (!text || !text[0]) {
        set_err(errbuf, errlen, "empty input text");
        return -1;
    }

    if (nt_stricmp(cfg->embed_mode, "static") == 0) {
        if (!cfg->embed_static_path[0]) {
            set_err(errbuf, errlen, "embed_static_path not configured");
            return -1;
        }

        NtStaticEmbedModel *local_model = NULL;
        NtStaticEmbedModel *m = NULL;
        if (static_cache) {
            if (*static_cache && strcmp((*static_cache)->path, cfg->embed_static_path) != 0) {
                nt_static_embed_free(*static_cache);
                *static_cache = NULL;
            }
            if (!*static_cache) {
                *static_cache = nt_static_embed_load(cfg->embed_static_path, errbuf, errlen);
                if (!*static_cache) return -1;
            }
            m = *static_cache;
        } else {
            local_model = nt_static_embed_load(cfg->embed_static_path, errbuf, errlen);
            if (!local_model) return -1;
            m = local_model;
        }

        int rc = nt_static_embed_text(m, text, out);
        if (rc != 0) {
            set_err(errbuf, errlen, "no matching vocabulary tokens in static model");
        } else if (model_sig_out && sig_cap > 0) {
            snprintf(model_sig_out, sig_cap, "static:%s", path_basename(cfg->embed_static_path));
        }

        if (local_model) nt_static_embed_free(local_model);
        return rc;
    }

    if (nt_stricmp(cfg->embed_mode, "api") == 0) {
#ifdef _WIN32
        return embed_via_api(cfg, text, out, model_sig_out, sig_cap, errbuf, errlen);
#else
        set_err(errbuf, errlen, "api embeddings require Win32");
        return -1;
#endif
    }

    if (errbuf && errlen) snprintf(errbuf, errlen, "unknown embed_mode: %s", cfg->embed_mode);
    return -1;
}
