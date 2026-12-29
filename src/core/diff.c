#include "core/diff.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

#define MAX_LCS_CELLS 1500000u
#define MAX_DISPLAY_LINES 400u
#define MAX_FALLBACK_LINES 200u

typedef struct DiffLine {
    const char *ptr;
    size_t len;
} DiffLine;

typedef struct DiffOp {
    char tag;       /* ' ', '-', '+' */
    size_t old_idx; /* 0-based line index in old (valid for ' ' and '-') */
    size_t new_idx; /* 0-based line index in new (valid for ' ' and '+') */
} DiffOp;

static int line_eq(DiffLine a, DiffLine b) {
    return (a.len == b.len) && (a.len == 0 || memcmp(a.ptr, b.ptr, a.len) == 0);
}

static int split_lines(const char *data, size_t len, DiffLine **out_lines, size_t *out_count) {
    *out_lines = NULL;
    *out_count = 0;
    if (!data || len == 0) return 0;

    size_t cap = 64;
    DiffLine *lines = (DiffLine *)malloc(cap * sizeof(DiffLine));
    if (!lines) return -1;

    size_t count = 0;
    size_t pos = 0;
    while (pos < len) {
        const char *nl = (const char *)memchr(data + pos, '\n', len - pos);
        size_t end = nl ? (size_t)(nl - data) : len;
        size_t llen = end - pos;
        if (llen > 0 && data[pos + llen - 1] == '\r') {
            --llen;
        }
        if (count >= cap) {
            size_t nc = cap * 2;
            DiffLine *tmp = (DiffLine *)realloc(lines, nc * sizeof(DiffLine));
            if (!tmp) {
                free(lines);
                return -1;
            }
            lines = tmp;
            cap = nc;
        }
        lines[count].ptr = data + pos;
        lines[count].len = llen;
        ++count;
        pos = nl ? (end + 1) : len;
    }

    *out_lines = lines;
    *out_count = count;
    return 0;
}

static void append_diff_line(NtStrBuf *out, char tag, DiffLine ln) {
    nt_sb_append_char(out, tag);
    if (ln.len > 0) nt_sb_append(out, ln.ptr, ln.len);
    nt_sb_append_char(out, '\n');
}

