#include "core/config.h"
#include "core/sec.h"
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
    cfg->mcp_timeout_ms = 60000;
    cfg->verify_tls = 1;
    cfg->tls_proxy_enabled = 0;
    cfg->tls_proxy_port = 8088;
    cfg->max_turns = 25;
    cfg->max_subagents = 2;
    cfg->approval_mode = NT_APPROVAL_CONFIRM;
    cfg->ui_theme = NT_THEME_PAPER;
    cfg->show_inline_images = 1;
    cfg->notify_balloon_turn = 1;
    cfg->notify_balloon_approval = 1;
    cfg->notify_balloon_control = 1;
    cfg->notify_balloon_bg = 1;
    cfg->notify_only_unfocused = 1;
    cfg->notify_sound_turn = 1;
    cfg->notify_sound_approval = 1;
    cfg->notify_flash_taskbar = 1;
    cfg->notify_sound_style = NT_SOUND_ASTERISK;
    cfg->memory_enabled = 1;
    cfg->memory_index_workspace = 1;
    cfg->memory_auto_distill = 1;
    copy_str(cfg->embed_mode, sizeof(cfg->embed_mode), "none");
    cfg->trust_cwd = 0;
    cfg->plain_ui = 0;
#ifdef _WIN32
    copy_str(cfg->db_path, sizeof(cfg->db_path), ".ntcode\\ntcode.db");
#else
    copy_str(cfg->db_path, sizeof(cfg->db_path), ".ntcode/ntcode.db");
#endif
}

static void str_list_clear(char ***arr_io, size_t *count_io) {
    if (!arr_io || !count_io) return;
    if (*arr_io) {
        for (size_t i = 0; i < *count_io; ++i) {
            free((*arr_io)[i]);
        }
        free(*arr_io);
        *arr_io = NULL;
    }
    *count_io = 0;
}

static int str_list_contains(char *const *arr, size_t count, const char *name) {
    if (!arr || !name || !name[0]) return 0;
    for (size_t i = 0; i < count; ++i) {
        if (arr[i] && nt_stricmp(arr[i], name) == 0) return 1;
    }
    return 0;
}

static int str_list_set(char ***arr_io, size_t *count_io, const char *name, int present) {
    if (!arr_io || !count_io || !name || !name[0]) return -1;
    size_t count = *count_io;
    char **arr = *arr_io;

    size_t found = count;
    for (size_t i = 0; i < count; ++i) {
        if (arr[i] && nt_stricmp(arr[i], name) == 0) {
            found = i;
            break;
        }
    }

    if (present) {
        if (found < count) return 0;
        char *dup = nt_strdup(name);
        if (!dup) return -1;
        char **na = (char **)realloc(arr, (count + 1) * sizeof(char *));
        if (!na) {
            free(dup);
            return -1;
        }
        na[count] = dup;
        *arr_io = na;
        *count_io = count + 1;
        return 0;
    }

    if (found >= count) return 0;
    free(arr[found]);
    for (size_t i = found + 1; i < count; ++i) {
        arr[i - 1] = arr[i];
    }
    *count_io = count - 1;
    if (*count_io == 0) {
        free(arr);
        *arr_io = NULL;
    }
    return 0;
}

static int str_list_copy(char *const *src, size_t src_count, char ***dst_out, size_t *dst_count_out) {
    *dst_out = NULL;
    *dst_count_out = 0;
    if (!src || src_count == 0) return 0;
    char **arr = (char **)calloc(src_count, sizeof(char *));
    if (!arr) return -1;
    for (size_t i = 0; i < src_count; ++i) {
        arr[i] = nt_strdup(src[i] ? src[i] : "");
        if (!arr[i]) {
            for (size_t j = 0; j < i; ++j) free(arr[j]);
            free(arr);
            return -1;
        }
    }
    *dst_out = arr;
    *dst_count_out = src_count;
    return 0;
}

static void str_list_union_json(yyjson_val *v, char ***arr_io, size_t *count_io) {
    if (!v || !yyjson_is_arr(v)) return;
    yyjson_val *item;
    size_t idx, max;
    yyjson_arr_foreach(v, idx, max, item) {
        if (yyjson_is_str(item)) {
            const char *ts = yyjson_get_str(item);
            if (ts && ts[0]) {
                str_list_set(arr_io, count_io, ts, 1);
            }
        }
    }
}

static void str_list_write_json(yyjson_mut_doc *doc, yyjson_mut_val *root,
                                const char *key, char *const *arr, size_t count) {
    if (!arr || count == 0) return;
    yyjson_mut_val *ja = yyjson_mut_arr(doc);
    for (size_t i = 0; i < count; ++i) {
        if (arr[i] && arr[i][0]) {
            yyjson_mut_arr_add_str(doc, ja, arr[i]);
        }
    }
    if (yyjson_mut_arr_size(ja) > 0) {
        yyjson_mut_obj_add_val(doc, root, key, ja);
    }
}

