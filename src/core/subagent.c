#include "core/subagent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/agent_loop.h"
#include "core/bg_tasks.h"

const char *nt_sub_state_name(NtSubagentState st) {
    switch (st) {
        case NT_SUB_RUNNING: return "running";
        case NT_SUB_DONE:    return "done";
        case NT_SUB_FAILED:  return "failed";
        case NT_SUB_STOPPED: return "stopped";
        default:             return "unknown";
    }
}

#ifdef _WIN32
#include <windows.h>

#define SUB_MAX_SLOTS       16u
#define SUB_RING_CAPACITY   65536u
#define SUB_FINAL_MAX_BYTES 32768u

static void copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= dst_sz) n = dst_sz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

typedef struct NtSubSlot {
    int in_use;
    int id;
    char label[96];
    char role[16];
    char model[128];
    char prompt_preview[256];
    char *prompt_full;
    NtConfig child_cfg;
    NtSubagentState state;
    int notify_on_done;
    int waited;
    int stop_req;
    DWORD start_tick;
    DWORD end_tick;
    unsigned int prompt_tokens;
    unsigned int completion_tokens;
    unsigned int total_tokens;
    char error[256];

    NtRingBuf transcript;
    NtStrBuf final_text;

    HANDLE hDoneEvent;
    HANDLE hThread;
    NtSubagentMgr *mgr;
} NtSubSlot;

struct NtSubagentMgr {
    CRITICAL_SECTION cs;
    NtAgentSession *parent;
    NtSubagentEventCb on_event;
    void *user_ctx;
    NtSubagentApprovalCb on_ask_approval;
    void *ask_ctx;
    int next_id;
    int shutting_down;
    NtSubSlot slots[SUB_MAX_SLOTS];
};

static void fill_sub_info_locked(const NtSubSlot *s, NtSubagentInfo *out) {
    memset(out, 0, sizeof(*out));
    out->id = s->id;
    copy_str(out->label, sizeof(out->label), s->label);
    copy_str(out->role, sizeof(out->role), s->role);
    copy_str(out->model, sizeof(out->model), s->model);
    copy_str(out->prompt, sizeof(out->prompt), s->prompt_preview);
    out->state = s->state;
    out->notify_on_done = s->notify_on_done;
    out->waited = s->waited;
    out->prompt_tokens = s->prompt_tokens;
    out->completion_tokens = s->completion_tokens;
    out->total_tokens = s->total_tokens;
    out->output_bytes = s->transcript.total_written;
    copy_str(out->error, sizeof(out->error), s->error);
    DWORD now = (s->state == NT_SUB_RUNNING) ? GetTickCount() : s->end_tick;
    out->elapsed_sec = (unsigned long)((DWORD)(now - s->start_tick) / 1000u);
}

static void sub_cb_text(NtColor color, const char *text, size_t len, void *ctx) {
    (void)color;
    NtSubSlot *s = (NtSubSlot *)ctx;
    if (!s || !s->mgr || !text || len == 0) return;
    EnterCriticalSection(&s->mgr->cs);
    nt_ring_write(&s->transcript, text, len);
    LeaveCriticalSection(&s->mgr->cs);
}

static void sub_cb_usage(const NtUsage *u, void *ctx) {
    NtSubSlot *s = (NtSubSlot *)ctx;
    if (!s || !s->mgr || !u || !u->has_usage) return;
    EnterCriticalSection(&s->mgr->cs);
    s->prompt_tokens += u->prompt_tokens;
    s->completion_tokens += u->completion_tokens;
    s->total_tokens += u->total_tokens;
    LeaveCriticalSection(&s->mgr->cs);
}

static int sub_cb_cancel(void *ctx) {
    NtSubSlot *s = (NtSubSlot *)ctx;
    if (!s || !s->mgr) return 1;
    EnterCriticalSection(&s->mgr->cs);
    int stop = (s->stop_req || s->mgr->shutting_down) ? 1 : 0;
    LeaveCriticalSection(&s->mgr->cs);
    return stop;
}

static NtApprovalReply sub_cb_ask_approval(const char *tool_name,
                                           const char *args_preview,
                                           const char *reason,
                                           void *ctx) {
    NtSubSlot *s = (NtSubSlot *)ctx;
    if (!s || !s->mgr) return NT_REPLY_NO;
    if (strcmp(s->role, "research") == 0) return NT_REPLY_NO;
    if (!s->mgr->on_ask_approval) return NT_REPLY_NO;
    return s->mgr->on_ask_approval(tool_name, args_preview, reason, s->mgr->ask_ctx);
}

