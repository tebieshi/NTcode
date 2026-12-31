#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "core/memory.h"
#include "core/sec.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sqlite3.h"

#ifdef _WIN32
#include <windows.h>
#include "platform/utf.h"
#define NT_PATH_SEP '\\'
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#define NT_PATH_SEP '/'
#endif

#define MEM_MAX_FILE_BYTES (256u * 1024u)
#define MEM_BINARY_PROBE_BYTES 1024u
#define MEM_CHUNK_TARGET_BYTES 1500u
#define MEM_MAX_WALK_DEPTH 12
#define MEM_DEFAULT_MAX_FILES 200
#define MEM_DEFAULT_SEARCH_LIMIT 8
#define MEM_CANDIDATE_LIMIT 40
#define MEM_MAX_FTS_TOKENS 16

static void set_err(char *errbuf, size_t errlen, const char *msg) {
    if (errbuf && errlen > 0) {
        snprintf(errbuf, errlen, "%s", msg ? msg : "error");
    }
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int exec_sql(sqlite3 *db, const char *sql, char *errbuf, size_t errlen) {
    char *errmsg = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &errmsg) != SQLITE_OK) {
        if (errbuf && errlen > 0) {
            snprintf(errbuf, errlen, "sqlite: %s", errmsg ? errmsg : "exec failed");
        }
        sqlite3_free(errmsg);
        return -1;
    }
    return 0;
}

static int mem_fts_exists(sqlite3 *db) {
    if (!db) return 0;
    sqlite3_stmt *st = NULL;
    const char *sql = "SELECT 1 FROM sqlite_master WHERE type='table' AND name='mem_fts' LIMIT 1;";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    int found = (sqlite3_step(st) == SQLITE_ROW) ? 1 : 0;
    sqlite3_finalize(st);
    return found;
}

int nt_memory_init_schema(sqlite3 *db, char *errbuf, size_t errlen) {
    if (!db) {
        set_err(errbuf, errlen, "null database handle");
        return -1;
    }

    const char *base_sql =
        "CREATE TABLE IF NOT EXISTS mem_docs ("
        "  doc_key TEXT PRIMARY KEY,"
        "  source TEXT NOT NULL,"
        "  title TEXT,"
        "  session_id TEXT,"
        "  file_path TEXT,"
        "  mtime INTEGER DEFAULT 0,"
        "  file_size INTEGER DEFAULT 0,"
        "  content TEXT,"
        "  updated_at INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS mem_vecs ("
        "  doc_key TEXT PRIMARY KEY,"
        "  model_sig TEXT NOT NULL,"
        "  dims INTEGER NOT NULL,"
        "  scale REAL NOT NULL,"
        "  vec BLOB NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_mem_docs_session ON mem_docs(session_id);"
        "CREATE INDEX IF NOT EXISTS idx_mem_docs_source ON mem_docs(source);";

    if (exec_sql(db, base_sql, errbuf, errlen) != 0) {
        return -1;
    }

    const char *fts_sql =
        "CREATE VIRTUAL TABLE IF NOT EXISTS mem_fts USING fts5("
        "  title, content, doc_key UNINDEXED, source UNINDEXED,"
        "  tokenize='porter unicode61'"
        ");";
    if (exec_sql(db, fts_sql, errbuf, errlen) != 0) {
        return -1;
    }
    return 0;
}

void nt_memory_sanitize_slug(const char *raw, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    out[0] = '\0';
    if (!raw || !raw[0]) {
        copy_str(out, out_cap, "note");
        return;
    }

    size_t j = 0;
    for (size_t i = 0; raw[i] && j + 1 < out_cap; ++i) {
        unsigned char c = (unsigned char)raw[i];
        if (c >= 'A' && c <= 'Z') {
            out[j++] = (char)(c + ('a' - 'A'));
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out[j++] = (char)c;
        } else if (c == '-' || c == '_' || c == '.' || c == ' ' || c == '\t' || c == '/' || c == '\\') {
            if (j > 0 && out[j - 1] != '-') {
                out[j++] = '-';
            }
        }
    }
    while (j > 0 && out[j - 1] == '-') --j;
    out[j] = '\0';
    if (j == 0) {
        copy_str(out, out_cap, "note");
    }
}

