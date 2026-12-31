#include "net/mcp_client.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net/http_sse.h"
#include "core/sec.h"
#include "yyjson.h"

#ifdef _WIN32
#include <windows.h>
#include "net/tls_sock.h"
#endif

#define MAX_MCP_RESULT_BYTES (32u * 1024u)
#define MAX_MCP_DESC_LEN     300u
#define MAX_MCP_FULL_NAME    64u

static const NtMcpPreset MCP_PRESETS[] = {
    {
        "Microsoft Learn MCP",
        "mslearn",
        "https://learn.microsoft.com/api/mcp",
        "streamable",
        "",
        ""
    },
    {
        "grep.app (GitHub Search)",
        "grep_app",
        "https://mcp.grep.app",
        "streamable",
        "",
        ""
    },
    {
        "You.com Search MCP",
        "you_com",
        "https://api.you.com/mcp",
        "streamable",
        "X-API-Key",
        ""
    }
};

size_t nt_mcp_preset_count(void) {
    return sizeof(MCP_PRESETS) / sizeof(MCP_PRESETS[0]);
}

const NtMcpPreset *nt_mcp_preset_get(size_t idx) {
    if (idx >= nt_mcp_preset_count()) return NULL;
    return &MCP_PRESETS[idx];
}

static void free_tools_array(NtMcpTool *tools, size_t count) {
    if (!tools) return;
    for (size_t i = 0; i < count; ++i) {
        free(tools[i].input_schema_json);
    }
    free(tools);
}

void nt_mcp_registry_init(NtMcpRegistry *reg) {
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
    reg->next_rpc_id = 1;
}

void nt_mcp_registry_free(NtMcpRegistry *reg) {
    if (!reg) return;
    if (reg->servers) {
        for (size_t i = 0; i < reg->server_count; ++i) {
            free_tools_array(reg->servers[i].tools, reg->servers[i].tool_count);
        }
        free(reg->servers);
    }
    memset(reg, 0, sizeof(*reg));
}

const NtMcpServerState *nt_mcp_registry_find(const NtMcpRegistry *reg, const char *server_name) {
    if (!reg || !server_name || !server_name[0]) return NULL;
    for (size_t i = 0; i < reg->server_count; ++i) {
        if (nt_stricmp(reg->servers[i].name, server_name) == 0) {
            return &reg->servers[i];
        }
    }
    return NULL;
}

void nt_mcp_sanitize_ident(const char *in, char *out, size_t out_len) {
    if (!out || out_len == 0) return;
    out[0] = '\0';
    if (!in || !in[0]) return;
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < out_len; ++i) {
        unsigned char c = (unsigned char)in[i];
        if (isalnum(c)) {
            out[j++] = (char)tolower(c);
        } else if (j > 0 && out[j - 1] != '_') {
            out[j++] = '_';
        }
    }
    while (j > 0 && out[j - 1] == '_') --j;
    out[j] = '\0';
}

static char *build_rpc_common(int has_id, int id, const char *method, const char *params_json) {
    if (!method || !method[0]) return NULL;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return NULL;
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "jsonrpc", "2.0");
    if (has_id) {
        yyjson_mut_obj_add_int(doc, root, "id", (int64_t)id);
    }
    yyjson_mut_obj_add_str(doc, root, "method", method);

    yyjson_doc *pdoc = NULL;
    if (params_json && params_json[0]) {
        pdoc = yyjson_read(params_json, strlen(params_json), 0);
        if (pdoc) {
            yyjson_mut_val *pv = yyjson_val_mut_copy(doc, yyjson_doc_get_root(pdoc));
            if (pv) yyjson_mut_obj_add_val(doc, root, "params", pv);
        }
    }
    char *out = yyjson_mut_write(doc, 0, NULL);
    if (pdoc) yyjson_doc_free(pdoc);
    yyjson_mut_doc_free(doc);
    return out;
}

char *nt_mcp_build_rpc_request(int id, const char *method, const char *params_json) {
    return build_rpc_common(1, id, method, params_json);
}

char *nt_mcp_build_rpc_notification(const char *method, const char *params_json) {
    return build_rpc_common(0, 0, method, params_json);
}

int nt_mcp_parse_header_value(const char *headers_raw, const char *header_name,
                              char *val_out, size_t val_len) {
    if (val_out && val_len) val_out[0] = '\0';
    if (!headers_raw || !header_name || !header_name[0] || !val_out || val_len == 0) return -1;

    size_t hlen = strlen(header_name);
    const char *p = headers_raw;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t line_len = nl ? (size_t)(nl - p) : strlen(p);
        while (line_len > 0 && p[line_len - 1] == '\r') --line_len;
        if (line_len > hlen && p[hlen] == ':' && nt_strnicmp(p, header_name, hlen) == 0) {
            const char *vp = p + hlen + 1;
            size_t rem = line_len - hlen - 1;
            while (rem > 0 && (*vp == ' ' || *vp == '\t')) { ++vp; --rem; }
            while (rem > 0 && (vp[rem - 1] == ' ' || vp[rem - 1] == '\t')) --rem;
            if (rem >= val_len) rem = val_len - 1;
            memcpy(val_out, vp, rem);
            val_out[rem] = '\0';
            return 0;
        }
        p = nl ? (nl + 1) : (p + line_len);
    }
    return -1;
}

