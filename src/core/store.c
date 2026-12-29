#include "core/store.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sqlite3.h"

#define MAX_INLINE_BLOB_BYTES (4u * 1024u * 1024u)

struct NtStore {
    sqlite3 *db;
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

    NtStore *s = (NtStore *)calloc(1, sizeof(*s));
    if (!s) {
        sqlite3_close(db);
        return NULL;
    }
    s->db = db;
    return s;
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

int nt_store_log_message(NtStore *s, const char *session_id, int turn_id,
                         const char *role, const char *content,
                         const char *reasoning_content) {
    if (!s || !s->db || !session_id) return -1;
    sqlite3_stmt *st = NULL;
    const char *sql =
        "INSERT INTO messages (session_id, turn_id, role, content, reasoning_content, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_text(st, 1, session_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, turn_id);
    sqlite3_bind_text(st, 3, role ? role : "", -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, content ? content : "", -1, SQLITE_TRANSIENT);
    if (reasoning_content && *reasoning_content)
        sqlite3_bind_text(st, 5, reasoning_content, -1, SQLITE_TRANSIENT);
    else
        sqlite3_bind_null(st, 5);
    sqlite3_bind_int64(st, 6, (sqlite3_int64)now_epoch());
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

static int put_blob(sqlite3 *db, const char *sha256, const void *data, size_t len) {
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
        nt_sha256_hex(before_snapshot_json, blen, before_hash);
        if (put_blob(s->db, before_hash, before_snapshot_json, blen) != 0) return -1;
        has_blob = 1;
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

    for (size_t i = 0; i < count; ++i) {
        free(entries[i].kind);
        free(entries[i].target_path);
        free(entries[i].blob_data);
    }
    free(entries);

    if (restored_count_out) *restored_count_out = restored;
    return failures ? -1 : 0;
}