static int is_fts_tok_byte(unsigned char c) {
    if (c >= 0x80) return 1;
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static unsigned char lower_ascii_byte(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

int nt_memory_build_fts_query(const char *raw_query, NtStrBuf *out) {
    if (!out) return -1;
    nt_sb_clear(out);
    if (!raw_query || !raw_query[0]) return -1;

    char toks[MEM_MAX_FTS_TOKENS][128];
    size_t tok_count = 0;
    char first_single[2] = {0, 0};
    int has_single = 0;

    const unsigned char *p = (const unsigned char *)raw_query;
    while (*p && tok_count < MEM_MAX_FTS_TOKENS) {
        while (*p && !is_fts_tok_byte(*p)) ++p;
        if (!*p) break;

        char buf[128];
        size_t len = 0;
        while (*p && is_fts_tok_byte(*p)) {
            if (len + 1 < sizeof(buf)) {
                buf[len++] = (char)lower_ascii_byte(*p);
            }
            ++p;
        }
        buf[len] = '\0';

        if (len == 1) {
            if (!has_single) {
                first_single[0] = buf[0];
                first_single[1] = '\0';
                has_single = 1;
            }
            continue;
        }
        if (len < 2) continue;

        int dup = 0;
        for (size_t i = 0; i < tok_count; ++i) {
            if (strcmp(toks[i], buf) == 0) {
                dup = 1;
                break;
            }
        }
        if (!dup) {
            copy_str(toks[tok_count], sizeof(toks[tok_count]), buf);
            ++tok_count;
        }
    }

    if (tok_count == 0) {
        if (!has_single) return -1;
        copy_str(toks[0], sizeof(toks[0]), first_single);
        tok_count = 1;
    }

    for (size_t i = 0; i < tok_count; ++i) {
        if (i > 0) nt_sb_append_str(out, " OR ");
        nt_sb_append_char(out, '"');
        nt_sb_append_str(out, toks[i]);
        nt_sb_append_char(out, '"');
    }
    return 0;
}

static int delete_doc_internal(sqlite3 *db, int has_fts, const char *doc_key) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "DELETE FROM mem_docs WHERE doc_key = ?;", -1, &st, NULL) != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(st, 1, doc_key, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) return -1;

    if (has_fts) {
        if (sqlite3_prepare_v2(db, "DELETE FROM mem_fts WHERE doc_key = ?;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, doc_key, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }

    if (sqlite3_prepare_v2(db, "DELETE FROM mem_vecs WHERE doc_key = ?;", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, doc_key, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    return 0;
}

int nt_memory_upsert_doc(NtStore *store,
                         const NtConfig *cfg,
                         NtStaticEmbedModel **static_cache,
                         const char *doc_key,
                         const char *source,
                         const char *title,
                         const char *session_id,
                         const char *file_path,
                         int64_t mtime,
                         int64_t file_size,
                         const char *content,
                         char *errbuf,
                         size_t errlen) {
    sqlite3 *db = nt_store_raw_db(store);
    if (!db || !doc_key || !doc_key[0] || !source || !source[0]) {
        set_err(errbuf, errlen, "invalid memory document arguments");
        return -1;
    }

    NtStrBuf redacted;
    nt_sb_init(&redacted);
    nt_sec_redact_for_config(cfg, content ? content : "", &redacted);
    const char *safe_content = redacted.data ? redacted.data : "";

    int has_fts = mem_fts_exists(db);
    if (exec_sql(db, "SAVEPOINT nt_mem_upsert;", errbuf, errlen) != 0) {
        nt_sb_free(&redacted);
        return -1;
    }

    if (delete_doc_internal(db, has_fts, doc_key) != 0) {
        exec_sql(db, "ROLLBACK TO nt_mem_upsert;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_upsert;", NULL, 0);
        nt_sb_free(&redacted);
        set_err(errbuf, errlen, "failed to clear prior memory doc");
        return -1;
    }

    sqlite3_stmt *st = NULL;
    const char *ins_doc =
        "INSERT INTO mem_docs (doc_key, source, title, session_id, file_path, mtime, file_size, content, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db, ins_doc, -1, &st, NULL) != SQLITE_OK) {
        exec_sql(db, "ROLLBACK TO nt_mem_upsert;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_upsert;", NULL, 0);
        nt_sb_free(&redacted);
        set_err(errbuf, errlen, sqlite3_errmsg(db));
        return -1;
    }
    sqlite3_bind_text(st, 1, doc_key, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, source, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, title ? title : "", -1, SQLITE_TRANSIENT);
    if (session_id && session_id[0]) sqlite3_bind_text(st, 4, session_id, -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(st, 4);
    if (file_path && file_path[0]) sqlite3_bind_text(st, 5, file_path, -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(st, 5);
    sqlite3_bind_int64(st, 6, (sqlite3_int64)mtime);
    sqlite3_bind_int64(st, 7, (sqlite3_int64)file_size);
    sqlite3_bind_text(st, 8, safe_content, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 9, (sqlite3_int64)time(NULL));
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        exec_sql(db, "ROLLBACK TO nt_mem_upsert;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_upsert;", NULL, 0);
        nt_sb_free(&redacted);
        set_err(errbuf, errlen, sqlite3_errmsg(db));
        return -1;
    }

    if (has_fts) {
        const char *ins_fts =
            "INSERT INTO mem_fts (title, content, doc_key, source) VALUES (?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db, ins_fts, -1, &st, NULL) != SQLITE_OK) {
            exec_sql(db, "ROLLBACK TO nt_mem_upsert;", NULL, 0);
            exec_sql(db, "RELEASE nt_mem_upsert;", NULL, 0);
            nt_sb_free(&redacted);
            set_err(errbuf, errlen, sqlite3_errmsg(db));
            return -1;
        }
        sqlite3_bind_text(st, 1, title ? title : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, safe_content, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 3, doc_key, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 4, source, -1, SQLITE_TRANSIENT);
        rc = sqlite3_step(st);
        sqlite3_finalize(st);
        if (rc != SQLITE_DONE) {
            exec_sql(db, "ROLLBACK TO nt_mem_upsert;", NULL, 0);
            exec_sql(db, "RELEASE nt_mem_upsert;", NULL, 0);
            nt_sb_free(&redacted);
            set_err(errbuf, errlen, sqlite3_errmsg(db));
            return -1;
        }
    }

    if (exec_sql(db, "RELEASE nt_mem_upsert;", errbuf, errlen) != 0) {
        nt_sb_free(&redacted);
        return -1;
    }

    /* Optional vector embedding — failure never breaks FTS5 indexing. */
    if (cfg && cfg->embed_mode[0] && nt_stricmp(cfg->embed_mode, "none") != 0) {
        NtStrBuf embed_input;
        nt_sb_init(&embed_input);
        if (title && title[0]) {
            nt_sb_append_str(&embed_input, title);
            nt_sb_append_char(&embed_input, '\n');
        }
        nt_sb_append_str(&embed_input, safe_content);

        NtEmbedVec vec = {0, 0.0f, NULL};
        char sig[160] = {0};
        if (nt_embed_text(cfg, static_cache, embed_input.data ? embed_input.data : "",
                          &vec, sig, sizeof(sig), NULL, 0) == 0 &&
            vec.data && vec.dims > 0 && vec.dims <= (size_t)INT_MAX) {
            const char *ins_vec =
                "INSERT OR REPLACE INTO mem_vecs (doc_key, model_sig, dims, scale, vec) "
                "VALUES (?, ?, ?, ?, ?);";
            if (sqlite3_prepare_v2(db, ins_vec, -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, doc_key, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st, 2, sig, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st, 3, (int)vec.dims);
                sqlite3_bind_double(st, 4, (double)vec.scale);
                sqlite3_bind_blob(st, 5, vec.data, (int)vec.dims, SQLITE_TRANSIENT);
                sqlite3_step(st);
                sqlite3_finalize(st);
            }
        }
        nt_embed_vec_free(&vec);
        nt_sb_free(&embed_input);
    }

    nt_sb_free(&redacted);
    return 0;
}

int nt_memory_delete_doc(NtStore *store, const char *doc_key) {
    sqlite3 *db = nt_store_raw_db(store);
    if (!db || !doc_key || !doc_key[0]) return -1;
    int has_fts = mem_fts_exists(db);
    if (exec_sql(db, "SAVEPOINT nt_mem_del;", NULL, 0) != 0) return -1;
    int rc = delete_doc_internal(db, has_fts, doc_key);
    if (rc != 0) {
        exec_sql(db, "ROLLBACK TO nt_mem_del;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_del;", NULL, 0);
        return -1;
    }
    return exec_sql(db, "RELEASE nt_mem_del;", NULL, 0);
}

int nt_memory_delete_session_docs(NtStore *store, const char *session_id) {
    sqlite3 *db = nt_store_raw_db(store);
    if (!db || !session_id || !session_id[0]) return -1;
    int has_fts = mem_fts_exists(db);

    if (exec_sql(db, "SAVEPOINT nt_mem_del_sess;", NULL, 0) != 0) return -1;
    sqlite3_stmt *st = NULL;

    if (has_fts) {
        const char *sql_fts =
            "DELETE FROM mem_fts WHERE doc_key IN ("
            "  SELECT doc_key FROM mem_docs WHERE source = 'session' AND session_id = ?"
            ");";
        if (sqlite3_prepare_v2(db, sql_fts, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }

    const char *sql_vec =
        "DELETE FROM mem_vecs WHERE doc_key IN ("
        "  SELECT doc_key FROM mem_docs WHERE source = 'session' AND session_id = ?"
        ");";
    if (sqlite3_prepare_v2(db, sql_vec, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }

    const char *sql_docs = "DELETE FROM mem_docs WHERE source = 'session' AND session_id = ?;";
    if (sqlite3_prepare_v2(db, sql_docs, -1, &st, NULL) != SQLITE_OK) {
        exec_sql(db, "ROLLBACK TO nt_mem_del_sess;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_del_sess;", NULL, 0);
        return -1;
    }
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        exec_sql(db, "ROLLBACK TO nt_mem_del_sess;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_del_sess;", NULL, 0);
        return -1;
    }
    return exec_sql(db, "RELEASE nt_mem_del_sess;", NULL, 0);
}

int nt_memory_purge_session_docs(NtStore *store, const char *keep_session_id) {
    sqlite3 *db = nt_store_raw_db(store);
    if (!db) return -1;
    int keep = (keep_session_id && keep_session_id[0]);
    int has_fts = mem_fts_exists(db);

    if (exec_sql(db, "SAVEPOINT nt_mem_purge_sess;", NULL, 0) != 0) return -1;
    sqlite3_stmt *st = NULL;

    if (has_fts) {
        const char *sql_fts = keep
            ? "DELETE FROM mem_fts WHERE doc_key IN (SELECT doc_key FROM mem_docs WHERE source = 'session' AND (session_id IS NULL OR session_id != ?));"
            : "DELETE FROM mem_fts WHERE doc_key IN (SELECT doc_key FROM mem_docs WHERE source = 'session');";
        if (sqlite3_prepare_v2(db, sql_fts, -1, &st, NULL) == SQLITE_OK) {
            if (keep) sqlite3_bind_text(st, 1, keep_session_id, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }

    const char *sql_vec = keep
        ? "DELETE FROM mem_vecs WHERE doc_key IN (SELECT doc_key FROM mem_docs WHERE source = 'session' AND (session_id IS NULL OR session_id != ?));"
        : "DELETE FROM mem_vecs WHERE doc_key IN (SELECT doc_key FROM mem_docs WHERE source = 'session');";
    if (sqlite3_prepare_v2(db, sql_vec, -1, &st, NULL) == SQLITE_OK) {
        if (keep) sqlite3_bind_text(st, 1, keep_session_id, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }

    const char *sql_docs = keep
        ? "DELETE FROM mem_docs WHERE source = 'session' AND (session_id IS NULL OR session_id != ?);"
        : "DELETE FROM mem_docs WHERE source = 'session';";
    if (sqlite3_prepare_v2(db, sql_docs, -1, &st, NULL) != SQLITE_OK) {
        exec_sql(db, "ROLLBACK TO nt_mem_purge_sess;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_purge_sess;", NULL, 0);
        return -1;
    }
    if (keep) sqlite3_bind_text(st, 1, keep_session_id, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        exec_sql(db, "ROLLBACK TO nt_mem_purge_sess;", NULL, 0);
        exec_sql(db, "RELEASE nt_mem_purge_sess;", NULL, 0);
        return -1;
    }
    return exec_sql(db, "RELEASE nt_mem_purge_sess;", NULL, 0);
}

static void delete_workspace_file_docs(sqlite3 *db, int has_fts, const char *file_path) {
    sqlite3_stmt *st = NULL;
    if (has_fts) {
        const char *sql_fts =
            "DELETE FROM mem_fts WHERE doc_key IN ("
            "  SELECT doc_key FROM mem_docs WHERE source = 'workspace' AND file_path = ?"
            ");";
        if (sqlite3_prepare_v2(db, sql_fts, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, file_path, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }
    const char *sql_vec =
        "DELETE FROM mem_vecs WHERE doc_key IN ("
        "  SELECT doc_key FROM mem_docs WHERE source = 'workspace' AND file_path = ?"
        ");";
    if (sqlite3_prepare_v2(db, sql_vec, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, file_path, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    const char *sql_docs = "DELETE FROM mem_docs WHERE source = 'workspace' AND file_path = ?;";
    if (sqlite3_prepare_v2(db, sql_docs, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, file_path, -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
}

/* --- Portable filesystem helpers (Win32 UTF-16 + POSIX) --- */

static int portable_mkdir_one(const char *dir) {
#ifdef _WIN32
    wchar_t *wd = nt_utf8_to_utf16(dir);
    if (!wd) return -1;
    BOOL ok = CreateDirectoryW(wd, NULL);
    DWORD err = ok ? 0 : GetLastError();
    free(wd);
    return (ok || err == ERROR_ALREADY_EXISTS) ? 0 : -1;
#else
    if (mkdir(dir, 0700) == 0 || errno == EEXIST) return 0;
    return -1;
#endif
}

static int portable_mkdirs(const char *dir_path) {
    if (!dir_path || !dir_path[0]) return -1;
    char buf[1024];
    size_t len = strlen(dir_path);
    if (len >= sizeof(buf)) return -1;
    memcpy(buf, dir_path, len + 1);

    size_t i = 0;
#ifdef _WIN32
    if (len >= 2 && buf[1] == ':') i = 2;
    else if (len >= 2 && buf[0] == '\\' && buf[1] == '\\') i = 2;
#endif
    for (; buf[i]; ++i) {
        if ((buf[i] == '/' || buf[i] == '\\') && i > 0) {
            char saved = buf[i];
            buf[i] = '\0';
            if (buf[0] && portable_mkdir_one(buf) != 0) {
                /* Keep trying deeper paths only if parent already existed as root. */
            }
            buf[i] = saved;
        }
    }
    return portable_mkdir_one(buf);
}

static int portable_write_file(const char *path, const void *data, size_t len) {
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return -1;
    FILE *fp = _wfopen(wp, L"wb");
    free(wp);
#else
    FILE *fp = fopen(path, "wb");
#endif
    if (!fp) return -1;
    int ok = (len == 0) || (fwrite(data, 1, len, fp) == len);
    if (fclose(fp) != 0) ok = 0;
    return ok ? 0 : -1;
}

static int portable_unlink(const char *path) {
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return -1;
    int rc = _wunlink(wp);
    free(wp);
    return (rc == 0 || errno == ENOENT) ? 0 : -1;
#else
    if (unlink(path) == 0 || errno == ENOENT) return 0;
    return -1;
#endif
}

static int portable_stat_file(const char *path, int64_t *mtime_out, int64_t *size_out) {
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return -1;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    BOOL ok = GetFileAttributesExW(wp, GetFileExInfoStandard, &fad);
    free(wp);
    if (!ok || (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return -1;
    uint64_t fsize = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
    uint64_t ft = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) |
                  (uint64_t)fad.ftLastWriteTime.dwLowDateTime;
    int64_t epoch = (ft >= 116444736000000000ULL)
        ? (int64_t)((ft - 116444736000000000ULL) / 10000000ULL)
        : 0;
    if (mtime_out) *mtime_out = epoch;
    if (size_out) *size_out = (int64_t)fsize;
    return 0;
#else
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    if (mtime_out) *mtime_out = (int64_t)st.st_mtime;
    if (size_out) *size_out = (int64_t)st.st_size;
    return 0;
#endif
}

static int portable_read_file_bounded(const char *path, size_t max_bytes,
                                      char **data_out, size_t *len_out) {
    *data_out = NULL;
    *len_out = 0;
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return -1;
    FILE *fp = _wfopen(wp, L"rb");
    free(wp);
#else
    FILE *fp = fopen(path, "rb");
#endif
    if (!fp) return -1;

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    long sz = ftell(fp);
    if (sz < 0 || (size_t)sz > max_bytes) {
        fclose(fp);
        return -1;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return -1;
    }

    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return -1;
    }
    size_t n = sz > 0 ? fread(buf, 1, (size_t)sz, fp) : 0;
    fclose(fp);
    if (n != (size_t)sz) {
        free(buf);
        return -1;
    }
    buf[n] = '\0';
    *data_out = buf;
    *len_out = n;
    return 0;
}

static int doc_is_unchanged(sqlite3 *db, const char *doc_key, int64_t mtime, int64_t file_size) {
    sqlite3_stmt *st = NULL;
    const char *sql = "SELECT mtime, file_size FROM mem_docs WHERE doc_key = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, doc_key, -1, SQLITE_TRANSIENT);
    int same = 0;
    if (sqlite3_step(st) == SQLITE_ROW) {
        int64_t db_mtime = (int64_t)sqlite3_column_int64(st, 0);
        int64_t db_size = (int64_t)sqlite3_column_int64(st, 1);
        if (db_mtime == mtime && db_size == file_size) same = 1;
    }
    sqlite3_finalize(st);
    return same;
}

static void strip_trailing_seps(const char *src, char *out, size_t out_cap) {
    copy_str(out, out_cap, src);
    size_t len = strlen(out);
    while (len > 1 && (out[len - 1] == '/' || out[len - 1] == '\\')) {
#ifdef _WIN32
        if (len == 3 && out[1] == ':') break;
#endif
        out[--len] = '\0';
    }
}

static int build_note_path(const char *cwd, const char *global_dir, int is_global,
                           const char *safe_slug, char *dir_out, size_t dir_cap,
                           char *path_out, size_t path_cap) {
    const char *base = is_global ? global_dir : cwd;
    if (!base || !base[0] || !safe_slug || !safe_slug[0]) return -1;

    char clean_base[768];
    strip_trailing_seps(base, clean_base, sizeof(clean_base));
    if (!clean_base[0]) return -1;

    int dn = is_global
        ? snprintf(dir_out, dir_cap, "%s%cmemory", clean_base, NT_PATH_SEP)
        : snprintf(dir_out, dir_cap, "%s%c.ntcode%cmemory", clean_base, NT_PATH_SEP, NT_PATH_SEP);
    if (dn < 0 || (size_t)dn >= dir_cap) return -1;

    int pn = snprintf(path_out, path_cap, "%s%c%s.md", dir_out, NT_PATH_SEP, safe_slug);
    if (pn < 0 || (size_t)pn >= path_cap) return -1;
    return 0;
}

int nt_memory_save_note(NtStore *store,
                        const NtConfig *cfg,
                        NtStaticEmbedModel **static_cache,
                        const char *cwd,
                        const char *global_dir,
                        int is_global,
                        const char *slug,
                        const char *title,
                        const char *tags,
                        const char *content,
                        char *path_out,
                        size_t path_cap,
                        char *errbuf,
                        size_t errlen) {
    if (path_out && path_cap > 0) path_out[0] = '\0';
    if (!slug || !slug[0]) {
        set_err(errbuf, errlen, "missing note slug");
        return -1;
    }

    char safe_slug[96];
    nt_memory_sanitize_slug(slug, safe_slug, sizeof(safe_slug));

    char note_dir[896];
    char note_path[1024];
    if (build_note_path(cwd, global_dir, is_global, safe_slug,
                        note_dir, sizeof(note_dir), note_path, sizeof(note_path)) != 0) {
        set_err(errbuf, errlen, "invalid note directory");
        return -1;
    }

    if (portable_mkdirs(note_dir) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot create directory: %s", note_dir);
        return -1;
    }

    NtStrBuf red_title, red_tags, red_body, crlf_body, md;
    nt_sb_init(&red_title);
    nt_sb_init(&red_tags);
    nt_sb_init(&red_body);
    nt_sb_init(&crlf_body);
    nt_sb_init(&md);

    nt_sec_redact_for_config(cfg, (title && title[0]) ? title : safe_slug, &red_title);
    nt_sec_redact_for_config(cfg, tags ? tags : "", &red_tags);
    nt_sec_redact_for_config(cfg, content ? content : "", &red_body);
    nt_normalize_line_endings(red_body.data ? red_body.data : "", red_body.len, 1, &crlf_body);

    nt_sb_appendf(&md, "---\r\ntitle: %s\r\ntags: %s\r\n---\r\n\r\n",
                  red_title.data ? red_title.data : safe_slug,
                  red_tags.data ? red_tags.data : "");
    if (crlf_body.data && crlf_body.len > 0) {
        nt_sb_append(&md, crlf_body.data, crlf_body.len);
        if (crlf_body.data[crlf_body.len - 1] != '\n') {
            nt_sb_append_str(&md, "\r\n");
        }
    }

    if (portable_write_file(note_path, md.data ? md.data : "", md.len) != 0) {
        nt_sb_free(&red_title);
        nt_sb_free(&red_tags);
        nt_sb_free(&red_body);
        nt_sb_free(&crlf_body);
        nt_sb_free(&md);
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to write note: %s", note_path);
        return -1;
    }

#ifdef _WIN32
    if (is_global) {
        nt_sec_restrict_file_acl(note_path);
    }
#endif

    int64_t mtime = (int64_t)time(NULL);
    int64_t fsize = (int64_t)md.len;
    portable_stat_file(note_path, &mtime, &fsize);

    char doc_key[256];
    snprintf(doc_key, sizeof(doc_key), "note:%s:%s", is_global ? "global" : "ws", safe_slug);
    const char *source = is_global ? "note_global" : "note_ws";

    int rc = 0;
    if (store && nt_store_raw_db(store)) {
        rc = nt_memory_upsert_doc(store, cfg, static_cache, doc_key, source,
                                  red_title.data ? red_title.data : safe_slug,
                                  NULL, note_path, mtime, fsize,
                                  crlf_body.data ? crlf_body.data : "",
                                  errbuf, errlen);
    }

    if (rc == 0 && path_out && path_cap > 0) {
        copy_str(path_out, path_cap, note_path);
    }

    nt_sb_free(&red_title);
    nt_sb_free(&red_tags);
    nt_sb_free(&red_body);
    nt_sb_free(&crlf_body);
    nt_sb_free(&md);
    return rc;
}

int nt_memory_forget_note(NtStore *store,
                          const char *cwd,
                          const char *global_dir,
                          int is_global,
                          const char *slug,
                          char *errbuf,
                          size_t errlen) {
    if (!slug || !slug[0]) {
        set_err(errbuf, errlen, "missing note slug");
        return -1;
    }

    char safe_slug[96];
    nt_memory_sanitize_slug(slug, safe_slug, sizeof(safe_slug));

    char note_dir[896];
    char note_path[1024];
    if (build_note_path(cwd, global_dir, is_global, safe_slug,
                        note_dir, sizeof(note_dir), note_path, sizeof(note_path)) == 0) {
        if (portable_unlink(note_path) != 0) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "failed to delete note file: %s", note_path);
            return -1;
        }
    }

    if (store && nt_store_raw_db(store)) {
        char doc_key[256];
        snprintf(doc_key, sizeof(doc_key), "note:%s:%s", is_global ? "global" : "ws", safe_slug);
        if (nt_memory_delete_doc(store, doc_key) != 0) {
            set_err(errbuf, errlen, "failed to delete note from index");
            return -1;
        }
    }
    return 0;
}

static void parse_note_frontmatter(const char *raw, char *title_out, size_t title_cap,
                                   const char **body_out) {
    if (title_out && title_cap > 0) title_out[0] = '\0';
    *body_out = raw ? raw : "";
    if (!raw) return;

    if (strncmp(raw, "---\r\n", 5) != 0 && strncmp(raw, "---\n", 4) != 0) {
        return;
    }
    const char *p = (raw[3] == '\r') ? raw + 5 : raw + 4;
    const char *end = NULL;
    const char *cur = p;
    while (*cur) {
        const char *nl = strchr(cur, '\n');
        size_t line_len = nl ? (size_t)(nl - cur) : strlen(cur);
        size_t trim_len = line_len;
        while (trim_len > 0 && cur[trim_len - 1] == '\r') --trim_len;

        if (trim_len == 3 && memcmp(cur, "---", 3) == 0) {
            end = nl ? (nl + 1) : (cur + line_len);
            break;
        }
        if (trim_len > 6 && nt_strnicmp(cur, "title:", 6) == 0 && title_out && title_cap > 0) {
            const char *val = cur + 6;
            size_t vlen = trim_len - 6;
            while (vlen > 0 && (*val == ' ' || *val == '\t')) { ++val; --vlen; }
            if (vlen >= title_cap) vlen = title_cap - 1;
            memcpy(title_out, val, vlen);
            title_out[vlen] = '\0';
        }
        if (!nl) break;
        cur = nl + 1;
    }

    if (end) {
        while (*end == '\r' || *end == '\n') ++end;
        *body_out = end;
    }
}

static int ends_with_md_ci(const char *name) {
    size_t len = strlen(name);
    return (len > 3 && nt_stricmp(name + len - 3, ".md") == 0);
}

static void sync_one_note_file(NtStore *store, const NtConfig *cfg, NtStaticEmbedModel **static_cache,
                               const char *full_path, const char *fname, int is_global,
                               int *indexed_io) {
    if (!ends_with_md_ci(fname)) return;
    sqlite3 *db = nt_store_raw_db(store);
    if (!db) return;

    int64_t mtime = 0, fsize = 0;
    if (portable_stat_file(full_path, &mtime, &fsize) != 0) return;
    if (fsize < 0 || (uint64_t)fsize > MEM_MAX_FILE_BYTES) return;

    size_t stem_len = strlen(fname) - 3;
    char stem[128];
    if (stem_len >= sizeof(stem)) stem_len = sizeof(stem) - 1;
    memcpy(stem, fname, stem_len);
    stem[stem_len] = '\0';

    char safe_slug[96];
    nt_memory_sanitize_slug(stem, safe_slug, sizeof(safe_slug));

    char doc_key[256];
    snprintf(doc_key, sizeof(doc_key), "note:%s:%s", is_global ? "global" : "ws", safe_slug);
    if (doc_is_unchanged(db, doc_key, mtime, fsize)) return;

    char *raw = NULL;
    size_t rlen = 0;
    if (portable_read_file_bounded(full_path, MEM_MAX_FILE_BYTES, &raw, &rlen) != 0) return;

    char title[192];
    const char *body = NULL;
    parse_note_frontmatter(raw, title, sizeof(title), &body);
    if (!title[0]) copy_str(title, sizeof(title), safe_slug);

    const char *source = is_global ? "note_global" : "note_ws";
    if (nt_memory_upsert_doc(store, cfg, static_cache, doc_key, source, title,
                             NULL, full_path, mtime, fsize, body, NULL, 0) == 0) {
        if (indexed_io) *indexed_io += 1;
    }
    free(raw);
}

static void sync_notes_dir(NtStore *store, const NtConfig *cfg, NtStaticEmbedModel **static_cache,
                           const char *dir_path, int is_global, int *indexed_io) {
    if (!dir_path || !dir_path[0]) return;
#ifdef _WIN32
    char pat[1024];
    snprintf(pat, sizeof(pat), "%s\\*.md", dir_path);
    wchar_t *wpat = nt_utf8_to_utf16(pat);
    if (!wpat) return;
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(wpat, &fd);
    free(wpat);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        char *fname = nt_utf16_to_utf8(fd.cFileName);
        if (!fname) continue;
        char full[1024];
        snprintf(full, sizeof(full), "%s\\%s", dir_path, fname);
        sync_one_note_file(store, cfg, static_cache, full, fname, is_global, indexed_io);
        free(fname);
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
#else
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (!ends_with_md_ci(ent->d_name)) continue;
        char full[1024];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;
        sync_one_note_file(store, cfg, static_cache, full, ent->d_name, is_global, indexed_io);
    }
    closedir(d);
#endif
}

int nt_memory_sync_notes(NtStore *store,
                         const NtConfig *cfg,
                         NtStaticEmbedModel **static_cache,
                         const char *cwd,
                         const char *global_dir,
                         int *indexed_out) {
    if (indexed_out) *indexed_out = 0;
    if (!store || !nt_store_raw_db(store)) return -1;

    int count = 0;
    if (global_dir && global_dir[0]) {
        char clean[768], dir[896];
        strip_trailing_seps(global_dir, clean, sizeof(clean));
        snprintf(dir, sizeof(dir), "%s%cmemory", clean, NT_PATH_SEP);
        sync_notes_dir(store, cfg, static_cache, dir, 1, &count);
    }
    if (cwd && cwd[0]) {
        char clean[768], dir[896];
        strip_trailing_seps(cwd, clean, sizeof(clean));
        snprintf(dir, sizeof(dir), "%s%c.ntcode%cmemory", clean, NT_PATH_SEP, NT_PATH_SEP);
        sync_notes_dir(store, cfg, static_cache, dir, 0, &count);
    }

    if (indexed_out) *indexed_out = count;
    return 0;
}

/* --- Workspace indexing --- */

static int should_skip_dir(const char *name) {
    if (!name || !name[0]) return 1;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 1;
    static const char *const SKIP[] = {
        ".git", ".ntcode", "build", "third_party", "node_modules", "__pycache__"
    };
    for (size_t i = 0; i < sizeof(SKIP) / sizeof(SKIP[0]); ++i) {
        if (nt_stricmp(name, SKIP[i]) == 0) return 1;
    }
    return 0;
}

static int is_probably_binary(const char *data, size_t len) {
    size_t probe = len < MEM_BINARY_PROBE_BYTES ? len : MEM_BINARY_PROBE_BYTES;
    for (size_t i = 0; i < probe; ++i) {
        if (data[i] == '\0') return 1;
    }
    return 0;
}

typedef struct WsWalkCtx {
    NtStore *store;
    const NtConfig *cfg;
    NtStaticEmbedModel **static_cache;
    sqlite3 *db;
    int has_fts;
    int visited_files;
    int max_files;
    int indexed_files;
} WsWalkCtx;

static void index_workspace_file(WsWalkCtx *ctx, const char *full_path, const char *rel_path) {
    if (ctx->visited_files >= ctx->max_files) return;

    int64_t mtime = 0, fsize = 0;
    if (portable_stat_file(full_path, &mtime, &fsize) != 0) return;
    if (fsize < 0 || (uint64_t)fsize > MEM_MAX_FILE_BYTES) return;

    ctx->visited_files += 1;

    char first_key[256];
    snprintf(first_key, sizeof(first_key), "ws:%.240s#0", rel_path);
    if (doc_is_unchanged(ctx->db, first_key, mtime, fsize)) return;

    char *data = NULL;
    size_t len = 0;
    if (portable_read_file_bounded(full_path, MEM_MAX_FILE_BYTES, &data, &len) != 0) return;
    if (len == 0 || is_probably_binary(data, len)) {
        free(data);
        return;
    }

    delete_workspace_file_docs(ctx->db, ctx->has_fts, full_path);

    size_t pos = 0;
    int chunk_idx = 0;
    while (pos < len) {
        size_t end = pos;
        if (len - pos <= MEM_CHUNK_TARGET_BYTES) {
            end = len;
        } else {
            size_t scan_limit = pos + MEM_CHUNK_TARGET_BYTES;
            size_t last_nl = 0;
            for (size_t i = pos; i < scan_limit; ++i) {
                if (data[i] == '\n') last_nl = i + 1;
            }
            if (last_nl > pos) {
                end = last_nl;
            } else {
                /* Single long line: advance to next newline or cap. */
                size_t cap = pos + MEM_CHUNK_TARGET_BYTES;
                while (cap < len && data[cap] != '\n' && (cap - pos) < MEM_CHUNK_TARGET_BYTES * 2u) {
                    ++cap;
                }
                if (cap < len && data[cap] == '\n') ++cap;
                end = cap;
            }
        }
        if (end <= pos) break;

        char saved = data[end];
        data[end] = '\0';

        char doc_key[256];
        snprintf(doc_key, sizeof(doc_key), "ws:%.230s#%d", rel_path, chunk_idx);
        char title[192];
        if (chunk_idx == 0 && end == len) {
            copy_str(title, sizeof(title), rel_path);
        } else {
            snprintf(title, sizeof(title), "%.160s (part %d)", rel_path, chunk_idx + 1);
        }

        nt_memory_upsert_doc(ctx->store, ctx->cfg, ctx->static_cache,
                             doc_key, "workspace", title, NULL, full_path,
                             mtime, fsize, data + pos, NULL, 0);

        data[end] = saved;
        pos = end;
        ++chunk_idx;
    }

    if (chunk_idx > 0) ctx->indexed_files += 1;
    free(data);
}

static void walk_workspace_dir(WsWalkCtx *ctx, const char *dir_path, const char *rel_prefix, int depth) {
    if (depth > MEM_MAX_WALK_DEPTH || ctx->visited_files >= ctx->max_files) return;

#ifdef _WIN32
    char pat[1024];
    int pn = snprintf(pat, sizeof(pat), "%s\\*", dir_path);
    if (pn < 0 || (size_t)pn >= sizeof(pat)) return;
    wchar_t *wpat = nt_utf8_to_utf16(pat);
    if (!wpat) return;
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(wpat, &fd);
    free(wpat);
    if (hf == INVALID_HANDLE_VALUE) return;

    do {
        if (ctx->visited_files >= ctx->max_files) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        char *name = nt_utf16_to_utf8(fd.cFileName);
        if (!name) continue;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            free(name);
            continue;
        }
        char full[1024], rel[768];
        int fn = snprintf(full, sizeof(full), "%s\\%s", dir_path, name);
        int rn = (rel_prefix && rel_prefix[0])
            ? snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, name)
            : snprintf(rel, sizeof(rel), "%s", name);
        if (fn > 0 && (size_t)fn < sizeof(full) && rn > 0 && (size_t)rn < sizeof(rel)) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (!should_skip_dir(name)) {
                    walk_workspace_dir(ctx, full, rel, depth + 1);
                }
            } else {
                index_workspace_file(ctx, full, rel);
            }
        }
        free(name);
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
#else
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ctx->visited_files >= ctx->max_files) break;
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char full[1024], rel[768];
        int fn = snprintf(full, sizeof(full), "%s/%s", dir_path, name);
        int rn = (rel_prefix && rel_prefix[0])
            ? snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, name)
            : snprintf(rel, sizeof(rel), "%s", name);
        if (fn < 0 || (size_t)fn >= sizeof(full) || rn < 0 || (size_t)rn >= sizeof(rel)) continue;

        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!should_skip_dir(name)) {
                walk_workspace_dir(ctx, full, rel, depth + 1);
            }
        } else if (S_ISREG(st.st_mode)) {
            index_workspace_file(ctx, full, rel);
        }
    }
    closedir(d);
#endif
}

int nt_memory_sync_workspace(NtStore *store,
                             const NtConfig *cfg,
                             NtStaticEmbedModel **static_cache,
                             const char *cwd,
                             int max_files,
                             int *indexed_out) {
    if (indexed_out) *indexed_out = 0;
    sqlite3 *db = nt_store_raw_db(store);
    if (!db || !cwd || !cwd[0]) return -1;

    char clean_cwd[768];
    strip_trailing_seps(cwd, clean_cwd, sizeof(clean_cwd));
    if (!clean_cwd[0]) return -1;

    WsWalkCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.store = store;
    ctx.cfg = cfg;
    ctx.static_cache = static_cache;
    ctx.db = db;
    ctx.has_fts = mem_fts_exists(db);
    ctx.max_files = (max_files > 0) ? max_files : MEM_DEFAULT_MAX_FILES;

    walk_workspace_dir(&ctx, clean_cwd, "", 0);
    if (indexed_out) *indexed_out = ctx.indexed_files;
    return 0;
}

/* --- Backfill missing vectors for existing mem_docs --- */

typedef struct BackfillRow {
    char *doc_key;
    char *title;
    char *content;
} BackfillRow;

static void free_backfill_rows(BackfillRow *rows, size_t count) {
    if (!rows) return;
    for (size_t i = 0; i < count; ++i) {
        free(rows[i].doc_key);
        free(rows[i].title);
        free(rows[i].content);
    }
    free(rows);
}

static char *dup_cstr(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n + 1);
    return out;
}

int nt_memory_backfill_vectors(NtStore *store,
                               const NtConfig *cfg,
                               NtStaticEmbedModel **static_cache,
                               int max_docs,
                               int *embedded_out,
                               char *errbuf,
                               size_t errlen) {
    if (embedded_out) *embedded_out = 0;
    if (errbuf && errlen > 0) errbuf[0] = '\0';

    sqlite3 *db = nt_store_raw_db(store);
    if (!db) {
        set_err(errbuf, errlen, "database unavailable");
        return -1;
    }

    char expected_sig[160] = {0};
    int sig_rc = nt_embed_expected_sig(cfg, expected_sig, sizeof(expected_sig));
    if (sig_rc == 1) return 1;
    if (sig_rc != 0) {
        set_err(errbuf, errlen, "embedding mode enabled but model/path is not configured");
        return -1;
    }

    int is_static = (nt_stricmp(cfg->embed_mode, "static") == 0);
    NtStaticEmbedModel *local_cache = NULL;
    NtStaticEmbedModel **active_cache = static_cache ? static_cache : &local_cache;

    /* Preload & validate static model before scanning docs so load errors surface immediately. */
    if (is_static) {
        NtEmbedVec probe = {0, 0.0f, NULL};
        char probe_err[256] = {0};
        if (!*active_cache) {
            *active_cache = nt_static_embed_load(cfg->embed_static_path, probe_err, sizeof(probe_err));
            if (!*active_cache) {
                set_err(errbuf, errlen, probe_err[0] ? probe_err : "failed to load static embedding model");
                return -1;
            }
        } else {
            /* Trigger cache reload if path changed via nt_embed_text on a tiny probe. */
            int prc = nt_embed_text(cfg, active_cache, "a", &probe, NULL, 0, probe_err, sizeof(probe_err));
            nt_embed_vec_free(&probe);
            if (prc != 0 && !*active_cache) {
                set_err(errbuf, errlen, probe_err[0] ? probe_err : "failed to load static embedding model");
                return -1;
            }
        }
    }

    int limit = (max_docs > 0) ? max_docs : 500;
    const char *sql =
        "SELECT d.doc_key, d.title, d.content "
        "FROM mem_docs d "
        "LEFT JOIN mem_vecs v ON v.doc_key = d.doc_key AND v.model_sig = ? "
        "WHERE v.doc_key IS NULL "
        "ORDER BY d.updated_at DESC "
        "LIMIT ?;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        set_err(errbuf, errlen, sqlite3_errmsg(db));
        if (local_cache) nt_static_embed_free(local_cache);
        return -1;
    }
    sqlite3_bind_text(st, 1, expected_sig, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, limit);

    BackfillRow *rows = NULL;
    size_t row_count = 0, row_cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *dk = (const char *)sqlite3_column_text(st, 0);
        const char *tt = (const char *)sqlite3_column_text(st, 1);
        const char *ct = (const char *)sqlite3_column_text(st, 2);
        if (!dk || !dk[0]) continue;
        if (row_count >= row_cap) {
            size_t nc = row_cap ? row_cap * 2 : 32;
            BackfillRow *tmp = (BackfillRow *)realloc(rows, nc * sizeof(BackfillRow));
            if (!tmp) break;
            rows = tmp;
            row_cap = nc;
        }
        rows[row_count].doc_key = dup_cstr(dk);
        rows[row_count].title = dup_cstr(tt ? tt : "");
        rows[row_count].content = dup_cstr(ct ? ct : "");
        if (!rows[row_count].doc_key || !rows[row_count].title || !rows[row_count].content) {
            free(rows[row_count].doc_key);
            free(rows[row_count].title);
            free(rows[row_count].content);
            break;
        }
        ++row_count;
    }
    sqlite3_finalize(st);

    int embedded = 0;
    int fatal_rc = 0;
    const char *ins_vec =
        "INSERT OR REPLACE INTO mem_vecs (doc_key, model_sig, dims, scale, vec) "
        "VALUES (?, ?, ?, ?, ?);";

    for (size_t i = 0; i < row_count; ++i) {
        NtStrBuf embed_input;
        nt_sb_init(&embed_input);
        if (rows[i].title[0]) {
            nt_sb_append_str(&embed_input, rows[i].title);
            nt_sb_append_char(&embed_input, '\n');
        }
        nt_sb_append_str(&embed_input, rows[i].content);

        NtEmbedVec vec = {0, 0.0f, NULL};
        char sig[160] = {0};
        char ebuf[256] = {0};
        int erc = nt_embed_text(cfg, active_cache,
                                embed_input.data ? embed_input.data : "",
                                &vec, sig, sizeof(sig), ebuf, sizeof(ebuf));
        nt_sb_free(&embed_input);

        if (erc == 0 && vec.data && vec.dims > 0 && vec.dims <= (size_t)INT_MAX) {
            sqlite3_stmt *ist = NULL;
            if (sqlite3_prepare_v2(db, ins_vec, -1, &ist, NULL) == SQLITE_OK) {
                sqlite3_bind_text(ist, 1, rows[i].doc_key, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ist, 2, sig[0] ? sig : expected_sig, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(ist, 3, (int)vec.dims);
                sqlite3_bind_double(ist, 4, (double)vec.scale);
                sqlite3_bind_blob(ist, 5, vec.data, (int)vec.dims, SQLITE_TRANSIENT);
                if (sqlite3_step(ist) == SQLITE_DONE) {
                    ++embedded;
                }
                sqlite3_finalize(ist);
            }
        } else if (erc < 0) {
            if (!is_static) {
                /* API error: stop immediately rather than hammering a failing endpoint. */
                set_err(errbuf, errlen, ebuf[0] ? ebuf : "API embedding request failed");
                nt_embed_vec_free(&vec);
                fatal_rc = -1;
                break;
            }
            /* Static mode: skip docs with zero matching vocab tokens; fail if model itself failed. */
            if (strstr(ebuf, "no matching vocabulary") == NULL) {
                set_err(errbuf, errlen, ebuf[0] ? ebuf : "static embedding failed");
                nt_embed_vec_free(&vec);
                fatal_rc = -1;
                break;
            }
        }
        nt_embed_vec_free(&vec);
    }

    free_backfill_rows(rows, row_count);
    if (local_cache) nt_static_embed_free(local_cache);
    if (embedded_out) *embedded_out = embedded;
    return fatal_rc;
}

/* --- Search (FTS5 BM25 + optional RRF hybrid vector ranking) --- */

#define MEM_VEC_MIN_COSINE 0.10f

typedef struct SearchCandidate {
    NtMemoryHit hit;
    int fts_rank; /* -1 if absent */
    int vec_rank; /* -1 if absent */
    double bm25_score;
} SearchCandidate;

typedef struct VecHit {
    char doc_key[256];
    float dot;
} VecHit;

static int cmp_vec_hit_desc(const void *a, const void *b) {
    const VecHit *va = (const VecHit *)a;
    const VecHit *vb = (const VecHit *)b;
    if (va->dot > vb->dot) return -1;
    if (va->dot < vb->dot) return 1;
    return strcmp(va->doc_key, vb->doc_key);
}

static int cmp_candidate_desc(const void *a, const void *b) {
    const SearchCandidate *ca = (const SearchCandidate *)a;
    const SearchCandidate *cb = (const SearchCandidate *)b;
    if (ca->hit.score > cb->hit.score) return -1;
    if (ca->hit.score < cb->hit.score) return 1;
    return strcmp(ca->hit.doc_key, cb->hit.doc_key);
}

static void make_snippet_single_line(const char *src, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t out = 0;
    int prev_ws = 1;
    for (size_t i = 0; src[i] && out + 1 < dst_cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_ws && out + 1 < dst_cap) {
                dst[out++] = ' ';
                prev_ws = 1;
            }
        } else {
            dst[out++] = (char)c;
            prev_ws = 0;
        }
    }
    while (out > 0 && dst[out - 1] == ' ') --out;
    dst[out] = '\0';
}

