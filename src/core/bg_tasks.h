#ifndef NTCODE_BG_TASKS_H
#define NTCODE_BG_TASKS_H

#include <stddef.h>
#include <stdint.h>

#include "core/strbuf.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Portable ring buffer and multi-line batch helpers (unit-tested on host & Win32). */
int    nt_proc_needs_temp_script(const char *command);
int    nt_proc_format_batch_script(const char *command, NtStrBuf *out);

typedef struct NtRingBuf {
    char *buf;
    size_t cap;
    size_t head;          /* Next write index in [0, cap) */
    size_t len;           /* Current valid bytes in [0, cap] */
    uint64_t total_written;
} NtRingBuf;

int    nt_ring_init(NtRingBuf *rb, size_t cap);
void   nt_ring_free(NtRingBuf *rb);
void   nt_ring_write(NtRingBuf *rb, const char *data, size_t len);
size_t nt_ring_read_tail(const NtRingBuf *rb, char *out, size_t out_cap, size_t tail_bytes);

typedef enum NtBgTaskState {
    NT_BG_RUNNING   = 0,
    NT_BG_EXITED    = 1,
    NT_BG_FAILED    = 2,
    NT_BG_TIMED_OUT = 3,
    NT_BG_STOPPED   = 4
} NtBgTaskState;

const char *nt_bg_state_name(NtBgTaskState st);

typedef struct NtBgTaskInfo {
    int id;
    char label[96];
    char command[256];
    char cwd[520];
    char log_path[580];
    NtBgTaskState state;
    int is_daemon;
    int notify_on_exit;
    unsigned long exit_code;
    unsigned long pid;
    unsigned long elapsed_sec;
    uint64_t total_bytes;
    uint32_t timeout_ms;
} NtBgTaskInfo;

typedef struct NtBgTaskStartOpts {
    const char *command;
    const char *label;
    const char *cwd;
    uint32_t timeout_ms;    /* Ignored when is_daemon != 0. 0 => default 300000ms (5 min). */
    int is_daemon;
    int notify_on_exit;     /* Ignored when is_daemon != 0 (daemons never auto-wakeup). */
} NtBgTaskStartOpts;

typedef void (*NtBgTaskEventCb)(void *user_ctx, int task_id, const char *label,
                                NtBgTaskState state, unsigned long exit_code,
                                int want_wakeup, const char *summary);

typedef struct NtBgTaskMgr NtBgTaskMgr;

NtBgTaskMgr *nt_bg_mgr_create(const NtOsCaps *caps, const char *default_cwd,
                              NtBgTaskEventCb on_event, void *user_ctx);
void         nt_bg_mgr_destroy(NtBgTaskMgr *mgr);
struct NtConfig;
void         nt_bg_mgr_set_cwd(NtBgTaskMgr *mgr, const char *cwd);
void         nt_bg_mgr_set_redact_config(NtBgTaskMgr *mgr, const struct NtConfig *cfg);
void         nt_bg_mgr_set_callback(NtBgTaskMgr *mgr, NtBgTaskEventCb on_event, void *user_ctx);

int  nt_bg_task_start(NtBgTaskMgr *mgr, const NtBgTaskStartOpts *opts,
                      NtBgTaskInfo *out_info, char *errbuf, size_t errlen);
int  nt_bg_task_list(NtBgTaskMgr *mgr, NtBgTaskInfo **out_items, size_t *out_count);
int  nt_bg_task_get_info(NtBgTaskMgr *mgr, int task_id, NtBgTaskInfo *out_info);
int  nt_bg_task_read_output(NtBgTaskMgr *mgr, int task_id, size_t tail_bytes,
                            NtStrBuf *out, uint64_t *total_bytes_out,
                            int *truncated_out, NtBgTaskState *state_out,
                            unsigned long *exit_code_out);
int  nt_bg_task_wait(NtBgTaskMgr *mgr, int task_id, uint32_t wait_ms,
                     int (*should_cancel)(void *ctx), void *cancel_ctx,
                     uint32_t *waited_ms_out);
int  nt_bg_task_stop(NtBgTaskMgr *mgr, int task_id);
int  nt_bg_task_clear_finished(NtBgTaskMgr *mgr);
int  nt_bg_task_running_count(NtBgTaskMgr *mgr);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_BG_TASKS_H */