static void clear_providers(NtConfig *cfg) {
    if (!cfg) return;
    if (cfg->providers) {
        for (size_t i = 0; i < cfg->provider_count; ++i) {
            nt_sec_zero(cfg->providers[i].api_key, sizeof(cfg->providers[i].api_key));
            str_list_clear(&cfg->providers[i].models, &cfg->providers[i].model_count);
        }
        free(cfg->providers);
        cfg->providers = NULL;
    }
    cfg->provider_count = 0;
}

static void clear_mcp_servers(NtConfig *cfg) {
    if (!cfg) return;
    if (cfg->mcp_servers) {
        for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
            nt_sec_zero(cfg->mcp_servers[i].api_key, sizeof(cfg->mcp_servers[i].api_key));
        }
    }
    free(cfg->mcp_servers);
    cfg->mcp_servers = NULL;
    cfg->mcp_server_count = 0;
}

void nt_config_clear_disabled_tools(NtConfig *cfg) {
    if (!cfg) return;
    str_list_clear(&cfg->disabled_tools, &cfg->disabled_tool_count);
}

int nt_config_is_tool_disabled(const NtConfig *cfg, const char *tool_name) {
    return cfg ? str_list_contains(cfg->disabled_tools, cfg->disabled_tool_count, tool_name) : 0;
}

int nt_config_set_tool_disabled(NtConfig *cfg, const char *name, int disabled) {
    return cfg ? str_list_set(&cfg->disabled_tools, &cfg->disabled_tool_count, name, disabled) : -1;
}

void nt_config_clear_disabled_mcp(NtConfig *cfg) {
    if (!cfg) return;
    str_list_clear(&cfg->disabled_mcp_servers, &cfg->disabled_mcp_server_count);
}

int nt_config_is_mcp_disabled(const NtConfig *cfg, const char *name) {
    return cfg ? str_list_contains(cfg->disabled_mcp_servers, cfg->disabled_mcp_server_count, name) : 0;
}

int nt_config_set_mcp_disabled(NtConfig *cfg, const char *name, int disabled) {
    return cfg ? str_list_set(&cfg->disabled_mcp_servers, &cfg->disabled_mcp_server_count, name, disabled) : -1;
}

void nt_config_clear_disabled_skills(NtConfig *cfg) {
    if (!cfg) return;
    str_list_clear(&cfg->disabled_skills, &cfg->disabled_skill_count);
}

int nt_config_is_skill_disabled(const NtConfig *cfg, const char *name) {
    return cfg ? str_list_contains(cfg->disabled_skills, cfg->disabled_skill_count, name) : 0;
}

int nt_config_set_skill_disabled(NtConfig *cfg, const char *name, int disabled) {
    return cfg ? str_list_set(&cfg->disabled_skills, &cfg->disabled_skill_count, name, disabled) : -1;
}

int nt_config_add_or_update_provider(NtConfig *cfg, const char *name,
                                     const char *base_url, const char *api_key) {
    if (!cfg || !name || !name[0]) return -1;
    for (size_t i = 0; i < cfg->provider_count; ++i) {
        if (nt_stricmp(cfg->providers[i].name, name) == 0) {
            if (base_url) copy_str(cfg->providers[i].base_url, sizeof(cfg->providers[i].base_url), base_url);
            if (api_key) copy_str(cfg->providers[i].api_key, sizeof(cfg->providers[i].api_key), api_key);
            return 0;
        }
    }
    NtProviderConfig *np = (NtProviderConfig *)realloc(
        cfg->providers, (cfg->provider_count + 1) * sizeof(NtProviderConfig));
    if (!np) return -1;
    cfg->providers = np;
    NtProviderConfig *p = &cfg->providers[cfg->provider_count++];
    memset(p, 0, sizeof(*p));
    copy_str(p->name, sizeof(p->name), name);
    copy_str(p->base_url, sizeof(p->base_url), base_url ? base_url : "");
    copy_str(p->api_key, sizeof(p->api_key), api_key ? api_key : "");
    return 0;
}

int nt_config_remove_provider(NtConfig *cfg, const char *name) {
    if (!cfg || !name || !name[0]) return -1;
    for (size_t i = 0; i < cfg->provider_count; ++i) {
        if (nt_stricmp(cfg->providers[i].name, name) == 0) {
            nt_sec_zero(cfg->providers[i].api_key, sizeof(cfg->providers[i].api_key));
            str_list_clear(&cfg->providers[i].models, &cfg->providers[i].model_count);
            for (size_t j = i + 1; j < cfg->provider_count; ++j) {
                cfg->providers[j - 1] = cfg->providers[j];
            }
            cfg->provider_count--;
            if (cfg->provider_count == 0) {
                free(cfg->providers);
                cfg->providers = NULL;
            }
            return 0;
        }
    }
    return -1;
}

