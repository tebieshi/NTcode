#include "net/llm_client.h"
#include "core/sec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

#ifdef _WIN32
#include "net/http_sse.h"
#endif

static void copy_cstr(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= dst_sz) n = dst_sz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void nt_message_init(NtMessage *m, const char *role, int user_turn_idx) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    copy_cstr(m->role, sizeof(m->role), role ? role : "user");
    nt_sb_init(&m->content);
    nt_sb_init(&m->reasoning_content);
    nt_sb_init(&m->image_data_url);
    m->user_turn_idx = user_turn_idx;
}

void nt_message_free(NtMessage *m) {
    if (!m) return;
    nt_sb_free(&m->content);
    nt_sb_free(&m->reasoning_content);
    nt_sb_free(&m->image_data_url);
    for (size_t i = 0; i < m->tool_call_count; ++i) {
        nt_sb_free(&m->tool_calls[i].arguments);
    }
    free(m->tool_calls);
    m->tool_calls = NULL;
    m->tool_call_count = 0;
    m->tool_call_cap = 0;
}

static NtToolCall *ensure_tool_call_slot(NtMessage *m, size_t index) {
    if (index >= 128) return NULL;
    if (index >= m->tool_call_cap) {
        size_t new_cap = m->tool_call_cap ? m->tool_call_cap : 4;
        while (new_cap <= index) new_cap *= 2;
        NtToolCall *p = (NtToolCall *)realloc(m->tool_calls, new_cap * sizeof(NtToolCall));
        if (!p) return NULL;
        memset(p + m->tool_call_cap, 0, (new_cap - m->tool_call_cap) * sizeof(NtToolCall));
        m->tool_calls = p;
        m->tool_call_cap = new_cap;
    }
    if (index >= m->tool_call_count) {
        for (size_t i = m->tool_call_count; i <= index; ++i) {
            nt_sb_init(&m->tool_calls[i].arguments);
        }
        m->tool_call_count = index + 1;
    }
    return &m->tool_calls[index];
}

NtToolCall *nt_message_add_tool_call(NtMessage *m, const char *id, const char *name, const char *args) {
    if (!m) return NULL;
    size_t idx = m->tool_call_count;
    NtToolCall *tc = ensure_tool_call_slot(m, idx);
    if (!tc) return NULL;
    if (id) copy_cstr(tc->id, sizeof(tc->id), id);
    if (name) copy_cstr(tc->name, sizeof(tc->name), name);
    if (args) nt_sb_append_str(&tc->arguments, args);
    return tc;
}

void nt_history_init(NtChatHistory *h) {
    if (!h) return;
    h->items = NULL;
    h->count = 0;
    h->cap = 0;
}

void nt_history_free(NtChatHistory *h) {
    if (!h) return;
    for (size_t i = 0; i < h->count; ++i) {
        nt_message_free(&h->items[i]);
    }
    free(h->items);
    h->items = NULL;
    h->count = 0;
    h->cap = 0;
}

void nt_history_clear(NtChatHistory *h) {
    if (!h) return;
    for (size_t i = 0; i < h->count; ++i) {
        nt_message_free(&h->items[i]);
    }
    h->count = 0;
}

NtMessage *nt_history_push(NtChatHistory *h, const char *role, int user_turn_idx) {
    if (!h) return NULL;
    if (h->count >= h->cap) {
        size_t new_cap = h->cap ? h->cap * 2 : 16;
        NtMessage *p = (NtMessage *)realloc(h->items, new_cap * sizeof(NtMessage));
        if (!p) return NULL;
        h->items = p;
        h->cap = new_cap;
    }
    NtMessage *m = &h->items[h->count++];
    nt_message_init(m, role, user_turn_idx);
    return m;
}

int nt_llm_build_endpoint_url(const char *base_url, char *out, size_t out_len) {
    if (!base_url || !out || out_len == 0) return -1;
    size_t n = strlen(base_url);
    while (n > 0 && base_url[n - 1] == '/') --n;
    if (n == 0) return -1;

    if (n >= 17 && strncmp(base_url + n - 17, "/chat/completions", 17) == 0) {
        snprintf(out, out_len, "%.*s", (int)n, base_url);
    } else {
        snprintf(out, out_len, "%.*s/chat/completions", (int)n, base_url);
    }
    return 0;
}

