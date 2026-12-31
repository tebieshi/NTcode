#include "core/policy.h"
#include "core/strbuf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include "platform/utf.h"
#endif

#include "yyjson.h"

static void set_reason(char *out, size_t len, const char *msg) {
    if (!out || len == 0) return;
    snprintf(out, len, "%s", msg ? msg : "");
}

/* Normalize slashes, collapse repeated slashes and '.' segments, lowercase. Caller frees via nt_sb_free. */
static void normalize_path_dyn(const char *src, NtStrBuf *out) {
    nt_sb_init(out);
    if (!src || !*src) return;

    char *canon = NULL;
#ifdef _WIN32
    wchar_t *wsrc = nt_utf8_to_utf16(src);
    if (wsrc) {
        DWORD need = GetFullPathNameW(wsrc, 0, NULL, NULL);
        if (need > 0 && need < 32768u) {
            wchar_t *wfull = (wchar_t *)malloc((need + 2u) * sizeof(wchar_t));
            if (wfull) {
                DWORD got = GetFullPathNameW(wsrc, need + 1u, wfull, NULL);
                if (got > 0 && got < need + 1u) {
                    canon = nt_utf16_to_utf8(wfull);
                }
                free(wfull);
            }
        }
        free(wsrc);
    }
#endif
    const char *p = canon ? canon : src;
    int prev_slash = 0;
    for (size_t i = 0; p[i]; ++i) {
        char c = p[i];
        if (c == '/') c = '\\';
        if (c == '\\') {
            /* Keep leading double-backslash for UNC/device detection. */
            if (i == 1 && prev_slash) {
                nt_sb_append_char(out, '\\');
                continue;
            }
            if (prev_slash) continue;
            /* Collapse "\.\" segment. */
            if (p[i + 1] == '.' && (p[i + 2] == '\\' || p[i + 2] == '/' || p[i + 2] == '\0')) {
                ++i;
                continue;
            }
            prev_slash = 1;
            nt_sb_append_char(out, '\\');
        } else {
            prev_slash = 0;
            nt_sb_append_char(out, (char)tolower((unsigned char)c));
        }
    }
    free(canon);
}

static int is_dos_device_name(const char *base) {
    if (!base || !*base) return 0;
    /* Strip trailing dots/spaces and extension. */
    char stem[16];
    size_t n = 0;
    for (const char *p = base; *p && *p != '.' && *p != ':' && n + 1 < sizeof(stem); ++p) {
        stem[n++] = (char)tolower((unsigned char)*p);
    }
    while (n > 0 && stem[n - 1] == ' ') --n;
    stem[n] = '\0';
    if (strcmp(stem, "con") == 0 || strcmp(stem, "prn") == 0 ||
        strcmp(stem, "aux") == 0 || strcmp(stem, "nul") == 0) {
        return 1;
    }
    if ((strncmp(stem, "com", 3) == 0 || strncmp(stem, "lpt", 3) == 0) &&
        stem[3] >= '1' && stem[3] <= '9' && stem[4] == '\0') {
        return 1;
    }
    return 0;
}

static int has_unsafe_path_syntax(const char *path) {
    if (!path || !*path) return 0;
    /* Reject UNC, device, or extended-length prefixes. */
    if ((path[0] == '\\' || path[0] == '/') && (path[1] == '\\' || path[1] == '/')) {
        return 1;
    }
    /* Reject NTFS Alternate Data Streams (':' anywhere after drive letter). */
    size_t start = (isalpha((unsigned char)path[0]) && path[1] == ':') ? 2u : 0u;
    if (strchr(path + start, ':') != NULL) return 1;
    /* Check each segment for reserved DOS device names. */
    const char *p = path + start;
    while (*p) {
        while (*p == '\\' || *p == '/') ++p;
        if (!*p) break;
        const char *seg = p;
        while (*p && *p != '\\' && *p != '/') ++p;
        size_t slen = (size_t)(p - seg);
        if (slen > 0 && slen < 64u) {
            char buf[64];
            memcpy(buf, seg, slen);
            buf[slen] = '\0';
            if (is_dos_device_name(buf)) return 1;
        }
    }
    return 0;
}