int nt_diff_unified(const char *label,
                    const char *old_data, size_t old_len, int old_existed,
                    const char *new_data, size_t new_len, int new_existed,
                    int context_lines,
                    NtStrBuf *out) {
    if (!out) return -1;
    if (context_lines <= 0) context_lines = 3;
    if (!label || !label[0]) label = "file";

    /* Binary detection */
    if ((old_existed && old_data && old_len > 0 && memchr(old_data, '\0', old_len) != NULL) ||
        (new_existed && new_data && new_len > 0 && memchr(new_data, '\0', new_len) != NULL)) {
        nt_sb_appendf(out, "--- a/%s\n+++ b/%s\n[binary file: before %lu bytes, current %lu bytes]\n",
                      label, label,
                      (unsigned long)(old_existed ? old_len : 0),
                      (unsigned long)(new_existed ? new_len : 0));
        return 0;
    }

    /* Identical check */
    if (old_existed == new_existed &&
        old_len == new_len &&
        (old_len == 0 || (old_data && new_data && memcmp(old_data, new_data, old_len) == 0))) {
        nt_sb_append_str(out, "No differences (current file matches backup).\n");
        return 0;
    }

    DiffLine *old_lines = NULL, *new_lines = NULL;
    size_t old_n = 0, new_n = 0;

    if (old_existed && split_lines(old_data, old_len, &old_lines, &old_n) != 0) {
        return -1;
    }
    if (new_existed && split_lines(new_data, new_len, &new_lines, &new_n) != 0) {
        free(old_lines);
        return -1;
    }

    /* New file */
    if (!old_existed && new_existed) {
        nt_sb_appendf(out, "--- /dev/null\n+++ b/%s\n", label);
        if (new_n == 0) {
            nt_sb_append_str(out, "@@ -0,0 +0,0 @@ (empty file)\n");
        } else {
            nt_sb_appendf(out, "@@ -0,0 +1,%lu @@\n", (unsigned long)new_n);
            size_t show = (new_n > MAX_DISPLAY_LINES) ? MAX_DISPLAY_LINES : new_n;
            for (size_t i = 0; i < show; ++i) {
                append_diff_line(out, '+', new_lines[i]);
            }
            if (new_n > show) {
                nt_sb_appendf(out, "+ ... (%lu more lines)\n", (unsigned long)(new_n - show));
            }
        }
        free(old_lines);
        free(new_lines);
        return 0;
    }

    /* Deleted file */
    if (old_existed && !new_existed) {
        nt_sb_appendf(out, "--- a/%s\n+++ /dev/null\n", label);
        if (old_n == 0) {
            nt_sb_append_str(out, "@@ -0,0 +0,0 @@ (empty file deleted)\n");
        } else {
            nt_sb_appendf(out, "@@ -1,%lu +0,0 @@\n", (unsigned long)old_n);
            size_t show = (old_n > MAX_DISPLAY_LINES) ? MAX_DISPLAY_LINES : old_n;
            for (size_t i = 0; i < show; ++i) {
                append_diff_line(out, '-', old_lines[i]);
            }
            if (old_n > show) {
                nt_sb_appendf(out, "- ... (%lu more lines)\n", (unsigned long)(old_n - show));
            }
        }
        free(old_lines);
        free(new_lines);
        return 0;
    }

    /* Both existed: trim common prefix and suffix first. */
    size_t prefix = 0;
    while (prefix < old_n && prefix < new_n && line_eq(old_lines[prefix], new_lines[prefix])) {
        ++prefix;
    }

    size_t suffix = 0;
    while (suffix < (old_n - prefix) && suffix < (new_n - prefix) &&
           line_eq(old_lines[old_n - 1 - suffix], new_lines[new_n - 1 - suffix])) {
        ++suffix;
    }

    size_t m = old_n - prefix - suffix;
    size_t n = new_n - prefix - suffix;

    if (m == 0 && n == 0) {
        nt_sb_append_str(out, "No text differences (line endings may differ).\n");
        free(old_lines);
        free(new_lines);
        return 0;
    }

    nt_sb_appendf(out, "--- a/%s\n+++ b/%s\n", label, label);

    size_t cells = (m + 1) * (n + 1);
    int use_lcs = (m < 65000 && n < 65000 && cells <= MAX_LCS_CELLS);
    uint16_t *dp = NULL;
    if (use_lcs) {
        dp = (uint16_t *)calloc(cells, sizeof(uint16_t));
        if (!dp) use_lcs = 0;
    }

    if (!use_lcs) {
        /* Bounded fallback for huge rewrites */
        size_t ctx_before = (prefix > (size_t)context_lines) ? (size_t)context_lines : prefix;
        size_t ctx_after = (suffix > (size_t)context_lines) ? (size_t)context_lines : suffix;
        size_t os = prefix - ctx_before;
        size_t ns = prefix - ctx_before;
        nt_sb_appendf(out, "@@ -%lu,%lu +%lu,%lu @@ (large diff truncated)\n",
                      (unsigned long)(os + 1), (unsigned long)(ctx_before + m + ctx_after),
                      (unsigned long)(ns + 1), (unsigned long)(ctx_before + n + ctx_after));
        for (size_t i = os; i < prefix; ++i) append_diff_line(out, ' ', old_lines[i]);
        size_t sm = (m > MAX_FALLBACK_LINES) ? MAX_FALLBACK_LINES : m;
        for (size_t i = 0; i < sm; ++i) append_diff_line(out, '-', old_lines[prefix + i]);
        if (m > sm) nt_sb_appendf(out, "- ... (%lu more removed lines)\n", (unsigned long)(m - sm));
        size_t sn = (n > MAX_FALLBACK_LINES) ? MAX_FALLBACK_LINES : n;
        for (size_t j = 0; j < sn; ++j) append_diff_line(out, '+', new_lines[prefix + j]);
        if (n > sn) nt_sb_appendf(out, "+ ... (%lu more added lines)\n", (unsigned long)(n - sn));
        for (size_t i = 0; i < ctx_after; ++i) append_diff_line(out, ' ', old_lines[prefix + m + i]);
        free(old_lines);
        free(new_lines);
        return 0;
    }

    /* Fill bottom-up LCS DP table on middle slice [prefix..prefix+m), [prefix..prefix+n). */
    size_t stride = n + 1;
    for (size_t i = m; i-- > 0; ) {
        for (size_t j = n; j-- > 0; ) {
            if (line_eq(old_lines[prefix + i], new_lines[prefix + j])) {
                dp[i * stride + j] = (uint16_t)(dp[(i + 1) * stride + (j + 1)] + 1);
            } else {
                uint16_t down = dp[(i + 1) * stride + j];
                uint16_t right = dp[i * stride + (j + 1)];
                dp[i * stride + j] = (down >= right) ? down : right;
            }
        }
    }

    /* Build full edit op array for prefix (keep last ctx), middle (DP), suffix (keep first ctx). */
    size_t ops_cap = (size_t)context_lines * 2 + m + n + 8;
    DiffOp *ops = (DiffOp *)malloc(ops_cap * sizeof(DiffOp));
    if (!ops) {
        free(dp);
        free(old_lines);
        free(new_lines);
        return -1;
    }
    size_t ops_n = 0;

    size_t pre_start = (prefix > (size_t)context_lines) ? (prefix - (size_t)context_lines) : 0;
    for (size_t p = pre_start; p < prefix; ++p) {
        ops[ops_n].tag = ' ';
        ops[ops_n].old_idx = p;
        ops[ops_n].new_idx = p;
        ++ops_n;
    }

    size_t i = 0, j = 0;
    while (i < m || j < n) {
        if (i < m && j < n && line_eq(old_lines[prefix + i], new_lines[prefix + j])) {
            ops[ops_n].tag = ' ';
            ops[ops_n].old_idx = prefix + i;
            ops[ops_n].new_idx = prefix + j;
            ++ops_n;
            ++i;
            ++j;
        } else if (i < m && (j == n || dp[(i + 1) * stride + j] >= dp[i * stride + (j + 1)])) {
            ops[ops_n].tag = '-';
            ops[ops_n].old_idx = prefix + i;
            ops[ops_n].new_idx = prefix + j;
            ++ops_n;
            ++i;
        } else {
            ops[ops_n].tag = '+';
            ops[ops_n].old_idx = prefix + i;
            ops[ops_n].new_idx = prefix + j;
            ++ops_n;
            ++j;
        }
    }
    free(dp);

    size_t suf_keep = (suffix > (size_t)context_lines) ? (size_t)context_lines : suffix;
    for (size_t s = 0; s < suf_keep; ++s) {
        ops[ops_n].tag = ' ';
        ops[ops_n].old_idx = prefix + m + s;
        ops[ops_n].new_idx = prefix + n + s;
        ++ops_n;
    }

    /* Emit unified hunks grouping edits separated by <= 2 * context_lines unchanged lines. */
    size_t pos = 0;
    while (pos < ops_n) {
        while (pos < ops_n && ops[pos].tag == ' ') ++pos;
        if (pos >= ops_n) break;

        size_t h_start = (pos > (size_t)context_lines) ? (pos - (size_t)context_lines) : 0;
        size_t h_end = pos;
        size_t run_ctx = 0;
        while (h_end < ops_n) {
            if (ops[h_end].tag != ' ') {
                run_ctx = 0;
            } else {
                ++run_ctx;
                if (run_ctx > (size_t)context_lines * 2) {
                    /* Look ahead to see if there's another edit; if not, stop here. */
                    break;
                }
            }
            ++h_end;
        }
        /* Trim trailing context down to context_lines. */
        if (h_end > 0) {
            size_t tail = 0;
            while (tail < h_end && ops[h_end - 1 - tail].tag == ' ') ++tail;
            if (tail > (size_t)context_lines) {
                h_end -= (tail - (size_t)context_lines);
            }
        }
        if (h_end <= h_start) {
            ++pos;
            continue;
        }

        size_t old_count = 0, new_count = 0;
        for (size_t k = h_start; k < h_end; ++k) {
            if (ops[k].tag == ' ' || ops[k].tag == '-') ++old_count;
            if (ops[k].tag == ' ' || ops[k].tag == '+') ++new_count;
        }
        size_t old_start = ops[h_start].old_idx + (old_count > 0 ? 1 : 0);
        size_t new_start = ops[h_start].new_idx + (new_count > 0 ? 1 : 0);
        nt_sb_appendf(out, "@@ -%lu,%lu +%lu,%lu @@\n",
                      (unsigned long)old_start, (unsigned long)old_count,
                      (unsigned long)new_start, (unsigned long)new_count);

        for (size_t k = h_start; k < h_end; ++k) {
            if (ops[k].tag == ' ') append_diff_line(out, ' ', old_lines[ops[k].old_idx]);
            else if (ops[k].tag == '-') append_diff_line(out, '-', old_lines[ops[k].old_idx]);
            else append_diff_line(out, '+', new_lines[ops[k].new_idx]);
        }

        pos = h_end;
    }

    free(ops);
    free(old_lines);
    free(new_lines);
    return 0;
}

