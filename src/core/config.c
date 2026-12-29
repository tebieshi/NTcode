#include "core/config.h"
#include "core/strbuf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

#ifdef _WIN32
#include <windows.h>
#include "platform/install_helper.h"
#include "platform/utf.h"
#include "tools/fs_tools.h"
#endif

static void copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= dst_sz) n = dst_sz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void nt_config_init(NtConfig *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    copy_str(cfg->base_url, sizeof(cfg->base_url), "https://openrouter.ai/api/v1");
    copy_str(cfg->model, sizeof(cfg->model), "qwen/qwen3-coder");
    cfg->reasoning_history = NT_REASON_INTERLEAVED;
    cfg->parallel_tool_calls = 1;
    cfg->include_usage = 1;
    copy_str(cfg->prompt_cache_key, sizeof(cfg->prompt_cache_key), "auto");
    cfg->timeout_ms = 120000;
    cfg->verify_tls = 1;
    cfg->max_turns = 25;
    cfg->approval_mode = NT_APPROVAL_CONFIRM;
    cfg->trust_cwd = 0;
    cfg->plain_ui = 0;
#ifdef _WIN32
    copy_str(cfg->db_path, sizeof(cfg->db_path), ".ntcode\\ntcode.db");
#else
    copy_str(cfg->db_path, sizeof(cfg->db_path), ".ntcode/ntcode.db");
#endif
}

void nt_config_clear_disabled_tools(NtConfig *cfg) {
    if (!cfg) return;
    if (cfg->disabled_tools) {
        for (size_t i = 0; i < cfg->disabled_tool_count; ++i) {
            free(cfg->disabled_tools[i]);
        }
        free(cfg->disabled_tools);
        cfg->disabled_tools = NULL;
    }
    cfg->disabled_tool_count = 0;
}

int nt_config_is_tool_disabled(const NtConfig *cfg, const char *tool_name) {
    if (!cfg || !tool_name || !tool_name[0] || !cfg->disabled_tools) return 0;
    for (size_t i = 0; i < cfg->disabled_tool_count; ++i) {
        if (cfg->disabled_tools[i] && nt_stricmp(cfg->disabled_tools[i], tool_name) == 0) {
            return 1;
        }
    }
    return 0;
}

void nt_config_free(NtConfig *cfg) {
    if (!cfg) return;
    free(cfg->extra_body_json);
    cfg->extra_body_json = NULL;
    nt_config_clear_disabled_tools(cfg);
}

int nt_config_copy(NtConfig *dst, const NtConfig *src) {
    if (!dst || !src) return -1;
    if (dst == src) return 0;

    char *new_extra = NULL;
    if (src->extra_body_json) {
        new_extra = nt_strdup(src->extra_body_json);
        if (!new_extra) return -1;
    }

    char **new_dt = NULL;
    size_t new_dt_count = 0;
    if (src->disabled_tools && src->disabled_tool_count > 0) {
        new_dt = (char **)calloc(src->disabled_tool_count, sizeof(char *));
        if (!new_dt) {
            free(new_extra);
            return -1;
        }
        for (size_t i = 0; i < src->disabled_tool_count; ++i) {
            new_dt[i] = nt_strdup(src->disabled_tools[i] ? src->disabled_tools[i] : "");
            if (!new_dt[i]) {
                for (size_t j = 0; j < i; ++j) free(new_dt[j]);
                free(new_dt);
                free(new_extra);
                return -1;
            }
        }
        new_dt_count = src->disabled_tool_count;
    }

    nt_config_free(dst);
    memcpy(dst, src, sizeof(*dst));
    dst->extra_body_json = new_extra;
    dst->disabled_tools = new_dt;
    dst->disabled_tool_count = new_dt_count;
    return 0;
}