#ifdef _WIN32
static int path_has_reparse_point(const char *path) {
    if (!path || !*path) return 0;
    wchar_t *wpath = nt_utf8_to_utf16(path);
    if (!wpath) return 0;
    size_t len = wcslen(wpath);
    int found = 0;
    /* Walk existing path prefixes to catch junctions/symlinks anywhere along the chain. */
    for (size_t i = 0; i < len; ++i) {
        if (wpath[i] == L'\\' || wpath[i] == L'/') {
            if (i <= 2 && wpath[1] == L':') continue;
            if (i == 0) continue;
            wchar_t saved = wpath[i];
            wpath[i] = L'\0';
            DWORD attr = GetFileAttributesW(wpath);
            wpath[i] = saved;
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        DWORD attr = GetFileAttributesW(wpath);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            found = 1;
        }
    }
    free(wpath);
    return found;
}
#endif

static int ends_with_ci(const char *s, size_t n, const char *suf) {
    size_t sl = strlen(suf);
    return (n >= sl && strcmp(s + n - sl, suf) == 0) ? 1 : 0;
}

static int is_danger_path(const char *path, const char *cwd) {
    if (!path || !*path) return 0;
    if (has_unsafe_path_syntax(path)) return 1;

    NtStrBuf full;
    nt_sb_init(&full);
    int has_drive = (isalpha((unsigned char)path[0]) && path[1] == ':');
    int is_abs = has_drive || path[0] == '\\' || path[0] == '/';
    if (!is_abs && cwd && *cwd) {
        nt_sb_appendf(&full, "%s\\%s", cwd, path);
    } else {
        nt_sb_append_str(&full, path);
    }

    NtStrBuf norm_sb;
    normalize_path_dyn(full.data ? full.data : path, &norm_sb);
    nt_sb_free(&full);
    const char *norm = norm_sb.data ? norm_sb.data : "";
    size_t n = norm_sb.len;

    int danger = 0;
    if (strstr(norm, "\\windows\\") || strstr(norm, "\\winnt\\") ||
        strstr(norm, "\\window~") || strstr(norm, "\\progra~") ||
        strstr(norm, "\\program files\\") || strstr(norm, "\\program files (x86)\\") ||
        strstr(norm, "\\startup\\") || strstr(norm, "boot.ini") ||
        strstr(norm, "\\.ntcode\\") || strstr(norm, "\\ntcode.json") ||
        strstr(norm, "\\.git\\hooks\\")) {
        danger = 1;
    }
    if (!danger && (
        ends_with_ci(norm, n, "\\windows") ||
        ends_with_ci(norm, n, "\\winnt") ||
        ends_with_ci(norm, n, "\\program files") ||
        ends_with_ci(norm, n, "\\program files (x86)") ||
        ends_with_ci(norm, n, "\\startup") ||
        ends_with_ci(norm, n, "\\.ntcode") ||
        ends_with_ci(norm, n, "\\ntcode.json") ||
        ends_with_ci(norm, n, "\\.git\\hooks"))) {
        danger = 1;
    }
    nt_sb_free(&norm_sb);
    return danger;
}

static int is_sensitive_read_path(const char *path, const char *cwd) {
    if (!path || !*path) return 0;
    if (has_unsafe_path_syntax(path)) return 1;
    NtStrBuf norm_sb;
    normalize_path_dyn(path, &norm_sb);
    const char *norm = norm_sb.data ? norm_sb.data : "";
    size_t n = norm_sb.len;
    int sens = 0;
    /* Flag reading global config.json outside cwd. */
    if (ends_with_ci(norm, n, "\\ntcode\\config.json") ||
        ends_with_ci(norm, n, "\\ntcode\\ntcode.json")) {
        sens = 1;
        if (cwd && *cwd) {
            NtStrBuf nc;
            normalize_path_dyn(cwd, &nc);
            if (nc.data && nc.len > 0 && strncmp(norm, nc.data, nc.len) == 0 &&
                (norm[nc.len] == '\\' || norm[nc.len] == '\0')) {
                sens = 0;
            }
            nt_sb_free(&nc);
        }
    }
    nt_sb_free(&norm_sb);
    return sens;
}

static int is_path_inside_cwd(const char *path, const char *cwd) {
    if (!path || !*path) return 0;
    if (has_unsafe_path_syntax(path)) return 0;
    if (strstr(path, "..")) return 0;

    int has_drive = (isalpha((unsigned char)path[0]) && path[1] == ':');
    int is_abs = has_drive || path[0] == '\\' || path[0] == '/';
    if (!is_abs) {
#ifdef _WIN32
        if (cwd && *cwd) {
            NtStrBuf joined;
            nt_sb_init(&joined);
            nt_sb_appendf(&joined, "%s\\%s", cwd, path);
            int rep = path_has_reparse_point(joined.data ? joined.data : path);
            nt_sb_free(&joined);
            if (rep) return 0;
        }
#endif
        return 1;
    }
    if (!cwd || !*cwd) return 0;

#ifdef _WIN32
    if (path_has_reparse_point(path)) return 0;
#endif

    NtStrBuf np_sb, nc_sb;
    normalize_path_dyn(path, &np_sb);
    normalize_path_dyn(cwd, &nc_sb);
    const char *np = np_sb.data ? np_sb.data : "";
    const char *nc = nc_sb.data ? nc_sb.data : "";
    size_t cl = nc_sb.len;
    while (cl > 0 && nc[cl - 1] == '\\') --cl;
    int inside = (cl > 0 && strncmp(np, nc, cl) == 0 && (np[cl] == '\0' || np[cl] == '\\')) ? 1 : 0;
    nt_sb_free(&np_sb);
    nt_sb_free(&nc_sb);
    return inside;
}

