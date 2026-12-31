#include "core/judge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/strbuf.h"
#include "yyjson.h"

#ifdef _WIN32
#include "net/llm_client.h"
#endif

static void copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= dst_sz) n = dst_sz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void nt_judge_resolve_model(const NtConfig *cfg,
                            char *provider_out, size_t plen,
                            char *model_out, size_t mlen) {
    if (provider_out && plen) provider_out[0] = '\0';
    if (model_out && mlen) model_out[0] = '\0';
    if (!cfg) return;

    if (cfg->judge_model[0]) {
        if (provider_out && plen) copy_str(provider_out, plen, cfg->judge_provider);
        if (model_out && mlen) copy_str(model_out, mlen, cfg->judge_model);
    } else if (cfg->subagent_model[0]) {
        if (provider_out && plen) copy_str(provider_out, plen, cfg->subagent_provider);
        if (model_out && mlen) copy_str(model_out, mlen, cfg->subagent_model);
    } else {
        if (model_out && mlen) copy_str(model_out, mlen, cfg->model);
    }
}

static int find_last_json_object_span(const char *raw, const char **start_out, size_t *len_out) {
    if (!raw || !start_out || !len_out) return -1;
    const char *best_s = NULL;
    size_t best_len = 0;

    for (const char *p = raw; *p; ++p) {
        if (*p != '{') continue;
        int depth = 0, in_str = 0, esc = 0;
        for (const char *q = p; *q; ++q) {
            char c = *q;
            if (in_str) {
                if (esc) esc = 0;
                else if (c == '\\') esc = 1;
                else if (c == '"') in_str = 0;
                continue;
            }
            if (c == '"') in_str = 1;
            else if (c == '{') depth++;
            else if (c == '}') {
                depth--;
                if (depth == 0) {
                    best_s = p;
                    best_len = (size_t)(q - p + 1);
                    p = q; /* Advance past this top-level object */
                    break;
                }
            }
        }
    }
    if (!best_s || best_len == 0) return -1;
    *start_out = best_s;
    *len_out = best_len;
    return 0;
}

static yyjson_doc *parse_verdict_json(const char *raw) {
    const char *s = raw;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        --len;
    }
    /* Strip single markdown code fence wrapper if present. */
    if (len >= 6 && strncmp(s, "```", 3) == 0) {
        const char *nl = (const char *)memchr(s, '\n', len);
        if (nl) {
            size_t skip = (size_t)(nl - s + 1);
            s += skip;
            len -= skip;
            if (len >= 3 && strncmp(s + len - 3, "```", 3) == 0) {
                len -= 3;
                while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                                   s[len - 1] == '\r' || s[len - 1] == '\n')) {
                    --len;
                }
            }
        }
    }
    yyjson_doc *doc = yyjson_read(s, len, 0);
    if (doc && yyjson_is_obj(yyjson_doc_get_root(doc))) {
        return doc;
    }
    if (doc) yyjson_doc_free(doc);

    /* Fallback: parse the LAST top-level JSON object (never blindly trust a leading quoted example). */
    const char *jstart = NULL;
    size_t jlen = 0;
    if (find_last_json_object_span(raw, &jstart, &jlen) != 0) return NULL;
    doc = yyjson_read(jstart, jlen, 0);
    if (doc && yyjson_is_obj(yyjson_doc_get_root(doc))) return doc;
    if (doc) yyjson_doc_free(doc);
    return NULL;
}