static void make_sub_summary(const NtStrBuf *final_text, const NtRingBuf *ring,
                             char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (final_text && final_text->data && final_text->len > 0) {
        size_t n = final_text->len;
        if (n >= out_sz) n = out_sz - 1;
        memcpy(out, final_text->data, n);
        out[n] = '\0';
    } else if (ring) {
        nt_ring_read_tail(ring, out, out_sz, out_sz - 1);
    }
    size_t len = strlen(out);
    for (size_t i = 0; i < len; ++i) {
        if (out[i] == '\r' || out[i] == '\n') out[i] = ' ';
    }
    while (len > 0 && out[len - 1] == ' ') out[--len] = '\0';
}

static DWORD WINAPI subagent_thread_proc(LPVOID param) {
    NtSubSlot *s = (NtSubSlot *)param;
    NtSubagentMgr *mgr = s->mgr;

    NtAgentCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.on_text = sub_cb_text;
    cbs.on_usage = sub_cb_usage;
    cbs.should_cancel = sub_cb_cancel;
    if (strcmp(s->role, "worker") == 0) {
        cbs.on_ask_approval = sub_cb_ask_approval;
    }
    cbs.ctx = s;

    NtAgentSession *child = nt_session_create_subagent(mgr->parent, &s->child_cfg,
                                                       s->role, &cbs);
    NtSubagentState final_st = NT_SUB_FAILED;
    char err_msg[256] = {0};
    NtStrBuf final_copy;
    nt_sb_init(&final_copy);

    if (!child) {
        snprintf(err_msg, sizeof(err_msg), "failed to create subagent session");
    } else {
        int interactive = (strcmp(s->role, "worker") == 0 && mgr->on_ask_approval != NULL) ? 1 : 0;
        int rc = nt_session_run_turn(child, s->prompt_full ? s->prompt_full : "", interactive);

        int was_stopped = 0;
        EnterCriticalSection(&mgr->cs);
        was_stopped = (s->stop_req || mgr->shutting_down) ? 1 : 0;
        LeaveCriticalSection(&mgr->cs);

        const char *last = nt_session_last_assistant_text(child);
        if (last && last[0]) {
            size_t ll = strlen(last);
            if (ll > SUB_FINAL_MAX_BYTES) ll = SUB_FINAL_MAX_BYTES;
            nt_sb_append(&final_copy, last, ll);
        }

        if (was_stopped) {
            final_st = NT_SUB_STOPPED;
        } else if (rc == 0) {
            final_st = NT_SUB_DONE;
        } else {
            final_st = NT_SUB_FAILED;
            snprintf(err_msg, sizeof(err_msg), "subagent exited with error (check log)");
        }
        nt_session_destroy(child);
    }

    NtSubagentEventCb cb = NULL;
    void *ctx = NULL;
    int sub_id = 0;
    char label[96] = {0};
    char role[16] = {0};
    char summary[320] = {0};
    int want_wakeup = 0;

    EnterCriticalSection(&mgr->cs);
    nt_sb_clear(&s->final_text);
    if (final_copy.data && final_copy.len > 0) {
        nt_sb_append(&s->final_text, final_copy.data, final_copy.len);
    }
    copy_str(s->error, sizeof(s->error), err_msg);
    s->state = final_st;
    s->end_tick = GetTickCount();
    sub_id = s->id;
    copy_str(label, sizeof(label), s->label);
    copy_str(role, sizeof(role), s->role);
    make_sub_summary(&s->final_text, &s->transcript, summary, sizeof(summary));
    want_wakeup = (final_st != NT_SUB_STOPPED && s->notify_on_done && !s->waited && !mgr->shutting_down);
    if (!mgr->shutting_down) {
        cb = mgr->on_event;
        ctx = mgr->user_ctx;
    }
    if (s->hDoneEvent) SetEvent(s->hDoneEvent);
    LeaveCriticalSection(&mgr->cs);

    nt_sb_free(&final_copy);

    if (cb) {
        cb(ctx, sub_id, label, role, final_st, want_wakeup, summary);
    }
    return 0;
}

NtSubagentMgr *nt_sub_mgr_create(NtAgentSession *parent,
                                 NtSubagentEventCb on_event, void *user_ctx,
                                 NtSubagentApprovalCb on_ask_approval, void *ask_ctx) {
    NtSubagentMgr *mgr = (NtSubagentMgr *)calloc(1, sizeof(NtSubagentMgr));
    if (!mgr) return NULL;
    InitializeCriticalSection(&mgr->cs);
    mgr->parent = parent;
    mgr->on_event = on_event;
    mgr->user_ctx = user_ctx;
    mgr->on_ask_approval = on_ask_approval;
    mgr->ask_ctx = ask_ctx;
    mgr->next_id = 1;
    return mgr;
}