int nt_config_provider_add_model(NtConfig *cfg, const char *provider_name, const char *model_id) {
    if (!cfg || !provider_name || !provider_name[0] || !model_id || !model_id[0]) return -1;
    for (size_t i = 0; i < cfg->provider_count; ++i) {
        if (nt_stricmp(cfg->providers[i].name, provider_name) == 0) {
            return str_list_set(&cfg->providers[i].models, &cfg->providers[i].model_count, model_id, 1);
        }
    }
    return -1;
}

int nt_config_provider_remove_model(NtConfig *cfg, const char *provider_name, const char *model_id) {
    if (!cfg || !provider_name || !provider_name[0] || !model_id || !model_id[0]) return -1;
    for (size_t i = 0; i < cfg->provider_count; ++i) {
        if (nt_stricmp(cfg->providers[i].name, provider_name) == 0) {
            return str_list_set(&cfg->providers[i].models, &cfg->providers[i].model_count, model_id, 0);
        }
    }
    return -1;
}

int nt_config_add_or_update_mcp(NtConfig *cfg, const NtMcpServerConfig *srv) {
    if (!cfg || !srv || !srv->name[0] || !srv->url[0]) return -1;
    for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
        if (nt_stricmp(cfg->mcp_servers[i].name, srv->name) == 0) {
            cfg->mcp_servers[i] = *srv;
            if (!cfg->mcp_servers[i].transport[0]) {
                copy_str(cfg->mcp_servers[i].transport, sizeof(cfg->mcp_servers[i].transport), "auto");
            }
            return 0;
        }
    }
    NtMcpServerConfig *nm = (NtMcpServerConfig *)realloc(
        cfg->mcp_servers, (cfg->mcp_server_count + 1) * sizeof(NtMcpServerConfig));
    if (!nm) return -1;
    cfg->mcp_servers = nm;
    NtMcpServerConfig *d = &cfg->mcp_servers[cfg->mcp_server_count++];
    *d = *srv;
    if (!d->transport[0]) copy_str(d->transport, sizeof(d->transport), "auto");
    return 0;
}

int nt_config_remove_mcp(NtConfig *cfg, const char *name) {
    if (!cfg || !name || !name[0]) return -1;
    for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
        if (nt_stricmp(cfg->mcp_servers[i].name, name) == 0) {
            nt_sec_zero(cfg->mcp_servers[i].api_key, sizeof(cfg->mcp_servers[i].api_key));
            for (size_t j = i + 1; j < cfg->mcp_server_count; ++j) {
                cfg->mcp_servers[j - 1] = cfg->mcp_servers[j];
            }
            cfg->mcp_server_count--;
            if (cfg->mcp_server_count == 0) {
                free(cfg->mcp_servers);
                cfg->mcp_servers = NULL;
            }
            return 0;
        }
    }
    return -1;
}

void nt_config_free(NtConfig *cfg) {
    if (!cfg) return;
    nt_sec_zero(cfg->api_key, sizeof(cfg->api_key));
    free(cfg->extra_body_json);
    cfg->extra_body_json = NULL;
    clear_providers(cfg);
    clear_mcp_servers(cfg);
    nt_config_clear_disabled_tools(cfg);
    nt_config_clear_disabled_mcp(cfg);
    nt_config_clear_disabled_skills(cfg);
}

