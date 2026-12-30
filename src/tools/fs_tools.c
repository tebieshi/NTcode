#include "tools/fs_tools.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define PCRE2_CODE_UNIT_WIDTH 8
#include "pcre2.h"
#include "yyjson.h"

#include "core/md_lite.h"
#include "platform/utf.h"
#include "tools/vision_tools.h"

#define FS_MAX_READ_BYTES     32768u
#define FS_DEFAULT_MAX_LINES  250
#define FS_MAX_GREP_FILE_SIZE (2u * 1024u * 1024u)
#define FS_DEFAULT_MAX_GLOB   200
#define FS_DEFAULT_MAX_GREP   100

#ifndef FILE_ATTRIBUTE_REPARSE_POINT
#define FILE_ATTRIBUTE_REPARSE_POINT 0x00000400
#endif

static char *make_error_json(const char *msg) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    yyjson_mut_obj_add_str(doc, root, "error", msg ? msg : "unknown error");
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

static int is_binary_buffer(const unsigned char *buf, size_t len) {
    size_t check = (len < 8192) ? len : 8192;
    for (size_t i = 0; i < check; ++i) {
        if (buf[i] == 0) return 1;
    }
    return 0;
}

int nt_fs_read_raw(const char *path, unsigned char **data_out, size_t *len_out) {
    if (!path || !data_out || !len_out) return -1;
    *data_out = NULL;
    *len_out = 0;

    wchar_t *wpath = nt_utf8_to_utf16(path);
    if (!wpath) return -1;

    HANDLE h = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);
    if (h == INVALID_HANDLE_VALUE) return -1;

    DWORD hi = 0;
    DWORD lo = GetFileSize(h, &hi);
    if (lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) {
        CloseHandle(h);
        return -1;
    }
    if (hi > 0 || lo > (16u * 1024u * 1024u)) {
        CloseHandle(h);
        return -2; /* file too large (> 16 MB) */
    }

    unsigned char *buf = (unsigned char *)malloc((size_t)lo + 1);
    if (!buf) {
        CloseHandle(h);
        return -1;
    }

    size_t total = 0;
    while (total < (size_t)lo) {
        DWORD got = 0;
        if (!ReadFile(h, buf + total, (DWORD)((size_t)lo - total), &got, NULL)) {
            free(buf);
            CloseHandle(h);
            return -1;
        }
        if (got == 0) break;
        total += got;
    }
    CloseHandle(h);
    buf[total] = '\0';
    *data_out = buf;
    *len_out = total;
    return 0;
}

int nt_fs_mkdirs(const char *dir_path) {
    if (!dir_path || !*dir_path) return 0;
    char tmp[MAX_PATH * 2];
    size_t n = strlen(dir_path);
    if (n >= sizeof(tmp)) return -1;
    memcpy(tmp, dir_path, n + 1);

    for (size_t i = 0; tmp[i]; ++i) {
        if (tmp[i] == '/') tmp[i] = '\\';
    }
    while (n > 0 && tmp[n - 1] == '\\') {
        if (n == 3 && isalpha((unsigned char)tmp[0]) && tmp[1] == ':') break;
        tmp[--n] = '\0';
    }

    size_t start = 0;
    if (isalpha((unsigned char)tmp[0]) && tmp[1] == ':' && tmp[2] == '\\') start = 3;
    else if (tmp[0] == '\\') start = 1;

    for (size_t i = start; tmp[i]; ++i) {
        if (tmp[i] == '\\') {
            tmp[i] = '\0';
            wchar_t *w = nt_utf8_to_utf16(tmp);
            if (w) {
                CreateDirectoryW(w, NULL);
                free(w);
            }
            tmp[i] = '\\';
        }
    }
    wchar_t *wfull = nt_utf8_to_utf16(tmp);
    if (wfull) {
        DWORD attr = GetFileAttributesW(wfull);
        if (attr == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(wfull, NULL)) {
                DWORD err = GetLastError();
                free(wfull);
                return (err == ERROR_ALREADY_EXISTS) ? 0 : -1;
            }
        }
        free(wfull);
    }
    return 0;
}

static int ensure_parent_dir(const char *file_path) {
    const char *ls1 = strrchr(file_path, '\\');
    const char *ls2 = strrchr(file_path, '/');
    const char *sep = (ls1 > ls2) ? ls1 : ls2;
    if (!sep || sep == file_path) return 0;
    /* Don't mkdir "C:" alone */
    if ((sep - file_path) == 2 && isalpha((unsigned char)file_path[0]) && file_path[1] == ':') return 0;

    char *dir = nt_strndup(file_path, (size_t)(sep - file_path));
    if (!dir) return -1;
    int rc = nt_fs_mkdirs(dir);
    free(dir);
    return rc;
}