static int inspect_jsonrpc_obj(const char *json, size_t len, int expected_id,
                               int *matched_out, char **result_json_out,
                               char *errbuf, size_t errlen) {
    *matched_out = 0;
    yyjson_doc *doc = yyjson_read(json, len, 0);
    if (!doc) return -1;
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return -1;
    }

    yyjson_val *idv = yyjson_obj_get(root, "id");
    if (expected_id > 0) {
        if (!idv || !yyjson_is_int(idv) || (int)yyjson_get_int(idv) != expected_id) {
            yyjson_doc_free(doc);
            return 0;
        }
    }

    *matched_out = 1;
    yyjson_val *errv = yyjson_obj_get(root, "error");
    if (errv && yyjson_is_obj(errv)) {
        yyjson_val *msgv = yyjson_obj_get(errv, "message");
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "MCP error: %s",
                     (msgv && yyjson_is_str(msgv)) ? yyjson_get_str(msgv) : "JSON-RPC error");
        }
        yyjson_doc_free(doc);
        return -1;
    }

    yyjson_val *resv = yyjson_obj_get(root, "result");
    if (!resv) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "MCP response missing result");
        yyjson_doc_free(doc);
        return -1;
    }

    if (result_json_out) {
        *result_json_out = yyjson_val_write(resv, 0, NULL);
    }
    yyjson_doc_free(doc);
    return 0;
}

typedef struct SseExtractCtx {
    int expected_id;
    int found;
    int had_err;
    char *result_json;
    char *errbuf;
    size_t errlen;
} SseExtractCtx;

static int sse_extract_cb(const char *data, size_t len, void *ctx) {
    SseExtractCtx *ec = (SseExtractCtx *)ctx;
    if (ec->found) return 1;
    int matched = 0;
    int rc = inspect_jsonrpc_obj(data, len, ec->expected_id, &matched,
                                 &ec->result_json, ec->errbuf, ec->errlen);
    if (matched) {
        ec->found = 1;
        ec->had_err = (rc != 0) ? 1 : 0;
        return 1; /* stop parsing once target response is found */
    }
    return 0;
}

int nt_mcp_extract_jsonrpc_result(const char *raw_body, size_t body_len,
                                  const char *content_type, int expected_id,
                                  char **result_json_out,
                                  char *errbuf, size_t errlen) {
    if (result_json_out) *result_json_out = NULL;
    if (!raw_body || body_len == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "empty MCP response");
        return -1;
    }

    int is_sse = 0;
    if (content_type && (strstr(content_type, "event-stream") || strstr(content_type, "EVENT-STREAM"))) {
        is_sse = 1;
    } else if (body_len >= 5 && memcmp(raw_body, "data:", 5) == 0) {
        is_sse = 1;
    } else if (body_len >= 6 && memcmp(raw_body, "event:", 6) == 0) {
        is_sse = 1;
    }

    if (is_sse) {
        SseExtractCtx ec;
        memset(&ec, 0, sizeof(ec));
        ec.expected_id = expected_id;
        ec.errbuf = errbuf;
        ec.errlen = errlen;

        NtStrBuf ev;
        nt_sb_init(&ev);
        size_t pos = 0;
        while (pos <= body_len && !ec.found) {
            const char *nl = (pos < body_len) ? (const char *)memchr(raw_body + pos, '\n', body_len - pos) : NULL;
            size_t end = nl ? (size_t)(nl - raw_body) : body_len;
            size_t ll = end - pos;
            const char *lp = raw_body + pos;
            if (ll > 0 && lp[ll - 1] == '\r') --ll;

            if (ll == 0) {
                if (ev.len > 0) {
                    sse_extract_cb(ev.data, ev.len, &ec);
                    nt_sb_clear(&ev);
                }
            } else if (ll >= 5 && memcmp(lp, "data:", 5) == 0) {
                const char *vp = lp + 5;
                size_t vl = ll - 5;
                if (vl > 0 && *vp == ' ') { ++vp; --vl; }
                if (ev.len > 0) nt_sb_append_char(&ev, '\n');
                nt_sb_append(&ev, vp, vl);
            }

            if (!nl) break;
            pos = end + 1;
        }
        if (!ec.found && ev.len > 0) {
            sse_extract_cb(ev.data, ev.len, &ec);
        }
        nt_sb_free(&ev);

        if (!ec.found) {
            free(ec.result_json);
            if (errbuf && errlen && !errbuf[0]) {
                snprintf(errbuf, errlen, "MCP SSE response missing id=%d", expected_id);
            }
            return -1;
        }
        if (ec.had_err) {
            free(ec.result_json);
            return -1;
        }
        if (result_json_out) *result_json_out = ec.result_json;
        else free(ec.result_json);
        return 0;
    }

    int matched = 0;
    char *res = NULL;
    int rc = inspect_jsonrpc_obj(raw_body, body_len, expected_id, &matched, &res, errbuf, errlen);
    if (!matched || rc != 0) {
        free(res);
        if (errbuf && errlen && !errbuf[0]) {
            snprintf(errbuf, errlen, "invalid JSON-RPC response");
        }
        return -1;
    }
    if (result_json_out) *result_json_out = res;
    else free(res);
    return 0;
}

