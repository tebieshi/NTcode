#include "core/policy.h"
#include "core/strbuf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

static void set_reason(char *out, size_t len, const char *msg) {
    if (!out || len == 0) return;
    snprintf(out, len, "%s", msg ? msg : "");
}

static void normalize_lower_slashes(const char *src, char *dst, size_t dst_sz) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < dst_sz; ++i) {
        char c = src[i];
        if (c == '/') c = '\\';
        dst[i] = (char)tolower((unsigned char)c);
    }
    dst[i] = '\0';
}

static int is_danger_path(const char *path, const char *cwd) {
    if (!path || !*path) return 0;
    char resolved[512];
    int has_drive = (isalpha((unsigned char)path[0]) && path[1] == ':');
    int is_abs = has_drive || path[0] == '\\' || path[0] == '/';
    const char *target = path;
    if (!is_abs && cwd && *cwd) {
        snprintf(resolved, sizeof(resolved), "%s\\%s", cwd, path);
        target = resolved;
    }
    char norm[512];
    normalize_lower_slashes(target, norm, sizeof(norm));
    if (strstr(norm, "\\winnt\\") || strstr(norm, "\\windows\\system32\\") ||
        strstr(norm, "\\windows\\syswow64\\") || strstr(norm, "\\program files\\") ||
        strstr(norm, "\\program files (x86)\\") || strstr(norm, "boot.ini")) {
        return 1;
    }
    size_t n = strlen(norm);
    if ((n >= 6 && strcmp(norm + n - 6, "\\winnt") == 0) ||
        (n >= 17 && strcmp(norm + n - 17, "\\windows\\system32") == 0) ||
        (n >= 17 && strcmp(norm + n - 17, "\\windows\\syswow64") == 0) ||
        (n >= 14 && strcmp(norm + n - 14, "\\program files") == 0) ||
        (n >= 20 && strcmp(norm + n - 20, "\\program files (x86)") == 0)) {
        return 1;
    }
    return 0;
}

static int is_path_inside_cwd(const char *path, const char *cwd) {
    if (!path || !*path) return 0;
    /* Reject parent traversals conservatively. */
    if (strstr(path, "..")) return 0;
    /* Relative paths without drive letter or leading slash stay in cwd. */
    int has_drive = (isalpha((unsigned char)path[0]) && path[1] == ':');
    int is_abs = has_drive || path[0] == '\\' || path[0] == '/';
    if (!is_abs) return 1;
    if (!cwd || !*cwd) return 0;

    char np[512], nc[512];
    normalize_lower_slashes(path, np, sizeof(np));
    normalize_lower_slashes(cwd, nc, sizeof(nc));
    size_t cl = strlen(nc);
    while (cl > 0 && nc[cl - 1] == '\\') nc[--cl] = '\0';
    if (cl == 0) return 0;
    if (strncmp(np, nc, cl) == 0 && (np[cl] == '\0' || np[cl] == '\\')) {
        return 1;
    }
    return 0;
}

static int is_danger_command(const char *cmd) {
    if (!cmd) return 0;
    char low[1024];
    size_t i = 0;
    for (; cmd[i] && i + 1 < sizeof(low); ++i) {
        low[i] = (char)tolower((unsigned char)cmd[i]);
    }
    low[i] = '\0';

    static const char *const DANGER[] = {
        "format ", "del /s", "erase /s", "rmdir /s", "rd /s",
        "reg delete", "shutdown", "net user", "bcdedit", "diskpart",
        "rm -rf", NULL
    };
    for (int k = 0; DANGER[k]; ++k) {
        if (strstr(low, DANGER[k])) return 1;
    }
    return 0;
}