static int is_danger_command(const char *cmd) {
    if (!cmd) return 0;
    NtStrBuf low_sb;
    nt_sb_init(&low_sb);
    for (size_t i = 0; cmd[i]; ++i) {
        if (cmd[i] == '^') continue; /* Strip cmd.exe caret escapes before matching */
        nt_sb_append_char(&low_sb, (char)tolower((unsigned char)cmd[i]));
    }
    const char *low = low_sb.data ? low_sb.data : "";

    static const char *const DANGER[] = {
        "format ", "format.com", "del /s", "del /q", "erase /s", "erase /q",
        "rmdir /s", "rd /s", "reg delete", "reg.exe delete", "reg add", "reg.exe add",
        "shutdown", "net user", "net localgroup", "bcdedit", "diskpart", "rm -rf",
        "sc delete", "sc config", "powershell", "mshta", "rundll32", "certutil",
        "cscript", "wscript", "takeown", "icacls", "cacls", NULL
    };
    int danger = 0;
    for (int k = 0; DANGER[k]; ++k) {
        if (strstr(low, DANGER[k])) {
            danger = 1;
            break;
        }
    }
    nt_sb_free(&low_sb);
    return danger;
}

static int is_danger_reg_key(const char *key) {
    if (!key || !*key) return 0;
    NtStrBuf norm_sb;
    nt_sb_init(&norm_sb);
    for (size_t i = 0; key[i]; ++i) {
        char c = key[i];
        if (c == '/') c = '\\';
        nt_sb_append_char(&norm_sb, (char)tolower((unsigned char)c));
    }
    const char *norm = norm_sb.data ? norm_sb.data : "";
    static const char *const KEYS[] = {
        "currentcontrolset", "controlset00", "\\sam", "\\security", "winlogon",
        "\\currentversion\\run", "\\policies\\explorer\\run",
        "image file execution options", "appinit_dlls",
        "\\environment", "hkey_classes_root\\", "hkcr\\", NULL
    };
    int danger = 0;
    for (int k = 0; KEYS[k]; ++k) {
        if (strstr(norm, KEYS[k])) {
            danger = 1;
            break;
        }
    }
    nt_sb_free(&norm_sb);
    return danger;
}

#ifdef _WIN32
static int cwd_shadows_command(const char *cwd, const char *exe_base) {
    if (!cwd || !*cwd || !exe_base || !*exe_base) return 0;
    static const char *const EXTS[] = { "", ".exe", ".bat", ".cmd", ".com", NULL };
    for (int i = 0; EXTS[i]; ++i) {
        NtStrBuf cand;
        nt_sb_init(&cand);
        nt_sb_appendf(&cand, "%s\\%s%s", cwd, exe_base, EXTS[i]);
        wchar_t *wc = nt_utf8_to_utf16(cand.data ? cand.data : "");
        nt_sb_free(&cand);
        if (!wc) continue;
        DWORD attr = GetFileAttributesW(wc);
        free(wc);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return 1;
        }
    }
    return 0;
}
#endif

