#ifndef NTCODE_STRBUF_H
#define NTCODE_STRBUF_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtStrBuf {
    char *data;
    size_t len;
    size_t cap;
} NtStrBuf;

void nt_sb_init(NtStrBuf *sb);
void nt_sb_free(NtStrBuf *sb);
void nt_sb_clear(NtStrBuf *sb);
int  nt_sb_reserve(NtStrBuf *sb, size_t extra);
int  nt_sb_append(NtStrBuf *sb, const char *data, size_t len);
int  nt_sb_append_str(NtStrBuf *sb, const char *s);
int  nt_sb_append_char(NtStrBuf *sb, char c);
int  nt_sb_appendf(NtStrBuf *sb, const char *fmt, ...);
char *nt_sb_take(NtStrBuf *sb);

/* Portable helpers (avoid CRT divergences across Win2K msvcrt and POSIX). */
char *nt_strdup(const char *s);
char *nt_strndup(const char *s, size_t len);
int   nt_stricmp(const char *a, const char *b);
int   nt_strnicmp(const char *a, const char *b, size_t n);

/* Self-contained RFC 6234 SHA-256 -> 64 lowercase hex chars + NUL. */
void nt_sha256_raw(const void *data, size_t len, uint8_t out[32]);
void nt_sha256_hex(const void *data, size_t len, char out_hex[65]);

/* Normalize line endings: when to_crlf != 0 converts bare LF -> CRLF without doubling CRLF. */
int nt_normalize_line_endings(const char *src, size_t src_len, int to_crlf, NtStrBuf *out);

/* Return 1 if reasoning_content looks like an opaque/encrypted ciphertext blob (e.g. rt1.1.<b64>). */
int nt_is_opaque_reasoning(const char *s, size_t len);

/* Standard RFC 4648 base64 encoder (appends encoded ASCII to out). */
int nt_base64_encode(const void *data, size_t len, NtStrBuf *out);

/*
 * Append dir to a semicolon-delimited Windows PATH string if not already present.
 * Compares trimmed, unquoted, trailing-slash-stripped segments case-insensitively.
 * Returns: 1 = appended, 0 = already present (existing copied to out), -1 = error.
 */
int nt_path_append_if_missing(const char *existing, const char *dir, NtStrBuf *out);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_STRBUF_H */