int nt_mcp_parse_tools_list(const char *server_name, const char *result_json,
                            NtMcpTool **tools_out, size_t *count_out) {
    if (tools_out) *tools_out = NULL;
    if (count_out) *count_out = 0;
    if (!server_name || !result_json || !tools_out || !count_out) return -1;

    yyjson_doc *doc = yyjson_read(result_json, strlen(result_json), 0);
    if (!doc) return -1;
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *arr = yyjson_is_obj(root) ? yyjson_obj_get(root, "tools") : NULL;
    if (!arr || !yyjson_is_arr(arr)) {
        yyjson_doc_free(doc);
        return 0;
    }

    char srv_san[32];
    nt_mcp_sanitize_ident(server_name, srv_san, sizeof(srv_san));
    if (!srv_san[0]) snprintf(srv_san, sizeof(srv_san), "srv");

    size_t n = yyjson_arr_size(arr);
    NtMcpTool *list = (n > 0) ? (NtMcpTool *)calloc(n, sizeof(NtMcpTool)) : NULL;
    size_t got = 0;

    if (list) {
        size_t idx, max;
        yyjson_val *item;
        yyjson_arr_foreach(arr, idx, max, item) {
            if (!yyjson_is_obj(item)) continue;
            yyjson_val *nv = yyjson_obj_get(item, "name");
            if (!yyjson_is_str(nv) || !yyjson_get_str(nv)[0]) continue;
            NtMcpTool *t = &list[got++];
            memset(t, 0, sizeof(*t));
            snprintf(t->server_name, sizeof(t->server_name), "%s", server_name);
            snprintf(t->orig_name, sizeof(t->orig_name), "%s", yyjson_get_str(nv));

            char tool_san[48];
            nt_mcp_sanitize_ident(t->orig_name, tool_san, sizeof(tool_san));
            if (!tool_san[0]) snprintf(tool_san, sizeof(tool_san), "tool");

            char combined[128];
            snprintf(combined, sizeof(combined), "mcp_%s_%s", srv_san, tool_san);
            if (strlen(combined) > MAX_MCP_FULL_NAME) {
                combined[MAX_MCP_FULL_NAME] = '\0';
            }
            snprintf(t->full_name, sizeof(t->full_name), "%s", combined);

            yyjson_val *dv = yyjson_obj_get(item, "description");
            if (dv && yyjson_is_str(dv)) {
                size_t dl = yyjson_get_len(dv);
                if (dl > MAX_MCP_DESC_LEN) dl = MAX_MCP_DESC_LEN;
                memcpy(t->description, yyjson_get_str(dv), dl);
                t->description[dl] = '\0';
            }

            yyjson_val *sv = yyjson_obj_get(item, "inputSchema");
            if (sv && yyjson_is_obj(sv)) {
                t->input_schema_json = yyjson_val_write(sv, 0, NULL);
            }
            if (!t->input_schema_json) {
                t->input_schema_json = nt_strdup("{\"type\":\"object\",\"properties\":{}}");
            }
        }
    }

    yyjson_doc_free(doc);
    if (got == 0) {
        free_tools_array(list, 0);
        return 0;
    }
    *tools_out = list;
    *count_out = got;
    return 0;
}

char *nt_mcp_format_call_result(const char *result_json) {
    NtStrBuf text;
    nt_sb_init(&text);
    int is_error = 0;

    yyjson_doc *doc = result_json ? yyjson_read(result_json, strlen(result_json), 0) : NULL;
    if (doc && yyjson_is_obj(yyjson_doc_get_root(doc))) {
        yyjson_val *root = yyjson_doc_get_root(doc);
        yyjson_val *ev = yyjson_obj_get(root, "isError");
        if (ev && yyjson_is_bool(ev) && yyjson_get_bool(ev)) {
            is_error = 1;
        }
        yyjson_val *cv = yyjson_obj_get(root, "content");
        if (cv && yyjson_is_arr(cv)) {
            size_t idx, max;
            yyjson_val *item;
            yyjson_arr_foreach(cv, idx, max, item) {
                if (text.len >= MAX_MCP_RESULT_BYTES) break;
                if (!yyjson_is_obj(item)) continue;
                yyjson_val *tv = yyjson_obj_get(item, "text");
                if (tv && yyjson_is_str(tv)) {
                    if (text.len > 0) nt_sb_append_char(&text, '\n');
                    nt_sb_append(&text, yyjson_get_str(tv), yyjson_get_len(tv));
                    continue;
                }
                yyjson_val *rv = yyjson_obj_get(item, "resource");
                if (rv && yyjson_is_obj(rv)) {
                    yyjson_val *rt = yyjson_obj_get(rv, "text");
                    if (rt && yyjson_is_str(rt)) {
                        if (text.len > 0) nt_sb_append_char(&text, '\n');
                        nt_sb_append(&text, yyjson_get_str(rt), yyjson_get_len(rt));
                        continue;
                    }
                }
                char *jpart = yyjson_val_write(item, 0, NULL);
                if (jpart) {
                    if (text.len > 0) nt_sb_append_char(&text, '\n');
                    nt_sb_append_str(&text, jpart);
                    free(jpart);
                }
            }
        } else {
            char *raw = yyjson_val_write(root, 0, NULL);
            if (raw) {
                nt_sb_append_str(&text, raw);
                free(raw);
            }
        }
    } else if (result_json) {
        nt_sb_append_str(&text, result_json);
    }
    if (doc) yyjson_doc_free(doc);

    if (text.len > MAX_MCP_RESULT_BYTES) {
        text.data[MAX_MCP_RESULT_BYTES] = '\0';
        text.len = MAX_MCP_RESULT_BYTES;
        nt_sb_append_str(&text, "\n[truncated]");
    }

    yyjson_mut_doc *odoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *oroot = yyjson_mut_obj(odoc);
    yyjson_mut_doc_set_root(odoc, oroot);
    yyjson_mut_obj_add_bool(odoc, oroot, "ok", !is_error);
    yyjson_mut_obj_add_str(odoc, oroot, is_error ? "error" : "content",
                           text.data ? text.data : "");
    char *out = yyjson_mut_write(odoc, 0, NULL);
    yyjson_mut_doc_free(odoc);
    nt_sb_free(&text);
    return out;
}