static int parse_scope_clause(const char *scope, const char *col, char *out, size_t cap) {
    if (!scope || !scope[0] || nt_stricmp(scope, "all") == 0) {
        out[0] = '\0';
        return 0;
    }
    if (nt_stricmp(scope, "session") == 0) {
        snprintf(out, cap, " AND %s = 'session'", col);
        return 0;
    }
    if (nt_stricmp(scope, "notes") == 0) {
        snprintf(out, cap, " AND %s IN ('note_ws', 'note_global')", col);
        return 0;
    }
    if (nt_stricmp(scope, "workspace") == 0) {
        snprintf(out, cap, " AND %s = 'workspace'", col);
        return 0;
    }
    return -1;
}

static SearchCandidate *find_or_add_candidate(SearchCandidate **arr, size_t *count, size_t *cap,
                                              const char *doc_key) {
    for (size_t i = 0; i < *count; ++i) {
        if (strcmp((*arr)[i].hit.doc_key, doc_key) == 0) return &(*arr)[i];
    }
    if (*count >= *cap) {
        size_t nc = (*cap) ? (*cap * 2) : 32;
        SearchCandidate *tmp = (SearchCandidate *)realloc(*arr, nc * sizeof(SearchCandidate));
        if (!tmp) return NULL;
        *arr = tmp;
        *cap = nc;
    }
    SearchCandidate *c = &(*arr)[(*count)++];
    memset(c, 0, sizeof(*c));
    copy_str(c->hit.doc_key, sizeof(c->hit.doc_key), doc_key);
    c->fts_rank = -1;
    c->vec_rank = -1;
    return c;
}