int nt_fs_write_raw(const char *path, const void *data, size_t len) {
    if (!path) return -1;
    ensure_parent_dir(path);

    wchar_t *wpath = nt_utf8_to_utf16(path);
    if (!wpath) return -1;

    HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);
    if (h == INVALID_HANDLE_VALUE) return -1;

    const unsigned char *p = (const unsigned char *)data;
    size_t sent = 0;
    while (sent < len) {
        DWORD chunk = (len - sent > 1048576u) ? 1048576u : (DWORD)(len - sent);
        DWORD wr = 0;
        if (!WriteFile(h, p + sent, chunk, &wr, NULL) || wr == 0) {
            CloseHandle(h);
            return -1;
        }
        sent += wr;
    }
    CloseHandle(h);
    return 0;
}

int nt_fs_delete_raw(const char *path) {
    if (!path) return -1;
    wchar_t *wpath = nt_utf8_to_utf16(path);
    if (!wpath) return -1;
    BOOL ok = DeleteFileW(wpath);
    free(wpath);
    return ok ? 0 : -1;
}

int nt_fs_get_cwd(char *out, size_t out_len) {
    wchar_t wcwd[MAX_PATH * 2];
    DWORD n = GetCurrentDirectoryW((DWORD)(sizeof(wcwd) / sizeof(wcwd[0])), wcwd);
    if (n == 0 || n >= sizeof(wcwd) / sizeof(wcwd[0])) return -1;
    char *u = nt_utf16_to_utf8(wcwd);
    if (!u) return -1;
    snprintf(out, out_len, "%s", u);
    free(u);
    return 0;
}

int nt_fs_get_exe_path(char *out, size_t out_len) {
    wchar_t wp[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, wp, (DWORD)(sizeof(wp) / sizeof(wp[0])));
    if (n == 0 || n >= sizeof(wp) / sizeof(wp[0])) return -1;
    char *u = nt_utf16_to_utf8(wp);
    if (!u) return -1;
    snprintf(out, out_len, "%s", u);
    free(u);
    return 0;
}

int nt_fs_get_exe_dir(char *out, size_t out_len) {
    if (nt_fs_get_exe_path(out, out_len) != 0) return -1;
    char *sep = strrchr(out, '\\');
    if (sep) *sep = '\0';
    return 0;
}

static void resolve_abs_path(const char *path, char *out, size_t out_len) {
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) {
        snprintf(out, out_len, "%s", path);
        return;
    }
    wchar_t wfull[MAX_PATH * 2];
    DWORD n = GetFullPathNameW(wp, (DWORD)(sizeof(wfull) / sizeof(wfull[0])), wfull, NULL);
    free(wp);
    if (n > 0 && n < sizeof(wfull) / sizeof(wfull[0])) {
        char *u = nt_utf16_to_utf8(wfull);
        if (u) {
            snprintf(out, out_len, "%s", u);
            free(u);
            return;
        }
    }
    snprintf(out, out_len, "%s", path);
}

int nt_fs_restore_cb(const char *target_path,
                     int before_existed,
                     const void *blob_data,
                     size_t blob_len,
                     void *ctx) {
    (void)ctx;
    if (before_existed) {
        return nt_fs_write_raw(target_path, blob_data ? blob_data : "", blob_len);
    }
    return nt_fs_delete_raw(target_path);
}

/* --- Glob matching (case-insensitive for Windows paths) --- */

static int glob_match_ci(const char *pat, const char *str) {
    while (*pat && *str) {
        if (pat[0] == '*' && pat[1] == '*') {
            while (pat[0] == '*' && pat[1] == '*') ++pat;
            if (*pat == '*' ) ++pat;
            if (*pat == '/' || *pat == '\\') ++pat;
            if (!*pat) return 1;
            for (const char *s = str; *s; ++s) {
                if (glob_match_ci(pat, s)) return 1;
            }
            return glob_match_ci(pat, str + strlen(str));
        }
        if (*pat == '*') {
            ++pat;
            if (!*pat) return strchr(str, '\\') == NULL && strchr(str, '/') == NULL ? 1 : 0;
            for (const char *s = str; ; ++s) {
                if (glob_match_ci(pat, s)) return 1;
                if (!*s || *s == '\\' || *s == '/') break;
            }
            return 0;
        }
        if (*pat == '?') {
            if (*str == '\\' || *str == '/') return 0;
            ++pat;
            ++str;
            continue;
        }
        char cp = (*pat == '/') ? '\\' : (char)tolower((unsigned char)*pat);
        char cs = (*str == '/') ? '\\' : (char)tolower((unsigned char)*str);
        if (cp != cs) return 0;
        ++pat;
        ++str;
    }
    while (*pat == '*') ++pat;
    return (*pat == '\0' && *str == '\0');
}