int nt_mcp_resolve_relative_url(const char *base_url, const char *rel_or_abs,
                                char *out, size_t out_len) {
    if (!out || out_len == 0) return -1;
    out[0] = '\0';
    if (!rel_or_abs || !rel_or_abs[0]) return -1;

    if (nt_strnicmp(rel_or_abs, "http://", 7) == 0 ||
        nt_strnicmp(rel_or_abs, "https://", 8) == 0) {
        snprintf(out, out_len, "%s", rel_or_abs);
        return 0;
    }
    if (!base_url || !base_url[0]) return -1;

    const char *scheme_end = strstr(base_url, "://");
    if (!scheme_end) return -1;
    const char *path_start = strchr(scheme_end + 3, '/');
    size_t origin_len = path_start ? (size_t)(path_start - base_url) : strlen(base_url);

    if (rel_or_abs[0] == '/') {
        if (origin_len + strlen(rel_or_abs) + 1 > out_len) return -1;
        memcpy(out, base_url, origin_len);
        snprintf(out + origin_len, out_len - origin_len, "%s", rel_or_abs);
        return 0;
    }

    const char *last_slash = path_start ? strrchr(path_start, '/') : NULL;
    size_t base_dir_len = last_slash ? (size_t)(last_slash - base_url + 1) : origin_len;
    if (base_dir_len + strlen(rel_or_abs) + 2 > out_len) return -1;
    memcpy(out, base_url, base_dir_len);
    if (!last_slash) {
        out[base_dir_len++] = '/';
    }
    snprintf(out + base_dir_len, out_len - base_dir_len, "%s", rel_or_abs);
    return 0;
}

char *nt_mcp_merge_tools_schema_json(const char *builtin_schema_json,
                                     const NtConfig *cfg,
                                     const NtMcpRegistry *mcp) {
    yyjson_mut_doc *odoc = yyjson_mut_doc_new(NULL);
    if (!odoc) return NULL;
    yyjson_mut_val *oarr = yyjson_mut_arr(odoc);
    yyjson_mut_doc_set_root(odoc, oarr);

    if (builtin_schema_json && builtin_schema_json[0]) {
        yyjson_doc *bdoc = yyjson_read(builtin_schema_json, strlen(builtin_schema_json), 0);
        if (bdoc && yyjson_is_arr(yyjson_doc_get_root(bdoc))) {
            size_t idx, max;
            yyjson_val *item;
            yyjson_arr_foreach(yyjson_doc_get_root(bdoc), idx, max, item) {
                yyjson_val *fn = yyjson_obj_get(item, "function");
                yyjson_val *nv = fn ? yyjson_obj_get(fn, "name") : NULL;
                const char *tname = (nv && yyjson_is_str(nv)) ? yyjson_get_str(nv) : NULL;
                if (tname && cfg && nt_config_is_tool_disabled(cfg, tname)) {
                    continue;
                }
                yyjson_mut_val *cp = yyjson_val_mut_copy(odoc, item);
                if (cp) yyjson_mut_arr_add_val(oarr, cp);
            }
        }
        if (bdoc) yyjson_doc_free(bdoc);
    }

    if (mcp && cfg) {
        for (size_t i = 0; i < mcp->server_count; ++i) {
            const NtMcpServerState *st = &mcp->servers[i];
            if (st->connected != 1) continue;
            if (nt_config_is_mcp_disabled(cfg, st->name)) continue;
            for (size_t j = 0; j < st->tool_count; ++j) {
                const NtMcpTool *t = &st->tools[j];
                if (!t->full_name[0]) continue;
                yyjson_mut_val *wrap = yyjson_mut_obj(odoc);
                yyjson_mut_obj_add_str(odoc, wrap, "type", "function");
                yyjson_mut_val *fn = yyjson_mut_obj(odoc);
                yyjson_mut_obj_add_str(odoc, fn, "name", t->full_name);
                if (t->description[0]) {
                    yyjson_mut_obj_add_str(odoc, fn, "description", t->description);
                }
                yyjson_doc *sdoc = t->input_schema_json
                    ? yyjson_read(t->input_schema_json, strlen(t->input_schema_json), 0)
                    : NULL;
                if (sdoc && yyjson_is_obj(yyjson_doc_get_root(sdoc))) {
                    yyjson_mut_val *sv = yyjson_val_mut_copy(odoc, yyjson_doc_get_root(sdoc));
                    if (sv) yyjson_mut_obj_add_val(odoc, fn, "parameters", sv);
                } else {
                    yyjson_mut_val *defp = yyjson_mut_obj(odoc);
                    yyjson_mut_obj_add_str(odoc, defp, "type", "object");
                    yyjson_mut_obj_add_val(odoc, defp, "properties", yyjson_mut_obj(odoc));
                    yyjson_mut_obj_add_val(odoc, fn, "parameters", defp);
                }
                if (sdoc) yyjson_doc_free(sdoc);
                yyjson_mut_obj_add_val(odoc, wrap, "function", fn);
                yyjson_mut_arr_add_val(oarr, wrap);
            }
        }
    }

    char *out = yyjson_mut_write(odoc, 0, NULL);
    yyjson_mut_doc_free(odoc);
    return out;
}

#ifdef _WIN32

static NtMcpServerState *upsert_server_state(NtMcpRegistry *reg, const char *name) {
    for (size_t i = 0; i < reg->server_count; ++i) {
        if (nt_stricmp(reg->servers[i].name, name) == 0) {
            return &reg->servers[i];
        }
    }
    NtMcpServerState *ns = (NtMcpServerState *)realloc(
        reg->servers, (reg->server_count + 1) * sizeof(NtMcpServerState));
    if (!ns) return NULL;
    reg->servers = ns;
    NtMcpServerState *st = &reg->servers[reg->server_count++];
    memset(st, 0, sizeof(*st));
    snprintf(st->name, sizeof(st->name), "%s", name);
    return st;
}