static int is_safe_readonly_command(const char *cmd) {
    if (!cmd) return 0;
    while (*cmd == ' ' || *cmd == '\t') ++cmd;
    if (!*cmd) return 0;

    /* Reject shell chaining, redirection, variable expansion, escaping, or subshell operators. */
    if (strpbrk(cmd, "&|><;\n\r`%^")) return 0;

    static const char *const PREFIXES[] = {
        "dir", "type", "findstr", "sc query", "netstat", "ipconfig",
        "ver", "whoami", "hostname", "rg", "git status", "git diff", "git log",
        NULL
    };
    for (int k = 0; PREFIXES[k]; ++k) {
        size_t pl = strlen(PREFIXES[k]);
        if (nt_strnicmp(cmd, PREFIXES[k], pl) == 0 &&
            (cmd[pl] == '\0' || cmd[pl] == ' ' || cmd[pl] == '\t')) {
            if (strncmp(PREFIXES[k], "git ", 4) == 0) {
                char low[1024];
                size_t i = 0;
                for (; cmd[i] && i + 1 < sizeof(low); ++i) {
                    low[i] = (char)tolower((unsigned char)cmd[i]);
                }
                low[i] = '\0';
                if (strstr(low, "--output") || strstr(low, "--ext-diff")) return 0;
                const char *p = low + pl;
                while (*p) {
                    while (*p == ' ' || *p == '\t') ++p;
                    if (!*p) break;
                    if (p[0] == '-' && p[1] == 'o' &&
                        (p[2] == '\0' || p[2] == ' ' || p[2] == '\t' || p[2] == '=')) {
                        return 0;
                    }
                    while (*p && *p != ' ' && *p != '\t') ++p;
                }
            } else if (strcmp(PREFIXES[k], "ipconfig") == 0) {
                char low[1024];
                size_t i = 0;
                for (; cmd[i] && i + 1 < sizeof(low); ++i) {
                    low[i] = (char)tolower((unsigned char)cmd[i]);
                }
                low[i] = '\0';
                if (strstr(low, "/release") || strstr(low, "/renew") ||
                    strstr(low, "/flushdns") || strstr(low, "/registerdns") ||
                    strstr(low, "/setclassid")) {
                    return 0;
                }
            }
            return 1;
        }
    }
    return 0;
}