static int glob_match_path_or_base(const char *pat, const char *rel_path, const char *base_name) {
    if (!pat || !*pat) return 1;
    if (strchr(pat, '/') || strchr(pat, '\\')) {
        return glob_match_ci(pat, rel_path);
    }
    return glob_match_ci(pat, base_name);
}

static int should_skip_dir(const char *name) {
    return (nt_stricmp(name, ".git") == 0 ||
            nt_stricmp(name, "build") == 0 ||
            nt_stricmp(name, "node_modules") == 0 ||
            nt_stricmp(name, ".ntcode") == 0);
}

/* --- fs_read --- */

static int is_supported_image_buffer(const char *path, const unsigned char *buf, size_t len) {
    if (len >= 8 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') return 1;
    if (len >= 2 && buf[0] == 'B' && buf[1] == 'M') return 1;
    if (len >= 3 && buf[0] == 0xFF && buf[1] == 0xD8 && buf[2] == 0xFF) return 1;
    if (len >= 6 && buf[0] == 'G' && buf[1] == 'I' && buf[2] == 'F' && buf[3] == '8' &&
        (buf[4] == '7' || buf[4] == '9') && buf[5] == 'a') return 1;
    if (path && nt_md_is_local_image_target(path, strlen(path), NULL, 0)) return 1;
    return 0;
}

char *nt_tool_fs_read(const char *args_json,
                      NtStrBuf *attached_image_url_out,
                      char *attached_label_out,
                      size_t attached_label_sz) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_error_json("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *pv = yyjson_obj_get(root, "path");
    if (!yyjson_is_str(pv)) {
        yyjson_doc_free(doc);
        return make_error_json("missing required string parameter: path");
    }
    const char *path = yyjson_get_str(pv);
    int start_line = 1;
    int end_line = 0;
    yyjson_val *sv = yyjson_obj_get(root, "start_line");
    yyjson_val *ev = yyjson_obj_get(root, "end_line");
    if (yyjson_is_int(sv) && yyjson_get_int(sv) >= 1) start_line = (int)yyjson_get_int(sv);
    if (yyjson_is_int(ev) && yyjson_get_int(ev) >= 1) end_line = (int)yyjson_get_int(ev);

    unsigned char *raw = NULL;
    size_t raw_len = 0;
    int rrc = nt_fs_read_raw(path, &raw, &raw_len);
    if (rrc == -2) {
        yyjson_doc_free(doc);
        return make_error_json("file exceeds 16 MB read limit");
    }
    if (rrc != 0) {
        char ebuf[320];
        snprintf(ebuf, sizeof(ebuf), "cannot read file: %s", path);
        yyjson_doc_free(doc);
        return make_error_json(ebuf);
    }
    if (is_supported_image_buffer(path, raw, raw_len)) {
        char *ires = nt_vision_attach_image_bytes(path, raw, raw_len,
                                                  attached_image_url_out,
                                                  attached_label_out,
                                                  attached_label_sz);
        free(raw);
        yyjson_doc_free(doc);
        return ires;
    }
    if (is_binary_buffer(raw, raw_len)) {
        free(raw);
        yyjson_doc_free(doc);
        return make_error_json("file appears to be binary");
    }

    int effective_end = (end_line > 0) ? end_line : (start_line + FS_DEFAULT_MAX_LINES - 1);
    NtStrBuf out;
    nt_sb_init(&out);
    int line_no = 1;
    int total_lines = 0;
    int truncated = 0;
    size_t pos = 0;
    while (pos <= raw_len) {
        if (pos == raw_len && raw_len > 0 && raw[raw_len - 1] == '\n') break;
        size_t nl = pos;
        while (nl < raw_len && raw[nl] != '\n') ++nl;
        size_t llen = nl - pos;
        if (llen > 0 && raw[pos + llen - 1] == '\r') --llen;
        total_lines = line_no;

        if (line_no >= start_line && line_no <= effective_end) {
            if (out.len + llen + 16 <= FS_MAX_READ_BYTES) {
                nt_sb_appendf(&out, "%d| ", line_no);
                nt_sb_append(&out, (const char *)(raw + pos), llen);
                nt_sb_append_char(&out, '\n');
            } else {
                truncated = 1;
            }
        } else if (line_no > effective_end) {
            truncated = 1;
        }
        if (nl == raw_len) break;
        pos = nl + 1;
        ++line_no;
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "path", path);
    yyjson_mut_obj_add_int(mdoc, mroot, "total_lines", total_lines);
    yyjson_mut_obj_add_int(mdoc, mroot, "start_line", start_line);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", truncated != 0);
    yyjson_mut_obj_add_str(mdoc, mroot, "content", out.data ? out.data : "");

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    nt_sb_free(&out);
    free(raw);
    yyjson_doc_free(doc);
    return res;
}

/* --- fs_edit --- */

static size_t count_occurrences(const char *hay, size_t hay_len, const char *needle, size_t needle_len) {
    if (needle_len == 0 || hay_len < needle_len) return 0;
    size_t count = 0;
    size_t pos = 0;
    while (pos <= hay_len - needle_len) {
        const char *hit = (const char *)memchr(hay + pos, needle[0], hay_len - needle_len - pos + 1);
        if (!hit) break;
        size_t idx = (size_t)(hit - hay);
        if (memcmp(hit, needle, needle_len) == 0) {
            ++count;
            pos = idx + needle_len;
        } else {
            pos = idx + 1;
        }
    }
    return count;
}

char *nt_tool_fs_edit(const char *args_json, NtStore *store, const char *session_id, int turn_id, int *seq_io) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_error_json("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *pv = yyjson_obj_get(root, "path");
    yyjson_val *ov = yyjson_obj_get(root, "old_text");
    yyjson_val *nv = yyjson_obj_get(root, "new_text");
    yyjson_val *rv = yyjson_obj_get(root, "replace_all");
    if (!yyjson_is_str(pv) || !yyjson_is_str(ov) || !yyjson_is_str(nv)) {
        yyjson_doc_free(doc);
        return make_error_json("fs_edit requires string parameters: path, old_text, new_text");
    }
    const char *path = yyjson_get_str(pv);
    const char *old_text = yyjson_get_str(ov);
    size_t old_len = yyjson_get_len(ov);
    const char *new_text = yyjson_get_str(nv);
    size_t new_len = yyjson_get_len(nv);
    int replace_all = yyjson_is_bool(rv) ? (yyjson_get_bool(rv) ? 1 : 0) : 0;

    if (old_len == 0) {
        yyjson_doc_free(doc);
        return make_error_json("old_text must not be empty");
    }

    char abs_path[MAX_PATH * 2];
    resolve_abs_path(path, abs_path, sizeof(abs_path));

    unsigned char *raw = NULL;
    size_t raw_len = 0;
    if (nt_fs_read_raw(abs_path, &raw, &raw_len) != 0) {
        char ebuf[320];
        snprintf(ebuf, sizeof(ebuf), "cannot read file: %s", abs_path);
        yyjson_doc_free(doc);
        return make_error_json(ebuf);
    }

    size_t hits = count_occurrences((const char *)raw, raw_len, old_text, old_len);
    char *alt_old = NULL;
    char *alt_new = NULL;
    const char *use_old = old_text;
    size_t use_old_len = old_len;
    const char *use_new = new_text;
    size_t use_new_len = new_len;

    /* If file uses CRLF and model passed LF-only snippets, adapt transparently. */
    if (hits == 0 && memchr(raw, '\r', raw_len) && memchr(old_text, '\n', old_len) && !memchr(old_text, '\r', old_len)) {
        NtStrBuf ao, an;
        nt_sb_init(&ao);
        nt_sb_init(&an);
        for (size_t i = 0; i < old_len; ++i) {
            if (old_text[i] == '\n') nt_sb_append_char(&ao, '\r');
            nt_sb_append_char(&ao, old_text[i]);
        }
        for (size_t i = 0; i < new_len; ++i) {
            if (new_text[i] == '\n' && (i == 0 || new_text[i - 1] != '\r')) nt_sb_append_char(&an, '\r');
            nt_sb_append_char(&an, new_text[i]);
        }
        alt_old = ao.data;
        use_old_len = ao.len;
        use_old = alt_old;
        alt_new = an.data;
        use_new_len = an.len;
        use_new = alt_new;
        hits = count_occurrences((const char *)raw, raw_len, use_old, use_old_len);
    }

    if (hits == 0) {
        free(alt_old); free(alt_new); free(raw); yyjson_doc_free(doc);
        return make_error_json("old_text not found in file");
    }
    if (hits > 1 && !replace_all) {
        char ebuf[160];
        snprintf(ebuf, sizeof(ebuf), "old_text matched %lu times; provide more context or set replace_all=true",
                 (unsigned long)hits);
        free(alt_old); free(alt_new); free(raw); yyjson_doc_free(doc);
        return make_error_json(ebuf);
    }

    NtStrBuf updated;
    nt_sb_init(&updated);
    size_t pos = 0;
    size_t replaced = 0;
    while (pos <= raw_len) {
        if (pos <= raw_len - use_old_len && use_old_len <= raw_len) {
            const char *hit = (const char *)memchr(raw + pos, use_old[0], raw_len - use_old_len - pos + 1);
            if (hit) {
                size_t idx = (size_t)(hit - (const char *)raw);
                if (memcmp(hit, use_old, use_old_len) == 0) {
                    nt_sb_append(&updated, (const char *)(raw + pos), idx - pos);
                    nt_sb_append(&updated, use_new, use_new_len);
                    pos = idx + use_old_len;
                    ++replaced;
                    if (!replace_all) {
                        nt_sb_append(&updated, (const char *)(raw + pos), raw_len - pos);
                        break;
                    }
                    continue;
                }
                nt_sb_append(&updated, (const char *)(raw + pos), idx - pos + 1);
                pos = idx + 1;
                continue;
            }
        }
        nt_sb_append(&updated, (const char *)(raw + pos), raw_len - pos);
        break;
    }

    int wrc = nt_fs_write_raw(abs_path, updated.data ? updated.data : "", updated.len);
    int backed_up = 0;
    if (wrc == 0 && store && session_id) {
        int seq = seq_io ? (*seq_io)++ : 0;
        nt_store_record_file_mutation(store, session_id, turn_id, seq, "fs_edit", abs_path,
                                      1, raw, raw_len, updated.data, updated.len, &backed_up);
    }
    free(alt_old);
    free(alt_new);
    free(raw);
    nt_sb_free(&updated);
    yyjson_doc_free(doc);

    if (wrc != 0) {
        return make_error_json("failed to write updated file");
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "path", abs_path);
    yyjson_mut_obj_add_uint(mdoc, mroot, "replacements", (uint64_t)replaced);
    yyjson_mut_obj_add_bool(mdoc, mroot, "backed_up", backed_up != 0);
    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

/* --- fs_write --- */

char *nt_tool_fs_write(const char *args_json, NtStore *store, const char *session_id, int turn_id, int *seq_io) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_error_json("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *pv = yyjson_obj_get(root, "path");
    yyjson_val *cv = yyjson_obj_get(root, "content");
    if (!yyjson_is_str(pv) || !yyjson_is_str(cv)) {
        yyjson_doc_free(doc);
        return make_error_json("fs_write requires string parameters: path, content");
    }
    const char *path = yyjson_get_str(pv);
    const char *content = yyjson_get_str(cv);
    size_t content_len = yyjson_get_len(cv);

    yyjson_val *lev = yyjson_obj_get(root, "line_endings");
    const char *le_mode = yyjson_is_str(lev) ? yyjson_get_str(lev) : "auto";

    char abs_path[MAX_PATH * 2];
    resolve_abs_path(path, abs_path, sizeof(abs_path));

    wchar_t *wabs = nt_utf8_to_utf16(abs_path);
    DWORD attr = wabs ? GetFileAttributesW(wabs) : INVALID_FILE_ATTRIBUTES;
    free(wabs);
    int before_existed = (attr != INVALID_FILE_ATTRIBUTES) ? 1 : 0;

    unsigned char *before = NULL;
    size_t before_len = 0;
    if (before_existed) {
        if (nt_fs_read_raw(abs_path, &before, &before_len) != 0) {
            before = NULL;
            before_len = (16u * 1024u * 1024u) + 1u;
        }
    }

    int to_crlf = 1;
    if (nt_stricmp(le_mode, "lf") == 0) {
        to_crlf = 0;
    } else if (nt_stricmp(le_mode, "crlf") == 0) {
        to_crlf = 1;
    } else if (before_existed && before && before_len > 0) {
        int has_lf = (memchr(before, '\n', before_len) != NULL);
        int has_cr = (memchr(before, '\r', before_len) != NULL);
        if (has_lf && !has_cr) {
            to_crlf = 0;
        }
    }

    NtStrBuf final_buf;
    nt_sb_init(&final_buf);
    if (nt_normalize_line_endings(content, content_len, to_crlf, &final_buf) != 0) {
        nt_sb_free(&final_buf);
        free(before);
        yyjson_doc_free(doc);
        return make_error_json("out of memory normalizing line endings");
    }

    const char *write_ptr = final_buf.data ? final_buf.data : "";
    size_t write_len = final_buf.len;

    int wrc = nt_fs_write_raw(abs_path, write_ptr, write_len);
    int backed_up = 0;
    if (wrc == 0 && store && session_id) {
        int seq = seq_io ? (*seq_io)++ : 0;
        nt_store_record_file_mutation(store, session_id, turn_id, seq, "fs_write", abs_path,
                                      before_existed, before, before_len, write_ptr, write_len, &backed_up);
    }
    free(before);
    nt_sb_free(&final_buf);
    yyjson_doc_free(doc);
    if (wrc != 0) {
        return make_error_json("failed to write file");
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "path", abs_path);
    yyjson_mut_obj_add_uint(mdoc, mroot, "bytes", (uint64_t)write_len);
    yyjson_mut_obj_add_str(mdoc, mroot, "line_endings", to_crlf ? "crlf" : "lf");
    yyjson_mut_obj_add_bool(mdoc, mroot, "existed", before_existed != 0);
    yyjson_mut_obj_add_bool(mdoc, mroot, "backed_up", backed_up != 0);
    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

/* --- Recursive directory walker (shared by fs_glob & fs_grep) --- */

typedef struct GlobCtx {
    const char *pattern;
    int max_results;
    int count;
    int truncated;
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
} GlobCtx;

typedef int (*WalkFileCb)(const char *full_path, const char *rel_path, const char *base_name, void *ctx);

static void walk_dir_rec(const char *root_dir, const char *rel_prefix,
                         WalkFileCb cb, void *ctx, int *stop_flag, int depth) {
    if (*stop_flag || depth > 64) return;

    char search[MAX_PATH * 4];
    if (rel_prefix[0]) {
        int sn = snprintf(search, sizeof(search), "%s\\%s\\*", root_dir, rel_prefix);
        if (sn < 0 || (size_t)sn >= sizeof(search)) return;
    } else {
        int sn = snprintf(search, sizeof(search), "%s\\*", root_dir);
        if (sn < 0 || (size_t)sn >= sizeof(search)) return;
    }
    wchar_t *wsearch = nt_utf8_to_utf16(search);
    if (!wsearch) return;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wsearch, &fd);
    free(wsearch);
    if (h == INVALID_HANDLE_VALUE) return;

    do {
        if (*stop_flag) break;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;

        char *name = nt_utf16_to_utf8(fd.cFileName);
        if (!name) continue;

        char rel[MAX_PATH * 2];
        char full[MAX_PATH * 4];
        if (rel_prefix[0]) {
            int rn = snprintf(rel, sizeof(rel), "%s\\%s", rel_prefix, name);
            if (rn < 0 || (size_t)rn >= sizeof(rel)) { free(name); continue; }
        } else {
            int rn = snprintf(rel, sizeof(rel), "%s", name);
            if (rn < 0 || (size_t)rn >= sizeof(rel)) { free(name); continue; }
        }
        int fn = snprintf(full, sizeof(full), "%s\\%s", root_dir, rel);
        if (fn < 0 || (size_t)fn >= sizeof(full)) { free(name); continue; }

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !should_skip_dir(name)) {
                walk_dir_rec(root_dir, rel, cb, ctx, stop_flag, depth + 1);
            }
        } else {
            if (cb(full, rel, name, ctx) != 0) {
                *stop_flag = 1;
            }
        }
        free(name);
    } while (FindNextFileW(h, &fd));

    FindClose(h);
}