int nt_config_parse_mode(const char *s, NtApprovalMode *out) {
    if (!s || !out) return -1;
    if (nt_stricmp(s, "confirm") == 0) { *out = NT_APPROVAL_CONFIRM; return 0; }
    if (nt_stricmp(s, "audit") == 0)   { *out = NT_APPROVAL_AUDIT;   return 0; }
    if (nt_stricmp(s, "yolo") == 0 || nt_stricmp(s, "cowboy") == 0) {
        *out = NT_APPROVAL_YOLO;
        return 0;
    }
    return -1;
}

int nt_config_parse_reasoning_history(const char *s, NtReasoningHistory *out) {
    if (!s || !out) return -1;
    if (nt_stricmp(s, "interleaved") == 0) { *out = NT_REASON_INTERLEAVED; return 0; }
    if (nt_stricmp(s, "always") == 0)      { *out = NT_REASON_ALWAYS;      return 0; }
    if (nt_stricmp(s, "drop") == 0)        { *out = NT_REASON_DROP;        return 0; }
    return -1;
}

const char *nt_config_mode_name(NtApprovalMode mode) {
    switch (mode) {
        case NT_APPROVAL_AUDIT: return "audit";
        case NT_APPROVAL_YOLO:  return "yolo";
        default:                return "confirm";
    }
}

const char *nt_config_reasoning_history_name(NtReasoningHistory rh) {
    switch (rh) {
        case NT_REASON_ALWAYS: return "always";
        case NT_REASON_DROP:   return "drop";
        default:               return "interleaved";
    }
}

static char *read_text_file_small(const char *path, size_t *out_len) {
    if (!path || !path[0]) return NULL;
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return NULL;
    HANDLE h = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD hi = 0;
    DWORD lo = GetFileSize(h, &hi);
    if ((lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) || hi != 0 || lo > 262144u) {
        CloseHandle(h);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)lo + 1);
    if (!buf) {
        CloseHandle(h);
        return NULL;
    }
    DWORD got = 0;
    if (lo > 0 && !ReadFile(h, buf, lo, &got, NULL)) {
        free(buf);
        CloseHandle(h);
        return NULL;
    }
    CloseHandle(h);
    buf[got] = '\0';
    if (out_len) *out_len = (size_t)got;
    return buf;
#else
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || sz > 262144) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[got] = '\0';
    if (out_len) *out_len = got;
    return buf;
#endif
}