NtPolicyDecision nt_policy_check(const NtConfig *cfg,
                                 const char *cwd,
                                 const char *tool_name,
                                 const char *args_json,
                                 char *reason_out,
                                 size_t reason_len) {
    if (!cfg || !tool_name) {
        set_reason(reason_out, reason_len, "missing config or tool name");
        return NT_DECISION_DENY;
    }

    /* Read-only tools (plus task/subagent inspection & stop) are always allowed. */
    if (strcmp(tool_name, "fs_read") == 0 ||
        strcmp(tool_name, "fs_glob") == 0 ||
        strcmp(tool_name, "fs_grep") == 0 ||
        strcmp(tool_name, "reg_query") == 0 ||
        strcmp(tool_name, "sys_inspect") == 0 ||
        strcmp(tool_name, "com_inspect") == 0 ||
        strcmp(tool_name, "a11y_tree") == 0 ||
        strcmp(tool_name, "task_list") == 0 ||
        strcmp(tool_name, "task_output") == 0 ||
        strcmp(tool_name, "subagent_list") == 0 ||
        strcmp(tool_name, "subagent_output") == 0 ||
        strcmp(tool_name, "subagent_wait") == 0 ||
        strcmp(tool_name, "subagent_stop") == 0) {
        set_reason(reason_out, reason_len, "read-only tool");
        return NT_DECISION_ALLOW;
    }

    /* Research subagents run locked in audit mode so spawning them is always safe. */
    if (strcmp(tool_name, "subagent_spawn") == 0) {
        const char *role = "research";
        yyjson_doc *rdoc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
        yyjson_val *rroot = rdoc ? yyjson_doc_get_root(rdoc) : NULL;
        yyjson_val *rv = (rroot && yyjson_is_obj(rroot)) ? yyjson_obj_get(rroot, "role") : NULL;
        if (yyjson_is_str(rv) && yyjson_get_str(rv)[0]) role = yyjson_get_str(rv);
        if (strcmp(role, "research") == 0) {
            if (rdoc) yyjson_doc_free(rdoc);
            set_reason(reason_out, reason_len, "read-only research subagent");
            return NT_DECISION_ALLOW;
        }
        if (rdoc) yyjson_doc_free(rdoc);
        if (cfg->approval_mode == NT_APPROVAL_AUDIT) {
            set_reason(reason_out, reason_len, "worker subagent blocked in audit mode");
            return NT_DECISION_DENY;
        }
        if (cfg->approval_mode == NT_APPROVAL_YOLO) {
            set_reason(reason_out, reason_len, "auto-approved (yolo mode)");
            return NT_DECISION_ALLOW;
        }
        set_reason(reason_out, reason_len, "worker subagent can mutate files/system and requires confirmation");
        return NT_DECISION_ASK;
    }

    /* screen_capture is read-only unless a custom save_path is provided. */
    if (strcmp(tool_name, "screen_capture") == 0) {
        const char *save_path = "";
        yyjson_doc *sdoc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
        yyjson_val *sroot = sdoc ? yyjson_doc_get_root(sdoc) : NULL;
        yyjson_val *spv = (sroot && yyjson_is_obj(sroot)) ? yyjson_obj_get(sroot, "save_path") : NULL;
        if (yyjson_is_str(spv)) save_path = yyjson_get_str(spv);
        if (!save_path || !*save_path) {
            if (sdoc) yyjson_doc_free(sdoc);
            set_reason(reason_out, reason_len, "read-only tool");
            return NT_DECISION_ALLOW;
        }
        if (sdoc) yyjson_doc_free(sdoc);
    }

    /* win32_ui read-only inspection actions are allowed even in audit mode. */
    if (strcmp(tool_name, "win32_ui") == 0 && args_json && *args_json) {
        yyjson_doc *wdoc = yyjson_read(args_json, strlen(args_json), 0);
        if (wdoc) {
            yyjson_val *av = yyjson_obj_get(yyjson_doc_get_root(wdoc), "action");
            if (yyjson_is_str(av)) {
                const char *act = yyjson_get_str(av);
                if (strcmp(act, "list_windows") == 0 ||
                    strcmp(act, "tree") == 0 ||
                    strcmp(act, "menus") == 0 ||
                    strcmp(act, "find_dialogs") == 0) {
                    yyjson_doc_free(wdoc);
                    set_reason(reason_out, reason_len, "read-only UI inspection");
                    return NT_DECISION_ALLOW;
                }
            }
            yyjson_doc_free(wdoc);
        }
    }

    if (cfg->approval_mode == NT_APPROVAL_AUDIT) {
        set_reason(reason_out, reason_len, "blocked by audit mode (read-only)");
        return NT_DECISION_DENY;
    }

    if (cfg->approval_mode == NT_APPROVAL_YOLO) {
        set_reason(reason_out, reason_len, "auto-approved (yolo mode)");
        return NT_DECISION_ALLOW;
    }

    if (strcmp(tool_name, "task_stop") == 0) {
        set_reason(reason_out, reason_len, "stopping background task");
        return NT_DECISION_ALLOW;
    }

    /* Confirm mode: parse relevant fields from args_json. */
    yyjson_doc *doc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
    yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;

    if (strcmp(tool_name, "fs_edit") == 0 || strcmp(tool_name, "fs_write") == 0 ||
        strcmp(tool_name, "screen_capture") == 0) {
        const char *field = (strcmp(tool_name, "screen_capture") == 0) ? "save_path" : "path";
        yyjson_val *pv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, field) : NULL;
        const char *path = yyjson_is_str(pv) ? yyjson_get_str(pv) : "";

        if (is_danger_path(path, cwd)) {
            if (doc) yyjson_doc_free(doc);
            set_reason(reason_out, reason_len, "sensitive system path requires confirmation");
            return NT_DECISION_ASK;
        }
        if (cfg->trust_cwd && is_path_inside_cwd(path, cwd)) {
            if (doc) yyjson_doc_free(doc);
            set_reason(reason_out, reason_len, "workspace edit allowed (--trust-cwd)");
            return NT_DECISION_ALLOW;
        }
        if (doc) yyjson_doc_free(doc);
        set_reason(reason_out, reason_len, "file mutation requires confirmation");
        return NT_DECISION_ASK;
    }

    if (strcmp(tool_name, "proc_exec") == 0) {
        yyjson_val *cv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, "command") : NULL;
        const char *cmd = yyjson_is_str(cv) ? yyjson_get_str(cv) : "";

        if (is_danger_command(cmd)) {
            if (doc) yyjson_doc_free(doc);
            set_reason(reason_out, reason_len, "potentially destructive command requires confirmation");
            return NT_DECISION_ASK;
        }
        if (is_safe_readonly_command(cmd)) {
            if (doc) yyjson_doc_free(doc);
            set_reason(reason_out, reason_len, "read-only command");
            return NT_DECISION_ALLOW;
        }
        if (doc) yyjson_doc_free(doc);
        set_reason(reason_out, reason_len, "shell command requires confirmation");
        return NT_DECISION_ASK;
    }

    if (strcmp(tool_name, "reg_write") == 0) {
        yyjson_val *kv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, "key") : NULL;
        const char *key = yyjson_is_str(kv) ? yyjson_get_str(kv) : "";
        char norm[512];
        normalize_lower_slashes(key, norm, sizeof(norm));
        if (doc) yyjson_doc_free(doc);
        if (strstr(norm, "currentcontrolset") || strstr(norm, "\\sam") ||
            strstr(norm, "\\security") || strstr(norm, "winlogon")) {
            set_reason(reason_out, reason_len, "sensitive registry key mutation requires confirmation");
        } else {
            set_reason(reason_out, reason_len, "registry mutation requires confirmation");
        }
        return NT_DECISION_ASK;
    }

    if (strcmp(tool_name, "svc_manage") == 0) {
        if (doc) yyjson_doc_free(doc);
        set_reason(reason_out, reason_len, "service control/config change requires confirmation");
        return NT_DECISION_ASK;
    }

    if (strcmp(tool_name, "com_eval") == 0) {
        if (doc) yyjson_doc_free(doc);
        set_reason(reason_out, reason_len, "COM ActiveScript execution requires confirmation");
        return NT_DECISION_ASK;
    }

    if (strcmp(tool_name, "win32_ui") == 0) {
        if (doc) yyjson_doc_free(doc);
        set_reason(reason_out, reason_len, "Win32 UI interaction requires confirmation");
        return NT_DECISION_ASK;
    }

    if (strcmp(tool_name, "input_send") == 0) {
        if (doc) yyjson_doc_free(doc);
        set_reason(reason_out, reason_len, "synthetic mouse/keyboard input requires confirmation");
        return NT_DECISION_ASK;
    }

    if (strncmp(tool_name, "mcp_", 4) == 0) {
        if (doc) yyjson_doc_free(doc);
        if (cfg->approval_mode == NT_APPROVAL_AUDIT) {
            set_reason(reason_out, reason_len, "remote MCP tool blocked in audit mode");
            return NT_DECISION_DENY;
        }
        if (cfg->approval_mode == NT_APPROVAL_YOLO) {
            set_reason(reason_out, reason_len, "auto-approved (yolo mode)");
            return NT_DECISION_ALLOW;
        }
        set_reason(reason_out, reason_len, "remote MCP tool call requires confirmation");
        return NT_DECISION_ASK;
    }

    if (doc) yyjson_doc_free(doc);
    set_reason(reason_out, reason_len, "tool call requires confirmation");
    return NT_DECISION_ASK;
}