static const NtMcpServerConfig *find_mcp_cfg(const NtConfig *cfg, const char *name) {
    if (!cfg || !name) return NULL;
    for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
        if (nt_stricmp(cfg->mcp_servers[i].name, name) == 0) {
            return &cfg->mcp_servers[i];
        }
    }
    return NULL;
}

static size_t build_mcp_headers(const NtMcpServerConfig *srv, const char *session_id,
                                NtHttpHeader *hdrs, size_t max_hdrs,
                                char *auth_buf, size_t auth_sz) {
    size_t n = 0;
    if (n < max_hdrs) { hdrs[n].name = "Content-Type"; hdrs[n].value = "application/json"; ++n; }
    if (n < max_hdrs) { hdrs[n].name = "Accept"; hdrs[n].value = "application/json, text/event-stream"; ++n; }
    if (session_id && session_id[0] && !nt_sec_has_ctl(session_id, 0) && n < max_hdrs) {
        hdrs[n].name = "Mcp-Session-Id";
        hdrs[n].value = session_id;
        ++n;
    }
    if (srv->auth_header[0] && srv->api_key[0] &&
        nt_sec_valid_header_name(srv->auth_header) &&
        !nt_sec_has_ctl(srv->auth_prefix, 0) &&
        !nt_sec_has_ctl(srv->api_key, 0) &&
        n < max_hdrs) {
        if (strncmp(srv->url, "http://", 7) == 0 &&
            strncmp(srv->url + 7, "127.0.0.1", 9) != 0 &&
            strncmp(srv->url + 7, "localhost", 9) != 0 &&
            strncmp(srv->url + 7, "[::1]", 5) != 0) {
            fprintf(stderr, "[warn] Sending MCP API key over plaintext http:// to non-loopback host!\n");
        }
        snprintf(auth_buf, auth_sz, "%s%s", srv->auth_prefix, srv->api_key);
        hdrs[n].name = srv->auth_header;
        hdrs[n].value = auth_buf;
        ++n;
    }
    return n;
}

static uint32_t mcp_effective_timeout(const NtConfig *cfg) {
    uint32_t t = (cfg && cfg->mcp_timeout_ms >= 1000u) ? cfg->mcp_timeout_ms : 60000u;
    if (t > 600000u) t = 600000u;
    return t;
}

static int streamable_rpc(NtMcpRegistry *reg, const NtMcpServerConfig *srv,
                          NtMcpServerState *st, const NtConfig *cfg,
                          const char *method, const char *params_json,
                          char **result_json_out, int *http_status_out,
                          char *errbuf, size_t errlen) {
    int id = reg->next_rpc_id++;
    if (reg->next_rpc_id <= 0) reg->next_rpc_id = 1;
    char *body = nt_mcp_build_rpc_request(id, method, params_json);
    if (!body) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "OOM building MCP request");
        return -1;
    }

    char auth_buf[320] = {0};
    NtHttpHeader hdrs[6];
    size_t nh = build_mcp_headers(srv, st->session_id, hdrs, 6, auth_buf, sizeof(auth_buf));

    NtHttpResponse resp;
    uint32_t timeout = mcp_effective_timeout(cfg);
    int rc = nt_http_request("POST", srv->url, hdrs, nh, body, strlen(body),
                             timeout, cfg->verify_tls, &resp, errbuf, errlen);
    free(body);
    if (rc != 0) {
        nt_http_response_free(&resp);
        return -1;
    }
    if (http_status_out) *http_status_out = resp.status_code;

    if (resp.headers.data) {
        char sid[128] = {0};
        if (nt_mcp_parse_header_value(resp.headers.data, "Mcp-Session-Id", sid, sizeof(sid)) == 0 && sid[0]) {
            snprintf(st->session_id, sizeof(st->session_id), "%s", sid);
        }
    }

    if (resp.status_code < 200 || resp.status_code >= 300) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "HTTP %d from MCP server", resp.status_code);
        }
        nt_http_response_free(&resp);
        return -1;
    }

    rc = nt_mcp_extract_jsonrpc_result(resp.body.data ? resp.body.data : "", resp.body.len,
                                       resp.content_type, id, result_json_out, errbuf, errlen);
    nt_http_response_free(&resp);
    return rc;
}

static void streamable_notify(const NtMcpServerConfig *srv, const NtMcpServerState *st,
                              const NtConfig *cfg, const char *method) {
    char *body = nt_mcp_build_rpc_notification(method, NULL);
    if (!body) return;
    char auth_buf[320] = {0};
    NtHttpHeader hdrs[6];
    size_t nh = build_mcp_headers(srv, st->session_id, hdrs, 6, auth_buf, sizeof(auth_buf));
    NtHttpResponse resp;
    char err[128] = {0};
    nt_http_request("POST", srv->url, hdrs, nh, body, strlen(body),
                    10000u, cfg->verify_tls, &resp, err, sizeof(err));
    nt_http_response_free(&resp);
    free(body);
}