static int glob_cb(const char *full_path, const char *rel_path, const char *base_name, void *ctx) {
    (void)full_path;
    GlobCtx *g = (GlobCtx *)ctx;
    if (!glob_match_path_or_base(g->pattern, rel_path, base_name)) return 0;
    if (g->count >= g->max_results) {
        g->truncated = 1;
        return 1;
    }
    yyjson_mut_arr_append(g->arr, yyjson_mut_strcpy(g->doc, rel_path));
    ++g->count;
    return 0;
}

char *nt_tool_fs_glob(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_error_json("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *rv = yyjson_obj_get(root, "root");
    yyjson_val *pv = yyjson_obj_get(root, "pattern");
    yyjson_val *mv = yyjson_obj_get(root, "max_results");
    if (!yyjson_is_str(pv)) {
        yyjson_doc_free(doc);
        return make_error_json("missing required string parameter: pattern");
    }

    const char *root_dir = yyjson_is_str(rv) ? yyjson_get_str(rv) : ".";
    char abs_root[MAX_PATH * 2];
    resolve_abs_path(root_dir, abs_root, sizeof(abs_root));
    size_t rl = strlen(abs_root);
    while (rl > 0 && (abs_root[rl - 1] == '\\' || abs_root[rl - 1] == '/')) {
        if (rl == 3 && isalpha((unsigned char)abs_root[0]) && abs_root[1] == ':') break;
        abs_root[--rl] = '\0';
    }

    int max_res = (yyjson_is_int(mv) && yyjson_get_int(mv) > 0) ? (int)yyjson_get_int(mv) : FS_DEFAULT_MAX_GLOB;
    if (max_res > 1000) max_res = 1000;

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    GlobCtx gctx;
    gctx.pattern = yyjson_get_str(pv);
    gctx.max_results = max_res;
    gctx.count = 0;
    gctx.truncated = 0;
    gctx.doc = mdoc;
    gctx.arr = arr;

    int stop = 0;
    walk_dir_rec(abs_root, "", glob_cb, &gctx, &stop, 0);

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "root", abs_root);
    yyjson_mut_obj_add_int(mdoc, mroot, "count", gctx.count);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", gctx.truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "files", arr);

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    yyjson_doc_free(doc);
    return res;
}