int nt_config_copy(NtConfig *dst, const NtConfig *src) {
    if (!dst || !src) return -1;
    if (dst == src) return 0;

    char *new_extra = NULL;
    if (src->extra_body_json) {
        new_extra = nt_strdup(src->extra_body_json);
        if (!new_extra) return -1;
    }

    char **new_dt = NULL, **new_dm = NULL, **new_ds = NULL;
    size_t new_dt_c = 0, new_dm_c = 0, new_ds_c = 0;
    NtProviderConfig *new_prov = NULL;
    size_t new_prov_c = 0;
    NtMcpServerConfig *new_mcp = NULL;
    size_t new_mcp_c = 0;

    if (str_list_copy(src->disabled_tools, src->disabled_tool_count, &new_dt, &new_dt_c) != 0 ||
        str_list_copy(src->disabled_mcp_servers, src->disabled_mcp_server_count, &new_dm, &new_dm_c) != 0 ||
        str_list_copy(src->disabled_skills, src->disabled_skill_count, &new_ds, &new_ds_c) != 0) {
        goto fail;
    }

    if (src->providers && src->provider_count > 0) {
        new_prov = (NtProviderConfig *)calloc(src->provider_count, sizeof(NtProviderConfig));
        if (!new_prov) goto fail;
        for (size_t i = 0; i < src->provider_count; ++i) {
            copy_str(new_prov[i].name, sizeof(new_prov[i].name), src->providers[i].name);
            copy_str(new_prov[i].base_url, sizeof(new_prov[i].base_url), src->providers[i].base_url);
            copy_str(new_prov[i].api_key, sizeof(new_prov[i].api_key), src->providers[i].api_key);
            if (str_list_copy(src->providers[i].models, src->providers[i].model_count,
                              &new_prov[i].models, &new_prov[i].model_count) != 0) {
                goto fail;
            }
            new_prov_c = i + 1;
        }
    }

    if (src->mcp_servers && src->mcp_server_count > 0) {
        new_mcp = (NtMcpServerConfig *)malloc(src->mcp_server_count * sizeof(NtMcpServerConfig));
        if (!new_mcp) goto fail;
        memcpy(new_mcp, src->mcp_servers, src->mcp_server_count * sizeof(NtMcpServerConfig));
        new_mcp_c = src->mcp_server_count;
    }

    nt_config_free(dst);
    memcpy(dst, src, sizeof(*dst));
    dst->extra_body_json = new_extra;
    dst->disabled_tools = new_dt;
    dst->disabled_tool_count = new_dt_c;
    dst->disabled_mcp_servers = new_dm;
    dst->disabled_mcp_server_count = new_dm_c;
    dst->disabled_skills = new_ds;
    dst->disabled_skill_count = new_ds_c;
    dst->providers = new_prov;
    dst->provider_count = new_prov_c;
    dst->mcp_servers = new_mcp;
    dst->mcp_server_count = new_mcp_c;
    return 0;

fail:
    free(new_extra);
    str_list_clear(&new_dt, &new_dt_c);
    str_list_clear(&new_dm, &new_dm_c);
    str_list_clear(&new_ds, &new_ds_c);
    if (new_prov) {
        for (size_t i = 0; i < new_prov_c; ++i) {
            str_list_clear(&new_prov[i].models, &new_prov[i].model_count);
        }
        free(new_prov);
    }
    free(new_mcp);
    return -1;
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

int nt_config_parse_theme(const char *s, NtUiTheme *out) {
    if (!s || !out) return -1;
    if (nt_stricmp(s, "paper") == 0)     { *out = NT_THEME_PAPER;     return 0; }
    if (nt_stricmp(s, "crt_green") == 0) { *out = NT_THEME_CRT_GREEN; return 0; }
    if (nt_stricmp(s, "crt_amber") == 0) { *out = NT_THEME_CRT_AMBER; return 0; }
    return -1;
}

const char *nt_config_theme_name(NtUiTheme t) {
    switch (t) {
        case NT_THEME_CRT_GREEN: return "crt_green";
        case NT_THEME_CRT_AMBER: return "crt_amber";
        default:                 return "paper";
    }
}

int nt_config_parse_notify_sound(const char *s, NtNotifySound *out) {
    if (!s || !out) return -1;
    if (nt_stricmp(s, "none") == 0)        { *out = NT_SOUND_NONE;        return 0; }
    if (nt_stricmp(s, "default") == 0)     { *out = NT_SOUND_DEFAULT;     return 0; }
    if (nt_stricmp(s, "asterisk") == 0)    { *out = NT_SOUND_ASTERISK;    return 0; }
    if (nt_stricmp(s, "exclamation") == 0) { *out = NT_SOUND_EXCLAMATION; return 0; }
    return -1;
}

const char *nt_config_notify_sound_name(NtNotifySound s) {
    switch (s) {
        case NT_SOUND_NONE:        return "none";
        case NT_SOUND_DEFAULT:     return "default";
        case NT_SOUND_EXCLAMATION: return "exclamation";
        default:                   return "asterisk";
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
        char *plain = NULL;
        if (nt_sec_unprotect_string(k, &plain) == 0 && plain) {
            copy_str(cfg->api_key, sizeof(cfg->api_key), plain);
            nt_sec_zero(plain, strlen(plain));
            free(plain);
            if (k && k[0]) cfg->api_key_from_env = 0;
        } else {
            cfg->api_key[0] = '\0';
        }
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
    if ((v = yyjson_obj_get(root, "timeout_ms")) && yyjson_is_uint(v)) {
        uint32_t tv = (uint32_t)yyjson_get_uint(v);
        if (tv >= 1000u && tv <= 600000u) cfg->timeout_ms = tv;
    }
    if ((v = yyjson_obj_get(root, "mcp_timeout_ms")) && yyjson_is_uint(v)) {
        uint32_t mt = (uint32_t)yyjson_get_uint(v);
        if (mt >= 1000u && mt <= 600000u) cfg->mcp_timeout_ms = mt;
    }
    if ((v = yyjson_obj_get(root, "verify_tls")) && yyjson_is_bool(v))
        cfg->verify_tls = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "tls_proxy_enabled")) && yyjson_is_bool(v))
        cfg->tls_proxy_enabled = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "tls_proxy_port")) && yyjson_is_uint(v)) {
        uint64_t pp = yyjson_get_uint(v);
        if (pp >= 1024u && pp <= 65535u) cfg->tls_proxy_port = (uint16_t)pp;
    }
    if ((v = yyjson_obj_get(root, "max_turns")) && yyjson_is_int(v)) {
        int mt = (int)yyjson_get_int(v);
        if (mt > 0 && mt <= 500) cfg->max_turns = mt;
    }
    if ((v = yyjson_obj_get(root, "max_subagents")) && yyjson_is_int(v)) {
        int ms = (int)yyjson_get_int(v);
        if (ms >= 1 && ms <= 4) cfg->max_subagents = ms;
    }
    if ((v = yyjson_obj_get(root, "approval_mode")) && yyjson_is_str(v)) {
        NtApprovalMode m;
        if (nt_config_parse_mode(yyjson_get_str(v), &m) == 0) cfg->approval_mode = m;
    }
    if ((v = yyjson_obj_get(root, "ui_theme")) && yyjson_is_str(v)) {
        NtUiTheme t;
        if (nt_config_parse_theme(yyjson_get_str(v), &t) == 0) cfg->ui_theme = t;
    }
    if ((v = yyjson_obj_get(root, "show_inline_images")) && yyjson_is_bool(v))
        cfg->show_inline_images = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "encrypt_sessions")) && yyjson_is_bool(v))
        cfg->encrypt_sessions = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_balloon_turn")) && yyjson_is_bool(v))
        cfg->notify_balloon_turn = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_balloon_approval")) && yyjson_is_bool(v))
        cfg->notify_balloon_approval = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_balloon_control")) && yyjson_is_bool(v))
        cfg->notify_balloon_control = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_balloon_bg")) && yyjson_is_bool(v))
        cfg->notify_balloon_bg = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_only_unfocused")) && yyjson_is_bool(v))
        cfg->notify_only_unfocused = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_sound_turn")) && yyjson_is_bool(v))
        cfg->notify_sound_turn = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_sound_approval")) && yyjson_is_bool(v))
        cfg->notify_sound_approval = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_flash_taskbar")) && yyjson_is_bool(v))
        cfg->notify_flash_taskbar = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "notify_sound_style")) && yyjson_is_str(v)) {
        NtNotifySound ns;
        if (nt_config_parse_notify_sound(yyjson_get_str(v), &ns) == 0) cfg->notify_sound_style = ns;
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
    if ((v = yyjson_obj_get(root, "subagent_provider")) && yyjson_is_str(v))
        copy_str(cfg->subagent_provider, sizeof(cfg->subagent_provider), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "subagent_model")) && yyjson_is_str(v))
        copy_str(cfg->subagent_model, sizeof(cfg->subagent_model), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "approval_judge")) && yyjson_is_bool(v))
        cfg->approval_judge = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "judge_provider")) && yyjson_is_str(v))
        copy_str(cfg->judge_provider, sizeof(cfg->judge_provider), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "judge_model")) && yyjson_is_str(v))
        copy_str(cfg->judge_model, sizeof(cfg->judge_model), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "memory_enabled")) && yyjson_is_bool(v))
        cfg->memory_enabled = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "memory_index_workspace")) && yyjson_is_bool(v))
        cfg->memory_index_workspace = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "memory_auto_distill")) && yyjson_is_bool(v))
        cfg->memory_auto_distill = yyjson_get_bool(v) ? 1 : 0;
    if ((v = yyjson_obj_get(root, "embed_mode")) && yyjson_is_str(v)) {
        const char *em = yyjson_get_str(v);
        if (em && nt_stricmp(em, "api") == 0) {
            copy_str(cfg->embed_mode, sizeof(cfg->embed_mode), "api");
        } else if (em && nt_stricmp(em, "static") == 0) {
            copy_str(cfg->embed_mode, sizeof(cfg->embed_mode), "static");
        } else {
            copy_str(cfg->embed_mode, sizeof(cfg->embed_mode), "none");
        }
    }
    if ((v = yyjson_obj_get(root, "embed_provider")) && yyjson_is_str(v))
        copy_str(cfg->embed_provider, sizeof(cfg->embed_provider), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "embed_model")) && yyjson_is_str(v))
        copy_str(cfg->embed_model, sizeof(cfg->embed_model), yyjson_get_str(v));
    if ((v = yyjson_obj_get(root, "embed_static_path")) && yyjson_is_str(v))
        copy_str(cfg->embed_static_path, sizeof(cfg->embed_static_path), yyjson_get_str(v));

    if ((v = yyjson_obj_get(root, "providers")) && yyjson_is_arr(v)) {
        clear_providers(cfg);
        yyjson_val *item;
        size_t idx, max;
        yyjson_arr_foreach(v, idx, max, item) {
            if (!yyjson_is_obj(item)) continue;
            yyjson_val *nv = yyjson_obj_get(item, "name");
            yyjson_val *bv = yyjson_obj_get(item, "base_url");
            yyjson_val *kv = yyjson_obj_get(item, "api_key");
            if (!yyjson_is_str(nv) || !yyjson_get_str(nv)[0]) continue;
            const char *pname = yyjson_get_str(nv);
            char *plain_pk = NULL;
            const char *raw_pk = yyjson_is_str(kv) ? yyjson_get_str(kv) : "";
            if (nt_sec_unprotect_string(raw_pk, &plain_pk) != 0 || !plain_pk) {
                plain_pk = nt_strdup("");
            }
            nt_config_add_or_update_provider(cfg, pname,
                                             yyjson_is_str(bv) ? yyjson_get_str(bv) : "",
                                             plain_pk ? plain_pk : "");
            if (plain_pk) {
                nt_sec_zero(plain_pk, strlen(plain_pk));
                free(plain_pk);
            }
            yyjson_val *mv = yyjson_obj_get(item, "models");
            if (mv && yyjson_is_arr(mv)) {
                yyjson_val *mi;
                size_t midx, mmax;
                yyjson_arr_foreach(mv, midx, mmax, mi) {
                    if (yyjson_is_str(mi) && yyjson_get_str(mi)[0]) {
                        nt_config_provider_add_model(cfg, pname, yyjson_get_str(mi));
                    }
                }
            }
        }
    }

    if ((v = yyjson_obj_get(root, "mcp_servers")) && yyjson_is_arr(v)) {
        clear_mcp_servers(cfg);
        yyjson_val *item;
        size_t idx, max;
        yyjson_arr_foreach(v, idx, max, item) {
            if (!yyjson_is_obj(item)) continue;
            yyjson_val *nv = yyjson_obj_get(item, "name");
            yyjson_val *uv = yyjson_obj_get(item, "url");
            if (!yyjson_is_str(nv) || !yyjson_is_str(uv)) continue;
            NtMcpServerConfig srv;
            memset(&srv, 0, sizeof(srv));
            copy_str(srv.name, sizeof(srv.name), yyjson_get_str(nv));
            copy_str(srv.url, sizeof(srv.url), yyjson_get_str(uv));
            yyjson_val *tv = yyjson_obj_get(item, "transport");
            yyjson_val *ah = yyjson_obj_get(item, "auth_header");
            yyjson_val *ap = yyjson_obj_get(item, "auth_prefix");
            yyjson_val *ak = yyjson_obj_get(item, "api_key");
            copy_str(srv.transport, sizeof(srv.transport),
                     (tv && yyjson_is_str(tv) && yyjson_get_str(tv)[0]) ? yyjson_get_str(tv) : "auto");
            if (ah && yyjson_is_str(ah)) copy_str(srv.auth_header, sizeof(srv.auth_header), yyjson_get_str(ah));
            if (ap && yyjson_is_str(ap)) copy_str(srv.auth_prefix, sizeof(srv.auth_prefix), yyjson_get_str(ap));
            if (ak && yyjson_is_str(ak)) {
                char *plain_mk = NULL;
                if (nt_sec_unprotect_string(yyjson_get_str(ak), &plain_mk) == 0 && plain_mk) {
                    copy_str(srv.api_key, sizeof(srv.api_key), plain_mk);
                    nt_sec_zero(plain_mk, strlen(plain_mk));
                    free(plain_mk);
                }
            }
            nt_config_add_or_update_mcp(cfg, &srv);
            nt_sec_zero(srv.api_key, sizeof(srv.api_key));
        }
    }

    copy_str(cfg->config_path, sizeof(cfg->config_path), path);
    yyjson_doc_free(doc);
    return 0;
}

