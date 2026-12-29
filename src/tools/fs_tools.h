#ifndef NTCODE_FS_TOOLS_H
#define NTCODE_FS_TOOLS_H

#include <stddef.h>

#include "core/store.h"
#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Raw Win32 UTF-8-path file helpers (Win2K-safe). */
int nt_fs_read_raw(const char *path, unsigned char **data_out, size_t *len_out);
int nt_fs_write_raw(const char *path, const void *data, size_t len);
int nt_fs_delete_raw(const char *path);
int nt_fs_mkdirs(const char *dir_path);
int nt_fs_get_cwd(char *out, size_t out_len);
int nt_fs_get_exe_dir(char *out, size_t out_len);
int nt_fs_get_exe_path(char *out, size_t out_len);

/* NtStore undo callback wired to Win32 CreateFileW / DeleteFileW. */
int nt_fs_restore_cb(const char *target_path,
                     int before_existed,
                     const void *blob_data,
                     size_t blob_len,
                     void *ctx);

/* Callback for shared PCRE2 grep walker (used by both fs_grep tool and `rg` applet). */
typedef int (*NtGrepMatchCb)(const char *path, int line_no, const char *line, size_t line_len, void *ctx);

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
                    size_t errlen);

/* JSON tool handlers (caller must free() returned JSON string). */
char *nt_tool_fs_read(const char *args_json,
                      NtStrBuf *attached_image_url_out,
                      char *attached_label_out,
                      size_t attached_label_sz);
char *nt_tool_fs_edit(const char *args_json, NtStore *store, const char *session_id, int turn_id, int *seq_io);
char *nt_tool_fs_write(const char *args_json, NtStore *store, const char *session_id, int turn_id, int *seq_io);
char *nt_tool_fs_glob(const char *args_json);
char *nt_tool_fs_grep(const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_FS_TOOLS_H */