/* --- Shared PCRE2 grep walker (used by fs_grep and `rg` applet) --- */

typedef struct GrepWalkCtx {
    pcre2_code *re;
    pcre2_match_data *md;
    const char *glob_filter;
    int max_results;
    int count;
    int truncated;
    NtGrepMatchCb cb;
    void *user_ctx;
} GrepWalkCtx;

static int grep_single_file(const char *full_path, const char *display_path, GrepWalkCtx *g) {
    unsigned char *raw = NULL;
    size_t raw_len = 0;
    if (nt_fs_read_raw(full_path, &raw, &raw_len) != 0) return 0;
    if (raw_len == 0 || raw_len > FS_MAX_GREP_FILE_SIZE || is_binary_buffer(raw, raw_len)) {
        free(raw);
        return 0;
    }

    int line_no = 1;
    size_t pos = 0;
    while (pos < raw_len) {
        size_t nl = pos;
        while (nl < raw_len && raw[nl] != '\n') ++nl;
        size_t llen = nl - pos;
        if (llen > 0 && raw[pos + llen - 1] == '\r') --llen;

        int rc = pcre2_match(g->re, (PCRE2_SPTR)(raw + pos), llen, 0, 0, g->md, NULL);
        if (rc >= 0) {
            if (g->max_results > 0 && g->count >= g->max_results) {
                g->truncated = 1;
                free(raw);
                return 1;
            }
            ++g->count;
            if (g->cb && g->cb(display_path, line_no, (const char *)(raw + pos), llen, g->user_ctx) != 0) {
                g->truncated = 1;
                free(raw);
                return 1;
            }
        }
        if (nl == raw_len) break;
        pos = nl + 1;
        ++line_no;
    }
    free(raw);
    return 0;
}