static int refresh_streamable(NtMcpRegistry *reg, const NtMcpServerConfig *srv,
                              NtMcpServerState *st, const NtConfig *cfg,
                              int *http_status_out, char *errbuf, size_t errlen) {
    st->session_id[0] = '\0';
    const char *init_params =
        "{\"protocolVersion\":\"2025-03-26\",\"capabilities\":{},"
        "\"clientInfo\":{\"name\":\"NTcode\",\"version\":\"1.10.0\"}}";

    char *init_res = NULL;
    if (streamable_rpc(reg, srv, st, cfg, "initialize", init_params,
                       &init_res, http_status_out, errbuf, errlen) != 0) {
        free(init_res);
        return -1;
    }
    free(init_res);

    streamable_notify(srv, st, cfg, "notifications/initialized");

    char *list_res = NULL;
    if (streamable_rpc(reg, srv, st, cfg, "tools/list", "{}",
                       &list_res, http_status_out, errbuf, errlen) != 0) {
        free(list_res);
        return -1;
    }

    NtMcpTool *tools = NULL;
    size_t tcount = 0;
    nt_mcp_parse_tools_list(srv->name, list_res, &tools, &tcount);
    free(list_res);

    free_tools_array(st->tools, st->tool_count);
    st->tools = tools;
    st->tool_count = tcount;
    snprintf(st->active_transport, sizeof(st->active_transport), "streamable");
    snprintf(st->resolved_endpoint, sizeof(st->resolved_endpoint), "%s", srv->url);
    st->connected = 1;
    st->last_error[0] = '\0';
    return 0;
}

typedef struct LegacySseCtx {
    NtHttpParser *parser;
    char endpoint[384];
    int got_endpoint;
    int target_id;
    int got_result;
    int had_err;
    char *result_json;
    char *errbuf;
    size_t errlen;
} LegacySseCtx;

static int legacy_sse_cb(const char *data, size_t len, void *ctx) {
    LegacySseCtx *lc = (LegacySseCtx *)ctx;
    if (strcmp(lc->parser->sse_event_type, "endpoint") == 0) {
        size_t cl = (len < sizeof(lc->endpoint) - 1) ? len : (sizeof(lc->endpoint) - 1);
        memcpy(lc->endpoint, data, cl);
        lc->endpoint[cl] = '\0';
        while (cl > 0 && (lc->endpoint[cl - 1] == '\r' || lc->endpoint[cl - 1] == '\n' || lc->endpoint[cl - 1] == ' ')) {
            lc->endpoint[--cl] = '\0';
        }
        lc->got_endpoint = 1;
        return 0;
    }
    if (lc->target_id > 0 && !lc->got_result) {
        int matched = 0;
        int rc = inspect_jsonrpc_obj(data, len, lc->target_id, &matched,
                                     &lc->result_json, lc->errbuf, lc->errlen);
        if (matched) {
            lc->got_result = 1;
            lc->had_err = (rc != 0) ? 1 : 0;
        }
    }
    return 0;
}

static NtConn *open_legacy_sse(const NtMcpServerConfig *srv, const NtConfig *cfg,
                               LegacySseCtx *lc, NtHttpParser *parser,
                               char *endpoint_out, size_t endpoint_len,
                               char *errbuf, size_t errlen) {
    NtUrl u;
    if (nt_url_parse(srv->url, &u) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid MCP SSE URL");
        return NULL;
    }
    uint32_t timeout = mcp_effective_timeout(cfg);
    NtConn *conn = nt_conn_open(&u, timeout, cfg->verify_tls, errbuf, errlen);
    if (!conn) return NULL;

    NtStrBuf req;
    nt_sb_init(&req);
    int is_def = (!u.is_tls && u.port == 80) || (u.is_tls && u.port == 443);
    if (is_def) nt_sb_appendf(&req, "GET %s HTTP/1.1\r\nHost: %s\r\n", u.path, u.host);
    else nt_sb_appendf(&req, "GET %s HTTP/1.1\r\nHost: %s:%u\r\n", u.path, u.host, (unsigned)u.port);
    nt_sb_append_str(&req, "Accept: text/event-stream\r\nUser-Agent: NTcode/1.10.0\r\nCache-Control: no-cache\r\n");
    if (srv->auth_header[0] && srv->api_key[0]) {
        nt_sb_appendf(&req, "%s: %s%s\r\n", srv->auth_header, srv->auth_prefix, srv->api_key);
    }
    nt_sb_append_str(&req, "\r\n");
    int wrc = nt_conn_write(conn, req.data, req.len);
    nt_sb_free(&req);
    if (wrc < 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed sending SSE GET");
        nt_conn_close(conn);
        return NULL;
    }

    memset(lc, 0, sizeof(*lc));
    lc->parser = parser;
    lc->errbuf = errbuf;
    lc->errlen = errlen;
    nt_http_parser_init(parser, 1, legacy_sse_cb, lc);

    DWORD deadline = GetTickCount() + timeout;
    char buf[2048];
    while (!lc->got_endpoint && (int32_t)(deadline - GetTickCount()) > 0) {
        int n = nt_conn_read(conn, buf, sizeof(buf));
        if (n > 0) {
            nt_http_parser_feed(parser, buf, (size_t)n);
        } else {
            break;
        }
    }
    if (!lc->got_endpoint || !lc->endpoint[0]) {
        if (errbuf && errlen && !errbuf[0]) snprintf(errbuf, errlen, "SSE server did not send endpoint event");
        nt_http_parser_free(parser);
        nt_conn_close(conn);
        return NULL;
    }
    if (nt_mcp_resolve_relative_url(srv->url, lc->endpoint, endpoint_out, endpoint_len) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid SSE endpoint URL");
        nt_http_parser_free(parser);
        nt_conn_close(conn);
        return NULL;
    }
    return conn;
}

