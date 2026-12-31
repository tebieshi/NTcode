#ifndef NTCODE_STORE_H
#define NTCODE_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "core/strbuf.h"
#include "net/llm_client.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtStore NtStore;
struct sqlite3;

struct sqlite3 *nt_store_raw_db(NtStore *s);
int nt_store_is_encrypted(const NtStore *s);

/* Callback invoked by nt_store_undo_last_turn() to restore/delete a file or registry value. */
typedef int (*NtRestoreMutationCb)(const char *kind,
                                   const char *target_path,
                                   int before_existed,
                                   const void *blob_data,
                                   size_t blob_len,
                                   void *ctx);

NtStore *nt_store_open(const char *db_path, char *errbuf, size_t errlen);
void nt_store_close(NtStore *s);

/* Opt-in DPAPI encryption for messages (content/reasoning/tool_calls_json). */
void nt_store_set_encrypt(NtStore *s, int enable);

/* Delete orphan blobs no longer referenced by any mutation row. */
int nt_store_gc_blobs(NtStore *s);

/* Delete a session and all of its messages/mutations, then GC orphan blobs. */
int nt_store_delete_session(NtStore *s, const char *session_id);

/* Delete all sessions except keep_session_id (NULL/empty = delete all), GC blobs, and VACUUM. */
int nt_store_purge_sessions(NtStore *s, const char *keep_session_id);

/* Run SQLite VACUUM to reclaim and zero free pages. */
int nt_store_vacuum(NtStore *s);

int nt_store_create_session(NtStore *s, const char *session_id, const char *model,
                            const char *cwd, char *errbuf, size_t errlen);

/* Reuse the most recent unused blank session (0 messages and 0 mutations) and prune any
 * older duplicate blank rows; otherwise create a new session with candidate_id.
 * Writes the active session ID into active_id_out. */
int nt_store_reuse_or_create_session(NtStore *s, const char *candidate_id, const char *model,
                                     const char *cwd, char *active_id_out, size_t active_id_len,
                                     char *errbuf, size_t errlen);

/* Delete session_id if and only if it has 0 messages and 0 mutations. */
int nt_store_delete_session_if_empty(NtStore *s, const char *session_id);

typedef struct NtSessionSummary {
    char id[48];
    char model[128];
    char cwd[512];
    int64_t created_at;
    int message_count;
    int mutation_count;
    char preview[160];
} NtSessionSummary;

typedef struct NtMutationInfo {
    int64_t id;
    char session_id[48];
    int turn_id;
    int seq;
    char kind[24];
    char target_path[512];
    int before_existed;
    int has_before_blob;
    size_t before_size;
    int64_t created_at;
} NtMutationInfo;

int nt_store_log_message(NtStore *s, const char *session_id, int turn_id,
                         const char *role, const char *content,
                         const char *reasoning_content);

int nt_store_log_message_ex(NtStore *s, const char *session_id, int turn_id,
                            const char *role, const char *content,
                            const char *reasoning_content,
                            const char *tool_call_id,
                            const char *tool_calls_json);

/* Session listing & resume helpers (caller frees *out). */
int nt_store_list_sessions(NtStore *s, NtSessionSummary **out, size_t *count_out, size_t limit);
int nt_store_find_latest_session(NtStore *s, const char *exclude_session_id, char *id_out, size_t id_len);
int nt_store_resolve_session(NtStore *s, const char *id_or_prefix, char *resolved_out, size_t resolved_len,
                             char *errbuf, size_t errlen);
int nt_store_load_messages(NtStore *s, const char *session_id, NtChatHistory *hist_out, int *max_turn_out);

/*
 * Record a file mutation with content-addressed SHA-256 backup blob (<= 4 MB).
 * If before_existed == 0, before_data/len are ignored and /undo deletes the file.
 */
int nt_store_record_file_mutation(NtStore *s, const char *session_id,
                                  int turn_id, int seq, const char *kind,
                                  const char *target_path,
                                  int before_existed, const void *before_data, size_t before_len,
                                  const void *after_data, size_t after_len,
                                  int *backed_up_out);

/*
 * Record a registry mutation (kind = "reg_write" or "reg_delete") with its
 * serialized JSON snapshot blob so /undo restores exact raw bytes/type or deletes.
 */
int nt_store_record_reg_mutation(NtStore *s, const char *session_id,
                                 int turn_id, int seq, const char *kind,
                                 const char *target_key,
                                 int before_existed, const char *before_snapshot_json,
                                 const char *after_summary);

/* Undo the highest turn_id with recorded mutations in reverse seq order. */
int nt_store_undo_last_turn(NtStore *s, const char *session_id,
                            NtRestoreMutationCb restore_cb, void *ctx,
                            NtStrBuf *summary_out, int *restored_count_out);

/* Undo a specific turn_id in a session in reverse seq order. */
int nt_store_undo_turn(NtStore *s, const char *session_id, int turn_id,
                       NtRestoreMutationCb restore_cb, void *ctx,
                       NtStrBuf *summary_out, int *restored_count_out);

/* List recorded mutations (if session_id is NULL/empty, lists across all sessions in DB). */
int nt_store_list_mutations(NtStore *s, const char *session_id, NtMutationInfo **out, size_t *count_out);

/* Fetch metadata and optional before-blob bytes for a mutation (caller frees *blob_out). */
int nt_store_get_mutation_before_blob(NtStore *s, int64_t mutation_id, NtMutationInfo *info_out,
                                      void **blob_out, size_t *blob_len_out);

/* Restore a single mutation row by ID and delete it from the ledger on success. */
int nt_store_undo_mutation_by_id(NtStore *s, int64_t mutation_id,
                                 NtRestoreMutationCb restore_cb, void *ctx,
                                 NtStrBuf *summary_out);

/* Return count of distinct undoable turns for this session. */
int nt_store_undo_turn_count(NtStore *s, const char *session_id);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_STORE_H */