char *nt_llm_build_request_json(const NtConfig *cfg,
                                const char *session_id,
                                const NtChatHistory *hist,
                                int current_user_turn,
                                const char *tools_json) {
    if (!cfg || !hist) return NULL;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return NULL;

    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);

    yyjson_mut_obj_add_str(doc, root, "model", cfg->model);
    yyjson_mut_obj_add_bool(doc, root, "stream", true);

    /* Messages array */
    yyjson_mut_val *msgs = yyjson_mut_arr(doc);
    yyjson_mut_obj_add_val(doc, root, "messages", msgs);

    for (size_t i = 0; i < hist->count; ++i) {
        const NtMessage *m = &hist->items[i];
        yyjson_mut_val *jm = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_str(doc, jm, "role", m->role);

        const char *content_s = m->content.data ? m->content.data : "";
        if (strcmp(m->role, "assistant") == 0) {
            if (m->tool_call_count > 0 && m->content.len == 0) {
                yyjson_mut_obj_add_str(doc, jm, "content", "");
            } else {
                yyjson_mut_obj_add_strncpy(doc, jm, "content", content_s, m->content.len);
            }

            int include_reasoning = 0;
            if (m->reasoning_content.len > 0) {
                if (cfg->reasoning_history == NT_REASON_ALWAYS) {
                    include_reasoning = 1;
                } else if (cfg->reasoning_history == NT_REASON_INTERLEAVED &&
                           m->user_turn_idx == current_user_turn) {
                    include_reasoning = 1;
                }
            }
            if (include_reasoning) {
                yyjson_mut_obj_add_strncpy(doc, jm, "reasoning_content",
                                           m->reasoning_content.data, m->reasoning_content.len);
            }

            if (m->tool_call_count > 0) {
                yyjson_mut_val *tarr = yyjson_mut_arr(doc);
                for (size_t t = 0; t < m->tool_call_count; ++t) {
                    const NtToolCall *tc = &m->tool_calls[t];
                    yyjson_mut_val *jtc = yyjson_mut_obj(doc);
                    yyjson_mut_obj_add_str(doc, jtc, "id", tc->id);
                    yyjson_mut_obj_add_str(doc, jtc, "type", "function");
                    yyjson_mut_val *jfn = yyjson_mut_obj(doc);
                    yyjson_mut_obj_add_str(doc, jfn, "name", tc->name);
                    yyjson_mut_obj_add_str(doc, jfn, "arguments",
                                           tc->arguments.data ? tc->arguments.data : "{}");
                    yyjson_mut_obj_add_val(doc, jtc, "function", jfn);
                    yyjson_mut_arr_append(tarr, jtc);
                }
                yyjson_mut_obj_add_val(doc, jm, "tool_calls", tarr);
            }
        } else if (strcmp(m->role, "tool") == 0) {
            yyjson_mut_obj_add_str(doc, jm, "tool_call_id", m->tool_call_id);
            yyjson_mut_obj_add_strncpy(doc, jm, "content", content_s, m->content.len);
        } else if (strcmp(m->role, "user") == 0 && m->image_data_url.len > 0 &&
                   m->user_turn_idx == current_user_turn) {
            yyjson_mut_val *parts = yyjson_mut_arr(doc);
            yyjson_mut_val *tp = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_str(doc, tp, "type", "text");
            yyjson_mut_obj_add_strncpy(doc, tp, "text", content_s, m->content.len);
            yyjson_mut_arr_append(parts, tp);

            yyjson_mut_val *ip = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_str(doc, ip, "type", "image_url");
            yyjson_mut_val *iu = yyjson_mut_obj(doc);
            yyjson_mut_obj_add_strncpy(doc, iu, "url", m->image_data_url.data, m->image_data_url.len);
            yyjson_mut_obj_add_val(doc, ip, "image_url", iu);
            yyjson_mut_arr_append(parts, ip);

            yyjson_mut_obj_add_val(doc, jm, "content", parts);
        } else {
            yyjson_mut_obj_add_strncpy(doc, jm, "content", content_s, m->content.len);
        }

        yyjson_mut_arr_append(msgs, jm);
    }

    /* Tools & parallel_tool_calls */
    yyjson_doc *tools_doc = NULL;
    if (tools_json && *tools_json) {
        tools_doc = yyjson_read(tools_json, strlen(tools_json), 0);
        if (tools_doc && yyjson_is_arr(yyjson_doc_get_root(tools_doc))) {
            yyjson_mut_val *tval = yyjson_val_mut_copy(doc, yyjson_doc_get_root(tools_doc));
            yyjson_mut_obj_add_val(doc, root, "tools", tval);
            yyjson_mut_obj_add_bool(doc, root, "parallel_tool_calls", cfg->parallel_tool_calls != 0);
        }
    }

    /* reasoning_effort */
    if (cfg->reasoning_effort[0]) {
        yyjson_mut_obj_add_str(doc, root, "reasoning_effort", cfg->reasoning_effort);
    }

    /* prompt_cache_key */
    if (cfg->prompt_cache_key[0] && nt_stricmp(cfg->prompt_cache_key, "none") != 0) {
        if (nt_stricmp(cfg->prompt_cache_key, "auto") == 0) {
            if (session_id && *session_id) {
                char keybuf[160];
                snprintf(keybuf, sizeof(keybuf), "ntcode-%s", session_id);
                yyjson_mut_obj_add_strcpy(doc, root, "prompt_cache_key", keybuf);
            }
        } else {
            yyjson_mut_obj_add_str(doc, root, "prompt_cache_key", cfg->prompt_cache_key);
        }
    }

    /* stream_options.include_usage */
    if (cfg->include_usage) {
        yyjson_mut_val *so = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_bool(doc, so, "include_usage", true);
        yyjson_mut_obj_add_val(doc, root, "stream_options", so);
    }

    /* Optional sampling params */
    if (cfg->has_max_tokens && cfg->max_tokens > 0) {
        yyjson_mut_obj_add_int(doc, root, "max_tokens", cfg->max_tokens);
    }
    if (cfg->has_temperature) {
        yyjson_mut_obj_add_real(doc, root, "temperature", cfg->temperature);
    }

    /* Extra top-level pass-through fields */
    yyjson_doc *extra_doc = NULL;
    if (cfg->extra_body_json && *cfg->extra_body_json) {
        extra_doc = yyjson_read(cfg->extra_body_json, strlen(cfg->extra_body_json), 0);
        if (extra_doc && yyjson_is_obj(yyjson_doc_get_root(extra_doc))) {
            yyjson_obj_iter iter;
            yyjson_obj_iter_init(yyjson_doc_get_root(extra_doc), &iter);
            yyjson_val *k, *v;
            while ((k = yyjson_obj_iter_next(&iter)) != NULL) {
                const char *ks = yyjson_get_str(k);
                /* Security: never let extra_body override core request structure. */
                if (ks && (strcmp(ks, "model") == 0 || strcmp(ks, "messages") == 0 ||
                           strcmp(ks, "tools") == 0 || strcmp(ks, "tool_choice") == 0 ||
                           strcmp(ks, "stream") == 0 || strcmp(ks, "stream_options") == 0)) {
                    continue;
                }
                v = yyjson_obj_iter_get_val(k);
                yyjson_mut_val *kc = yyjson_val_mut_copy(doc, k);
                yyjson_mut_val *vc = yyjson_val_mut_copy(doc, v);
                yyjson_mut_obj_put(root, kc, vc);
            }
        }
    }

    char *json = yyjson_mut_write(doc, 0, NULL);
    if (tools_doc) yyjson_doc_free(tools_doc);
    if (extra_doc) yyjson_doc_free(extra_doc);
    yyjson_mut_doc_free(doc);
    return json;
}