int nt_policy_is_hard_danger(const char *cwd, const char *tool_name, const char *args_json) {
    if (!tool_name) return 1;
    yyjson_doc *doc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
    yyjson_val *root = doc ? yyjson_doc_get_root(doc) : NULL;
    int danger = 0;

    if (strcmp(tool_name, "fs_edit") == 0 || strcmp(tool_name, "fs_write") == 0 ||
        strcmp(tool_name, "screen_capture") == 0) {
        const char *field = (strcmp(tool_name, "screen_capture") == 0) ? "save_path" : "path";
        yyjson_val *pv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, field) : NULL;
        const char *path = yyjson_is_str(pv) ? yyjson_get_str(pv) : "";
        if (is_danger_path(path, cwd)) danger = 1;
    } else if (strcmp(tool_name, "proc_exec") == 0) {
        yyjson_val *cv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, "command") : NULL;
        const char *cmd = yyjson_is_str(cv) ? yyjson_get_str(cv) : "";
        if (is_danger_command(cmd)) danger = 1;
    } else if (strcmp(tool_name, "reg_write") == 0) {
        yyjson_val *kv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, "key") : NULL;
        const char *key = yyjson_is_str(kv) ? yyjson_get_str(kv) : "";
        char norm[512];
        normalize_lower_slashes(key, norm, sizeof(norm));
        if (strstr(norm, "currentcontrolset") || strstr(norm, "\\sam") ||
            strstr(norm, "\\security") || strstr(norm, "winlogon")) {
            danger = 1;
        }
    } else if (strcmp(tool_name, "subagent_spawn") == 0) {
        yyjson_val *rv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, "role") : NULL;
        const char *role = (yyjson_is_str(rv) && yyjson_get_str(rv)[0]) ? yyjson_get_str(rv) : "research";
        if (strcmp(role, "worker") == 0) danger = 1;
    }

    if (doc) yyjson_doc_free(doc);
    return danger;
}