int nt_config_load_file(NtConfig *cfg, const char *path, char *errbuf, size_t errlen) {
    if (!cfg || !path) return -1;
    size_t len = 0;
    char *raw = read_text_file_small(path, &len);
    if (!raw) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot read config file: %s", path);
        return -1;
    }

    yyjson_read_err rerr;
    memset(&rerr, 0, sizeof(rerr));
    yyjson_doc *doc = yyjson_read_opts(raw, len, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS, NULL, &rerr);
    free(raw);
    if (!doc) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "invalid JSON in %s: %s (pos %lu)",
                     path, rerr.msg ? rerr.msg : "parse error", (unsigned long)rerr.pos);
        }
        return -1;
    }

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (errbuf && errlen) snprintf(errbuf, errlen, "config root must be a JSON object: %s", path);
        return -1;
    }

    yyjson_val *v;
    if ((v = yyjson_obj_get(root, "base_url")) && yyjson_is_str(v))
        copy_str(cfg->base_url, sizeof(cfg->base_url), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "api_key")) && yyjson_is_str(v)) {
        const char *k = yyjson_get_str(v);
        copy_str(cfg->api_key, sizeof(cfg->api_key), k);
        if (k && k[0]) cfg->api_key_from_env = 0;
    }
    if ((v = yyjson_obj_get(root, "model")) && yyjson_is_str(v))
        copy_str(cfg->model, sizeof(cfg->model), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "reasoning_effort")) && yyjson_is_str(v))
        copy_str(cfg->reasoning_effort, sizeof(cfg->reasoning_effort), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "reasoning_history")) && yyjson_is_str(v)) {
        NtReasoningHistory rh;
        if (nt_config_parse_reasoning_history(yyjson_get_str(v), &rh) == 0)
            cfg->reasoning_history = rh;
    }
    if ((v = yyjson_obj_get(root, "parallel_tool_calls")) && yyjson_is_bool(v))
        cfg->parallel_tool_calls = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "include_usage")) && yyjson_is_bool(v))
        cfg->include_usage = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "prompt_cache_key")) && yyjson_is_str(v))
        copy_str(cfg->prompt_cache_key, sizeof(cfg->prompt_cache_key), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "max_tokens")) && yyjson_is_int(v)) {
        cfg->has_max_tokens = 1;
        cfg->max_tokens = (int)yyjson_get_int(v);
    }
    if ((v = yyjson_obj_get(root, "temperature")) && yyjson_is_num(v)) {
        cfg->has_temperature = 1;
        cfg->temperature = yyjson_get_num(v);
    }
    if ((v = yyjson_obj_get(root, "timeout_ms")) && yyjson_is_uint(v))
        cfg->timeout_ms = (uint32_t)yyjson_get_uint(v);
    if ((v = yyjson_obj_get(root, "verify_tls")) && yyjson_is_bool(v))
        cfg->verify_tls = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "max_turns")) && yyjson_is_int(v)) {
        int mt = (int)yyjson_get_int(v);
        if (mt > 0 && mt <= 200) cfg->max_turns = mt;
    }
    if ((v = yyjson_obj_get(root, "approval_mode")) && yyjson_is_str(v)) {
        NtApprovalMode m;
        if (nt_config_parse_mode(yyjson_get_str(v), &m) == 0) cfg->approval_mode = m;
    }
    if ((v = yyjson_obj_get(root, "trust_cwd")) && yyjson_is_bool(v))
        cfg->trust_cwd = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "plain_ui")) && yyjson_is_bool(v))
        cfg->plain_ui = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "db_path")) && yyjson_is_str(v))
        copy_str(cfg->db_path, sizeof(cfg->db_path), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "extra_body")) && yyjson_is_obj(v)) {
        char *extra = yyjson_val_write(v, 0, NULL);
        if (extra) {
            free(cfg->extra_body_json);
            cfg->extra_body_json = extra;
        }
    }

    copy_str(cfg->config_path, sizeof(cfg->config_path), path);
    yyjson_doc_free(doc);
    return 0;
}

static void apply_workspace_fields(NtConfig *cfg, yyjson_val *root) {
    yyjson_val *v;
    /* Security boundary: NEVER read api_key, api_key_from_env, base_url, verify_tls, db_path, or config_path. */
    if ((v = yyjson_obj_get(root, "model")) && yyjson_is_str(v))
        copy_str(cfg->model, sizeof(cfg->model), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "reasoning_effort")) && yyjson_is_str(v))
        copy_str(cfg->reasoning_effort, sizeof(cfg->reasoning_effort), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "reasoning_history")) && yyjson_is_str(v)) {
        NtReasoningHistory rh;
        if (nt_config_parse_reasoning_history(yyjson_get_str(v), &rh) == 0)
            cfg->reasoning_history = rh;
    }
    if ((v = yyjson_obj_get(root, "parallel_tool_calls")) && yyjson_is_bool(v))
        cfg->parallel_tool_calls = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "include_usage")) && yyjson_is_bool(v))
        cfg->include_usage = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "prompt_cache_key")) && yyjson_is_str(v))
        copy_str(cfg->prompt_cache_key, sizeof(cfg->prompt_cache_key), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "max_tokens")) && yyjson_is_int(v)) {
        cfg->has_max_tokens = 1;
        cfg->max_tokens = (int)yyjson_get_int(v);
    }
    if ((v = yyjson_obj_get(root, "temperature")) && yyjson_is_num(v)) {
        cfg->has_temperature = 1;
        cfg->temperature = yyjson_get_num(v);
    }
    if ((v = yyjson_obj_get(root, "max_turns")) && yyjson_is_int(v)) {
        int mt = (int)yyjson_get_int(v);
        if (mt > 0 && mt <= 200) cfg->max_turns = mt;
    }
    if ((v = yyjson_obj_get(root, "approval_mode")) && yyjson_is_str(v)) {
        NtApprovalMode m;
        if (nt_config_parse_mode(yyjson_get_str(v), &m) == 0) cfg->approval_mode = m;
    }
    if ((v = yyjson_obj_get(root, "trust_cwd")) && yyjson_is_bool(v))
        cfg->trust_cwd = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "extra_body")) && yyjson_is_obj(v)) {
        char *extra = yyjson_val_write(v, 0, NULL);
        if (extra) {
            free(cfg->extra_body_json);
            cfg->extra_body_json = extra;
        }
    }
    if ((v = yyjson_obj_get(root, "disabled_tools")) && yyjson_is_arr(v)) {
        nt_config_clear_disabled_tools(cfg);
        size_t n = yyjson_arr_size(v);
        if (n > 0) {
            char **arr = (char **)calloc(n, sizeof(char *));
            if (arr) {
                size_t got = 0;
                yyjson_val *item;
                size_t idx, max;
                yyjson_arr_foreach(v, idx, max, item) {
                    if (yyjson_is_str(item)) {
                        const char *ts = yyjson_get_str(item);
                        if (ts && ts[0]) {
                            char *dup = nt_strdup(ts);
                            if (dup) arr[got++] = dup;
                        }
                    }
                }
                if (got > 0) {
                    cfg->disabled_tools = arr;
                    cfg->disabled_tool_count = got;
                } else {
                    free(arr);
                }
            }
        }
    }
}