void nt_llm_stream_init(NtLlmStreamAcc *acc, int user_turn_idx, const NtStreamCallbacks *cbs) {
    if (!acc) return;
    memset(acc, 0, sizeof(*acc));
    nt_message_init(&acc->assistant, "assistant", user_turn_idx);
    if (cbs) acc->cbs = *cbs;
}

void nt_llm_stream_free(NtLlmStreamAcc *acc) {
    if (!acc) return;
    nt_message_free(&acc->assistant);
    free(acc->tool_started);
    acc->tool_started = NULL;
    acc->tool_started_cap = 0;
}

static void mark_tool_started(NtLlmStreamAcc *acc, size_t idx, const char *id, const char *name) {
    if (idx >= acc->tool_started_cap) {
        size_t nc = acc->tool_started_cap ? acc->tool_started_cap : 4;
        while (nc <= idx) nc *= 2;
        int *p = (int *)realloc(acc->tool_started, nc * sizeof(int));
        if (!p) return;
        memset(p + acc->tool_started_cap, 0, (nc - acc->tool_started_cap) * sizeof(int));
        acc->tool_started = p;
        acc->tool_started_cap = nc;
    }
    if (!acc->tool_started[idx] && name && *name) {
        acc->tool_started[idx] = 1;
        if (acc->cbs.on_tool_start) {
            acc->cbs.on_tool_start(idx, id ? id : "", name, acc->cbs.ctx);
        }
    }
}