static int grep_file_cb(const char *full_path, const char *rel_path, const char *base_name, void *ctx) {
    GrepWalkCtx *g = (GrepWalkCtx *)ctx;
    if (g->glob_filter && *g->glob_filter && !glob_match_path_or_base(g->glob_filter, rel_path, base_name)) {
        return 0;
    }
    return grep_single_file(full_path, rel_path, g);
}

int nt_fs_grep_walk(const char *root,
                    const char *pattern,
                    const char *glob_filter,
                    int case_insensitive,
                    int max_results,
                    NtGrepMatchCb cb,
                    void *ctx,
                    int *match_count_out,
                    int *truncated_out,
                    char *errbuf,
                    size_t errlen) {
    if (!pattern || !*pattern) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "empty regex pattern");
        return -1;
    }

    uint32_t opts = PCRE2_UTF;
    if (case_insensitive) opts |= PCRE2_CASELESS;

    int errcode = 0;
    PCRE2_SIZE erroff = 0;
    pcre2_code *re = pcre2_compile((PCRE2_SPTR)pattern, PCRE2_ZERO_TERMINATED, opts, &errcode, &erroff, NULL);
    if (!re) {
        /* Retry without PCRE2_UTF if pattern contains non-UTF-8 raw bytes? No, report clean PCRE2 error. */
        if (errbuf && errlen) {
            PCRE2_UCHAR mb[128];
            pcre2_get_error_message(errcode, mb, sizeof(mb));
            snprintf(errbuf, errlen, "regex error at offset %lu: %s", (unsigned long)erroff, (const char *)mb);
        }
        return -1;
    }

    pcre2_match_data *md = pcre2_match_data_create_from_pattern(re, NULL);
    GrepWalkCtx gctx;
    memset(&gctx, 0, sizeof(gctx));
    gctx.re = re;
    gctx.md = md;
    gctx.glob_filter = glob_filter;
    gctx.max_results = max_results;
    gctx.cb = cb;
    gctx.user_ctx = ctx;

    const char *use_root = (root && *root) ? root : ".";
    char abs_root[MAX_PATH * 2];
    resolve_abs_path(use_root, abs_root, sizeof(abs_root));

    wchar_t *wroot = nt_utf8_to_utf16(abs_root);
    DWORD attr = wroot ? GetFileAttributesW(wroot) : INVALID_FILE_ATTRIBUTES;
    free(wroot);

    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        grep_single_file(abs_root, use_root, &gctx);
    } else {
        size_t rl = strlen(abs_root);
        while (rl > 0 && (abs_root[rl - 1] == '\\' || abs_root[rl - 1] == '/')) {
            if (rl == 3 && isalpha((unsigned char)abs_root[0]) && abs_root[1] == ':') break;
            abs_root[--rl] = '\0';
        }
        int stop = 0;
        walk_dir_rec(abs_root, "", grep_file_cb, &gctx, &stop, 0);
    }

    pcre2_match_data_free(md);
    pcre2_code_free(re);

    if (match_count_out) *match_count_out = gctx.count;
    if (truncated_out) *truncated_out = gctx.truncated;
    return 0;
}