static int approval_mode_rank(NtApprovalMode m) {
    if (m == NT_APPROVAL_AUDIT) return 2;
    if (m == NT_APPROVAL_CONFIRM) return 1;
    return 0; /* YOLO */
}

static void apply_workspace_fields(NtConfig *cfg, yyjson_val *root) {
    yyjson_val *v;
    /* Security & global-policy boundary: NEVER read api_key, api_key_from_env, base_url,
     * verify_tls, encrypt_sessions, timeout_ms, mcp_timeout_ms, max_turns, extra_body,
     * db_path, or config_path from workspace config. Approval/trust may only tighten. */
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
    if ((v = yyjson_obj_get(root, "approval_mode")) && yyjson_is_str(v)) {
        NtApprovalMode m;
        if (nt_config_parse_mode(yyjson_get_str(v), &m) == 0 &&
            approval_mode_rank(m) > approval_mode_rank(cfg->approval_mode)) {
            cfg->approval_mode = m;
        }
    }
    if ((v = yyjson_obj_get(root, "trust_cwd")) && yyjson_is_bool(v)) {
        if (!yyjson_get_bool(v)) cfg->trust_cwd = 0; /* Tightening only */
    }
    /* Union with globally disabled items so workspaces can never re-enable them. */
    str_list_union_json(yyjson_obj_get(root, "disabled_tools"),
                        &cfg->disabled_tools, &cfg->disabled_tool_count);
    str_list_union_json(yyjson_obj_get(root, "disabled_mcp_servers"),
                        &cfg->disabled_mcp_servers, &cfg->disabled_mcp_server_count);
    str_list_union_json(yyjson_obj_get(root, "disabled_skills"),
                        &cfg->disabled_skills, &cfg->disabled_skill_count);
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
    } else {
        /* Security: never auto-load untrusted CWD ./ntcode.json with global privileges. */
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
        "  \"approval_judge\": false,\r\n"
        "  \"trust_cwd\": false,\r\n"
        "  \"verify_tls\": true,\r\n"
        "  \"tls_proxy_enabled\": false,\r\n"
        "  \"tls_proxy_port\": 8088,\r\n"
        "  \"timeout_ms\": 120000,\r\n"
        "  \"mcp_timeout_ms\": 60000,\r\n"
        "  \"max_turns\": 25,\r\n"
        "  \"max_subagents\": 2\r\n"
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

    /* Never write secrets, approval_mode, trust_cwd, or extra_body to shareable workspace config. */
    if (cfg->model[0]) {
        yyjson_mut_obj_add_str(doc, root, "model", cfg->model);
    }
    if (cfg->reasoning_effort[0]) {
        yyjson_mut_obj_add_str(doc, root, "reasoning_effort", cfg->reasoning_effort);
    }
    yyjson_mut_obj_add_str(doc, root, "reasoning_history",
                           nt_config_reasoning_history_name(cfg->reasoning_history));

    str_list_write_json(doc, root, "disabled_tools", cfg->disabled_tools, cfg->disabled_tool_count);
    str_list_write_json(doc, root, "disabled_mcp_servers", cfg->disabled_mcp_servers, cfg->disabled_mcp_server_count);
    str_list_write_json(doc, root, "disabled_skills", cfg->disabled_skills, cfg->disabled_skill_count);

    size_t raw_len = 0;
    char *raw = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &raw_len);
    yyjson_mut_doc_free(doc);
    if (!raw) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to serialize workspace config JSON");
        return -1;
    }

    int rc = write_crlf_file(path, raw, raw_len, errbuf, errlen);
    free(raw);
    return rc;
}