int nt_config_load_workspace(NtConfig *cfg, const char *path, char *errbuf, size_t errlen) {
    if (!cfg || !path) return -1;
    size_t len = 0;
    char *raw = read_text_file_small(path, &len);
    if (!raw) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot read workspace config: %s", path);
        return -1;
    }

    yyjson_read_err rerr;
    memset(&rerr, 0, sizeof(rerr));
    yyjson_doc *doc = yyjson_read_opts(raw, len, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS, NULL, &rerr);
    free(raw);
    if (!doc) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "invalid JSON in %s: %s (pos %lu)",
                     path, rerr.msg ? rerr.msg : "parse error", (unsigned long)rerr.pos);
        }
        return -1;
    }

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        if (errbuf && errlen) snprintf(errbuf, errlen, "workspace config root must be a JSON object: %s", path);
        return -1;
    }

    apply_workspace_fields(cfg, root);
    copy_str(cfg->workspace_config_path, sizeof(cfg->workspace_config_path), path);
    yyjson_doc_free(doc);
    return 0;
}

static int file_exists_simple(const char *path) {
    if (!path || !path[0]) return 0;
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return 0;
    DWORD attr = GetFileAttributesW(wp);
    free(wp);
    return (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
#else
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
#endif
}

void nt_config_apply_env_overrides(NtConfig *cfg) {
    if (!cfg) return;
    const char *e;
    if ((e = getenv("NTCODE_BASE_URL")) && *e)
        copy_str(cfg->base_url, sizeof(cfg->base_url), e);
    if ((e = getenv("NTCODE_API_KEY")) && *e) {
        copy_str(cfg->api_key, sizeof(cfg->api_key), e);
        cfg->api_key_from_env = 1;
    } else if (!cfg->api_key[0] && (e = getenv("OPENAI_API_KEY")) && *e) {
        copy_str(cfg->api_key, sizeof(cfg->api_key), e);
        cfg->api_key_from_env = 1;
    }
    if ((e = getenv("NTCODE_MODEL")) && *e)
        copy_str(cfg->model, sizeof(cfg->model), e);
    if ((e = getenv("NTCODE_REASONING_EFFORT")) && *e)
        copy_str(cfg->reasoning_effort, sizeof(cfg->reasoning_effort), e);
    if ((e = getenv("NTCODE_PROMPT_CACHE_KEY")) && *e)
        copy_str(cfg->prompt_cache_key, sizeof(cfg->prompt_cache_key), e);
    if ((e = getenv("NTCODE_MODE")) && *e) {
        NtApprovalMode m;
        if (nt_config_parse_mode(e, &m) == 0) cfg->approval_mode = m;
    }
}

int nt_config_load_defaults(NtConfig *cfg, const char *explicit_path,
                            const char *exe_dir, char *errbuf, size_t errlen) {
    if (!cfg) return -1;
    nt_config_init(cfg);

    if (explicit_path && *explicit_path) {
        if (nt_config_load_file(cfg, explicit_path, errbuf, errlen) != 0) {
            return -1;
        }
    } else if (file_exists_simple("ntcode.json")) {
        if (nt_config_load_file(cfg, "ntcode.json", errbuf, errlen) != 0) {
            return -1;
        }
    } else {
        int loaded = 0;
#ifdef _WIN32
        char global_cfg[512];
        if (nt_install_get_global_config_path(global_cfg, sizeof(global_cfg)) == 0 &&
            file_exists_simple(global_cfg)) {
            if (nt_config_load_file(cfg, global_cfg, errbuf, errlen) != 0) {
                return -1;
            }
            loaded = 1;
        }
#endif
        if (!loaded && exe_dir && *exe_dir) {
            char candidate[512];
#ifdef _WIN32
            snprintf(candidate, sizeof(candidate), "%s\\ntcode.json", exe_dir);
#else
            snprintf(candidate, sizeof(candidate), "%s/ntcode.json", exe_dir);
#endif
            if (file_exists_simple(candidate)) {
                if (nt_config_load_file(cfg, candidate, errbuf, errlen) != 0) {
                    return -1;
                }
                loaded = 1;
            }
#ifdef _WIN32
            if (!loaded) {
                snprintf(candidate, sizeof(candidate), "%s\\config.json", exe_dir);
                if (file_exists_simple(candidate)) {
                    if (nt_config_load_file(cfg, candidate, errbuf, errlen) != 0) {
                        return -1;
                    }
                }
            }
#endif
        }
    }

#ifdef _WIN32
    {
        const char *ws_path = ".ntcode\\workspace.json";
        if (file_exists_simple(ws_path)) {
            if (nt_config_load_workspace(cfg, ws_path, errbuf, errlen) != 0) {
                return -1;
            }
        }
    }
#else
    {
        const char *ws_path = ".ntcode/workspace.json";
        if (file_exists_simple(ws_path)) {
            if (nt_config_load_workspace(cfg, ws_path, errbuf, errlen) != 0) {
                return -1;
            }
        }
    }
#endif

    nt_config_apply_env_overrides(cfg);
    return 0;
}

int nt_config_write_starter(const char *path, char *errbuf, size_t errlen) {
    if (!path || !path[0]) return -1;
    const char *tpl =
        "{\r\n"
        "  \"base_url\": \"https://openrouter.ai/api/v1\",\r\n"
        "  \"api_key\": \"\",\r\n"
        "  \"model\": \"qwen/qwen3-coder\",\r\n"
        "  \"reasoning_effort\": \"medium\",\r\n"
        "  \"reasoning_history\": \"interleaved\",\r\n"
        "  \"parallel_tool_calls\": true,\r\n"
        "  \"include_usage\": true,\r\n"
        "  \"prompt_cache_key\": \"auto\",\r\n"
        "  \"approval_mode\": \"confirm\",\r\n"
        "  \"trust_cwd\": false,\r\n"
        "  \"verify_tls\": true,\r\n"
        "  \"timeout_ms\": 120000,\r\n"
        "  \"max_turns\": 25\r\n"
        "}\r\n";
    size_t n = strlen(tpl);
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid UTF-8 path: %s", path);
        return -1;
    }
    HANDLE h = CreateFileW(wp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "cannot create %s (err %lu)", path, (unsigned long)GetLastError());
        }
        return -1;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(h, tpl, (DWORD)n, &written, NULL);
    CloseHandle(h);
    if (!ok || written != (DWORD)n) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "short write to %s", path);
        return -1;
    }
    return 0;
