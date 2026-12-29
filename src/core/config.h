#ifndef NTCODE_CONFIG_H
#define NTCODE_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum NtReasoningHistory {
    NT_REASON_INTERLEAVED = 0,
    NT_REASON_ALWAYS = 1,
    NT_REASON_DROP = 2
} NtReasoningHistory;

typedef enum NtApprovalMode {
    NT_APPROVAL_CONFIRM = 0,
    NT_APPROVAL_AUDIT = 1,
    NT_APPROVAL_YOLO = 2
} NtApprovalMode;

typedef struct NtConfig {
    char base_url[256];
    char api_key[256];
    int api_key_from_env;
    char model[128];
    char reasoning_effort[32];
    NtReasoningHistory reasoning_history;
    int parallel_tool_calls;
    int include_usage;
    char prompt_cache_key[128];
    char *extra_body_json; /* Optional raw JSON object string (heap-allocated). */

    int has_max_tokens;
    int max_tokens;
    int has_temperature;
    double temperature;

    uint32_t timeout_ms;
    int verify_tls;
    int max_turns;

    NtApprovalMode approval_mode;
    int trust_cwd;
    int plain_ui;

    char db_path[780];
    char config_path[780];
    char workspace_config_path[780];

    char **disabled_tools;
    size_t disabled_tool_count;
} NtConfig;

void nt_config_init(NtConfig *cfg);
void nt_config_free(NtConfig *cfg);
int  nt_config_copy(NtConfig *dst, const NtConfig *src);
void nt_config_clear_disabled_tools(NtConfig *cfg);
int  nt_config_is_tool_disabled(const NtConfig *cfg, const char *tool_name);
void nt_config_apply_env_overrides(NtConfig *cfg);

/* Load JSON config file into cfg (fields absent from JSON are left unchanged). */
int nt_config_load_file(NtConfig *cfg, const char *path, char *errbuf, size_t errlen);

/* Load non-secret workspace overrides from .ntcode/workspace.json (never touches api_key/base_url). */
int nt_config_load_workspace(NtConfig *cfg, const char *path, char *errbuf, size_t errlen);

/* Save non-secret workspace overrides to .ntcode/workspace.json (CRLF, zero secrets). */
int nt_config_save_workspace(const NtConfig *cfg, const char *path, char *errbuf, size_t errlen);

/* Load defaults -> config file (explicit, ./ntcode.json, Documents\NTcode\config.json, or exe-dir)
 * -> .ntcode\workspace.json (if present) -> env vars. */
int nt_config_load_defaults(NtConfig *cfg, const char *explicit_path,
                            const char *exe_dir, char *errbuf, size_t errlen);

/* Parse helpers. */
int nt_config_parse_mode(const char *s, NtApprovalMode *out);
int nt_config_parse_reasoning_history(const char *s, NtReasoningHistory *out);
const char *nt_config_mode_name(NtApprovalMode mode);
const char *nt_config_reasoning_history_name(NtReasoningHistory rh);

/* Write a clean starter ntcode.json file. */
int nt_config_write_starter(const char *path, char *errbuf, size_t errlen);

/* Serialize cfg to JSON with CRLF line endings (Win2K Notepad-safe). */
int nt_config_save_file(const NtConfig *cfg, const char *path, char *errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_CONFIG_H */
