#include "core/strbuf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void nt_sb_init(NtStrBuf *sb) {
    if (!sb) return;
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

void nt_sb_free(NtStrBuf *sb) {
    if (!sb) return;
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

void nt_sb_clear(NtStrBuf *sb) {
    if (!sb) return;
    sb->len = 0;
    if (sb->data) sb->data[0] = '\0';
}

int nt_sb_reserve(NtStrBuf *sb, size_t extra) {
    if (!sb) return -1;
    if (extra > SIZE_MAX - sb->len - 1) return -1;
    size_t needed = sb->len + extra + 1;
    if (needed <= sb->cap) return 0;

    size_t new_cap = sb->cap ? sb->cap : 64;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }

    char *p = (char *)realloc(sb->data, new_cap);
    if (!p) return -1;
    sb->data = p;
    sb->cap = new_cap;
    return 0;
}

int nt_sb_append(NtStrBuf *sb, const char *data, size_t len) {
    if (!sb) return -1;
    if (len == 0) {
        if (!sb->data) {
            if (nt_sb_reserve(sb, 0) != 0) return -1;
            sb->data[0] = '\0';
        }
        return 0;
    }
    if (!data) return -1;
    if (nt_sb_reserve(sb, len) != 0) return -1;
    memcpy(sb->data + sb->len, data, len);
    sb->len += len;
    sb->data[sb->len] = '\0';
    return 0;
}

int nt_sb_append_str(NtStrBuf *sb, const char *s) {
    if (!s) return 0;
    return nt_sb_append(sb, s, strlen(s));
}

int nt_sb_append_char(NtStrBuf *sb, char c) {
    return nt_sb_append(sb, &c, 1);
}

int nt_sb_appendf(NtStrBuf *sb, const char *fmt, ...) {
    if (!sb || !fmt) return -1;
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);

    char stack_buf[256];
    int n = vsnprintf(stack_buf, sizeof(stack_buf), fmt, ap);
    va_end(ap);

    if (n < 0) {
        va_end(ap2);
        return -1;
    }
    if ((size_t)n < sizeof(stack_buf)) {
        va_end(ap2);
        return nt_sb_append(sb, stack_buf, (size_t)n);
    }
    if (nt_sb_reserve(sb, (size_t)n) != 0) {
        va_end(ap2);
        return -1;
    }
    int n2 = vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    if (n2 < 0) return -1;
    sb->len += (size_t)n2;
    sb->data[sb->len] = '\0';
    return 0;
}

char *nt_sb_take(NtStrBuf *sb) {
    if (!sb) return NULL;
    char *out = sb->data;
    if (!out) {
        out = (char *)calloc(1, 1);
    }
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    return out;
}

char *nt_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

char *nt_strndup(const char *s, size_t len) {
    if (!s) return NULL;
    char *p = (char *)malloc(len + 1);
    if (!p) return NULL;
    if (len) memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

int nt_stricmp(const char *a, const char *b) {
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        ++a;
        ++b;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

int nt_strnicmp(const char *a, const char *b, size_t n) {
    if (n == 0) return 0;
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    for (size_t i = 0; i < n; ++i) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
    return 0;
}

/* --- Self-contained RFC 6234 SHA-256 --- */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

typedef struct {
    uint32_t h[8];
    uint64_t total_bits;
    uint8_t  buf[64];
    size_t   buf_len;
} NtSha256Ctx;

static void sha256_compress(NtSha256Ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] <<  8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i -  2], 17) ^ rotr32(w[i -  2], 19) ^ (w[i -  2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

void nt_sha256_raw(const void *data, size_t len, uint8_t out[32]) {
    NtSha256Ctx ctx;
    ctx.h[0] = 0x6a09e667u; ctx.h[1] = 0xbb67ae85u;
    ctx.h[2] = 0x3c6ef372u; ctx.h[3] = 0xa54ff53au;
    ctx.h[4] = 0x510e527fu; ctx.h[5] = 0x9b05688cu;
    ctx.h[6] = 0x1f83d9abu; ctx.h[7] = 0x5be0cd19u;
    ctx.total_bits = (uint64_t)len * 8u;
    ctx.buf_len = 0;

    const uint8_t *p = (const uint8_t *)data;
    while (len >= 64) {
        sha256_compress(&ctx, p);
        p += 64;
        len -= 64;
    }
    if (len > 0) {
        memcpy(ctx.buf, p, len);
        ctx.buf_len = len;
    }

    ctx.buf[ctx.buf_len++] = 0x80;
    if (ctx.buf_len > 56) {
        memset(ctx.buf + ctx.buf_len, 0, 64 - ctx.buf_len);
        sha256_compress(&ctx, ctx.buf);
        ctx.buf_len = 0;
    }
    memset(ctx.buf + ctx.buf_len, 0, 56 - ctx.buf_len);
    for (int i = 0; i < 8; ++i) {
        ctx.buf[56 + i] = (uint8_t)(ctx.total_bits >> (56 - 8 * i));
    }
    sha256_compress(&ctx, ctx.buf);

    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = (uint8_t)(ctx.h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx.h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx.h[i] >>  8);
        out[i * 4 + 3] = (uint8_t)(ctx.h[i]);
    }
}

void nt_sha256_hex(const void *data, size_t len, char out_hex[65]) {
    static const char hex[] = "0123456789abcdef";
    uint8_t digest[32];
    nt_sha256_raw(data, len, digest);
    for (int i = 0; i < 32; ++i) {
        out_hex[i * 2 + 0] = hex[(digest[i] >> 4) & 0x0fu];
        out_hex[i * 2 + 1] = hex[digest[i] & 0x0fu];
    }
    out_hex[64] = '\0';
}

int nt_normalize_line_endings(const char *src, size_t src_len, int to_crlf, NtStrBuf *out) {
    if (!out) return -1;
    if (src_len == 0) return nt_sb_append(out, "", 0);
    if (!src) return -1;
    if (!to_crlf) {
        return nt_sb_append(out, src, src_len);
    }
    if (nt_sb_reserve(out, src_len) != 0) return -1;
    for (size_t i = 0; i < src_len; ++i) {
        char c = src[i];
        if (c == '\n' && (i == 0 || src[i - 1] != '\r')) {
            if (nt_sb_append_char(out, '\r') != 0) return -1;
        }
        if (nt_sb_append_char(out, c) != 0) return -1;
    }
    return 0;
}

int nt_is_opaque_reasoning(const char *s, size_t len) {
    if (!s || len == 0) return 0;
    if ((len >= 4 && memcmp(s, "rt1.", 4) == 0) ||
        (len >= 5 && memcmp(s, "gAAAA", 5) == 0)) {
        return 1;
    }
    if (len < 48) return 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        int ok = (isalnum(c) || c == '+' || c == '/' || c == '=' ||
                  c == '.' || c == '_' || c == '-');
        if (!ok) return 0;
    }
    return 1;
}

