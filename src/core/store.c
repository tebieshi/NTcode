#include "core/store.h"
#include "core/memory.h"
#include "core/sec.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sqlite3.h"
#include "yyjson.h"

#define MAX_INLINE_BLOB_BYTES (4u * 1024u * 1024u)

struct NtStore {
    sqlite3 *db;
    int encrypt_sessions;
};

static long now_epoch(void) {
    return (long)time(NULL);
}

static int exec_sql(sqlite3 *db, const char *sql, char *errbuf, size_t errlen) {
    char *errmsg = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &errmsg) != SQLITE_OK) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "sqlite: %s", errmsg ? errmsg : "exec failed");
        sqlite3_free(errmsg);
        return -1;
    }
    return 0;
}

NtStore *nt_store_open(const char *db_path, char *errbuf, size_t errlen) {
    if (!db_path) return NULL;
    sqlite3 *db = NULL;
    if (sqlite3_open(db_path, &db) != SQLITE_OK) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "sqlite_open(%s): %s", db_path, db ? sqlite3_errmsg(db) : "oom");
        }
        if (db) sqlite3_close(db);
        return NULL;
    }

    const char *schema =
        "CREATE TABLE IF NOT EXISTS sessions ("
        "  id TEXT PRIMARY KEY,"
        "  model TEXT,"
        "  cwd TEXT,"
        "  created_at INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS messages ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id TEXT NOT NULL,"
        "  turn_id INTEGER NOT NULL,"
        "  role TEXT NOT NULL,"
        "  content TEXT,"
        "  reasoning_content TEXT,"
        "  tool_call_id TEXT,"
        "  tool_calls_json TEXT,"
        "  created_at INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS blobs ("
        "  sha256 TEXT PRIMARY KEY,"
        "  size INTEGER NOT NULL,"
        "  data BLOB NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS mutations ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id TEXT NOT NULL,"
        "  turn_id INTEGER NOT NULL,"
        "  seq INTEGER NOT NULL,"
        "  kind TEXT NOT NULL,"
        "  target_path TEXT NOT NULL,"
        "  before_existed INTEGER NOT NULL,"
        "  before_sha256 TEXT,"
        "  after_sha256 TEXT,"
        "  created_at INTEGER NOT NULL"
        ");";

    if (exec_sql(db, schema, errbuf, errlen) != 0) {
        sqlite3_close(db);
        return NULL;
    }

    /* Idempotent migrations for pre-v1.1 databases (ignore duplicate column errors). */
    sqlite3_exec(db, "ALTER TABLE messages ADD COLUMN tool_call_id TEXT;", NULL, NULL, NULL);
    sqlite3_exec(db, "ALTER TABLE messages ADD COLUMN tool_calls_json TEXT;", NULL, NULL, NULL);
    sqlite3_exec(db, "CREATE INDEX IF NOT EXISTS idx_messages_session ON messages(session_id, id);", NULL, NULL, NULL);
    sqlite3_exec(db, "CREATE INDEX IF NOT EXISTS idx_mutations_session ON mutations(session_id, turn_id, seq);", NULL, NULL, NULL);
    sqlite3_exec(db, "PRAGMA secure_delete = ON;", NULL, NULL, NULL);
    /* Non-fatal: initializes mem_docs, mem_vecs, and mem_fts when FTS5 is enabled. */
    (void)nt_memory_init_schema(db, NULL, 0);

#ifdef _WIN32
    if (strcmp(db_path, ":memory:") != 0) {
        nt_sec_restrict_file_acl(db_path);
    }
#endif

    NtStore *s = (NtStore *)calloc(1, sizeof(*s));
    if (!s) {
        sqlite3_close(db);
        return NULL;
    }
    s->db = db;
    return s;
}

void nt_store_set_encrypt(NtStore *s, int enable) {
    if (!s) return;
    s->encrypt_sessions = enable ? 1 : 0;
}

struct sqlite3 *nt_store_raw_db(NtStore *s) {
    return s ? s->db : NULL;
}

int nt_store_is_encrypted(const NtStore *s) {
    return (s && s->encrypt_sessions) ? 1 : 0;
}

int nt_store_gc_blobs(NtStore *s) {
    if (!s || !s->db) return -1;
    const char *sql =
        "DELETE FROM blobs WHERE sha256 NOT IN ("
        "  SELECT before_sha256 FROM mutations WHERE before_sha256 IS NOT NULL"
        ");";
    return exec_sql(s->db, sql, NULL, 0);
}

int nt_store_vacuum(NtStore *s) {
    if (!s || !s->db) return -1;
    return exec_sql(s->db, "VACUUM;", NULL, 0);
}

int nt_store_delete_session(NtStore *s, const char *session_id) {
    if (!s || !s->db || !session_id || !session_id[0]) return -1;
    exec_sql(s->db, "BEGIN IMMEDIATE;", NULL, 0);
    const char *stmts[] = {
        "DELETE FROM messages WHERE session_id = ?;",
        "DELETE FROM mutations WHERE session_id = ?;",
        "DELETE FROM sessions WHERE id = ?;"
    };
    int deleted = 0;
    for (int i = 0; i < 3; ++i) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(s->db, stmts[i], -1, &st, NULL) != SQLITE_OK) {
            exec_sql(s->db, "ROLLBACK;", NULL, 0);
            return -1;
        }
        sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
        int rc = sqlite3_step(st);
        if (i == 2 && sqlite3_changes(s->db) > 0) deleted = 1;
        sqlite3_finalize(st);
        if (rc != SQLITE_DONE) {
            exec_sql(s->db, "ROLLBACK;", NULL, 0);
            return -1;
        }
    }
    exec_sql(s->db, "COMMIT;", NULL, 0);
    (void)nt_memory_delete_session_docs(s, session_id);
    nt_store_gc_blobs(s);
    return deleted ? 0 : -1;
}