static int legacy_sse_rpc(NtMcpRegistry *reg, const NtMcpServerConfig *srv,
                          const NtConfig *cfg, const char *endpoint_url,
                          NtConn *conn, NtHttpParser *parser, LegacySseCtx *lc,
                          const char *method, const char *params_json,
                          char **result_json_out, char *errbuf, size_t errlen) {
    int id = reg->next_rpc_id++;
    if (reg->next_rpc_id <= 0) reg->next_rpc_id = 1;
    char *body = nt_mcp_build_rpc_request(id, method, params_json);
    if (!body) return -1;

    lc->target_id = id;
    lc->got_result = 0;
    lc->had_err = 0;
    free(lc->result_json);
    lc->result_json = NULL;

    char auth_buf[320] = {0};
    NtHttpHeader hdrs[5];
    size_t nh = build_mcp_headers(srv, NULL, hdrs, 5, auth_buf, sizeof(auth_buf));
    NtHttpResponse resp;
    char perr[160] = {0};
    uint32_t timeout = mcp_effective_timeout(cfg);
    int prc = nt_http_request("POST", endpoint_url, hdrs, nh, body, strlen(body),
                              timeout, cfg->verify_tls, &resp, perr, sizeof(perr));
    free(body);
    if (prc != 0 || resp.status_code < 200 || resp.status_code >= 300) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "%s", perr[0] ? perr : "HTTP POST to SSE endpoint failed");
        }
        nt_http_response_free(&resp);
        return -1;
    }
    /* Some servers answer inline in POST body instead of over SSE. */
    if (resp.body.len > 0) {
        char *inline_res = NULL;
        if (nt_mcp_extract_jsonrpc_result(resp.body.data, resp.body.len, resp.content_type,
                                          id, &inline_res, NULL, 0) == 0 && inline_res) {
            nt_http_response_free(&resp);
            if (result_json_out) *result_json_out = inline_res;
            else free(inline_res);
            return 0;
        }
        free(inline_res);
    }
    nt_http_response_free(&resp);

    DWORD deadline = GetTickCount() + timeout;
    char buf[2048];
    while (!lc->got_result && (int32_t)(deadline - GetTickCount()) > 0) {
        int n = nt_conn_read(conn, buf, sizeof(buf));
        if (n > 0) {
            nt_http_parser_feed(parser, buf, (size_t)n);
        } else {
            break;
        }
    }
    if (!lc->got_result) {
        if (errbuf && errlen && !errbuf[0]) {
            unsigned secs = (timeout >= 500u) ? (unsigned)((timeout + 500u) / 1000u) : 1u;
            snprintf(errbuf, errlen, "MCP request timed out after %u s", secs);
        }
        return -1;
    }
    if (lc->had_err) {
        free(lc->result_json);
        lc->result_json = NULL;
        return -1;
    }
    if (result_json_out) *result_json_out = lc->result_json;
    else free(lc->result_json);
    lc->result_json = NULL;
    return 0;
}

static int refresh_legacy_sse(NtMcpRegistry *reg, const NtMcpServerConfig *srv,
                              NtMcpServerState *st, const NtConfig *cfg,
                              char *errbuf, size_t errlen) {
    LegacySseCtx lc;
    NtHttpParser parser;
    char ep[384] = {0};
    NtConn *conn = open_legacy_sse(srv, cfg, &lc, &parser, ep, sizeof(ep), errbuf, errlen);
    if (!conn) return -1;

    const char *init_params =
        "{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{},"
        "\"clientInfo\":{\"name\":\"NTcode\",\"version\":\"1.10.0\"}}";
    char *res = NULL;
    int rc = legacy_sse_rpc(reg, srv, cfg, ep, conn, &parser, &lc,
                            "initialize", init_params, &res, errbuf, errlen);
    free(res);
    if (rc == 0) {
        char *nb = nt_mcp_build_rpc_notification("notifications/initialized", NULL);
        if (nb) {
            char auth_buf[320] = {0};
            NtHttpHeader hdrs[5];
            size_t nh = build_mcp_headers(srv, NULL, hdrs, 5, auth_buf, sizeof(auth_buf));
            NtHttpResponse nr;
            nt_http_request("POST", ep, hdrs, nh, nb, strlen(nb),
                            8000u, cfg->verify_tls, &nr, NULL, 0);
            nt_http_response_free(&nr);
            free(nb);
        }
        char *list_res = NULL;
        rc = legacy_sse_rpc(reg, srv, cfg, ep, conn, &parser, &lc,
                            "tools/list", "{}", &list_res, errbuf, errlen);
        if (rc == 0 && list_res) {
            NtMcpTool *tools = NULL;
            size_t tcount = 0;
            nt_mcp_parse_tools_list(srv->name, list_res, &tools, &tcount);
            free_tools_array(st->tools, st->tool_count);
            st->tools = tools;
            st->tool_count = tcount;
            snprintf(st->active_transport, sizeof(st->active_transport), "sse");
            snprintf(st->resolved_endpoint, sizeof(st->resolved_endpoint), "%s", ep);
            st->connected = 1;
            st->last_error[0] = '\0';
        }
        free(list_res);
    }

    free(lc.result_json);
    nt_http_parser_free(&parser);
    nt_conn_close(conn);
    return rc;
}

int nt_mcp_registry_refresh_server(NtMcpRegistry *reg, const NtConfig *cfg,
                                   const char *server_name,
                                   char *errbuf, size_t errlen) {
    if (!reg || !cfg || !server_name) return -1;
    const NtMcpServerConfig *srv = find_mcp_cfg(cfg, server_name);
    if (!srv) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "MCP server not found: %s", server_name);
        return -1;
    }
    NtMcpServerState *st = upsert_server_state(reg, srv->name);
    if (!st) return -1;

    char err[256] = {0};
    int rc = -1;
    if (nt_stricmp(srv->transport, "sse") == 0) {
        rc = refresh_legacy_sse(reg, srv, st, cfg, err, sizeof(err));
    } else {
        int http_status = 0;
        rc = refresh_streamable(reg, srv, st, cfg, &http_status, err, sizeof(err));
        if (rc != 0 && nt_stricmp(srv->transport, "auto") == 0 &&
            (http_status == 404 || http_status == 405)) {
            err[0] = '\0';
            rc = refresh_legacy_sse(reg, srv, st, cfg, err, sizeof(err));
        }
    }

    if (rc != 0) {
        st->connected = -1;
        snprintf(st->last_error, sizeof(st->last_error), "%s", err[0] ? err : "connection failed");
        if (errbuf && errlen) snprintf(errbuf, errlen, "%s", st->last_error);
    }
    return rc;
}