int nt_base64_encode(const void *data, size_t len, NtStrBuf *out) {
    static const char B64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (!out) return -1;
    if (len == 0) return nt_sb_append(out, "", 0);
    if (!data) return -1;

    size_t out_len = ((len + 2u) / 3u) * 4u;
    if (nt_sb_reserve(out, out_len) != 0) return -1;

    const unsigned char *p = (const unsigned char *)data;
    size_t i = 0;
    while (i < len) {
        size_t rem = len - i;
        uint32_t a = p[i];
        uint32_t b = (rem > 1) ? p[i + 1] : 0;
        uint32_t c = (rem > 2) ? p[i + 2] : 0;
        uint32_t triple = (a << 16) | (b << 8) | c;

        char quad[4];
        quad[0] = B64[(triple >> 18) & 0x3fu];
        quad[1] = B64[(triple >> 12) & 0x3fu];
        quad[2] = (rem > 1) ? B64[(triple >> 6) & 0x3fu] : '=';
        quad[3] = (rem > 2) ? B64[triple & 0x3fu] : '=';
        nt_sb_append(out, quad, 4);
        i += 3;
    }
    return 0;
}

static void trim_path_seg(const char *s, size_t len, const char **out_p, size_t *out_len) {
    while (len > 0 && (*s == ' ' || *s == '\t')) { ++s; --len; }
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) --len;
    if (len >= 2 && s[0] == '"' && s[len - 1] == '"') {
        ++s;
        len -= 2;
        while (len > 0 && (*s == ' ' || *s == '\t')) { ++s; --len; }
        while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) --len;
    }
    while (len > 0 && (s[len - 1] == '\\' || s[len - 1] == '/')) {
        --len;
    }
    *out_p = s;
    *out_len = len;
}

int nt_path_append_if_missing(const char *existing, const char *dir, NtStrBuf *out) {
    if (!out || !dir) return -1;
    const char *nd = NULL;
    size_t nd_len = 0;
    trim_path_seg(dir, strlen(dir), &nd, &nd_len);
    if (nd_len == 0) return -1;

    const char *ex = existing ? existing : "";
    size_t ex_len = strlen(ex);

    size_t pos = 0;
    while (pos <= ex_len) {
        const char *semi = strchr(ex + pos, ';');
        size_t slen = semi ? (size_t)(semi - (ex + pos)) : (ex_len - pos);
        const char *np = NULL;
        size_t np_len = 0;
        trim_path_seg(ex + pos, slen, &np, &np_len);
        if (np_len == nd_len && nt_strnicmp(np, nd, nd_len) == 0) {
            nt_sb_clear(out);
            if (ex_len > 0) nt_sb_append(out, ex, ex_len);
            else nt_sb_append(out, "", 0);
            return 0;
        }
        if (!semi) break;
        pos = (size_t)(semi - ex) + 1;
    }

    nt_sb_clear(out);
    if (ex_len > 0) {
        nt_sb_append(out, ex, ex_len);
        if (ex[ex_len - 1] != ';') {
            nt_sb_append_char(out, ';');
        }
    }
    nt_sb_append(out, nd, nd_len);
    return 1;
}
