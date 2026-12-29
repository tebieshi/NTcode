#ifndef NTCODE_SUBAGENT_H
#define NTCODE_SUBAGENT_H

#include <stddef.h>
#include <stdint.h>

#include "core/config.h"
#include "core/strbuf.h"
#include "platform/console_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtAgentSession NtAgentSession;

typedef enum NtSubagentState {
    NT_SUB_RUNNING = 0,
    NT_SUB_DONE    = 1,
    NT_SUB_FAILED  = 2,
    NT_SUB_STOPPED = 3
} NtSubagentState;

const char *nt_sub_state_name(NtSubagentState st);

typedef struct NtSubagentInfo {
    int id;
    char label[96];
    char role[16];
    char model[128];
    char prompt[256];
    NtSubagentState state;
    int notify_on_done;
    int waited;
    unsigned long elapsed_sec;
    unsigned int prompt_tokens;
    unsigned int completion_tokens;
    unsigned int total_tokens;
    uint64_t output_bytes;
    char error[256];
} NtSubagentInfo;

typedef struct NtSubagentSpawnOpts {
    const char *prompt;
    const char *label;
    const char *role;       /* "research" (default, locked to audit) or "worker" */
    int notify_on_done;     /* 1 => wake parent agent on completion even if idle */
} NtSubagentSpawnOpts;

typedef void (*NtSubagentEventCb)(void *user_ctx, int sub_id, const char *label,
                                  const char *role, NtSubagentState state,
                                  int want_wakeup, const char *summary);

typedef NtApprovalReply (*NtSubagentApprovalCb)(const char *tool_name,
                                                const char *args_preview,
                                                const char *reason,
                                                void *ctx);

typedef struct NtSubagentMgr NtSubagentMgr;

NtSubagentMgr *nt_sub_mgr_create(NtAgentSession *parent,
                                 NtSubagentEventCb on_event, void *user_ctx,
                                 NtSubagentApprovalCb on_ask_approval, void *ask_ctx);
void           nt_sub_mgr_destroy(NtSubagentMgr *mgr);
void           nt_sub_mgr_set_callback(NtSubagentMgr *mgr, NtSubagentEventCb on_event, void *user_ctx);

int  nt_sub_spawn(NtSubagentMgr *mgr, const NtSubagentSpawnOpts *opts,
                  const NtConfig *parent_cfg,
                  NtSubagentInfo *out_info, char *errbuf, size_t errlen);
int  nt_sub_list(NtSubagentMgr *mgr, NtSubagentInfo **out_items, size_t *out_count);
int  nt_sub_get_info(NtSubagentMgr *mgr, int sub_id, NtSubagentInfo *out_info);
int  nt_sub_get_output(NtSubagentMgr *mgr, int sub_id, int include_transcript,
                       NtStrBuf *out, NtSubagentState *state_out,
                       char *err_out, size_t err_out_len);
int  nt_sub_wait(NtSubagentMgr *mgr, int sub_id, uint32_t timeout_ms,
                 NtSubagentInfo *out_info, int *timed_out_out);
int  nt_sub_stop(NtSubagentMgr *mgr, int sub_id);
int  nt_sub_clear_finished(NtSubagentMgr *mgr);
int  nt_sub_running_count(NtSubagentMgr *mgr);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_SUBAGENT_H */