static void populate_doc_metadata(sqlite3 *db, SearchCandidate *c) {
    sqlite3_stmt *st = NULL;
    const char *sql =
        "SELECT source, COALESCE(title,''), COALESCE(session_id,''), "
        "       COALESCE(file_path,''), COALESCE(content,'') "
        "FROM mem_docs WHERE doc_key = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return;
    sqlite3_bind_text(st, 1, c->hit.doc_key, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st) == SQLITE_ROW) {
        const char *src = (const char *)sqlite3_column_text(st, 0);
        const char *ttl = (const char *)sqlite3_column_text(st, 1);
        const char *sid = (const char *)sqlite3_column_text(st, 2);
        const char *fp = (const char *)sqlite3_column_text(st, 3);
        const char *cnt = (const char *)sqlite3_column_text(st, 4);
        copy_str(c->hit.source, sizeof(c->hit.source), src ? src : "");
        copy_str(c->hit.title, sizeof(c->hit.title), ttl ? ttl : "");
        copy_str(c->hit.session_id, sizeof(c->hit.session_id), sid ? sid : "");
        copy_str(c->hit.file_path, sizeof(c->hit.file_path), fp ? fp : "");
        if (!c->hit.snippet[0] && cnt) {
            make_snippet_single_line(cnt, c->hit.snippet, sizeof(c->hit.snippet));
        }
    }
    sqlite3_finalize(st);
}