static const char *wrap_secret_for_doc(yyjson_mut_doc *doc, const char *plain) {
    if (!plain || !plain[0]) return "";
    char *wrapped = NULL;
    if (nt_sec_protect_string(plain, &wrapped) == 0 && wrapped) {
        yyjson_mut_val *sv = yyjson_mut_strcpy(doc, wrapped);
        nt_sec_zero(wrapped, strlen(wrapped));
        free(wrapped);
        return sv ? yyjson_mut_get_str(sv) : plain;
    }
    return plain;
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
    yyjson_mut_obj_add_str(doc, root, "api_key",
                           cfg->api_key_from_env ? "" : wrap_secret_for_doc(doc, cfg->api_key));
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
    yyjson_mut_obj_add_str(doc, root, "ui_theme", nt_config_theme_name(cfg->ui_theme));
    yyjson_mut_obj_add_bool(doc, root, "show_inline_images", cfg->show_inline_images ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "encrypt_sessions", cfg->encrypt_sessions ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_balloon_turn", cfg->notify_balloon_turn ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_balloon_approval", cfg->notify_balloon_approval ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_balloon_control", cfg->notify_balloon_control ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_balloon_bg", cfg->notify_balloon_bg ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_only_unfocused", cfg->notify_only_unfocused ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_sound_turn", cfg->notify_sound_turn ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_sound_approval", cfg->notify_sound_approval ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "notify_flash_taskbar", cfg->notify_flash_taskbar ? true : false);
    yyjson_mut_obj_add_str(doc, root, "notify_sound_style", nt_config_notify_sound_name(cfg->notify_sound_style));
    yyjson_mut_obj_add_bool(doc, root, "trust_cwd", cfg->trust_cwd ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "verify_tls", cfg->verify_tls ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "tls_proxy_enabled", cfg->tls_proxy_enabled ? true : false);
    yyjson_mut_obj_add_uint(doc, root, "tls_proxy_port", (uint64_t)(cfg->tls_proxy_port >= 1024u ? cfg->tls_proxy_port : 8088u));
    yyjson_mut_obj_add_uint(doc, root, "timeout_ms", (uint64_t)cfg->timeout_ms);
    yyjson_mut_obj_add_uint(doc, root, "mcp_timeout_ms", (uint64_t)cfg->mcp_timeout_ms);
    yyjson_mut_obj_add_int(doc, root, "max_turns", (int64_t)cfg->max_turns);
    yyjson_mut_obj_add_int(doc, root, "max_subagents", (int64_t)cfg->max_subagents);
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

    if (cfg->subagent_provider[0]) {
        yyjson_mut_obj_add_str(doc, root, "subagent_provider", cfg->subagent_provider);
    }
    if (cfg->subagent_model[0]) {
        yyjson_mut_obj_add_str(doc, root, "subagent_model", cfg->subagent_model);
    }
    yyjson_mut_obj_add_bool(doc, root, "approval_judge", cfg->approval_judge ? true : false);
    if (cfg->judge_provider[0]) {
        yyjson_mut_obj_add_str(doc, root, "judge_provider", cfg->judge_provider);
    }
    if (cfg->judge_model[0]) {
        yyjson_mut_obj_add_str(doc, root, "judge_model", cfg->judge_model);
    }
    yyjson_mut_obj_add_bool(doc, root, "memory_enabled", cfg->memory_enabled ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "memory_index_workspace", cfg->memory_index_workspace ? true : false);
    yyjson_mut_obj_add_bool(doc, root, "memory_auto_distill", cfg->memory_auto_distill ? true : false);
    {
        const char *em = cfg->embed_mode;
        if (!em[0] || (strcmp(em, "api") != 0 && strcmp(em, "static") != 0)) {
            em = "none";
        }
        yyjson_mut_obj_add_str(doc, root, "embed_mode", em);
    }
    if (cfg->embed_provider[0]) {
        yyjson_mut_obj_add_str(doc, root, "embed_provider", cfg->embed_provider);
    }
    if (cfg->embed_model[0]) {
        yyjson_mut_obj_add_str(doc, root, "embed_model", cfg->embed_model);
    }
    if (cfg->embed_static_path[0]) {
        yyjson_mut_obj_add_str(doc, root, "embed_static_path", cfg->embed_static_path);
    }
    if (cfg->providers && cfg->provider_count > 0) {
        yyjson_mut_val *pa = yyjson_mut_arr(doc);
        for (size_t i = 0; i < cfg->provider_count; ++i) {
            const NtProviderConfig *p = &cfg->providers[i];
            if (!p->name[0]) continue;
            yyjson_mut_val *po = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_str(doc, po, "name", p->name);
            yyjson_mut_obj_add_str(doc, po, "base_url", p->base_url);
            yyjson_mut_obj_add_str(doc, po, "api_key", wrap_secret_for_doc(doc, p->api_key));
            yyjson_mut_val *ma = yyjson_mut_arr(doc);
            for (size_t j = 0; j < p->model_count; ++j) {
                if (p->models[j] && p->models[j][0]) {
                    yyjson_mut_arr_add_str(doc, ma, p->models[j]);
                }
            }
            yyjson_mut_obj_add_val(doc, po, "models", ma);
            yyjson_mut_arr_add_val(pa, po);
        }
        yyjson_mut_obj_add_val(doc, root, "providers", pa);
    }
    if (cfg->mcp_servers && cfg->mcp_server_count > 0) {
        yyjson_mut_val *ma = yyjson_mut_arr(doc);
        for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
            const NtMcpServerConfig *ms = &cfg->mcp_servers[i];
            if (!ms->name[0] || !ms->url[0]) continue;
            yyjson_mut_val *mo = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_str(doc, mo, "name", ms->name);
            yyjson_mut_obj_add_str(doc, mo, "url", ms->url);
            yyjson_mut_obj_add_str(doc, mo, "transport", ms->transport[0] ? ms->transport : "auto");
            if (ms->auth_header[0]) yyjson_mut_obj_add_str(doc, mo, "auth_header", ms->auth_header);
            if (ms->auth_prefix[0]) yyjson_mut_obj_add_str(doc, mo, "auth_prefix", ms->auth_prefix);
            if (ms->api_key[0]) {
                yyjson_mut_obj_add_str(doc, mo, "api_key", wrap_secret_for_doc(doc, ms->api_key));
            }
            yyjson_mut_arr_add_val(ma, mo);
        }
        yyjson_mut_obj_add_val(doc, root, "mcp_servers", ma);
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
    nt_sec_zero(raw, raw_len);
    free(raw);
#ifdef _WIN32
    if (rc == 0) {
        nt_sec_restrict_file_acl(path);
    }
#endif
    return rc;
}