#else
    FILE *f = fopen(path, "wb");
    if (!f) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot create %s", path);
        return -1;
    }
    size_t w = fwrite(tpl, 1, n, f);
    fclose(f);
    if (w != n) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "short write to %s", path);
        return -1;
    }
    return 0;
#endif
}

static int write_crlf_file(const char *path, const char *raw, size_t raw_len, char *errbuf, size_t errlen) {
    NtStrBuf crlf;
    nt_sb_init(&crlf);
    nt_normalize_line_endings(raw, raw_len, 1, &crlf);
    if (crlf.len == 0 || crlf.data[crlf.len - 1] != '\n') {
        nt_sb_append_str(&crlf, "\r\n");
    }

    int rc = 0;
#ifdef _WIN32
    {
        const char *s1 = strrchr(path, '\\');
        const char *s2 = strrchr(path, '/');
        const char *sep = (s1 > s2) ? s1 : s2;
        if (sep && sep > path) {
            char *pdir = nt_strndup(path, (size_t)(sep - path));
            if (pdir) {
                nt_fs_mkdirs(pdir);
                free(pdir);
            }
        }
    }
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid UTF-8 path: %s", path);
        nt_sb_free(&crlf);
        return -1;
    }
    HANDLE h = CreateFileW(wp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "cannot create %s (err %lu)", path, (unsigned long)GetLastError());
        }
        nt_sb_free(&crlf);
        return -1;
    }
    DWORD written = 0;
    if (!WriteFile(h, crlf.data, (DWORD)crlf.len, &written, NULL) || written != (DWORD)crlf.len) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "short write to %s", path);
        rc = -1;
    }
    CloseHandle(h);