int nt_memory_search(NtStore *store,
                     const NtConfig *cfg,
                     NtStaticEmbedModel **static_cache,
                     const char *query,
                     const char *scope,
                     size_t limit,
                     NtMemoryHit **hits_out,
                     size_t *count_out,
                     const char **mode_out,
                     char *errbuf,
                     size_t errlen) {
    if (hits_out) *hits_out = NULL;
    if (count_out) *count_out = 0;
    if (mode_out) *mode_out = "fts5";

    sqlite3 *db = nt_store_raw_db(store);
    if (!db || !hits_out || !count_out) {
        set_err(errbuf, errlen, "invalid memory search arguments");
        return -1;
    }
    if (!query || !query[0]) return 0;

    if (limit == 0) limit = MEM_DEFAULT_SEARCH_LIMIT;
    if (limit > 100) limit = 100;

    char fts_scope[96], vec_scope[96];
    if (parse_scope_clause(scope, "mem_fts.source", fts_scope, sizeof(fts_scope)) != 0 ||
        parse_scope_clause(scope, "d.source", vec_scope, sizeof(vec_scope)) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid scope: %s", scope ? scope : "");
        return -1;
    }

    SearchCandidate *cands = NULL;
    size_t cand_count = 0, cand_cap = 0;

    /* 1. FTS5 BM25 search */
    int has_fts = mem_fts_exists(db);
    NtStrBuf fts_q;
    nt_sb_init(&fts_q);
    int has_fts_q = (nt_memory_build_fts_query(query, &fts_q) == 0);
    if (has_fts && has_fts_q && fts_q.data && fts_q.data[0]) {
        char sql[512];
        snprintf(sql, sizeof(sql),
                 "SELECT mem_fts.doc_key, mem_fts.source, mem_fts.title, "
                 "       COALESCE(d.session_id, ''), COALESCE(d.file_path, ''), "
                 "       snippet(mem_fts, 1, '[', ']', '...', 18), "
                 "       bm25(mem_fts) "
                 "FROM mem_fts "
                 "LEFT JOIN mem_docs d ON d.doc_key = mem_fts.doc_key "
                 "WHERE mem_fts MATCH ?%s "
                 "ORDER BY bm25(mem_fts) ASC "
                 "LIMIT %d;",
                 fts_scope, MEM_CANDIDATE_LIMIT);

        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, fts_q.data, -1, SQLITE_TRANSIENT);
            int rank = 0;
            while (sqlite3_step(st) == SQLITE_ROW) {
                const char *dk = (const char *)sqlite3_column_text(st, 0);
                if (!dk || !dk[0]) continue;
                SearchCandidate *c = find_or_add_candidate(&cands, &cand_count, &cand_cap, dk);
                if (!c) break;
                c->fts_rank = rank++;
                const char *src = (const char *)sqlite3_column_text(st, 1);
                const char *ttl = (const char *)sqlite3_column_text(st, 2);
                const char *sid = (const char *)sqlite3_column_text(st, 3);
                const char *fp = (const char *)sqlite3_column_text(st, 4);
                const char *snip = (const char *)sqlite3_column_text(st, 5);
                c->bm25_score = sqlite3_column_double(st, 6);
                copy_str(c->hit.source, sizeof(c->hit.source), src ? src : "");
                copy_str(c->hit.title, sizeof(c->hit.title), ttl ? ttl : "");
                copy_str(c->hit.session_id, sizeof(c->hit.session_id), sid ? sid : "");
                copy_str(c->hit.file_path, sizeof(c->hit.file_path), fp ? fp : "");
                if (snip) make_snippet_single_line(snip, c->hit.snippet, sizeof(c->hit.snippet));
            }
            sqlite3_finalize(st);
        }
    }
    nt_sb_free(&fts_q);

    /* 2. Optional hybrid vector search */
    int use_hybrid = 0;
    if (cfg && cfg->embed_mode[0] && nt_stricmp(cfg->embed_mode, "none") != 0) {
        NtEmbedVec qvec = {0, 0.0f, NULL};
        char sig[160] = {0};
        if (nt_embed_text(cfg, static_cache, query, &qvec, sig, sizeof(sig), NULL, 0) == 0 &&
            qvec.data && qvec.dims > 0 && qvec.scale > 0.0f) {
            use_hybrid = 1;

            char vsql[512];
            snprintf(vsql, sizeof(vsql),
                     "SELECT v.doc_key, v.scale, v.vec "
                     "FROM mem_vecs v "
                     "JOIN mem_docs d ON d.doc_key = v.doc_key "
                     "WHERE v.model_sig = ? AND v.dims = ?%s;",
                     vec_scope);

            VecHit *vhits = NULL;
            size_t vcount = 0, vcap = 0;
            sqlite3_stmt *st = NULL;
            if (sqlite3_prepare_v2(db, vsql, -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, sig, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(st, 2, (int)qvec.dims);
                while (sqlite3_step(st) == SQLITE_ROW) {
                    const char *dk = (const char *)sqlite3_column_text(st, 0);
                    float scale = (float)sqlite3_column_double(st, 1);
                    const void *blob = sqlite3_column_blob(st, 2);
                    int blen = sqlite3_column_bytes(st, 2);
                    if (!dk || !dk[0] || !blob || blen != (int)qvec.dims) continue;
                    float dot = nt_vec_dot_i8(qvec.data, qvec.scale, (const int8_t *)blob, scale, qvec.dims);
                    if (dot < MEM_VEC_MIN_COSINE) continue;
                    if (vcount >= vcap) {
                        size_t nc = vcap ? vcap * 2 : 64;
                        VecHit *tmp = (VecHit *)realloc(vhits, nc * sizeof(VecHit));
                        if (!tmp) break;
                        vhits = tmp;
                        vcap = nc;
                    }
                    copy_str(vhits[vcount].doc_key, sizeof(vhits[vcount].doc_key), dk);
                    vhits[vcount].dot = dot;
                    ++vcount;
                }
                sqlite3_finalize(st);
            }

            if (vcount > 0) {
                qsort(vhits, vcount, sizeof(VecHit), cmp_vec_hit_desc);
                size_t top_v = vcount < (size_t)MEM_CANDIDATE_LIMIT ? vcount : (size_t)MEM_CANDIDATE_LIMIT;
                for (size_t i = 0; i < top_v; ++i) {
                    SearchCandidate *c = find_or_add_candidate(&cands, &cand_count, &cand_cap,
                                                               vhits[i].doc_key);
                    if (!c) break;
                    c->vec_rank = (int)i;
                    if (!c->hit.source[0]) {
                        populate_doc_metadata(db, c);
                    }
                }
            }
            free(vhits);
        }
        nt_embed_vec_free(&qvec);
    }

    if (mode_out) *mode_out = use_hybrid ? "hybrid" : "fts5";

    if (cand_count == 0) {
        free(cands);
        return 0;
    }

    for (size_t i = 0; i < cand_count; ++i) {
        if (use_hybrid) {
            double s = 0.0;
            if (cands[i].fts_rank >= 0) s += 1.0 / (60.0 + (double)(cands[i].fts_rank + 1));
            if (cands[i].vec_rank >= 0) s += 1.0 / (60.0 + (double)(cands[i].vec_rank + 1));
            cands[i].hit.score = s;
        } else {
            /* SQLite FTS5 bm25() is negative when rare and >= 0 when df >= N/2 on tiny corpora.
             * Map strictly monotonically into (0, +inf) so valid matches never display score=0.000. */
            double x = -cands[i].bm25_score;
            cands[i].hit.score = (x >= 0.0) ? (1.0 + x) : (1.0 / (1.0 - x));
        }
    }

    qsort(cands, cand_count, sizeof(SearchCandidate), cmp_candidate_desc);

    size_t out_n = cand_count < limit ? cand_count : limit;
    NtMemoryHit *hits = (NtMemoryHit *)calloc(out_n, sizeof(NtMemoryHit));
    if (!hits) {
        free(cands);
        set_err(errbuf, errlen, "out of memory");
        return -1;
    }
    for (size_t i = 0; i < out_n; ++i) {
        hits[i] = cands[i].hit;
    }
    free(cands);
    *hits_out = hits;
    *count_out = out_n;
    return 0;
}

static int count_query_int(sqlite3 *db, const char *sql) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    int v = 0;
    if (sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return v;
}

int nt_memory_stats(NtStore *store, const NtConfig *cfg, NtMemoryStats *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    copy_str(out->embed_mode, sizeof(out->embed_mode),
             (cfg && cfg->embed_mode[0]) ? cfg->embed_mode : "none");

    sqlite3 *db = nt_store_raw_db(store);
    if (!db) return -1;

    out->fts_available = mem_fts_exists(db);
    out->session_docs = count_query_int(db, "SELECT COUNT(*) FROM mem_docs WHERE source = 'session';");
    out->note_ws_docs = count_query_int(db, "SELECT COUNT(*) FROM mem_docs WHERE source = 'note_ws';");
    out->note_global_docs = count_query_int(db, "SELECT COUNT(*) FROM mem_docs WHERE source = 'note_global';");
    out->workspace_docs = count_query_int(db, "SELECT COUNT(*) FROM mem_docs WHERE source = 'workspace';");
    out->vector_docs = count_query_int(db, "SELECT COUNT(*) FROM mem_vecs;");
    return 0;
}