int nt_store_purge_sessions(NtStore *s, const char *keep_session_id) {
    if (!s || !s->db) return -1;
    int keep = (keep_session_id && keep_session_id[0]);
    exec_sql(s->db, "BEGIN IMMEDIATE;", NULL, 0);
    const char *stmts_keep[] = {
        "DELETE FROM messages WHERE session_id != ?;",
        "DELETE FROM mutations WHERE session_id != ?;",
        "DELETE FROM sessions WHERE id != ?;"
    };
    const char *stmts_all[] = {
        "DELETE FROM messages;",
        "DELETE FROM mutations;",
        "DELETE FROM sessions;"
    };
    for (int i = 0; i < 3; ++i) {
        sqlite3_stmt *st = NULL;
        const char *sql = keep ? stmts_keep[i] : stmts_all[i];
        if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) {
            exec_sql(s->db, "ROLLBACK;", NULL, 0);
            return -1;
        }
        if (keep) sqlite3_bind_text(st, 1, keep_session_id, -1, SQLITE_TRANSIENT);
        int rc = sqlite3_step(st);
        sqlite3_finalize(st);
        if (rc != SQLITE_DONE) {
            exec_sql(s->db, "ROLLBACK;", NULL, 0);
            return -1;
        }
    }
    exec_sql(s->db, "COMMIT;", NULL, 0);
    (void)nt_memory_purge_session_docs(s, keep_session_id);
    nt_store_gc_blobs(s);
    nt_store_vacuum(s);
    return 0;
}

void nt_store_close(NtStore *s) {
    if (!s) return;
    if (s->db) sqlite3_close(s->db);
    free(s);
}

int nt_store_create_session(NtStore *s, const char *session_id, const char *model,
                            const char *cwd, char *errbuf, size_t errlen) {
    if (!s || !s->db || !session_id) return -1;
    sqlite3_stmt *st = NULL;
    const char *sql = "INSERT OR REPLACE INTO sessions (id, model, cwd, created_at) VALUES (?, ?, ?, ?);";
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "sqlite prepare: %s", sqlite3_errmsg(s->db));
        return -1;
    }
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, model ? model : "", -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, cwd ? cwd : "", -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 4, (sqlite3_int64)now_epoch());
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "sqlite insert session: %s", sqlite3_errmsg(s->db));
        return -1;
    }
    return 0;
}

int nt_store_reuse_or_create_session(NtStore *s, const char *candidate_id, const char *model,
                                     const char *cwd, char *active_id_out, size_t active_id_len,
                                     char *errbuf, size_t errlen) {
    if (!s || !s->db || !candidate_id || !candidate_id[0] || !active_id_out || active_id_len == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid session arguments");
        return -1;
    }

    char cand_copy[48];
    snprintf(cand_copy, sizeof(cand_copy), "%s", candidate_id);

    const char *find_sql =
        "SELECT s.id FROM sessions s "
        "WHERE NOT EXISTS (SELECT 1 FROM messages m WHERE m.session_id = s.id) "
        "  AND NOT EXISTS (SELECT 1 FROM mutations mu WHERE mu.session_id = s.id) "
        "ORDER BY s.created_at DESC, s.rowid DESC "
        "LIMIT 1;";

    char reused_id[48] = {0};
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, find_sql, -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char *id = sqlite3_column_text(st, 0);
            if (id && id[0]) {
                snprintf(reused_id, sizeof(reused_id), "%s", (const char *)id);
            }
        }
        sqlite3_finalize(st);
    }

    if (reused_id[0]) {
        const char *upd_sql =
            "UPDATE sessions SET model = ?, cwd = ?, created_at = ? WHERE id = ?;";
        st = NULL;
        if (sqlite3_prepare_v2(s->db, upd_sql, -1, &st, NULL) != SQLITE_OK) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "sqlite prepare update session: %s", sqlite3_errmsg(s->db));
            return -1;
        }
        sqlite3_bind_text(st, 1, model ? model : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, cwd ? cwd : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 3, (sqlite3_int64)now_epoch());
        sqlite3_bind_text(st, 4, reused_id, -1, SQLITE_TRANSIENT);
        int rc = sqlite3_step(st);
        sqlite3_finalize(st);
        if (rc != SQLITE_DONE) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "sqlite update session: %s", sqlite3_errmsg(s->db));
            return -1;
        }

        const char *prune_sql =
            "DELETE FROM sessions "
            "WHERE id != ? "
            "  AND NOT EXISTS (SELECT 1 FROM messages m WHERE m.session_id = sessions.id) "
            "  AND NOT EXISTS (SELECT 1 FROM mutations mu WHERE mu.session_id = sessions.id);";
        st = NULL;
        if (sqlite3_prepare_v2(s->db, prune_sql, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, reused_id, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }

        snprintf(active_id_out, active_id_len, "%s", reused_id);
        return 0;
    }

    if (nt_store_create_session(s, cand_copy, model, cwd, errbuf, errlen) != 0) {
        return -1;
    }
    snprintf(active_id_out, active_id_len, "%s", cand_copy);
    return 0;
}