void nt_sub_mgr_set_callback(NtSubagentMgr *mgr, NtSubagentEventCb on_event, void *user_ctx) {
    if (!mgr) return;
    EnterCriticalSection(&mgr->cs);
    mgr->on_event = on_event;
    mgr->user_ctx = user_ctx;
    LeaveCriticalSection(&mgr->cs);
}

void nt_sub_mgr_destroy(NtSubagentMgr *mgr) {
    if (!mgr) return;

    HANDLE threads[SUB_MAX_SLOTS];
    size_t nthreads = 0;

    EnterCriticalSection(&mgr->cs);
    mgr->shutting_down = 1;
    mgr->on_event = NULL;
    mgr->user_ctx = NULL;
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use) {
            mgr->slots[i].stop_req = 1;
            if (mgr->slots[i].hThread) {
                threads[nthreads++] = mgr->slots[i].hThread;
                mgr->slots[i].hThread = NULL;
            }
        }
    }
    LeaveCriticalSection(&mgr->cs);

    for (size_t i = 0; i < nthreads; ++i) {
        WaitForSingleObject(threads[i], 8000);
        CloseHandle(threads[i]);
    }

    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        NtSubSlot *s = &mgr->slots[i];
        if (s->in_use) {
            if (s->hDoneEvent) { CloseHandle(s->hDoneEvent); s->hDoneEvent = NULL; }
            free(s->prompt_full); s->prompt_full = NULL;
            nt_config_free(&s->child_cfg);
            nt_ring_free(&s->transcript);
            nt_sb_free(&s->final_text);
            s->in_use = 0;
        }
    }

    DeleteCriticalSection(&mgr->cs);
    free(mgr);
}

static void build_sub_label(const char *prompt, char *out, size_t out_sz) {
    if (!prompt || !prompt[0]) { copy_str(out, out_sz, "subagent"); return; }
    while (*prompt == ' ' || *prompt == '\t' || *prompt == '\r' || *prompt == '\n') prompt++;
    copy_str(out, out_sz, prompt);
    for (char *p = out; *p; ++p) {
        if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    }
    if (strlen(out) > 48 && out_sz > 48) {
        out[45] = '.'; out[46] = '.'; out[47] = '.'; out[48] = '\0';
    }
}

static void apply_subagent_model_override(NtConfig *child_cfg) {
    if (!child_cfg) return;
    if (child_cfg->subagent_provider[0]) {
        for (size_t i = 0; i < child_cfg->provider_count; ++i) {
            const NtProviderConfig *p = &child_cfg->providers[i];
            if (nt_stricmp(p->name, child_cfg->subagent_provider) == 0) {
                if (p->base_url[0]) {
                    copy_str(child_cfg->base_url, sizeof(child_cfg->base_url), p->base_url);
                }
                /* Always replace api_key (even if empty) so primary cloud keys never leak to another provider. */
                copy_str(child_cfg->api_key, sizeof(child_cfg->api_key), p->api_key);
                child_cfg->api_key_from_env = 0;
                break;
            }
        }
    }
    if (child_cfg->subagent_model[0]) {
        copy_str(child_cfg->model, sizeof(child_cfg->model), child_cfg->subagent_model);
    }
}