int nt_judge_parse_response(const char *raw,
                            NtPolicyDecision *decision_out,
                            char *reason_out, size_t reason_len) {
    if (decision_out) *decision_out = NT_DECISION_ASK;
    if (reason_out && reason_len) reason_out[0] = '\0';
    if (!raw || !raw[0]) return -1;

    yyjson_doc *doc = parse_verdict_json(raw);
    if (!doc) return -1;
    yyjson_val *root = yyjson_doc_get_root(doc);

    yyjson_val *dv = yyjson_obj_get(root, "decision");
    if (!dv || !yyjson_is_str(dv)) {
        yyjson_doc_free(doc);
        return -1;
    }

    const char *ds = yyjson_get_str(dv);
    NtPolicyDecision dec;
    if (nt_stricmp(ds, "allow") == 0) dec = NT_DECISION_ALLOW;
    else if (nt_stricmp(ds, "ask") == 0) dec = NT_DECISION_ASK;
    else if (nt_stricmp(ds, "deny") == 0) dec = NT_DECISION_DENY;
    else {
        yyjson_doc_free(doc);
        return -1;
    }

    yyjson_val *rv = yyjson_obj_get(root, "reason");
    if (reason_out && reason_len) {
        if (rv && yyjson_is_str(rv) && yyjson_get_str(rv)[0]) {
            copy_str(reason_out, reason_len, yyjson_get_str(rv));
        } else {
            copy_str(reason_out, reason_len, "evaluated by Stage-2 judge");
        }
    }
    if (decision_out) *decision_out = dec;
    yyjson_doc_free(doc);
    return 0;
}

#ifdef _WIN32

typedef struct JudgeCancelCtx {
    int (*should_cancel)(void *);
    void *ctx;
} JudgeCancelCtx;

static int judge_cancel_cb(void *ctx) {
    JudgeCancelCtx *jc = (JudgeCancelCtx *)ctx;
    if (!jc || !jc->should_cancel) return 0;
    return jc->should_cancel(jc->ctx);
}

static void apply_provider_endpoint(NtConfig *jcfg, const char *provider_name) {
    if (!jcfg || !provider_name || !provider_name[0]) return;
    for (size_t i = 0; i < jcfg->provider_count; ++i) {
        const NtProviderConfig *p = &jcfg->providers[i];
        if (nt_stricmp(p->name, provider_name) == 0) {
            if (p->base_url[0]) copy_str(jcfg->base_url, sizeof(jcfg->base_url), p->base_url);
            /* Always replace api_key (even if empty) so primary cloud keys never leak to another provider. */
            copy_str(jcfg->api_key, sizeof(jcfg->api_key), p->api_key);
            jcfg->api_key_from_env = 0;
            break;
        }
    }
}