#else
    FILE *f = fopen(path, "wb");
    if (!f) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot create %s", path);
        nt_sb_free(&crlf);
        return -1;
    }
    size_t w2 = fwrite(crlf.data, 1, crlf.len, f);
    fclose(f);
    if (w2 != crlf.len) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "short write to %s", path);
        rc = -1;
    }
#endif
    nt_sb_free(&crlf);
    return rc;
}

int nt_config_save_workspace(const NtConfig *cfg, const char *path, char *errbuf, size_t errlen) {
    if (!cfg || !path || !path[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid workspace config path");
        return -1;
    }

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
        return -1;
    }
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    /* Never write api_key or base_url to shareable workspace config. */
    if (cfg->model[0]) {
        yyjson_mut_obj_add_str(doc, root, "model", cfg->model);
    }
    if (cfg->reasoning_effort[0]) {
        yyjson_mut_obj_add_str(doc, root, "reasoning_effort", cfg->reasoning_effort);
    }
    yyjson_mut_obj_add_str(doc, root, "reasoning_history",
                           nt_config_reasoning_history_name(cfg->reasoning_history));
    yyjson_mut_obj_add_str(doc, root, "approval_mode", nt_config_mode_name(cfg->approval_mode));
    yyjson_mut_obj_add_bool(doc, root, "trust_cwd", cfg->trust_cwd ? true : false);
    yyjson_mut_obj_add_int(doc, root, "max_turns", (int64_t)cfg->max_turns);

    yyjson_doc *extra_doc = NULL;
    if (cfg->extra_body_json && cfg->extra_body_json[0]) {
        extra_doc = yyjson_read(cfg->extra_body_json, strlen(cfg->extra_body_json), 0);
        if (extra_doc && yyjson_is_obj(yyjson_doc_get_root(extra_doc))) {
            yyjson_mut_val *ev = yyjson_val_mut_copy(doc, yyjson_doc_get_root(extra_doc));
            if (ev) yyjson_mut_obj_add_val(doc, root, "extra_body", ev);
        }
    }

    if (cfg->disabled_tools && cfg->disabled_tool_count > 0) {
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (size_t i = 0; i < cfg->disabled_tool_count; ++i) {
            if (cfg->disabled_tools[i] && cfg->disabled_tools[i][0]) {
                yyjson_mut_arr_add_str(doc, arr, cfg->disabled_tools[i]);
            }
        }
        if (yyjson_mut_arr_size(arr) > 0) {
            yyjson_mut_obj_add_val(doc, root, "disabled_tools", arr);
        }
    }

    size_t raw_len = 0;
    char *raw = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &raw_len);
    if (extra_doc) yyjson_doc_free(extra_doc);
    yyjson_mut_doc_free(doc);
    if (!raw) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to serialize workspace config JSON");
        return -1;
    }

    int rc = write_crlf_file(path, raw, raw_len, errbuf, errlen);
    free(raw);
    return rc;
}