int nt_sub_spawn(NtSubagentMgr *mgr, const NtSubagentSpawnOpts *opts,
                 const NtConfig *parent_cfg,
                 NtSubagentInfo *out_info, char *errbuf, size_t errlen) {
    if (!mgr || !opts || !opts->prompt || !opts->prompt[0] || !parent_cfg) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing prompt or config");
        return -1;
    }

    const char *role = (opts->role && opts->role[0]) ? opts->role : "research";
    if (strcmp(role, "research") != 0 && strcmp(role, "worker") != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid role '%s' (must be 'research' or 'worker')", role);
        return -1;
    }

    int max_conc = parent_cfg->max_subagents;
    if (max_conc < 1) max_conc = 1;
    if (max_conc > 4) max_conc = 4;

    EnterCriticalSection(&mgr->cs);
    if (mgr->shutting_down) {
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "subagent manager shutting down");
        return -1;
    }

    int running = 0;
    size_t slot_idx = SUB_MAX_SLOTS;
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use) {
            if (mgr->slots[i].state == NT_SUB_RUNNING) running++;
        } else if (slot_idx == SUB_MAX_SLOTS) {
            slot_idx = i;
        }
    }

    if (running >= max_conc) {
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "max concurrent subagents (%d) reached; wait for or stop an existing subagent", max_conc);
        }
        return -1;
    }

    if (slot_idx == SUB_MAX_SLOTS) {
        int oldest_id = 0x7fffffff;
        for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
            if (mgr->slots[i].in_use && mgr->slots[i].state != NT_SUB_RUNNING &&
                mgr->slots[i].id < oldest_id) {
                oldest_id = mgr->slots[i].id;
                slot_idx = i;
            }
        }
        if (slot_idx < SUB_MAX_SLOTS) {
            NtSubSlot *old = &mgr->slots[slot_idx];
            if (old->hThread) { CloseHandle(old->hThread); old->hThread = NULL; }
            if (old->hDoneEvent) { CloseHandle(old->hDoneEvent); old->hDoneEvent = NULL; }
            free(old->prompt_full); old->prompt_full = NULL;
            nt_config_free(&old->child_cfg);
            nt_ring_free(&old->transcript);
            nt_sb_free(&old->final_text);
            memset(old, 0, sizeof(*old));
        }
    }
    if (slot_idx == SUB_MAX_SLOTS) {
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "no free subagent slots");
        return -1;
    }

    NtSubSlot *s = &mgr->slots[slot_idx];
    memset(s, 0, sizeof(*s));
    nt_config_init(&s->child_cfg);
    if (nt_config_copy(&s->child_cfg, parent_cfg) != 0) {
        nt_config_free(&s->child_cfg);
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory copying subagent config");
        return -1;
    }
    apply_subagent_model_override(&s->child_cfg);
    if (strcmp(role, "research") == 0) {
        s->child_cfg.approval_mode = NT_APPROVAL_AUDIT;
    }
    int cap_turns = parent_cfg->max_turns < 16 ? parent_cfg->max_turns : 16;
    if (cap_turns < 4) cap_turns = 4;
    s->child_cfg.max_turns = cap_turns;

    s->prompt_full = nt_strdup(opts->prompt);
    if (!s->prompt_full || nt_ring_init(&s->transcript, SUB_RING_CAPACITY) != 0) {
        free(s->prompt_full); s->prompt_full = NULL;
        nt_ring_free(&s->transcript);
        nt_config_free(&s->child_cfg);
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory allocating subagent buffers");
        return -1;
    }
    nt_sb_init(&s->final_text);
    s->hDoneEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s->hDoneEvent) {
        free(s->prompt_full); s->prompt_full = NULL;
        nt_ring_free(&s->transcript);
        nt_sb_free(&s->final_text);
        nt_config_free(&s->child_cfg);
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CreateEventW failed");
        return -1;
    }

    s->in_use = 1;
    s->id = mgr->next_id++;
    if (opts->label && opts->label[0]) copy_str(s->label, sizeof(s->label), opts->label);
    else build_sub_label(opts->prompt, s->label, sizeof(s->label));
    copy_str(s->role, sizeof(s->role), role);
    copy_str(s->model, sizeof(s->model), s->child_cfg.model);
    copy_str(s->prompt_preview, sizeof(s->prompt_preview), opts->prompt);
    s->state = NT_SUB_RUNNING;
    s->notify_on_done = opts->notify_on_done ? 1 : 0;
    s->start_tick = GetTickCount();
    s->end_tick = s->start_tick;
    s->mgr = mgr;

    HANDLE hThread = CreateThread(NULL, 0, subagent_thread_proc, s, 0, NULL);
    if (!hThread) {
        CloseHandle(s->hDoneEvent); s->hDoneEvent = NULL;
        free(s->prompt_full); s->prompt_full = NULL;
        nt_ring_free(&s->transcript);
        nt_sb_free(&s->final_text);
        nt_config_free(&s->child_cfg);
        s->in_use = 0;
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CreateThread failed for subagent");
        return -1;
    }
    s->hThread = hThread;

    int new_id = s->id;
    if (out_info) fill_sub_info_locked(s, out_info);
    LeaveCriticalSection(&mgr->cs);
    return new_id;
}

int nt_sub_list(NtSubagentMgr *mgr, NtSubagentInfo **out_items, size_t *out_count) {
    if (!out_items || !out_count) return -1;
    *out_items = NULL;
    *out_count = 0;
    if (!mgr) return 0;

    EnterCriticalSection(&mgr->cs);
    size_t n = 0;
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use) n++;
    }
    if (n == 0) {
        LeaveCriticalSection(&mgr->cs);
        return 0;
    }
    NtSubagentInfo *arr = (NtSubagentInfo *)calloc(n, sizeof(NtSubagentInfo));
    if (!arr) {
        LeaveCriticalSection(&mgr->cs);
        return -1;
    }
    size_t k = 0;
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use) fill_sub_info_locked(&mgr->slots[i], &arr[k++]);
    }
    LeaveCriticalSection(&mgr->cs);

    *out_items = arr;
    *out_count = k;
    return 0;
}