int nt_llm_stream_feed_sse(NtLlmStreamAcc *acc, const char *data, size_t len) {
    if (!acc) return 0;
    if (acc->cbs.should_cancel && acc->cbs.should_cancel(acc->cbs.ctx)) {
        return -1;
    }
    if (!data || len == 0) return 0;

    yyjson_doc *doc = yyjson_read(data, len, 0);
    if (!doc) {
        /* Some providers send keep-alive empty objects or non-JSON noise; skip gracefully. */
        return 0;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return 0;
    }

    /* Stream-level error object */
    yyjson_val *err = yyjson_obj_get(root, "error");
    if (err) {
        acc->has_error = 1;
        yyjson_val *emsg = yyjson_is_obj(err) ? yyjson_obj_get(err, "message") : err;
        if (yyjson_is_str(emsg)) {
            copy_cstr(acc->error_msg, sizeof(acc->error_msg), yyjson_get_str(emsg));
        } else {
            copy_cstr(acc->error_msg, sizeof(acc->error_msg), "API returned error event");
        }
        yyjson_doc_free(doc);
        return -1;
    }

    /* Usage object */
    yyjson_val *usage = yyjson_obj_get(root, "usage");
    if (usage && yyjson_is_obj(usage)) {
        acc->usage.has_usage = 1;
        yyjson_val *u;
        if ((u = yyjson_obj_get(usage, "prompt_tokens")) && yyjson_is_num(u))
            acc->usage.prompt_tokens = (uint32_t)yyjson_get_uint(u);
        if ((u = yyjson_obj_get(usage, "completion_tokens")) && yyjson_is_num(u))
            acc->usage.completion_tokens = (uint32_t)yyjson_get_uint(u);
        if ((u = yyjson_obj_get(usage, "total_tokens")) && yyjson_is_num(u))
            acc->usage.total_tokens = (uint32_t)yyjson_get_uint(u);

        yyjson_val *pdet = yyjson_obj_get(usage, "prompt_tokens_details");
        if (pdet && yyjson_is_obj(pdet)) {
            if ((u = yyjson_obj_get(pdet, "cached_tokens")) && yyjson_is_num(u))
                acc->usage.cached_tokens = (uint32_t)yyjson_get_uint(u);
        }
        if ((u = yyjson_obj_get(usage, "prompt_cache_hit_tokens")) && yyjson_is_num(u)) {
            acc->usage.cached_tokens = (uint32_t)yyjson_get_uint(u);
        }

        yyjson_val *cdet = yyjson_obj_get(usage, "completion_tokens_details");
        if (cdet && yyjson_is_obj(cdet)) {
            if ((u = yyjson_obj_get(cdet, "reasoning_tokens")) && yyjson_is_num(u))
                acc->usage.reasoning_tokens = (uint32_t)yyjson_get_uint(u);
        }
    }

    yyjson_val *choices = yyjson_obj_get(root, "choices");
    if (!choices || !yyjson_is_arr(choices) || yyjson_arr_size(choices) == 0) {
        yyjson_doc_free(doc);
        return 0;
    }

    yyjson_val *ch0 = yyjson_arr_get_first(choices);
    if (!ch0 || !yyjson_is_obj(ch0)) {
        yyjson_doc_free(doc);
        return 0;
    }

    yyjson_val *fr = yyjson_obj_get(ch0, "finish_reason");
    if (yyjson_is_str(fr)) {
        copy_cstr(acc->finish_reason, sizeof(acc->finish_reason), yyjson_get_str(fr));
    }

    yyjson_val *delta = yyjson_obj_get(ch0, "delta");
    if (delta && yyjson_is_obj(delta)) {
        /* Reasoning tokens: accept reasoning_content (DeepSeek/Qwen/OpenAI) or reasoning (OpenRouter). */
        yyjson_val *rc = yyjson_obj_get(delta, "reasoning_content");
        if (!yyjson_is_str(rc)) rc = yyjson_obj_get(delta, "reasoning");
        if (yyjson_is_str(rc)) {
            const char *s = yyjson_get_str(rc);
            size_t slen = yyjson_get_len(rc);
            if (slen > 0) {
                nt_sb_append(&acc->assistant.reasoning_content, s, slen);
                if (acc->cbs.on_reasoning) {
                    acc->cbs.on_reasoning(s, slen, acc->cbs.ctx);
                }
            }
        }

        /* Content tokens */
        yyjson_val *ct = yyjson_obj_get(delta, "content");
        if (yyjson_is_str(ct)) {
            const char *s = yyjson_get_str(ct);
            size_t slen = yyjson_get_len(ct);
            if (slen > 0) {
                nt_sb_append(&acc->assistant.content, s, slen);
                if (acc->cbs.on_content) {
                    acc->cbs.on_content(s, slen, acc->cbs.ctx);
                }
            }
        }

        /* Parallel tool call deltas keyed by integer index */
        yyjson_val *tcs = yyjson_obj_get(delta, "tool_calls");
        if (tcs && yyjson_is_arr(tcs)) {
            size_t idx_arr, max_arr;
            yyjson_val *item;
            yyjson_arr_foreach(tcs, idx_arr, max_arr, item) {
                if (!yyjson_is_obj(item)) continue;
                size_t tc_idx = idx_arr;
                yyjson_val *jiv = yyjson_obj_get(item, "index");
                if (jiv && yyjson_is_num(jiv)) tc_idx = (size_t)yyjson_get_uint(jiv);

                NtToolCall *tc = ensure_tool_call_slot(&acc->assistant, tc_idx);
                if (!tc) continue;

                yyjson_val *jid = yyjson_obj_get(item, "id");
                if (yyjson_is_str(jid) && yyjson_get_len(jid) > 0) {
                    copy_cstr(tc->id, sizeof(tc->id), yyjson_get_str(jid));
                }

                yyjson_val *jfn = yyjson_obj_get(item, "function");
                if (jfn && yyjson_is_obj(jfn)) {
                    yyjson_val *jn = yyjson_obj_get(jfn, "name");
                    if (yyjson_is_str(jn) && yyjson_get_len(jn) > 0) {
                        /* Some gateways stream name in fragments; usually it's whole. */
                        if (tc->name[0] == '\0') {
                            copy_cstr(tc->name, sizeof(tc->name), yyjson_get_str(jn));
                        } else {
                            size_t cur = strlen(tc->name);
                            size_t add = yyjson_get_len(jn);
                            if (cur + add < sizeof(tc->name)) {
                                memcpy(tc->name + cur, yyjson_get_str(jn), add);
                                tc->name[cur + add] = '\0';
                            }
                        }
                        mark_tool_started(acc, tc_idx, tc->id, tc->name);
                    }
                    yyjson_val *ja = yyjson_obj_get(jfn, "arguments");
                    if (yyjson_is_str(ja) && yyjson_get_len(ja) > 0) {
                        nt_sb_append(&tc->arguments, yyjson_get_str(ja), yyjson_get_len(ja));
                    }
                }
            }
        }
    }

    yyjson_doc_free(doc);
    return 0;
}

