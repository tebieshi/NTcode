#ifndef NTCODE_STORE_H
#define NTCODE_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtStore NtStore;

/* Callback invoked by nt_store_undo_last_turn() to restore/delete a file or registry value. */
typedef int (*NtRestoreMutationCb)(const char *kind,
                                   const char *target_path,
                                   int before_existed,
                                   const void *blob_data,
                                   size_t blob_len,
                                   void *ctx);

NtStore *nt_store_open(const char *db_path, char *errbuf, size_t errlen);
void nt_store_close(NtStore *s);

int nt_store_create_session(NtStore *s, const char *session_id, const char *model,
                            const char *cwd, char *errbuf, size_t errlen);

int nt_store_log_message(NtStore *s, const char *session_id, int turn_id,
                         const char *role, const char *content,
                         const char *reasoning_content);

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

/* Return count of distinct undoable turns for this session. */
int nt_store_undo_turn_count(NtStore *s, const char *session_id);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_STORE_H */
