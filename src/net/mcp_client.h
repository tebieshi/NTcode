#ifndef NTCODE_MCP_CLIENT_H
#define NTCODE_MCP_CLIENT_H

#include <stddef.h>

#include "core/config.h"
#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtMcpTool {
    char server_name[64];
    char orig_name[128];
    char full_name[128];      /* mcp_<sanitized_server>_<sanitized_tool>, <= 64 chars */
    char description[320];
    char *input_schema_json;  /* heap-allocated JSON object string */
} NtMcpTool;

typedef struct NtMcpServerState {
    char name[64];
    char session_id[128];
    char resolved_endpoint[384];
    char active_transport[16]; /* "streamable" or "sse" */
    int connected;             /* 0=idle, 1=connected, -1=error */
    char last_error[256];
    NtMcpTool *tools;
    size_t tool_count;
} NtMcpServerState;

typedef struct NtMcpRegistry {
    NtMcpServerState *servers;
    size_t server_count;
    int next_rpc_id;
} NtMcpRegistry;

typedef struct NtMcpPreset {
    const char *label;
    const char *name;
    const char *url;
    const char *transport;
    const char *auth_header;
    const char *auth_prefix;
} NtMcpPreset;

/* Registry lifecycle */
void nt_mcp_registry_init(NtMcpRegistry *reg);
void nt_mcp_registry_free(NtMcpRegistry *reg);
const NtMcpServerState *nt_mcp_registry_find(const NtMcpRegistry *reg, const char *server_name);

/* Built-in remote hosted MCP presets */
size_t nt_mcp_preset_count(void);
const NtMcpPreset *nt_mcp_preset_get(size_t idx);

/* Pure-C helpers (host-testable) */
void  nt_mcp_sanitize_ident(const char *in, char *out, size_t out_len);
char *nt_mcp_build_rpc_request(int id, const char *method, const char *params_json);
char *nt_mcp_build_rpc_notification(const char *method, const char *params_json);
int   nt_mcp_parse_header_value(const char *headers_raw, const char *header_name,
                                char *val_out, size_t val_len);
int   nt_mcp_extract_jsonrpc_result(const char *raw_body, size_t body_len,
                                    const char *content_type, int expected_id,
                                    char **result_json_out,
                                    char *errbuf, size_t errlen);
int   nt_mcp_parse_tools_list(const char *server_name, const char *result_json,
                              NtMcpTool **tools_out, size_t *count_out);
char *nt_mcp_format_call_result(const char *result_json);
int   nt_mcp_resolve_relative_url(const char *base_url, const char *rel_or_abs,
                                  char *out, size_t out_len);
char *nt_mcp_merge_tools_schema_json(const char *builtin_schema_json,
                                     const NtConfig *cfg,
                                     const NtMcpRegistry *mcp);

#ifdef _WIN32
/* Remote hosted MCP transport (Streamable HTTP + legacy HTTP+SSE fallback). */
int   nt_mcp_registry_refresh_server(NtMcpRegistry *reg, const NtConfig *cfg,
                                     const char *server_name,
                                     char *errbuf, size_t errlen);
int   nt_mcp_registry_refresh_all(NtMcpRegistry *reg, const NtConfig *cfg,
                                  NtStrBuf *summary_out);
char *nt_mcp_registry_call_tool(NtMcpRegistry *reg, const NtConfig *cfg,
                                const char *full_tool_name,
                                const char *args_json);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_MCP_CLIENT_H */
