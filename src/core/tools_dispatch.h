#ifndef NTCODE_TOOLS_DISPATCH_H
#define NTCODE_TOOLS_DISPATCH_H

#include "core/bg_tasks.h"
#include "core/config.h"
#include "core/store.h"
#include "core/strbuf.h"
#include "core/subagent.h"
#include "net/mcp_client.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

struct NtStaticEmbedModel;

typedef struct NtToolExecCtx {
    NtStore *store;
    const char *session_id;
    int turn_id;
    int mutation_seq;
    const NtOsCaps *caps;
    const NtConfig *cfg;
    const char *workspace_cwd;
    const char *global_dir;
    struct NtStaticEmbedModel **embed_cache;
    NtBgTaskMgr *bg_mgr;
    NtSubagentMgr *sub_mgr;
    int is_subagent;
    int (*should_cancel)(void *ctx);
    void *cancel_ctx;
    void (*proxy_status)(void *ctx, int *running_out, uint16_t *port_out,
                         unsigned long *reqs_out, unsigned long *errs_out);
    int  (*proxy_start)(void *ctx, uint16_t port, char *errbuf, size_t errlen);
    void (*proxy_stop)(void *ctx);
    void *proxy_ctx;
    NtStrBuf attached_image_url;
    char attached_image_label[256];
} NtToolExecCtx;

/* OpenAI function-calling tools JSON array covering all 28 built-in tools. */
const char *nt_tools_schema_json(void);

/* Canonical list of all 28 built-in tool names. */
const char *const *nt_tools_builtin_names(size_t *count_out);

/* Build merged tools JSON array filtering disabled built-in tools & adding enabled MCP tools. */
char *nt_tools_build_merged_schema_json(const NtConfig *cfg, const NtMcpRegistry *mcp);
char *nt_tools_build_merged_schema_json_ex(const NtConfig *cfg, const NtMcpRegistry *mcp, int is_subagent);

/* Execute a tool call by name and return heap-allocated JSON result string. */
char *nt_tools_execute(NtToolExecCtx *ctx, const char *name, const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_TOOLS_DISPATCH_H */