int nt_sub_get_info(NtSubagentMgr *mgr, int sub_id, NtSubagentInfo *out_info) {
    if (!mgr || !out_info || sub_id <= 0) return -1;
    int rc = -1;
    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].id == sub_id) {
            fill_sub_info_locked(&mgr->slots[i], out_info);
            rc = 0;
            break;
        }
    }
    LeaveCriticalSection(&mgr->cs);
    return rc;
}

int nt_sub_get_output(NtSubagentMgr *mgr, int sub_id, int include_transcript,
                      NtStrBuf *out, NtSubagentState *state_out,
                      char *err_out, size_t err_out_len) {
    if (!mgr || !out || sub_id <= 0) return -1;
    int found = 0;
    NtSubagentState st = NT_SUB_FAILED;

    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        NtSubSlot *s = &mgr->slots[i];
        if (s->in_use && s->id == sub_id) {
            found = 1;
            st = s->state;
            if (err_out && err_out_len > 0) copy_str(err_out, err_out_len, s->error);
            if (!include_transcript && s->final_text.data && s->final_text.len > 0) {
                nt_sb_append(out, s->final_text.data, s->final_text.len);
            } else {
                char *tmp = (char *)malloc(SUB_RING_CAPACITY + 1);
                if (tmp) {
                    size_t got = nt_ring_read_tail(&s->transcript, tmp, SUB_RING_CAPACITY + 1, 0);
                    nt_sb_append(out, tmp, got);
                    free(tmp);
                }
            }
            break;
        }
    }
    LeaveCriticalSection(&mgr->cs);

    if (!found) return -1;
    if (state_out) *state_out = st;
    return 0;
}

int nt_sub_wait(NtSubagentMgr *mgr, int sub_id, uint32_t timeout_ms,
                NtSubagentInfo *out_info, int *timed_out_out) {
    if (!mgr || sub_id <= 0) return -1;
    if (timeout_ms == 0) timeout_ms = 120000u;
    if (timeout_ms > 300000u) timeout_ms = 300000u;
    if (timed_out_out) *timed_out_out = 0;

    HANDLE hDone = NULL;
    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].id == sub_id) {
            mgr->slots[i].waited = 1;
            hDone = mgr->slots[i].hDoneEvent;
            break;
        }
    }
    LeaveCriticalSection(&mgr->cs);

    if (!hDone) return -1;

    DWORD wr = WaitForSingleObject(hDone, timeout_ms);
    if (wr == WAIT_TIMEOUT) {
        if (timed_out_out) *timed_out_out = 1;
    }

    if (out_info) nt_sub_get_info(mgr, sub_id, out_info);
    return 0;
}

int nt_sub_stop(NtSubagentMgr *mgr, int sub_id) {
    if (!mgr || sub_id <= 0) return -1;
    int found = 0;
    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].id == sub_id) {
            found = 1;
            mgr->slots[i].stop_req = 1;
            break;
        }
    }
    LeaveCriticalSection(&mgr->cs);
    return found ? 0 : -1;
}

int nt_sub_clear_finished(NtSubagentMgr *mgr) {
    if (!mgr) return 0;
    int cleared = 0;
    HANDLE to_close[SUB_MAX_SLOTS];
    size_t nc = 0;

    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        NtSubSlot *s = &mgr->slots[i];
        if (s->in_use && s->state != NT_SUB_RUNNING) {
            if (s->hThread) { to_close[nc++] = s->hThread; s->hThread = NULL; }
            if (s->hDoneEvent) { CloseHandle(s->hDoneEvent); s->hDoneEvent = NULL; }
            free(s->prompt_full); s->prompt_full = NULL;
            nt_config_free(&s->child_cfg);
            nt_ring_free(&s->transcript);
            nt_sb_free(&s->final_text);
            memset(s, 0, sizeof(*s));
            cleared++;
        }
    }
    LeaveCriticalSection(&mgr->cs);

    for (size_t i = 0; i < nc; ++i) {
        WaitForSingleObject(to_close[i], 2000);
        CloseHandle(to_close[i]);
    }
    return cleared;
}

int nt_sub_running_count(NtSubagentMgr *mgr) {
    if (!mgr) return 0;
    int cnt = 0;
    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < SUB_MAX_SLOTS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].state == NT_SUB_RUNNING) cnt++;
    }
    LeaveCriticalSection(&mgr->cs);
    return cnt;
}

#endif /* _WIN32 */