int nt_diff_format_reg_snapshot(const char *target_key,
                                int before_existed,
                                const char *before_json,
                                NtStrBuf *out) {
    if (!out) return -1;
    nt_sb_appendf(out, "Registry target: %s\n", (target_key && target_key[0]) ? target_key : "(unknown)");

    if (!before_existed) {
        nt_sb_append_str(out,
                         "Before state:    did not exist\n"
                         "Restore action:  delete this registry value.\n");
        if (before_json && before_json[0]) {
            nt_sb_appendf(out, "\nMetadata:\n%s\n", before_json);
        }
        return 0;
    }

    nt_sb_append_str(out,
                     "Before state:    existed\n"
                     "Restore action:  restore exact type and raw bytes below.\n\n");

    if (!before_json || !before_json[0]) {
        nt_sb_append_str(out, "(no snapshot JSON recorded)\n");
        return 0;
    }

    yyjson_doc *doc = yyjson_read(before_json, strlen(before_json), 0);
    if (!doc) {
        nt_sb_appendf(out, "Raw snapshot:\n%s\n", before_json);
        return 0;
    }

    char *pretty = yyjson_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
    yyjson_doc_free(doc);
    if (pretty) {
        nt_sb_append_str(out, pretty);
        nt_sb_append_char(out, '\n');
        free(pretty);
    } else {
        nt_sb_appendf(out, "%s\n", before_json);
    }
    return 0;
}
