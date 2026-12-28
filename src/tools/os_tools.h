#ifndef NTCODE_OS_TOOLS_H
#define NTCODE_OS_TOOLS_H

#include <stddef.h>

#include "core/store.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* NtStore undo callback for reg_write / reg_delete mutations. ctx = const NtOsCaps*. */
int nt_reg_restore_cb(const char *target_key,
                      int before_existed,
                      const void *blob_data,
                      size_t blob_len,
                      void *ctx);

/* JSON tool handlers (caller must free() returned JSON string). */
char *nt_tool_reg_query(const char *args_json, const NtOsCaps *caps);
char *nt_tool_reg_write(const char *args_json, const NtOsCaps *caps,
                        NtStore *store, const char *session_id,
                        int turn_id, int *seq_io);
char *nt_tool_svc_manage(const char *args_json);
char *nt_tool_sys_inspect(const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_OS_TOOLS_H */