static int is_safe_readonly_command(const char *cmd, const char *cwd) {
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
            NtStrBuf low_sb;
            nt_sb_init(&low_sb);
            for (size_t i = 0; cmd[i]; ++i) {
                nt_sb_append_char(&low_sb, (char)tolower((unsigned char)cmd[i]));
            }
            const char *low = low_sb.data ? low_sb.data : "";
            int safe = 1;

            if (strcmp(PREFIXES[k], "type") == 0 || strcmp(PREFIXES[k], "dir") == 0) {
                if (strstr(low, "..") || strstr(low, "\\\\")) safe = 0;
            } else if (strncmp(PREFIXES[k], "git ", 4) == 0) {
                if (strstr(low, "--output") || strstr(low, "--ext-diff") ||
                    strstr(low, "--no-index") || strstr(low, "--textconv") ||
                    strstr(low, "--exec-path") || strstr(low, "--git-dir") ||
                    strstr(low, "--work-tree")) {
                    safe = 0;
                }
                const char *p = low + pl;
                while (safe && *p) {
                    while (*p == ' ' || *p == '\t') ++p;
                    if (!*p) break;
                    if (p[0] == '-' && (p[1] == 'o' || p[1] == 'c') &&
                        (p[2] == '\0' || p[2] == ' ' || p[2] == '\t' || p[2] == '=')) {
                        safe = 0;
                    }
                    while (*p && *p != ' ' && *p != '\t') ++p;
                }
            } else if (strcmp(PREFIXES[k], "rg") == 0) {
                if (strstr(low, "--pre")) safe = 0;
            } else if (strcmp(PREFIXES[k], "ipconfig") == 0) {
                if (strstr(low, "/release") || strstr(low, "/renew") ||
                    strstr(low, "/flushdns") || strstr(low, "/registerdns") ||
                    strstr(low, "/setclassid")) {
                    safe = 0;
                }
            }

#ifdef _WIN32
            if (safe && strcmp(PREFIXES[k], "dir") != 0 &&
                strcmp(PREFIXES[k], "type") != 0 && strcmp(PREFIXES[k], "ver") != 0) {
                char base[32];
                size_t bi = 0;
                while (PREFIXES[k][bi] && PREFIXES[k][bi] != ' ' && bi + 1 < sizeof(base)) {
                    base[bi] = PREFIXES[k][bi];
                    ++bi;
                }
                base[bi] = '\0';
                if (cwd_shadows_command(cwd, base)) safe = 0;
            }
#else
            (void)cwd;
#endif
            nt_sb_free(&low_sb);
            return safe;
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

    /* Read-only file tools: guard against UNC/device paths and global config reads. */
    if (strcmp(tool_name, "fs_read") == 0 ||
        strcmp(tool_name, "fs_glob") == 0 ||
        strcmp(tool_name, "fs_grep") == 0) {
        if (args_json && *args_json) {
            yyjson_doc *fdoc = yyjson_read(args_json, strlen(args_json), 0);
            yyjson_val *froot = fdoc ? yyjson_doc_get_root(fdoc) : NULL;
            const char *tpath = NULL;
            if (froot && yyjson_is_obj(froot)) {
                yyjson_val *pv = yyjson_obj_get(froot, "path");
                if (!yyjson_is_str(pv)) pv = yyjson_obj_get(froot, "dir");
                if (yyjson_is_str(pv)) tpath = yyjson_get_str(pv);
            }
            int sens = tpath ? is_sensitive_read_path(tpath, cwd) : 0;
            if (fdoc) yyjson_doc_free(fdoc);
            if (sens) {
                if (cfg->approval_mode == NT_APPROVAL_AUDIT) {
                    set_reason(reason_out, reason_len, "sensitive/UNC read blocked in audit mode");
                    return NT_DECISION_DENY;
                }
                if (cfg->approval_mode == NT_APPROVAL_YOLO) {
                    set_reason(reason_out, reason_len, "auto-approved (yolo mode)");
                    return NT_DECISION_ALLOW;
                }
                set_reason(reason_out, reason_len, "sensitive/UNC/device path read requires confirmation");
                return NT_DECISION_ASK;
            }
        }
        set_reason(reason_out, reason_len, "read-only tool");
        return NT_DECISION_ALLOW;
    }

    /* Other read-only tools (plus task/subagent inspection & stop) are always allowed. */
    if (strcmp(tool_name, "reg_query") == 0 ||
        strcmp(tool_name, "sys_inspect") == 0 ||
        strcmp(tool_name, "com_inspect") == 0 ||
        strcmp(tool_name, "a11y_tree") == 0 ||
        strcmp(tool_name, "memory_search") == 0 ||
        strcmp(tool_name, "task_list") == 0 ||
        strcmp(tool_name, "task_output") == 0 ||
        strcmp(tool_name, "subagent_list") == 0 ||
        strcmp(tool_name, "subagent_output") == 0 ||
        strcmp(tool_name, "subagent_wait") == 0 ||
        strcmp(tool_name, "subagent_stop") == 0) {
        set_reason(reason_out, reason_len, "read-only tool");
        return NT_DECISION_ALLOW;
    }

    /* memory_save / memory_forget: audit denies, yolo allows, confirm allows workspace when trust_cwd. */
    if (strcmp(tool_name, "memory_save") == 0 || strcmp(tool_name, "memory_forget") == 0) {
        if (cfg->approval_mode == NT_APPROVAL_AUDIT) {
            set_reason(reason_out, reason_len, "memory mutation blocked in audit mode");
            return NT_DECISION_DENY;
        }
        if (cfg->approval_mode == NT_APPROVAL_YOLO) {
            set_reason(reason_out, reason_len, "auto-approved (yolo mode)");
            return NT_DECISION_ALLOW;
        }
        const char *scope = "workspace";
        yyjson_doc *mdoc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
        yyjson_val *mroot = mdoc ? yyjson_doc_get_root(mdoc) : NULL;
        yyjson_val *sv = (mroot && yyjson_is_obj(mroot)) ? yyjson_obj_get(mroot, "scope") : NULL;
        if (yyjson_is_str(sv) && yyjson_get_str(sv)[0]) scope = yyjson_get_str(sv);
        int allow_ws = (strcmp(scope, "workspace") == 0 && cfg->trust_cwd) ? 1 : 0;
        if (mdoc) yyjson_doc_free(mdoc);
        if (allow_ws) {
            set_reason(reason_out, reason_len, "workspace memory note allowed (trust_cwd)");
            return NT_DECISION_ALLOW;
        }
        set_reason(reason_out, reason_len, "saving/forgetting memory note requires confirmation");
        return NT_DECISION_ASK;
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

    /* tls_proxy status is read-only; start/stop are loopback-only but policy-gated. */
    if (strcmp(tool_name, "tls_proxy") == 0) {
        const char *action = "status";
        yyjson_doc *pdoc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
        yyjson_val *proot = pdoc ? yyjson_doc_get_root(pdoc) : NULL;
        yyjson_val *av = (proot && yyjson_is_obj(proot)) ? yyjson_obj_get(proot, "action") : NULL;
        if (yyjson_is_str(av) && yyjson_get_str(av)[0]) action = yyjson_get_str(av);
        if (strcmp(action, "status") == 0) {
            if (pdoc) yyjson_doc_free(pdoc);
            set_reason(reason_out, reason_len, "read-only tool");
            return NT_DECISION_ALLOW;
        }
        if (pdoc) yyjson_doc_free(pdoc);
        if (cfg->approval_mode == NT_APPROVAL_AUDIT) {
            set_reason(reason_out, reason_len, "starting/stopping TLS 1.3 proxy blocked in audit mode");
            return NT_DECISION_DENY;
        }
        if (cfg->approval_mode == NT_APPROVAL_YOLO) {
            set_reason(reason_out, reason_len, "auto-approved (yolo mode)");
            return NT_DECISION_ALLOW;
        }
        set_reason(reason_out, reason_len, "starting/stopping loopback TLS 1.3 proxy requires confirmation");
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
        yyjson_val *dv = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, "cwd") : NULL;
        const char *cmd = yyjson_is_str(cv) ? yyjson_get_str(cv) : "";
        const char *arg_cwd = yyjson_is_str(dv) ? yyjson_get_str(dv) : "";

        if (arg_cwd[0] && (has_unsafe_path_syntax(arg_cwd) || !is_path_inside_cwd(arg_cwd, cwd))) {
            if (doc) yyjson_doc_free(doc);
            set_reason(reason_out, reason_len, "proc_exec cwd outside trusted workspace requires confirmation");
            return NT_DECISION_ASK;
        }
        if (is_danger_command(cmd)) {
            if (doc) yyjson_doc_free(doc);
            set_reason(reason_out, reason_len, "potentially destructive command requires confirmation");
            return NT_DECISION_ASK;
        }
        if (is_safe_readonly_command(cmd, arg_cwd[0] ? arg_cwd : cwd)) {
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
        int sens = is_danger_reg_key(key);
        if (doc) yyjson_doc_free(doc);
        if (sens) {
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
        if (is_danger_reg_key(key)) danger = 1;
    } else if (strcmp(tool_name, "com_eval") == 0 ||
               strcmp(tool_name, "svc_manage") == 0 ||
               strcmp(tool_name, "input_send") == 0) {
        danger = 1;
    } else if (strcmp(tool_name, "win32_ui") == 0) {
        yyjson_val *av = (root && yyjson_is_obj(root)) ? yyjson_obj_get(root, "action") : NULL;
        const char *act = yyjson_is_str(av) ? yyjson_get_str(av) : "";
        if (strcmp(act, "list_windows") != 0 && strcmp(act, "tree") != 0 &&
            strcmp(act, "menus") != 0 && strcmp(act, "find_dialogs") != 0) {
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