int nt_config_save_file(const NtConfig *cfg, const char *path, char *errbuf, size_t errlen) {
    if (!cfg || !path || !path[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid config save path");
        return -1;
    }

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
        return -1;
    }
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    yyjson_mut_obj_add_str(doc, root, "base_url", cfg->base_url);
    yyjson_mut_obj_add_str(doc, root, "api_key", cfg->api_key_from_env ? "" : cfg->api_key);
    yyjson_mut_obj_add_str(doc, root, "model", cfg->model);
    if (cfg->reasoning_effort[0]) {
        yyjson_mut_obj_add_str(doc, root, "reasoning_effort", cfg->reasoning_effort);
    }
    yyjson_mut_obj_add_str(doc, root, "reasoning_history",
                           nt_config_reasoning_history_name(cfg->reasoning_history));
    yyjson_mut_obj_add_bool(doc, root, "parallel_tool_calls", cfg->parallel_tool_calls ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "include_usage", cfg->include_usage ? true : false);
    yyjson_mut_obj_add_str(doc, root, "prompt_cache_key", cfg->prompt_cache_key);
    yyjson_mut_obj_add_str(doc, root, "approval_mode", nt_config_mode_name(cfg->approval_mode));
    yyjson_mut_obj_add_bool(doc, root, "trust_cwd", cfg->trust_cwd ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "verify_tls", cfg->verify_tls ? true : false);
    yyjson_mut_obj_add_uint(doc, root, "timeout_ms", (uint64_t)cfg->timeout_ms);
    yyjson_mut_obj_add_int(doc, root, "max_turns", (int64_t)cfg->max_turns);
    if (cfg->db_path[0]) {
        yyjson_mut_obj_add_str(doc, root, "db_path", cfg->db_path);
    }
    if (cfg->plain_ui) {
        yyjson_mut_obj_add_bool(doc, root, "plain_ui", true);
    }
    if (cfg->has_max_tokens && cfg->max_tokens > 0) {
        yyjson_mut_obj_add_int(doc, root, "max_tokens", (int64_t)cfg->max_tokens);
    }
    if (cfg->has_temperature) {
        yyjson_mut_obj_add_real(doc, root, "temperature", cfg->temperature);
    }

    yyjson_doc *extra_doc = NULL;
    if (cfg->extra_body_json && cfg->extra_body_json[0]) {
        extra_doc = yyjson_read(cfg->extra_body_json, strlen(cfg->extra_body_json), 0);
        if (extra_doc && yyjson_is_obj(yyjson_doc_get_root(extra_doc))) {
            yyjson_mut_val *ev = yyjson_val_mut_copy(doc, yyjson_doc_get_root(extra_doc));
            if (ev) yyjson_mut_obj_add_val(doc, root, "extra_body", ev);
        }
    }

    size_t raw_len = 0;
    char *raw = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &raw_len);
    if (extra_doc) yyjson_doc_free(extra_doc);
    yyjson_mut_doc_free(doc);
    if (!raw) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to serialize config JSON");
        return -1;
    }

    int rc = write_crlf_file(path, raw, raw_len, errbuf, errlen);
    free(raw);
    return rc;
}