typedef struct JsonGrepCtx {
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
} JsonGrepCtx;

static int json_grep_cb(const char *path, int line_no, const char *line, size_t line_len, void *ctx) {
    JsonGrepCtx *jc = (JsonGrepCtx *)ctx;
    size_t clip = (line_len > 300) ? 300 : line_len;
    yyjson_mut_val *obj = yyjson_mut_obj(jc->doc);
    yyjson_mut_obj_add_strcpy(jc->doc, obj, "path", path);
    yyjson_mut_obj_add_int(jc->doc, obj, "line", line_no);
    yyjson_mut_obj_add_strncpy(jc->doc, obj, "text", line, clip);
    yyjson_mut_arr_append(jc->arr, obj);
    return 0;
}

char *nt_tool_fs_grep(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_error_json("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *pv = yyjson_obj_get(root, "pattern");
    if (!yyjson_is_str(pv)) {
        yyjson_doc_free(doc);
        return make_error_json("missing required string parameter: pattern");
    }
    yyjson_val *rv = yyjson_obj_get(root, "root");
    yyjson_val *gv = yyjson_obj_get(root, "glob");
    yyjson_val *civ = yyjson_obj_get(root, "case_insensitive");
    yyjson_val *mv = yyjson_obj_get(root, "max_results");

    const char *root_dir = yyjson_is_str(rv) ? yyjson_get_str(rv) : ".";
    const char *glob_f = yyjson_is_str(gv) ? yyjson_get_str(gv) : NULL;
    int ci = yyjson_is_bool(civ) ? (yyjson_get_bool(civ) ? 1 : 0) : 0;
    int max_res = (yyjson_is_int(mv) && yyjson_get_int(mv) > 0) ? (int)yyjson_get_int(mv) : FS_DEFAULT_MAX_GREP;
    if (max_res > 500) max_res = 500;

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    JsonGrepCtx jc;
    jc.doc = mdoc;
    jc.arr = arr;

    int count = 0, truncated = 0;
    char err[256] = {0};
    int rc = nt_fs_grep_walk(root_dir, yyjson_get_str(pv), glob_f, ci, max_res,
                             json_grep_cb, &jc, &count, &truncated, err, sizeof(err));
    yyjson_doc_free(doc);
    if (rc != 0) {
        yyjson_mut_doc_free(mdoc);
        return make_error_json(err[0] ? err : "grep failed");
    }

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_int(mdoc, mroot, "count", count);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "matches", arr);

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}