#ifdef _WIN32

static int sse_adapter_cb(const char *data, size_t len, void *ctx) {
    NtLlmStreamAcc *acc = (NtLlmStreamAcc *)ctx;
    if (acc && acc->cbs.should_cancel && acc->cbs.should_cancel(acc->cbs.ctx)) {
        return -1;
    }
    return nt_llm_stream_feed_sse(acc, data, len);
}

int nt_llm_chat_stream(const NtConfig *cfg,
                       const char *session_id,
                       const NtChatHistory *hist,
                       int current_user_turn,
                       const char *tools_json,
                       const NtStreamCallbacks *cbs,
                       NtMessage *assistant_out,
                       NtUsage *usage_out,
                       char *finish_reason_out, size_t finish_reason_len,
                       char *errbuf, size_t errlen) {
    char url[512];
    if (nt_llm_build_endpoint_url(cfg->base_url, url, sizeof(url)) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid base_url: %s", cfg->base_url);
        return -1;
    }

    char *req_json = nt_llm_build_request_json(cfg, session_id, hist, current_user_turn, tools_json);
    if (!req_json) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to build request JSON");
        return -1;
    }

    NtHttpHeader headers[4];
    size_t hcount = 0;
    headers[hcount++] = (NtHttpHeader){ "Content-Type", "application/json" };
    headers[hcount++] = (NtHttpHeader){ "Accept", "text/event-stream" };

    char auth_hdr[320];
    auth_hdr[0] = '\0';
    if (cfg->api_key[0]) {
        if (strncmp(url, "http://", 7) == 0 &&
            strncmp(url + 7, "127.0.0.1", 9) != 0 &&
            strncmp(url + 7, "localhost", 9) != 0 &&
            strncmp(url + 7, "[::1]", 5) != 0) {
            fprintf(stderr, "[warn] Sending API key over plaintext http:// to non-loopback host!\n");
        }
        snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", cfg->api_key);
        headers[hcount++] = (NtHttpHeader){ "Authorization", auth_hdr };
    }

    NtLlmStreamAcc acc;
    nt_llm_stream_init(&acc, current_user_turn, cbs);

    int status = 0;
    NtStrBuf err_body;
    nt_sb_init(&err_body);
    char perr[256] = {0};

    int rc = nt_http_post_sse(url, headers, hcount,
                              req_json, strlen(req_json),
                              cfg->timeout_ms, cfg->verify_tls,
                              sse_adapter_cb, &acc,
                              &status, &err_body,
                              perr, sizeof(perr));
    nt_sec_zero(auth_hdr, sizeof(auth_hdr));
    free(req_json);

    if (acc.has_error) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "%s", acc.error_msg);
        nt_sb_free(&err_body);
        nt_llm_stream_free(&acc);
        return -1;
    }
    if (rc != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "%s", perr[0] ? perr : "HTTP SSE error");
        nt_sb_free(&err_body);
        nt_llm_stream_free(&acc);
        return -1;
    }
    if (status < 200 || status >= 300) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "HTTP %d: %.200s",
                     status, err_body.data ? err_body.data : "(no body)");
        }
        nt_sb_free(&err_body);
        nt_llm_stream_free(&acc);
        return -1;
    }
    nt_sb_free(&err_body);

    /* Ensure every tool call has non-empty arguments JSON for downstream parsers. */
    for (size_t i = 0; i < acc.assistant.tool_call_count; ++i) {
        if (acc.assistant.tool_calls[i].arguments.len == 0) {
            nt_sb_append_str(&acc.assistant.tool_calls[i].arguments, "{}");
        }
        if (acc.assistant.tool_calls[i].id[0] == '\0') {
            snprintf(acc.assistant.tool_calls[i].id, sizeof(acc.assistant.tool_calls[i].id),
                     "call_%lu", (unsigned long)i);
        }
    }

    if (assistant_out) {
        *assistant_out = acc.assistant;
        memset(&acc.assistant, 0, sizeof(acc.assistant));
    }
    if (usage_out) *usage_out = acc.usage;
    if (finish_reason_out && finish_reason_len) {
        copy_cstr(finish_reason_out, finish_reason_len, acc.finish_reason);
    }

    nt_llm_stream_free(&acc);
    return 0;
}

#endif /* _WIN32 */