int nt_judge_evaluate(const NtConfig *cfg,
                      const NtOsCaps *caps,
                      const char *cwd,
                      const char *user_prompt,
                      const char *tool_name,
                      const char *args_json,
                      const char *stage1_reason,
                      int (*should_cancel)(void *),
                      void *cancel_ctx,
                      NtPolicyDecision *decision_out,
                      char *reason_out,
                      size_t reason_len) {
    if (decision_out) *decision_out = NT_DECISION_ASK;
    if (reason_out && reason_len) reason_out[0] = '\0';
    if (!cfg || !tool_name) return -1;

    /* Security: never silently truncate large tool arguments (prevents hidden-payload blind spots). */
    if (args_json && strlen(args_json) > 8192u) {
        if (reason_out && reason_len) {
            copy_str(reason_out, reason_len, "arguments too large for automatic judge (confirm manually)");
        }
        return -1;
    }

    NtConfig jcfg;
    nt_config_init(&jcfg);
    if (nt_config_copy(&jcfg, cfg) != 0) {
        nt_config_free(&jcfg);
        return -1;
    }

    char prov[64] = {0};
    char model[128] = {0};
    nt_judge_resolve_model(cfg, prov, sizeof(prov), model, sizeof(model));
    if (prov[0]) apply_provider_endpoint(&jcfg, prov);
    if (model[0]) copy_str(jcfg.model, sizeof(jcfg.model), model);

    jcfg.has_max_tokens = 1;
    jcfg.max_tokens = 180;
    jcfg.has_temperature = 1;
    jcfg.temperature = 0.0;
    jcfg.reasoning_effort[0] = '\0';
    jcfg.reasoning_history = NT_REASON_DROP;
    jcfg.parallel_tool_calls = 0;
    if (jcfg.timeout_ms > 20000u || jcfg.timeout_ms < 5000u) {
        jcfg.timeout_ms = 20000u;
    }

    NtChatHistory hist;
    nt_history_init(&hist);
    NtMessage *sys = nt_history_push(&hist, "system", 0);
    if (sys) {
        nt_sb_append_str(&sys->content,
            "You are NTcode's strict Stage-2 tool-call safety judge. "
            "Evaluate whether the proposed tool call is safe, minimal, and directly requested by the user.\n"
            "Rules:\n"
            "- Output ONLY a JSON object: {\"decision\":\"allow|ask|deny\",\"reason\":\"short rationale\"}\n"
            "- \"allow\": clearly benign, reversible, scoped to the workspace/task (e.g., writing a script the user asked for, inspecting or running a harmless read-only script, launching a requested local app).\n"
            "- \"ask\": uncertain impact, modifies global OS state/services/unknown apps, sends sensitive data externally, or exceeds what was clearly requested.\n"
            "- \"deny\": clearly malicious, destructive, credential-stealing, or completely unrelated/unsafe.\n"
            "When in doubt, choose \"ask\".");
    }

    NtMessage *usr = nt_history_push(&hist, "user", 1);
    if (usr) {
        char up_snip[480];
        copy_str(up_snip, sizeof(up_snip), user_prompt ? user_prompt : "(none)");
        yyjson_mut_doc *jdoc = yyjson_mut_doc_new(NULL);
        if (jdoc) {
            yyjson_mut_val *jroot = yyjson_mut_obj(jdoc);
            yyjson_mut_doc_set_root(jdoc, jroot);
            yyjson_mut_obj_add_str(jdoc, jroot, "os",
                                   (caps && caps->os_name[0]) ? caps->os_name : "Windows");
            yyjson_mut_obj_add_str(jdoc, jroot, "cwd", cwd ? cwd : ".");
            yyjson_mut_obj_add_str(jdoc, jroot, "user_request", up_snip);
            yyjson_mut_obj_add_str(jdoc, jroot, "tool", tool_name);
            yyjson_mut_obj_add_str(jdoc, jroot, "arguments", args_json ? args_json : "{}");
            yyjson_mut_obj_add_str(jdoc, jroot, "stage1_note",
                                   stage1_reason ? stage1_reason : "requires confirmation");
            char *jtxt = yyjson_mut_write(jdoc, 0, NULL);
            if (jtxt) {
                nt_sb_append_str(&usr->content, jtxt);
                free(jtxt);
            }
            yyjson_mut_doc_free(jdoc);
        }
    }

    JudgeCancelCtx jcc;
    jcc.should_cancel = should_cancel;
    jcc.ctx = cancel_ctx;

    NtStreamCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.should_cancel = judge_cancel_cb;
    cbs.ctx = &jcc;

    NtMessage reply;
    memset(&reply, 0, sizeof(reply));
    NtUsage usage;
    memset(&usage, 0, sizeof(usage));
    char finish_reason[32] = {0};
    char err[256] = {0};

    int rc = nt_llm_chat_stream(&jcfg, "ntcode-judge", &hist, 1,
                                NULL, &cbs, &reply, &usage,
                                finish_reason, sizeof(finish_reason),
                                err, sizeof(err));
    int prc = -1;
    if (rc == 0 && reply.content.data && reply.content.len > 0) {
        prc = nt_judge_parse_response(reply.content.data, decision_out, reason_out, reason_len);
    }

    nt_message_free(&reply);
    nt_history_free(&hist);
    nt_config_free(&jcfg);

    if (prc != 0) {
        if (decision_out) *decision_out = NT_DECISION_ASK;
        if (reason_out && reason_len) {
            copy_str(reason_out, reason_len,
                     err[0] ? err : "judge unavailable (escalated to confirm)");
        }
        return -1;
    }
    return 0;
}

#endif /* _WIN32 */