int nt_store_delete_session_if_empty(NtStore *s, const char *session_id) {
    if (!s || !s->db || !session_id || !session_id[0]) return -1;
    const char *sql =
        "DELETE FROM sessions "
        "WHERE id = ? "
        "  AND NOT EXISTS (SELECT 1 FROM messages m WHERE m.session_id = sessions.id) "
        "  AND NOT EXISTS (SELECT 1 FROM mutations mu WHERE mu.session_id = sessions.id);";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

static const char *maybe_encrypt_field(int enc, const char *plain, char **owned_out) {
    *owned_out = NULL;
    if (!enc || !plain || !plain[0]) return plain;
    char *wrapped = NULL;
    if (nt_sec_protect_string(plain, &wrapped) == 0 && wrapped) {
        *owned_out = wrapped;
        return wrapped;
    }
    return plain;
}

static const char *maybe_decrypt_field(const char *stored, char **owned_out) {
    *owned_out = NULL;
    if (!stored || !stored[0]) return "";
    if (!nt_sec_is_dpapi_wrapped(stored)) return stored;
    char *plain = NULL;
    if (nt_sec_unprotect_string(stored, &plain) == 0 && plain) {
        *owned_out = plain;
        return plain;
    }
    return "[encrypted — unreadable by this Windows account]";
}

int nt_store_log_message_ex(NtStore *s, const char *session_id, int turn_id,
                            const char *role, const char *content,
                            const char *reasoning_content,
                            const char *tool_call_id,
                            const char *tool_calls_json) {
    if (!s || !s->db || !session_id) return -1;
    sqlite3_stmt *st = NULL;
    const char *sql =
        "INSERT INTO messages "
        "(session_id, turn_id, role, content, reasoning_content, tool_call_id, tool_calls_json, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    char *enc_c = NULL, *enc_r = NULL, *enc_tc = NULL;
    const char *c_bind = maybe_encrypt_field(s->encrypt_sessions, content ? content : "", &enc_c);
    const char *r_bind = maybe_encrypt_field(s->encrypt_sessions, reasoning_content, &enc_r);
    const char *tc_bind = maybe_encrypt_field(s->encrypt_sessions, tool_calls_json, &enc_tc);
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, turn_id);
    sqlite3_bind_text(st, 3, role ? role : "", -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, c_bind ? c_bind : "", -1, SQLITE_TRANSIENT);
    if (r_bind && *r_bind)
        sqlite3_bind_text(st, 5, r_bind, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(st, 5);
    if (tool_call_id && *tool_call_id)
        sqlite3_bind_text(st, 6, tool_call_id, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(st, 6);
    if (tc_bind && *tc_bind)
        sqlite3_bind_text(st, 7, tc_bind, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(st, 7);
    sqlite3_bind_int64(st, 8, (sqlite3_int64)now_epoch());
    int rc = sqlite3_step(st);
    sqlite3_int64 msg_id = (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(s->db) : 0;
    sqlite3_finalize(st);
    free(enc_c);
    free(enc_r);
    free(enc_tc);
    if (rc == SQLITE_DONE && !s->encrypt_sessions && msg_id > 0 &&
        role && content && content[0] &&
        (strcmp(role, "user") == 0 || strcmp(role, "assistant") == 0)) {
        char doc_key[256];
        char title[192];
        snprintf(doc_key, sizeof(doc_key), "sess:%s:%lld", session_id, (long long)msg_id);
        snprintf(title, sizeof(title), "Session %s (%s turn %d)", session_id, role, turn_id);
        (void)nt_memory_upsert_doc(s, NULL, NULL, doc_key, "session", title,
                                   session_id, NULL, 0, 0, content, NULL, 0);
    }
    return (rc == SQLITE_DONE) ? 0 : -1;
}

int nt_store_log_message(NtStore *s, const char *session_id, int turn_id,
                         const char *role, const char *content,
                         const char *reasoning_content) {
    return nt_store_log_message_ex(s, session_id, turn_id, role, content, reasoning_content, NULL, NULL);
}

static void copy_preview_single_line(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t out = 0;
    int prev_ws = 1;
    for (size_t i = 0; src[i] && out + 1 < dst_sz; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_ws && out + 1 < dst_sz) {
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

int nt_store_list_sessions(NtStore *s, NtSessionSummary **out, size_t *count_out, size_t limit) {
    if (out) *out = NULL;
    if (count_out) *count_out = 0;
    if (!s || !s->db || !out || !count_out) return -1;
    if (limit == 0) limit = 50;

    const char *sql =
        "SELECT s.id, s.model, s.cwd, "
        "  COALESCE((SELECT MAX(m.created_at) FROM messages m WHERE m.session_id = s.id), s.created_at) AS last_at, "
        "  (SELECT COUNT(*) FROM messages m WHERE m.session_id = s.id) AS msg_cnt, "
        "  (SELECT COUNT(*) FROM mutations mu WHERE mu.session_id = s.id) AS mut_cnt, "
        "  (SELECT m.content FROM messages m WHERE m.session_id = s.id AND m.role = 'user' ORDER BY m.id ASC LIMIT 1) AS first_msg "
        "FROM sessions s "
        "ORDER BY last_at DESC, s.created_at DESC "
        "LIMIT ?;";

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int64(st, 1, (sqlite3_int64)limit);

    NtSessionSummary *arr = NULL;
    size_t count = 0, cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (count >= cap) {
            size_t nc = cap ? cap * 2 : 16;
            NtSessionSummary *tmp = (NtSessionSummary *)realloc(arr, nc * sizeof(NtSessionSummary));
            if (!tmp) {
                free(arr);
                sqlite3_finalize(st);
                return -1;
            }
            arr = tmp;
            cap = nc;
        }
        NtSessionSummary *it = &arr[count++];
        memset(it, 0, sizeof(*it));
        const unsigned char *id = sqlite3_column_text(st, 0);
        const unsigned char *md = sqlite3_column_text(st, 1);
        const unsigned char *cw = sqlite3_column_text(st, 2);
        const unsigned char *fm = sqlite3_column_text(st, 6);
        if (id) snprintf(it->id, sizeof(it->id), "%s", (const char *)id);
        if (md) snprintf(it->model, sizeof(it->model), "%s", (const char *)md);
        if (cw) snprintf(it->cwd, sizeof(it->cwd), "%s", (const char *)cw);
        it->created_at = (int64_t)sqlite3_column_int64(st, 3);
        it->message_count = sqlite3_column_int(st, 4);
        it->mutation_count = sqlite3_column_int(st, 5);
        if (fm) {
            char *dec_fm = NULL;
            const char *pv = maybe_decrypt_field((const char *)fm, &dec_fm);
            copy_preview_single_line(it->preview, sizeof(it->preview), pv);
            if (dec_fm) {
                nt_sec_zero(dec_fm, strlen(dec_fm));
                free(dec_fm);
            }
        }
    }
    sqlite3_finalize(st);
    *out = arr;
    *count_out = count;
    return 0;
}

int nt_store_find_latest_session(NtStore *s, const char *exclude_session_id, char *id_out, size_t id_len) {
    if (id_out && id_len) id_out[0] = '\0';
    if (!s || !s->db || !id_out || id_len == 0) return -1;

    const char *sql =
        "SELECT s.id FROM sessions s "
        "WHERE EXISTS (SELECT 1 FROM messages m WHERE m.session_id = s.id) "
        "  AND (?1 IS NULL OR s.id != ?1) "
        "ORDER BY (SELECT MAX(m.created_at) FROM messages m WHERE m.session_id = s.id) DESC, s.created_at DESC "
        "LIMIT 1;";

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    if (exclude_session_id && exclude_session_id[0])
        sqlite3_bind_text(st, 1, exclude_session_id, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(st, 1);

    int rc = -1;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *id = sqlite3_column_text(st, 0);
        if (id && id[0]) {
            snprintf(id_out, id_len, "%s", (const char *)id);
            rc = 0;
        }
    }
    sqlite3_finalize(st);
    return rc;
}

int nt_store_resolve_session(NtStore *s, const char *id_or_prefix, char *resolved_out, size_t resolved_len,
                             char *errbuf, size_t errlen) {
    if (resolved_out && resolved_len) resolved_out[0] = '\0';
    if (!s || !s->db || !id_or_prefix || !id_or_prefix[0] || !resolved_out || resolved_len == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid session id");
        return -1;
    }

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, "SELECT id FROM sessions WHERE id = ? LIMIT 1;", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, id_or_prefix, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            const unsigned char *id = sqlite3_column_text(st, 0);
            if (id) {
                snprintf(resolved_out, resolved_len, "%s", (const char *)id);
                sqlite3_finalize(st);
                return 0;
            }
        }
        sqlite3_finalize(st);
    }

    NtStrBuf pat;
    nt_sb_init(&pat);
    for (size_t i = 0; id_or_prefix[i]; ++i) {
        char c = id_or_prefix[i];
        if (c == '%' || c == '_' || c == '\\') nt_sb_append_char(&pat, '\\');
        nt_sb_append_char(&pat, c);
    }
    nt_sb_append_char(&pat, '%');

    char first_match[48] = {0};
    int matches = 0;
    if (sqlite3_prepare_v2(s->db,
                           "SELECT id FROM sessions WHERE id LIKE ? ESCAPE '\\' ORDER BY created_at DESC LIMIT 2;",
                           -1, &st, NULL) != SQLITE_OK) {
        nt_sb_free(&pat);
        if (errbuf && errlen) snprintf(errbuf, errlen, "sqlite query error");
        return -1;
    }
    sqlite3_bind_text(st, 1, pat.data ? pat.data : "%", -1, SQLITE_TRANSIENT);
    while (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *id = sqlite3_column_text(st, 0);
        if (id) {
            if (matches == 0) snprintf(first_match, sizeof(first_match), "%s", (const char *)id);
            ++matches;
        }
    }
    sqlite3_finalize(st);
    nt_sb_free(&pat);

    if (matches == 1) {
        snprintf(resolved_out, resolved_len, "%s", first_match);
        return 0;
    }
    if (matches == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "session not found: %s", id_or_prefix);
    } else {
        if (errbuf && errlen) snprintf(errbuf, errlen, "ambiguous session prefix: %s", id_or_prefix);
    }
    return -1;
}

typedef struct PendingTools {
    char **ids;
    int *answered;
    size_t count;
    int turn_id;
} PendingTools;

static void pending_tools_clear(PendingTools *pt) {
    if (!pt) return;
    if (pt->ids) {
        for (size_t i = 0; i < pt->count; ++i) free(pt->ids[i]);
        free(pt->ids);
    }
    free(pt->answered);
    pt->ids = NULL;
    pt->answered = NULL;
    pt->count = 0;
    pt->turn_id = 0;
}

static void pending_tools_flush(PendingTools *pt, NtChatHistory *hist) {
    if (!pt || !hist || pt->count == 0) {
        pending_tools_clear(pt);
        return;
    }
    for (size_t i = 0; i < pt->count; ++i) {
        if (!pt->answered[i] && pt->ids[i] && pt->ids[i][0]) {
            NtMessage *tm = nt_history_push(hist, "tool", pt->turn_id);
            if (tm) {
                snprintf(tm->tool_call_id, sizeof(tm->tool_call_id), "%s", pt->ids[i]);
                nt_sb_append_str(&tm->content, "{\"ok\":false,\"error\":\"session interrupted\"}");
            }
        }
    }
    pending_tools_clear(pt);
}

int nt_store_load_messages(NtStore *s, const char *session_id, NtChatHistory *hist_out, int *max_turn_out) {
    if (max_turn_out) *max_turn_out = 0;
    if (!s || !s->db || !session_id || !hist_out) return -1;

    const char *sql =
        "SELECT turn_id, role, content, reasoning_content, tool_call_id, tool_calls_json "
        "FROM messages WHERE session_id = ? ORDER BY id ASC;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);

    PendingTools pt;
    memset(&pt, 0, sizeof(pt));
    int max_turn = 0;

    while (sqlite3_step(st) == SQLITE_ROW) {
        int turn_id = sqlite3_column_int(st, 0);
        if (turn_id > max_turn) max_turn = turn_id;

        const unsigned char *r_raw = sqlite3_column_text(st, 1);
        const char *role = r_raw ? (const char *)r_raw : "";
        const unsigned char *c_raw = sqlite3_column_text(st, 2);
        const char *content_stored = c_raw ? (const char *)c_raw : "";
        const unsigned char *rc_raw = sqlite3_column_text(st, 3);
        const char *reasoning_stored = rc_raw ? (const char *)rc_raw : "";
        const unsigned char *tcid_raw = sqlite3_column_text(st, 4);
        const char *tcid = tcid_raw ? (const char *)tcid_raw : "";
        const unsigned char *tcjson_raw = sqlite3_column_text(st, 5);
        const char *tcjson_stored = tcjson_raw ? (const char *)tcjson_raw : "";

        if (strcmp(role, "system") == 0) {
            continue;
        }

        char *dec_c = NULL, *dec_r = NULL, *dec_tc = NULL;
        const char *content = maybe_decrypt_field(content_stored, &dec_c);
        const char *reasoning = maybe_decrypt_field(reasoning_stored, &dec_r);
        const char *tcjson = maybe_decrypt_field(tcjson_stored, &dec_tc);

        if (strcmp(role, "tool") == 0) {
            if (!tcid[0] || pt.count == 0) {
                /* Skip legacy v1.0 orphan tool row with no matching assistant.tool_calls. */
                if (dec_c) { nt_sec_zero(dec_c, strlen(dec_c)); free(dec_c); }
                if (dec_r) { nt_sec_zero(dec_r, strlen(dec_r)); free(dec_r); }
                if (dec_tc) { nt_sec_zero(dec_tc, strlen(dec_tc)); free(dec_tc); }
                continue;
            }
            int found = -1;
            for (size_t i = 0; i < pt.count; ++i) {
                if (!pt.answered[i] && pt.ids[i] && strcmp(pt.ids[i], tcid) == 0) {
                    found = (int)i;
                    break;
                }
            }
            if (found >= 0) {
                pt.answered[found] = 1;
                NtMessage *tm = nt_history_push(hist_out, "tool", turn_id);
                if (tm) {
                    snprintf(tm->tool_call_id, sizeof(tm->tool_call_id), "%s", tcid);
                    nt_sb_append_str(&tm->content, content);
                }
            }
            if (dec_c) { nt_sec_zero(dec_c, strlen(dec_c)); free(dec_c); }
            if (dec_r) { nt_sec_zero(dec_r, strlen(dec_r)); free(dec_r); }
            if (dec_tc) { nt_sec_zero(dec_tc, strlen(dec_tc)); free(dec_tc); }
            continue;
        }

        if (strcmp(role, "user") != 0 && strcmp(role, "assistant") != 0) {
            if (dec_c) { nt_sec_zero(dec_c, strlen(dec_c)); free(dec_c); }
            if (dec_r) { nt_sec_zero(dec_r, strlen(dec_r)); free(dec_r); }
            if (dec_tc) { nt_sec_zero(dec_tc, strlen(dec_tc)); free(dec_tc); }
            continue;
        }

        /* Close any unanswered tool calls from a previous interrupted assistant message. */
        pending_tools_flush(&pt, hist_out);

        NtMessage *m = nt_history_push(hist_out, role, turn_id);
        if (m) {
            if (content[0]) nt_sb_append_str(&m->content, content);
            if (reasoning[0]) nt_sb_append_str(&m->reasoning_content, reasoning);
        }

        if (m && strcmp(role, "assistant") == 0 && tcjson[0] && tcjson[0] == '[') {
            yyjson_doc *doc = yyjson_read(tcjson, strlen(tcjson), 0);
            if (doc && yyjson_is_arr(yyjson_doc_get_root(doc))) {
                yyjson_val *arr = yyjson_doc_get_root(doc);
                size_t n = yyjson_arr_size(arr);
                if (n > 0) {
                    pt.ids = (char **)calloc(n, sizeof(char *));
                    pt.answered = (int *)calloc(n, sizeof(int));
                    pt.turn_id = turn_id;
                    if (pt.ids && pt.answered) {
                        size_t idx, max;
                        yyjson_val *item;
                        yyjson_arr_foreach(arr, idx, max, item) {
                            if (!yyjson_is_obj(item)) continue;
                            yyjson_val *idv = yyjson_obj_get(item, "id");
                            yyjson_val *nv = yyjson_obj_get(item, "name");
                            yyjson_val *av = yyjson_obj_get(item, "arguments");
                            if (!yyjson_is_str(idv) || !yyjson_is_str(nv)) continue;
                            const char *id_s = yyjson_get_str(idv);
                            const char *name_s = yyjson_get_str(nv);
                            const char *args_s = yyjson_is_str(av) ? yyjson_get_str(av) : "{}";
                            if (!id_s || !id_s[0] || !name_s || !name_s[0]) continue;
                            nt_message_add_tool_call(m, id_s, name_s, args_s ? args_s : "{}");
                            pt.ids[pt.count++] = nt_strdup(id_s);
                        }
                    } else {
                        pending_tools_clear(&pt);
                    }
                }
            }
            if (doc) yyjson_doc_free(doc);
        }
        if (dec_c) { nt_sec_zero(dec_c, strlen(dec_c)); free(dec_c); }
        if (dec_r) { nt_sec_zero(dec_r, strlen(dec_r)); free(dec_r); }
        if (dec_tc) { nt_sec_zero(dec_tc, strlen(dec_tc)); free(dec_tc); }
    }
    sqlite3_finalize(st);
    pending_tools_flush(&pt, hist_out);

    if (max_turn_out) *max_turn_out = max_turn;
    return 0;
}

static int put_blob(sqlite3 *db, const char *sha256, const void *data, size_t len) {
    if (len > (size_t)INT_MAX) return -1;
    sqlite3_stmt *st = NULL;
    const char *sql = "INSERT OR IGNORE INTO blobs (sha256, size, data) VALUES (?, ?, ?);";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, sha256, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, (sqlite3_int64)len);
    sqlite3_bind_blob(st, 3, data ? data : "", (int)len, SQLITE_TRANSIENT);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

int nt_store_record_file_mutation(NtStore *s, const char *session_id,
                                  int turn_id, int seq, const char *kind,
                                  const char *target_path,
                                  int before_existed, const void *before_data, size_t before_len,
                                  const void *after_data, size_t after_len,
                                  int *backed_up_out) {
    if (backed_up_out) *backed_up_out = 0;
    if (!s || !s->db || !session_id || !target_path) return -1;

    char before_hash[65] = {0};
    char after_hash[65] = {0};
    int has_before_blob = 0;

    if (before_existed) {
        if (before_len <= MAX_INLINE_BLOB_BYTES) {
            nt_sha256_hex(before_data ? before_data : "", before_len, before_hash);
            if (put_blob(s->db, before_hash, before_data, before_len) != 0) return -1;
            has_before_blob = 1;
            if (backed_up_out) *backed_up_out = 1;
        }
    } else {
        if (backed_up_out) *backed_up_out = 1;
    }

    if (after_data) {
        nt_sha256_hex(after_data, after_len, after_hash);
    }

    sqlite3_stmt *st = NULL;
    const char *sql =
        "INSERT INTO mutations "
        "(session_id, turn_id, seq, kind, target_path, before_existed, before_sha256, after_sha256, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;

    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, turn_id);
    sqlite3_bind_int(st, 3, seq);
    sqlite3_bind_text(st, 4, kind ? kind : "fs_write", -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, target_path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 6, before_existed ? 1 : 0);
    if (has_before_blob)
        sqlite3_bind_text(st, 7, before_hash, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(st, 7);
    if (after_hash[0])
        sqlite3_bind_text(st, 8, after_hash, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(st, 8);
    sqlite3_bind_int64(st, 9, (sqlite3_int64)now_epoch());

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

int nt_store_record_reg_mutation(NtStore *s, const char *session_id,
                                 int turn_id, int seq, const char *kind,
                                 const char *target_key,
                                 int before_existed, const char *before_snapshot_json,
                                 const char *after_summary) {
    if (!s || !s->db || !session_id || !target_key) return -1;

    char before_hash[65] = {0};
    char after_hash[65] = {0};
    int has_blob = 0;

    if (before_snapshot_json && *before_snapshot_json) {
        size_t blen = strlen(before_snapshot_json);
        if (blen <= MAX_INLINE_BLOB_BYTES) {
            nt_sha256_hex(before_snapshot_json, blen, before_hash);
            if (put_blob(s->db, before_hash, before_snapshot_json, blen) != 0) return -1;
            has_blob = 1;
        }
    }
    if (after_summary && *after_summary) {
        nt_sha256_hex(after_summary, strlen(after_summary), after_hash);
    }

    sqlite3_stmt *st = NULL;
    const char *sql =
        "INSERT INTO mutations "
        "(session_id, turn_id, seq, kind, target_path, before_existed, before_sha256, after_sha256, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;

    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, turn_id);
    sqlite3_bind_int(st, 3, seq);
    sqlite3_bind_text(st, 4, kind ? kind : "reg_write", -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, target_key, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 6, before_existed ? 1 : 0);
    if (has_blob) sqlite3_bind_text(st, 7, before_hash, -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(st, 7);
    if (after_hash[0]) sqlite3_bind_text(st, 8, after_hash, -1, SQLITE_TRANSIENT);
    else sqlite3_bind_null(st, 8);
    sqlite3_bind_int64(st, 9, (sqlite3_int64)now_epoch());

    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

int nt_store_undo_turn_count(NtStore *s, const char *session_id) {
    if (!s || !s->db || !session_id) return 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db,
                           "SELECT COUNT(DISTINCT turn_id) FROM mutations WHERE session_id = ?;",
                           -1, &st, NULL) != SQLITE_OK) {
        return 0;
    }
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    int count = 0;
    if (sqlite3_step(st) == SQLITE_ROW) count = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return count;
}

typedef struct UndoEntry {
    int64_t id;
    char *kind;
    char *target_path;
    int before_existed;
    int has_blob;
    char before_sha256[65];
    void *blob_data;
    size_t blob_len;
} UndoEntry;

int nt_store_undo_turn(NtStore *s, const char *session_id, int target_turn,
                       NtRestoreMutationCb restore_cb, void *ctx,
                       NtStrBuf *summary_out, int *restored_count_out) {
    if (restored_count_out) *restored_count_out = 0;
    if (!s || !s->db || !session_id || !restore_cb) return -1;

    sqlite3_stmt *st = NULL;
    const char *q =
        "SELECT m.id, m.kind, m.target_path, m.before_existed, m.before_sha256, b.data, b.size "
        "FROM mutations m "
        "LEFT JOIN blobs b ON b.sha256 = m.before_sha256 "
        "WHERE m.session_id = ? AND m.turn_id = ? "
        "ORDER BY m.seq DESC, m.id DESC;";
    if (sqlite3_prepare_v2(s->db, q, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, target_turn);

    UndoEntry *entries = NULL;
    size_t count = 0, cap = 0;
    int oom = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (count >= cap) {
            size_t nc = cap ? cap * 2 : 8;
            UndoEntry *p = (UndoEntry *)realloc(entries, nc * sizeof(UndoEntry));
            if (!p) {
                oom = 1;
                break;
            }
            entries = p;
            cap = nc;
        }
        UndoEntry *e = &entries[count++];
        memset(e, 0, sizeof(*e));
        e->id = (int64_t)sqlite3_column_int64(st, 0);
        const unsigned char *kd = sqlite3_column_text(st, 1);
        e->kind = nt_strdup(kd ? (const char *)kd : "fs_write");
        const unsigned char *tp = sqlite3_column_text(st, 2);
        e->target_path = nt_strdup(tp ? (const char *)tp : "");
        if (!e->kind || !e->target_path) {
            oom = 1;
            break;
        }
        e->before_existed = sqlite3_column_int(st, 3);
        const unsigned char *sh = sqlite3_column_text(st, 4);
        if (sh) snprintf(e->before_sha256, sizeof(e->before_sha256), "%s", (const char *)sh);
        if (sqlite3_column_type(st, 5) != SQLITE_NULL) {
            int blen = sqlite3_column_bytes(st, 5);
            if (blen > 0) {
                e->blob_data = malloc((size_t)blen);
                if (e->blob_data) {
                    memcpy(e->blob_data, sqlite3_column_blob(st, 5), (size_t)blen);
                    e->blob_len = (size_t)blen;
                    e->has_blob = 1;
                }
            } else if (blen == 0) {
                e->blob_len = 0;
                e->has_blob = 1;
            }
        }
    }
    sqlite3_finalize(st);

    if (oom) {
        for (size_t i = 0; i < count; ++i) {
            free(entries[i].kind);
            free(entries[i].target_path);
            free(entries[i].blob_data);
        }
        free(entries);
        if (summary_out) nt_sb_append_str(summary_out, "Undo aborted: out of memory.");
        return -1;
    }

    if (count == 0) {
        free(entries);
        if (summary_out) nt_sb_append_str(summary_out, "Nothing to undo for that turn.");
        return 0;
    }

    int restored = 0;
    int failures = 0;
    if (summary_out) {
        nt_sb_appendf(summary_out, "Undoing turn %d (%lu mutation%s):\n",
                      target_turn, (unsigned long)count, count == 1 ? "" : "s");
    }

    sqlite3_stmt *del_st = NULL;
    sqlite3_prepare_v2(s->db, "DELETE FROM mutations WHERE id = ?;", -1, &del_st, NULL);

    for (size_t i = 0; i < count; ++i) {
        UndoEntry *e = &entries[i];
        int is_reg = (strncmp(e->kind, "reg_", 4) == 0);
        if (e->before_existed && !e->has_blob) {
            if (summary_out) {
                nt_sb_appendf(summary_out, "  [skip] %s (%s)\n", e->target_path,
                              e->before_sha256[0] ? "backup blob unavailable" : "exceeded backup cap");
            }
            ++failures;
            continue;
        }
        int rrc = restore_cb(e->kind, e->target_path, e->before_existed, e->blob_data, e->blob_len, ctx);
        if (rrc == 0) {
            ++restored;
            if (del_st) {
                sqlite3_reset(del_st);
                sqlite3_clear_bindings(del_st);
                sqlite3_bind_int64(del_st, 1, (sqlite3_int64)e->id);
                sqlite3_step(del_st);
            }
            if (summary_out) {
                const char *tag = is_reg
                    ? (e->before_existed ? "reg restored" : "reg deleted")
                    : (e->before_existed ? "restored" : "deleted");
                nt_sb_appendf(summary_out, "  [%s] %s\n", tag, e->target_path);
            }
        } else {
            ++failures;
            if (summary_out) nt_sb_appendf(summary_out, "  [failed] %s\n", e->target_path);
        }
    }

    if (del_st) sqlite3_finalize(del_st);
    if (restored > 0) nt_store_gc_blobs(s);

    for (size_t i = 0; i < count; ++i) {
        free(entries[i].kind);
        free(entries[i].target_path);
        free(entries[i].blob_data);
    }
    free(entries);

    if (restored_count_out) *restored_count_out = restored;
    return failures ? -1 : 0;
}

int nt_store_undo_last_turn(NtStore *s, const char *session_id,
                            NtRestoreMutationCb restore_cb, void *ctx,
                            NtStrBuf *summary_out, int *restored_count_out) {
    if (restored_count_out) *restored_count_out = 0;
    if (!s || !s->db || !session_id || !restore_cb) return -1;

    sqlite3_stmt *st = NULL;
    int target_turn = -1;
    if (sqlite3_prepare_v2(s->db,
                           "SELECT MAX(turn_id) FROM mutations WHERE session_id = ?;",
                           -1, &st, NULL) != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) {
        target_turn = sqlite3_column_int(st, 0);
    }
    sqlite3_finalize(st);

    if (target_turn < 0) {
        if (summary_out) nt_sb_append_str(summary_out, "Nothing to undo in this session.");
        return 0;
    }

    return nt_store_undo_turn(s, session_id, target_turn, restore_cb, ctx, summary_out, restored_count_out);
}

int nt_store_list_mutations(NtStore *s, const char *session_id, NtMutationInfo **out, size_t *count_out) {
    if (out) *out = NULL;
    if (count_out) *count_out = 0;
    if (!s || !s->db || !out || !count_out) return -1;

    int filter_sess = (session_id && session_id[0] != '\0');
    const char *sql = filter_sess
        ? "SELECT m.id, m.session_id, m.turn_id, m.seq, m.kind, m.target_path, "
          "  m.before_existed, (b.sha256 IS NOT NULL), COALESCE(b.size, 0), m.created_at "
          "FROM mutations m "
          "LEFT JOIN blobs b ON b.sha256 = m.before_sha256 "
          "WHERE m.session_id = ? "
          "ORDER BY m.id DESC LIMIT 500;"
        : "SELECT m.id, m.session_id, m.turn_id, m.seq, m.kind, m.target_path, "
          "  m.before_existed, (b.sha256 IS NOT NULL), COALESCE(b.size, 0), m.created_at "
          "FROM mutations m "
          "LEFT JOIN blobs b ON b.sha256 = m.before_sha256 "
          "ORDER BY m.id DESC LIMIT 500;";

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    if (filter_sess) sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);

    NtMutationInfo *arr = NULL;
    size_t count = 0, cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (count >= cap) {
            size_t nc = cap ? cap * 2 : 16;
            NtMutationInfo *tmp = (NtMutationInfo *)realloc(arr, nc * sizeof(NtMutationInfo));
            if (!tmp) {
                free(arr);
                sqlite3_finalize(st);
                return -1;
            }
            arr = tmp;
            cap = nc;
        }
        NtMutationInfo *mi = &arr[count++];
        memset(mi, 0, sizeof(*mi));
        mi->id = (int64_t)sqlite3_column_int64(st, 0);
        const unsigned char *sid = sqlite3_column_text(st, 1);
        const unsigned char *kd = sqlite3_column_text(st, 4);
        const unsigned char *tp = sqlite3_column_text(st, 5);
        if (sid) snprintf(mi->session_id, sizeof(mi->session_id), "%s", (const char *)sid);
        mi->turn_id = sqlite3_column_int(st, 2);
        mi->seq = sqlite3_column_int(st, 3);
        if (kd) snprintf(mi->kind, sizeof(mi->kind), "%s", (const char *)kd);
        if (tp) snprintf(mi->target_path, sizeof(mi->target_path), "%s", (const char *)tp);
        mi->before_existed = sqlite3_column_int(st, 6);
        mi->has_before_blob = sqlite3_column_int(st, 7);
        sqlite3_int64 bsz = sqlite3_column_int64(st, 8);
        mi->before_size = (bsz > 0) ? (size_t)bsz : 0;
        mi->created_at = (int64_t)sqlite3_column_int64(st, 9);
    }
    sqlite3_finalize(st);
    *out = arr;
    *count_out = count;
    return 0;
}

int nt_store_get_mutation_before_blob(NtStore *s, int64_t mutation_id, NtMutationInfo *info_out,
                                      void **blob_out, size_t *blob_len_out) {
    if (blob_out) *blob_out = NULL;
    if (blob_len_out) *blob_len_out = 0;
    if (info_out) memset(info_out, 0, sizeof(*info_out));
    if (!s || !s->db || mutation_id <= 0) return -1;

    const char *sql =
        "SELECT m.id, m.session_id, m.turn_id, m.seq, m.kind, m.target_path, "
        "  m.before_existed, (b.sha256 IS NOT NULL), COALESCE(b.size, 0), m.created_at, b.data "
        "FROM mutations m "
        "LEFT JOIN blobs b ON b.sha256 = m.before_sha256 "
        "WHERE m.id = ? LIMIT 1;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int64(st, 1, (sqlite3_int64)mutation_id);

    if (sqlite3_step(st) != SQLITE_ROW) {
        sqlite3_finalize(st);
        return -1;
    }

    if (info_out) {
        info_out->id = (int64_t)sqlite3_column_int64(st, 0);
        const unsigned char *sid = sqlite3_column_text(st, 1);
        const unsigned char *kd = sqlite3_column_text(st, 4);
        const unsigned char *tp = sqlite3_column_text(st, 5);
        if (sid) snprintf(info_out->session_id, sizeof(info_out->session_id), "%s", (const char *)sid);
        info_out->turn_id = sqlite3_column_int(st, 2);
        info_out->seq = sqlite3_column_int(st, 3);
        if (kd) snprintf(info_out->kind, sizeof(info_out->kind), "%s", (const char *)kd);
        if (tp) snprintf(info_out->target_path, sizeof(info_out->target_path), "%s", (const char *)tp);
        info_out->before_existed = sqlite3_column_int(st, 6);
        info_out->has_before_blob = sqlite3_column_int(st, 7);
        sqlite3_int64 bsz = sqlite3_column_int64(st, 8);
        info_out->before_size = (bsz > 0) ? (size_t)bsz : 0;
        info_out->created_at = (int64_t)sqlite3_column_int64(st, 9);
    }

    if (blob_out && blob_len_out && sqlite3_column_type(st, 10) != SQLITE_NULL) {
        int blen = sqlite3_column_bytes(st, 10);
        if (blen > 0) {
            void *buf = malloc((size_t)blen + 1);
            if (!buf) {
                sqlite3_finalize(st);
                return -1;
            }
            memcpy(buf, sqlite3_column_blob(st, 10), (size_t)blen);
            ((char *)buf)[blen] = '\0';
            *blob_out = buf;
            *blob_len_out = (size_t)blen;
        } else {
            *blob_len_out = 0;
        }
    }

    sqlite3_finalize(st);
    return 0;
}

int nt_store_undo_mutation_by_id(NtStore *s, int64_t mutation_id,
                                 NtRestoreMutationCb restore_cb, void *ctx,
                                 NtStrBuf *summary_out) {
    if (!s || !s->db || mutation_id <= 0 || !restore_cb) return -1;

    NtMutationInfo mi;
    void *blob = NULL;
    size_t blob_len = 0;
    if (nt_store_get_mutation_before_blob(s, mutation_id, &mi, &blob, &blob_len) != 0) {
        if (summary_out) nt_sb_append_str(summary_out, "Mutation not found.");
        return -1;
    }

    int is_reg = (strncmp(mi.kind, "reg_", 4) == 0);
    if (mi.before_existed && !mi.has_before_blob) {
        if (summary_out) {
            nt_sb_appendf(summary_out, "[skip] %s (backup blob unavailable or exceeded cap)", mi.target_path);
        }
        free(blob);
        return -1;
    }

    int rrc = restore_cb(mi.kind, mi.target_path, mi.before_existed, blob, blob_len, ctx);
    free(blob);
    if (rrc != 0) {
        if (summary_out) nt_sb_appendf(summary_out, "[failed] %s", mi.target_path);
        return -1;
    }

    sqlite3_stmt *del_st = NULL;
    if (sqlite3_prepare_v2(s->db, "DELETE FROM mutations WHERE id = ?;", -1, &del_st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(del_st, 1, (sqlite3_int64)mutation_id);
        sqlite3_step(del_st);
        sqlite3_finalize(del_st);
    }
    nt_store_gc_blobs(s);

    if (summary_out) {
        const char *tag = is_reg
            ? (mi.before_existed ? "reg restored" : "reg deleted")
            : (mi.before_existed ? "restored" : "deleted");
        nt_sb_appendf(summary_out, "[%s] %s", tag, mi.target_path);
    }
    return 0;
}
