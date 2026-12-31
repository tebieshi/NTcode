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

typedef enum NtUiTheme {
    NT_THEME_PAPER = 0,
    NT_THEME_CRT_GREEN = 1,
    NT_THEME_CRT_AMBER = 2
} NtUiTheme;

typedef enum NtNotifySound {
    NT_SOUND_NONE = 0,
    NT_SOUND_DEFAULT = 1,
    NT_SOUND_ASTERISK = 2,
    NT_SOUND_EXCLAMATION = 3
} NtNotifySound;

typedef struct NtProviderConfig {
    char name[64];
    char base_url[256];
    char api_key[256];
    char **models;
    size_t model_count;
} NtProviderConfig;

typedef struct NtMcpServerConfig {
    char name[64];
    char url[256];
    char transport[16];   /* "auto", "streamable", or "sse" */
    char auth_header[64]; /* e.g. "Authorization", "X-API-Key", or "" */
    char auth_prefix[32]; /* e.g. "Bearer " or "" */
    char api_key[256];    /* Global config ONLY */
} NtMcpServerConfig;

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
    uint32_t mcp_timeout_ms;
    int verify_tls;
    int tls_proxy_enabled;
    uint16_t tls_proxy_port;
    int max_turns;
    int max_subagents;

    NtApprovalMode approval_mode;
    NtUiTheme ui_theme;
    int show_inline_images;
    int encrypt_sessions;   /* Global-only: DPAPI-encrypt message bodies in ntcode.db */
    int ephemeral_mode;     /* Runtime-only: --ephemeral uses in-memory SQLite (:memory:) */
    int trust_cwd;
    int plain_ui;

    char db_path[780];
    char config_path[780];
    char workspace_config_path[780];

    /* Global-only (never loaded from or saved to .ntcode\workspace.json) */
    NtProviderConfig *providers;
    size_t provider_count;
    char subagent_provider[64];
    char subagent_model[128];
    int approval_judge;
    char judge_provider[64];
    char judge_model[128];
    int notify_balloon_turn;
    int notify_balloon_approval;
    int notify_balloon_control;
    int notify_balloon_bg;
    int notify_only_unfocused;
    int notify_sound_turn;
    int notify_sound_approval;
    int notify_flash_taskbar;
    NtNotifySound notify_sound_style;
    int  memory_enabled;          /* default 1 */
    int  memory_index_workspace;  /* default 1 */
    int  memory_auto_distill;     /* default 1 */
    char embed_mode[16];          /* "none" (default), "api", "static" */
    char embed_provider[64];      /* optional named provider; empty = active provider */
    char embed_model[128];        /* e.g. "nomic-embed-text" */
    char embed_static_path[512];  /* optional path to .nte1/.bin in Documents\NTcode\models\ */
    NtMcpServerConfig *mcp_servers;
    size_t mcp_server_count;

    /* Workspace-overridable toggle lists */
    char **disabled_tools;
    size_t disabled_tool_count;
    char **disabled_mcp_servers;
    size_t disabled_mcp_server_count;
    char **disabled_skills;
    size_t disabled_skill_count;
} NtConfig;

void nt_config_init(NtConfig *cfg);
void nt_config_free(NtConfig *cfg);
int  nt_config_copy(NtConfig *dst, const NtConfig *src);

void nt_config_clear_disabled_tools(NtConfig *cfg);
int  nt_config_is_tool_disabled(const NtConfig *cfg, const char *tool_name);
int  nt_config_set_tool_disabled(NtConfig *cfg, const char *name, int disabled);

void nt_config_clear_disabled_mcp(NtConfig *cfg);
int  nt_config_is_mcp_disabled(const NtConfig *cfg, const char *name);
int  nt_config_set_mcp_disabled(NtConfig *cfg, const char *name, int disabled);

void nt_config_clear_disabled_skills(NtConfig *cfg);
int  nt_config_is_skill_disabled(const NtConfig *cfg, const char *name);
int  nt_config_set_skill_disabled(NtConfig *cfg, const char *name, int disabled);

int  nt_config_add_or_update_provider(NtConfig *cfg, const char *name,
                                      const char *base_url, const char *api_key);
int  nt_config_remove_provider(NtConfig *cfg, const char *name);
int  nt_config_provider_add_model(NtConfig *cfg, const char *provider_name, const char *model_id);
int  nt_config_provider_remove_model(NtConfig *cfg, const char *provider_name, const char *model_id);

int  nt_config_add_or_update_mcp(NtConfig *cfg, const NtMcpServerConfig *srv);
int  nt_config_remove_mcp(NtConfig *cfg, const char *name);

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
int nt_config_parse_theme(const char *s, NtUiTheme *out);
int nt_config_parse_notify_sound(const char *s, NtNotifySound *out);
const char *nt_config_mode_name(NtApprovalMode mode);
const char *nt_config_reasoning_history_name(NtReasoningHistory rh);
const char *nt_config_theme_name(NtUiTheme t);
const char *nt_config_notify_sound_name(NtNotifySound s);

/* Write a clean starter ntcode.json file. */
int nt_config_write_starter(const char *path, char *errbuf, size_t errlen);

/* Serialize cfg to JSON with CRLF line endings (Win2K Notepad-safe). */
int nt_config_save_file(const NtConfig *cfg, const char *path, char *errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_CONFIG_H */
