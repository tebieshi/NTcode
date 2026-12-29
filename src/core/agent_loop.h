#ifndef NTCODE_AGENT_LOOP_H
#define NTCODE_AGENT_LOOP_H

#include <stddef.h>
#include <stdint.h>

#include "core/bg_tasks.h"
#include "core/config.h"
#include "core/skills.h"
#include "core/store.h"
#include "core/subagent.h"
#include "net/llm_client.h"
#include "net/mcp_client.h"
#include "net/tls_proxy.h"
#include "platform/console_ui.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtAgentCallbacks {
    void (*on_text)(NtColor color, const char *text, size_t len, void *ctx);
    void (*on_usage)(const NtUsage *u, void *ctx);
    NtApprovalReply (*on_ask_approval)(const char *tool_name,
                                       const char *args_preview,
                                       const char *reason,
                                       void *ctx);
    void (*on_mode_changed)(NtApprovalMode mode, void *ctx);
    void (*on_cwd_changed)(const char *new_cwd, void *ctx);
    void (*on_status)(const char *status_text, void *ctx);
    void (*on_bg_event)(int is_subagent, int item_id, const char *label,
                        const char *role, const char *state_name,
                        unsigned long exit_code, int want_wakeup,
                        const char *summary, void *ctx);
    int  (*should_cancel)(void *ctx);
    void *ctx;
} NtAgentCallbacks;

typedef struct NtAgentSession NtAgentSession;

NtAgentSession *nt_session_create(NtConfig *cfg, const NtOsCaps *caps, const NtAgentCallbacks *cbs);
NtAgentSession *nt_session_create_subagent(NtAgentSession *parent,
                                           NtConfig *child_cfg,
                                           const char *role,
                                           const NtAgentCallbacks *cbs);
void nt_session_destroy(NtAgentSession *s);

/* Run one user turn (may loop over tool calls up to max_turns). Returns 0=ok, -1=error. */
int nt_session_run_turn(NtAgentSession *s, const char *prompt, int interactive);

/* Execute a slash command. Returns 1 for /quit|/exit|/q, 0 otherwise. */
int nt_session_handle_slash(NtAgentSession *s, const char *line);

/* Restore files/registry from last mutated turn. Returns 0=ok, non-zero=error/empty. */
int nt_session_undo(NtAgentSession *s, char *summary_out, size_t summary_len);
int nt_session_restore_mutation_by_id(NtAgentSession *s, int64_t mutation_id,
                                      char *summary_out, size_t summary_len);
int nt_session_undo_turn_id(NtAgentSession *s, const char *session_id, int turn_id,
                            char *summary_out, size_t summary_len);

/* Session persistence & context compaction. */
int nt_session_new(NtAgentSession *s);
int nt_session_resume(NtAgentSession *s, const char *session_id, char *errbuf, size_t errlen);
int nt_session_compact(NtAgentSession *s);

void nt_session_clear(NtAgentSession *s);
void nt_session_sync_base_cfg(NtAgentSession *s);
void nt_session_refresh_system_prompt(NtAgentSession *s);
void nt_session_reload_skills(NtAgentSession *s);
int  nt_session_refresh_mcp(NtAgentSession *s, const char *server_name);
NtMcpRegistry *nt_session_mcp(NtAgentSession *s);
const NtSkillList *nt_session_skills(const NtAgentSession *s);
int  nt_session_set_cwd(NtAgentSession *s, const char *new_dir, char *errbuf, size_t errlen);
void nt_session_set_thinking(NtAgentSession *s, int show);
int  nt_session_get_thinking(const NtAgentSession *s);
const char *nt_session_cwd(const NtAgentSession *s);
const char *nt_session_id(const NtAgentSession *s);
NtStore *nt_session_store(NtAgentSession *s);
NtBgTaskMgr *nt_session_bg_mgr(NtAgentSession *s);
NtSubagentMgr *nt_session_sub_mgr(NtAgentSession *s);
void nt_session_bg_running_counts(NtAgentSession *s, int *tasks_out, int *subs_out);
int  nt_session_proxy_start(NtAgentSession *s, uint16_t port, char *errbuf, size_t errlen);
void nt_session_proxy_stop(NtAgentSession *s);
void nt_session_proxy_sync_options(NtAgentSession *s);
void nt_session_proxy_status(const NtAgentSession *s, int *running_out, uint16_t *port_out,
                             unsigned long *reqs_out, unsigned long *errs_out);
const char *nt_session_last_assistant_text(const NtAgentSession *s);
const NtUsage *nt_session_total_usage(const NtAgentSession *s);
const char *nt_session_version(void);

/* Run interactive console REPL or one-shot prompt (-p). Returns process exit code. */
int nt_agent_run(NtConfig *cfg, const NtOsCaps *caps,
                 const char *one_shot_prompt, const char *resume_id);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_AGENT_LOOP_H */