int nt_mcp_registry_refresh_all(NtMcpRegistry *reg, const NtConfig *cfg, NtStrBuf *summary_out) {
    if (!reg || !cfg) return -1;
    if (cfg->mcp_server_count == 0) {
        if (summary_out) nt_sb_append_str(summary_out, "No remote MCP servers configured.");
        return 0;
    }
    int fails = 0;
    for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
        const NtMcpServerConfig *srv = &cfg->mcp_servers[i];
        if (nt_config_is_mcp_disabled(cfg, srv->name)) {
            if (summary_out) nt_sb_appendf(summary_out, "  [skip] %s (disabled in workspace)\n", srv->name);
            continue;
        }
        char err[256] = {0};
        if (nt_mcp_registry_refresh_server(reg, cfg, srv->name, err, sizeof(err)) == 0) {
            const NtMcpServerState *st = nt_mcp_registry_find(reg, srv->name);
            if (summary_out) {
                nt_sb_appendf(summary_out, "  [OK]   %s (%s, %lu tools)\n",
                              srv->name,
                              st ? st->active_transport : "?",
                              (unsigned long)(st ? st->tool_count : 0));
            }
        } else {
            ++fails;
            if (summary_out) {
                nt_sb_appendf(summary_out, "  [FAIL] %s: %s\n", srv->name, err[0] ? err : "error");
            }
        }
    }
    return fails ? -1 : 0;
}

char *nt_mcp_registry_call_tool(NtMcpRegistry *reg, const NtConfig *cfg,
                                const char *full_tool_name,
                                const char *args_json) {
    if (!reg || !cfg || !full_tool_name) {
        return nt_strdup("{\"ok\":false,\"error\":\"invalid MCP call\"}");
    }

    const NtMcpServerState *owner = NULL;
    const NtMcpTool *tool = NULL;
    for (size_t i = 0; i < reg->server_count && !tool; ++i) {
        const NtMcpServerState *st = &reg->servers[i];
        if (st->connected != 1 || nt_config_is_mcp_disabled(cfg, st->name)) continue;
        for (size_t j = 0; j < st->tool_count; ++j) {
            if (strcmp(st->tools[j].full_name, full_tool_name) == 0) {
                owner = st;
                tool = &st->tools[j];
                break;
            }
        }
    }
    if (!owner || !tool) {
        return nt_strdup("{\"ok\":false,\"error\":\"MCP tool not connected or disabled\"}");
    }

    const NtMcpServerConfig *srv = find_mcp_cfg(cfg, owner->name);
    if (!srv) return nt_strdup("{\"ok\":false,\"error\":\"MCP server config missing\"}");

    yyjson_mut_doc *pdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *proot = yyjson_mut_obj(pdoc);
    yyjson_mut_doc_set_root(pdoc, proot);
    yyjson_mut_obj_add_str(pdoc, proot, "name", tool->orig_name);
    yyjson_doc *adoc = (args_json && args_json[0]) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
    if (adoc && yyjson_is_obj(yyjson_doc_get_root(adoc))) {
        yyjson_mut_val *av = yyjson_val_mut_copy(pdoc, yyjson_doc_get_root(adoc));
        if (av) yyjson_mut_obj_add_val(pdoc, proot, "arguments", av);
    } else {
        yyjson_mut_obj_add_val(pdoc, proot, "arguments", yyjson_mut_obj(pdoc));
    }
    char *params = yyjson_mut_write(pdoc, 0, NULL);
    if (adoc) yyjson_doc_free(adoc);
    yyjson_mut_doc_free(pdoc);

    char *res_json = NULL;
    char err[256] = {0};
    int rc = -1;

    NtMcpServerState *mut_st = upsert_server_state(reg, owner->name);
    if (mut_st && strcmp(mut_st->active_transport, "sse") == 0) {
        LegacySseCtx lc;
        NtHttpParser parser;
        char ep[384] = {0};
        NtConn *conn = open_legacy_sse(srv, cfg, &lc, &parser, ep, sizeof(ep), err, sizeof(err));
        if (conn) {
            rc = legacy_sse_rpc(reg, srv, cfg, ep, conn, &parser, &lc,
                                "tools/call", params, &res_json, err, sizeof(err));
            free(lc.result_json);
            nt_http_parser_free(&parser);
            nt_conn_close(conn);
        }
    } else if (mut_st) {
        int hs = 0;
        rc = streamable_rpc(reg, srv, mut_st, cfg, "tools/call", params,
                            &res_json, &hs, err, sizeof(err));
    }
    free(params);

    if (rc != 0) {
        free(res_json);
        yyjson_mut_doc *ed = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *er = yyjson_mut_obj(ed);
        yyjson_mut_doc_set_root(ed, er);
        yyjson_mut_obj_add_bool(ed, er, "ok", false);
        yyjson_mut_obj_add_str(ed, er, "error", err[0] ? err : "MCP call failed");
        char *out = yyjson_mut_write(ed, 0, NULL);
        yyjson_mut_doc_free(ed);
        return out;
    }

    char *formatted = nt_mcp_format_call_result(res_json);
    free(res_json);
    return formatted;
}

#endif /* _WIN32 */
