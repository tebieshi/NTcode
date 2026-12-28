#include "core/agent_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>

#include "yyjson.h"

#include "core/policy.h"
#include "core/store.h"
#include "core/strbuf.h"
#include "core/tools_dispatch.h"
#include "net/llm_client.h"
#include "platform/console_ui.h"
#include "tools/fs_tools.h"
#include "tools/os_tools.h"
#include "tools/proc_tools.h"

#define AGENT_VERSION "0.1.0-m4 (i686-nt5.0)"

static int combined_restore_cb(const char *kind,
                               const char *target_path,
                               int before_existed,
                               const void *blob_data,
                               size_t blob_len,
                               void *ctx) {
    if (kind && strncmp(kind, "reg_", 4) == 0) {
        return nt_reg_restore_cb(target_path, before_existed, blob_data, blob_len, ctx);
    }
    return nt_fs_restore_cb(target_path, before_existed, blob_data, blob_len, ctx);
}

typedef struct AgentState {
    NtConfig *cfg;
    const NtOsCaps *caps;
    NtConsoleUI ui;
    NtStore *store;
    NtChatHistory hist;
    char session_id[48];
    char cwd[MAX_PATH * 2];
    int user_turn;
    int show_thinking;
    NtUsage total_usage;
} AgentState;

typedef struct StreamUiCtx {
    NtConsoleUI *ui;
    int show_thinking;
    int in_reasoning;
    int reasoning_mode; /* 0=probing, 1=streaming plain, 2=suppressed opaque, 3=hidden by user */
    size_t reasoning_bytes;
    NtStrBuf reason_probe;
    int in_content;
} StreamUiCtx;

static void finish_reasoning_display(StreamUiCtx *sc) {
    if (!sc->in_reasoning) return;
    if (sc->reasoning_mode == 0 && sc->reason_probe.len > 0) {
        if (nt_is_opaque_reasoning(sc->reason_probe.data, sc->reason_probe.len)) {
            sc->reasoning_mode = 2;
        } else {
            nt_ui_println(sc->ui, NT_COL_DIM, "[thinking]");
            nt_ui_write(sc->ui, NT_COL_DIM, sc->reason_probe.data, sc->reason_probe.len);
            sc->reasoning_mode = 1;
        }
    }
    if (sc->reasoning_mode == 2) {
        char note[96];
        snprintf(note, sizeof(note), "[thinking: opaque token, %lu bytes]",
                 (unsigned long)sc->reasoning_bytes);
        nt_ui_println(sc->ui, NT_COL_DIM, note);
    } else if (sc->reasoning_mode == 3) {
        char note[96];
        snprintf(note, sizeof(note), "[thinking: hidden, %lu bytes]",
                 (unsigned long)sc->reasoning_bytes);
        nt_ui_println(sc->ui, NT_COL_DIM, note);
    } else if (sc->reasoning_mode == 1) {
        nt_ui_println(sc->ui, NT_COL_DEFAULT, "");
    }
    sc->in_reasoning = 0;
    nt_sb_free(&sc->reason_probe);
}

static void on_stream_reasoning(const char *delta, size_t len, void *ctx) {
    StreamUiCtx *sc = (StreamUiCtx *)ctx;
    sc->in_reasoning = 1;
    sc->reasoning_bytes += len;

    if (!sc->show_thinking) {
        sc->reasoning_mode = 3;
        return;
    }
    if (sc->reasoning_mode == 2) return;
    if (sc->reasoning_mode == 1) {
        nt_ui_write(sc->ui, NT_COL_DIM, delta, len);
        return;
    }

    nt_sb_append(&sc->reason_probe, delta, len);
    if (sc->reason_probe.len >= 64) {
        if (nt_is_opaque_reasoning(sc->reason_probe.data, sc->reason_probe.len)) {
            sc->reasoning_mode = 2;
            nt_sb_free(&sc->reason_probe);
        } else {
            nt_ui_println(sc->ui, NT_COL_DIM, "[thinking]");
            nt_ui_write(sc->ui, NT_COL_DIM, sc->reason_probe.data, sc->reason_probe.len);
            nt_sb_free(&sc->reason_probe);
            sc->reasoning_mode = 1;
        }
    }
}

static void on_stream_content(const char *delta, size_t len, void *ctx) {
    StreamUiCtx *sc = (StreamUiCtx *)ctx;
    if (sc->in_reasoning && !sc->in_content) {
        finish_reasoning_display(sc);
    }
    sc->in_content = 1;
    nt_ui_write(sc->ui, NT_COL_BRIGHT, delta, len);
}

static void on_stream_tool_start(size_t index, const char *id, const char *name, void *ctx) {
    (void)index;
    (void)id;
    (void)name;
    StreamUiCtx *sc = (StreamUiCtx *)ctx;
    if (sc->in_reasoning) finish_reasoning_display(sc);
    if (sc->in_content) {
        nt_ui_println(sc->ui, NT_COL_DEFAULT, "");
        sc->in_content = 0;
    }
}

static void make_session_id(char out[48]) {
    unsigned long t = (unsigned long)time(NULL);
    unsigned long tick = (unsigned long)GetTickCount();
    unsigned long pid = (unsigned long)GetCurrentProcessId();
    snprintf(out, 48, "%08lx%04lx%04lx", t, tick & 0xFFFFul, pid & 0xFFFFul);
}

static void ensure_db_parent_dir(const char *db_path) {
    if (!db_path) return;
    const char *s1 = strrchr(db_path, '\\');
    const char *s2 = strrchr(db_path, '/');
    const char *sep = (s1 > s2) ? s1 : s2;
    if (!sep || sep == db_path) return;
    char *dir = nt_strndup(db_path, (size_t)(sep - db_path));
    if (dir) {
        nt_fs_mkdirs(dir);
        free(dir);
    }
}

static void add_system_prompt(AgentState *st) {
    char *caps_json = nt_os_caps_to_json(st->caps);
    NtMessage *sys = nt_history_push(&st->hist, "system", 0);
    if (!sys) {
        free(caps_json);
        return;
    }
    nt_sb_appendf(&sys->content,
        "You are NTcode, a native AI coding and legacy Windows automation agent running directly inside %s.\n"
        "Current working directory: %s\n"
        "Approval mode: %s\n\n"
        "Environment capabilities (OsCaps):\n%s\n\n"
        "Guidelines:\n"
        "- Prefer built-in JSON tools (fs_read, fs_edit, fs_write, fs_glob, fs_grep, reg_query, reg_write, svc_manage, sys_inspect, com_inspect, com_eval, win32_ui) over cmd.exe one-liners.\n"
        "- All fs_edit, fs_write, and reg_write mutations are automatically backed up to SQLite for /undo.\n"
        "- fs_write defaults to CRLF line endings for new/CRLF files so Win2K Notepad and cmd.exe scripts work cleanly.\n"
        "- Use sys_inspect(kind='services'|'ports'|'processes'|'wmi') to inspect OS state and harden services/registry safely.\n"
        "- For desktop/app automation: prefer Tier 1 COM (com_inspect to discover ITypeInfo schema or ROT, then com_eval with JScript/VBScript and NT.print), then Tier 2 win32_ui (list_windows, tree, menus, menu_cmd, click, set_text, find_dialogs), then Tier 3 a11y_tree (MSAA on Win2K/XP, UIA on Win7+), and finally Tier 4 screen_capture + input_send.\n"
        "- When using proc_exec, remember this is stock Windows (do NOT assume PowerShell if has_powershell is false).\n"
        "- Built-in shims for rg, curl (with modern TLS 1.2/1.3), and jq are automatically on PATH inside proc_exec.\n"
        "- Be concise, verify your changes, and avoid destructive actions unless explicitly requested.\n",
        st->caps->os_name,
        st->cwd,
        nt_config_mode_name(st->cfg->approval_mode),
        caps_json ? caps_json : "{}");
    free(caps_json);
}

static void print_tool_result_summary(NtConsoleUI *ui, const char *name, const char *res_json) {
    if (!res_json) {
        nt_ui_println(ui, NT_COL_RED, "  -> (null result)");
        return;
    }
    yyjson_doc *doc = yyjson_read(res_json, strlen(res_json), 0);
    if (!doc) {
        nt_ui_println(ui, NT_COL_DEFAULT, "  -> done");
        return;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *okv = yyjson_obj_get(root, "ok");
    int ok = yyjson_is_bool(okv) ? yyjson_get_bool(okv) : 1;

    char line[256];
    if (!ok) {
        yyjson_val *ev = yyjson_obj_get(root, "error");
        snprintf(line, sizeof(line), "  -> FAIL: %s", yyjson_is_str(ev) ? yyjson_get_str(ev) : "error");
        nt_ui_println(ui, NT_COL_RED, line);
    } else if (strcmp(name, "fs_read") == 0) {
        yyjson_val *tl = yyjson_obj_get(root, "total_lines");
        yyjson_val *tr = yyjson_obj_get(root, "truncated");
        snprintf(line, sizeof(line), "  -> OK (%lld lines%s)",
                 yyjson_is_int(tl) ? (long long)yyjson_get_int(tl) : 0LL,
                 (yyjson_is_bool(tr) && yyjson_get_bool(tr)) ? ", truncated" : "");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "fs_edit") == 0) {
        yyjson_val *rp = yyjson_obj_get(root, "replacements");
        yyjson_val *bu = yyjson_obj_get(root, "backed_up");
        snprintf(line, sizeof(line), "  -> OK (%llu edit(s), backup=%s)",
                 yyjson_is_uint(rp) ? (unsigned long long)yyjson_get_uint(rp) : 0ULL,
                 (yyjson_is_bool(bu) && yyjson_get_bool(bu)) ? "yes" : "no");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "fs_write") == 0) {
        yyjson_val *by = yyjson_obj_get(root, "bytes");
        yyjson_val *bu = yyjson_obj_get(root, "backed_up");
        snprintf(line, sizeof(line), "  -> OK (%llu bytes, backup=%s)",
                 yyjson_is_uint(by) ? (unsigned long long)yyjson_get_uint(by) : 0ULL,
                 (yyjson_is_bool(bu) && yyjson_get_bool(bu)) ? "yes" : "no");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "fs_glob") == 0 || strcmp(name, "fs_grep") == 0) {
        yyjson_val *ct = yyjson_obj_get(root, "count");
        yyjson_val *tr = yyjson_obj_get(root, "truncated");
        snprintf(line, sizeof(line), "  -> OK (%lld matches%s)",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL,
                 (yyjson_is_bool(tr) && yyjson_get_bool(tr)) ? ", truncated" : "");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "proc_exec") == 0) {
        yyjson_val *ec = yyjson_obj_get(root, "exit_code");
        yyjson_val *ov = yyjson_obj_get(root, "output");
        size_t olen = yyjson_is_str(ov) ? yyjson_get_len(ov) : 0;
        snprintf(line, sizeof(line), "  -> OK (exit=%llu, %lu bytes)",
                 yyjson_is_uint(ec) ? (unsigned long long)yyjson_get_uint(ec) : 0ULL,
                 (unsigned long)olen);
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "reg_query") == 0) {
        yyjson_val *sk = yyjson_obj_get(root, "subkeys");
        yyjson_val *vl = yyjson_obj_get(root, "values");
        if (yyjson_is_arr(sk) || yyjson_is_arr(vl)) {
            snprintf(line, sizeof(line), "  -> OK (%lu subkeys, %lu values)",
                     (unsigned long)(yyjson_is_arr(sk) ? yyjson_arr_size(sk) : 0),
                     (unsigned long)(yyjson_is_arr(vl) ? yyjson_arr_size(vl) : 0));
        } else {
            yyjson_val *tv = yyjson_obj_get(root, "type");
            snprintf(line, sizeof(line), "  -> OK (%s)", yyjson_is_str(tv) ? yyjson_get_str(tv) : "value");
        }
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "reg_write") == 0) {
        yyjson_val *act = yyjson_obj_get(root, "action");
        yyjson_val *bu = yyjson_obj_get(root, "backed_up");
        snprintf(line, sizeof(line), "  -> OK (%s, backup=%s)",
                 yyjson_is_str(act) ? yyjson_get_str(act) : "write",
                 (yyjson_is_bool(bu) && yyjson_get_bool(bu)) ? "yes" : "no");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "svc_manage") == 0) {
        yyjson_val *ps = yyjson_obj_get(root, "prev_state");
        yyjson_val *ns = yyjson_obj_get(root, "new_state");
        snprintf(line, sizeof(line), "  -> OK (%s -> %s)",
                 yyjson_is_str(ps) ? yyjson_get_str(ps) : "?",
                 yyjson_is_str(ns) ? yyjson_get_str(ns) : "?");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "sys_inspect") == 0) {
        yyjson_val *kd = yyjson_obj_get(root, "kind");
        yyjson_val *ct = yyjson_obj_get(root, "count");
        snprintf(line, sizeof(line), "  -> OK (%s: %lld item(s))",
                 yyjson_is_str(kd) ? yyjson_get_str(kd) : "?",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL);
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "com_inspect") == 0) {
        yyjson_val *src = yyjson_obj_get(root, "source");
        yyjson_val *ct = yyjson_obj_get(root, "count");
        snprintf(line, sizeof(line), "  -> OK (%s: %lld item(s))",
                 yyjson_is_str(src) ? yyjson_get_str(src) : "ROT",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL);
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "com_eval") == 0) {
        yyjson_val *ov = yyjson_obj_get(root, "output");
        size_t olen = yyjson_is_str(ov) ? yyjson_get_len(ov) : 0;
        snprintf(line, sizeof(line), "  -> OK (%lu bytes output)", (unsigned long)olen);
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "win32_ui") == 0) {
        yyjson_val *act = yyjson_obj_get(root, "action");
        yyjson_val *ct = yyjson_obj_get(root, "count");
        if (yyjson_is_int(ct)) {
            snprintf(line, sizeof(line), "  -> OK (%s: %lld item(s))",
                     yyjson_is_str(act) ? yyjson_get_str(act) : "?",
                     (long long)yyjson_get_int(ct));
        } else {
            snprintf(line, sizeof(line), "  -> OK (%s)",
                     yyjson_is_str(act) ? yyjson_get_str(act) : "done");
        }
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "a11y_tree") == 0) {
        yyjson_val *be = yyjson_obj_get(root, "backend");
        yyjson_val *ct = yyjson_obj_get(root, "count");
        snprintf(line, sizeof(line), "  -> OK (%s: %lld node(s))",
                 yyjson_is_str(be) ? yyjson_get_str(be) : "a11y",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL);
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "screen_capture") == 0) {
        yyjson_val *wv = yyjson_obj_get(root, "width");
        yyjson_val *hv = yyjson_obj_get(root, "height");
        yyjson_val *bv = yyjson_obj_get(root, "bytes");
        yyjson_val *av = yyjson_obj_get(root, "attached");
        snprintf(line, sizeof(line), "  -> OK (%dx%d PNG, %llu bytes%s)",
                 yyjson_is_int(wv) ? (int)yyjson_get_int(wv) : 0,
                 yyjson_is_int(hv) ? (int)yyjson_get_int(hv) : 0,
                 yyjson_is_uint(bv) ? (unsigned long long)yyjson_get_uint(bv) : 0ULL,
                 (yyjson_is_bool(av) && yyjson_get_bool(av)) ? ", attached" : "");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else if (strcmp(name, "input_send") == 0) {
        yyjson_val *act = yyjson_obj_get(root, "action");
        snprintf(line, sizeof(line), "  -> OK (%s)",
                 yyjson_is_str(act) ? yyjson_get_str(act) : "sent");
        nt_ui_println(ui, NT_COL_GREEN, line);
    } else {
        nt_ui_println(ui, NT_COL_GREEN, "  -> OK");
    }
    yyjson_doc_free(doc);
}

static int run_user_turn(AgentState *st, const char *prompt, int interactive) {
    ++st->user_turn;
    NtMessage *um = nt_history_push(&st->hist, "user", st->user_turn);
    if (!um) return -1;
    nt_sb_append_str(&um->content, prompt);
    if (st->store) {
        nt_store_log_message(st->store, st->session_id, st->user_turn, "user", prompt, NULL);
    }

    NtToolExecCtx tctx;
    memset(&tctx, 0, sizeof(tctx));
    tctx.store = st->store;
    tctx.session_id = st->session_id;
    tctx.turn_id = st->user_turn;
    tctx.mutation_seq = 0;
    tctx.caps = st->caps;
    nt_sb_init(&tctx.attached_image_url);

    int allow_turn = 0;
    for (int step = 0; step < st->cfg->max_turns; ++step) {
        StreamUiCtx sc;
        memset(&sc, 0, sizeof(sc));
        sc.ui = &st->ui;
        sc.show_thinking = st->show_thinking;
        nt_sb_init(&sc.reason_probe);

        NtStreamCallbacks cbs;
        cbs.on_reasoning = on_stream_reasoning;
        cbs.on_content = on_stream_content;
        cbs.on_tool_start = on_stream_tool_start;
        cbs.ctx = &sc;

        NtMessage reply;
        memset(&reply, 0, sizeof(reply));
        NtUsage usage;
        memset(&usage, 0, sizeof(usage));
        char finish_reason[32] = {0};
        char err[512] = {0};

        int rc = nt_llm_chat_stream(st->cfg, st->session_id, &st->hist, st->user_turn,
                                    nt_tools_schema_json(), &cbs,
                                    &reply, &usage, finish_reason, sizeof(finish_reason),
                                    err, sizeof(err));
        if (sc.in_reasoning) finish_reasoning_display(&sc);
        nt_sb_free(&sc.reason_probe);
        if (sc.in_content) {
            nt_ui_println(&st->ui, NT_COL_DEFAULT, "");
        }
        if (rc != 0) {
            char msg[560];
            snprintf(msg, sizeof(msg), "[ERROR] %s", err[0] ? err : "request failed");
            nt_ui_println(&st->ui, NT_COL_RED, msg);
            nt_message_free(&reply);
            nt_sb_free(&tctx.attached_image_url);
            return -1;
        }

        if (usage.has_usage) {
            st->total_usage.has_usage = 1;
            st->total_usage.prompt_tokens += usage.prompt_tokens;
            st->total_usage.completion_tokens += usage.completion_tokens;
            st->total_usage.total_tokens += usage.total_tokens;
            st->total_usage.cached_tokens += usage.cached_tokens;
            st->total_usage.reasoning_tokens += usage.reasoning_tokens;
            nt_ui_usage_line(&st->ui, &usage);
        }

        /* Append assistant message to history (preserving reasoning_content & tool_calls). */
        NtMessage *slot = nt_history_push(&st->hist, "assistant", st->user_turn);
        if (!slot) {
            nt_message_free(&reply);
            nt_sb_free(&tctx.attached_image_url);
            return -1;
        }
        nt_message_free(slot);
        *slot = reply;
        slot->user_turn_idx = st->user_turn;

        if (st->store) {
            nt_store_log_message(st->store, st->session_id, st->user_turn, "assistant",
                                 slot->content.data, slot->reasoning_content.data);
        }

        if (slot->tool_call_count == 0) {
            nt_sb_free(&tctx.attached_image_url);
            return 0;
        }

        /* Execute all tool calls in this parallel batch before next API call. */
        size_t ncalls = slot->tool_call_count;
        /* Copy ids/names/args before pushing tool messages (realloc invalidates slot pointer!). */
        char **ids = (char **)calloc(ncalls, sizeof(char *));
        char **names = (char **)calloc(ncalls, sizeof(char *));
        char **args = (char **)calloc(ncalls, sizeof(char *));
        for (size_t i = 0; i < ncalls; ++i) {
            ids[i] = nt_strdup(slot->tool_calls[i].id);
            names[i] = nt_strdup(slot->tool_calls[i].name);
            args[i] = nt_strdup(slot->tool_calls[i].arguments.data ? slot->tool_calls[i].arguments.data : "{}");
        }

        for (size_t i = 0; i < ncalls; ++i) {
            char header[256];
            snprintf(header, sizeof(header), "[tool] %s", names[i]);
            nt_ui_print(&st->ui, NT_COL_YELLOW, header);
            if (args[i] && args[i][0]) {
                size_t pl = strlen(args[i]);
                if (pl > 140) pl = 140;
                nt_ui_print(&st->ui, NT_COL_DIM, " ");
                nt_ui_write(&st->ui, NT_COL_DIM, args[i], pl);
                if (strlen(args[i]) > 140) nt_ui_print(&st->ui, NT_COL_DIM, "...");
            }
            nt_ui_println(&st->ui, NT_COL_DEFAULT, "");

            char reason[160] = {0};
            NtPolicyDecision dec = nt_policy_check(st->cfg, st->cwd, names[i], args[i], reason, sizeof(reason));
            if (dec == NT_DECISION_ASK && allow_turn) {
                dec = NT_DECISION_ALLOW;
            }
            if (dec == NT_DECISION_ASK) {
                if (!interactive) {
                    dec = NT_DECISION_DENY;
                    snprintf(reason, sizeof(reason), "denied in non-interactive confirm mode (use --mode cowboy or --trust-cwd)");
                } else {
                    NtApprovalReply ar = nt_ui_ask_approval(&st->ui, names[i], args[i], reason);
                    if (ar == NT_REPLY_YES) {
                        dec = NT_DECISION_ALLOW;
                    } else if (ar == NT_REPLY_ALLOW_TURN) {
                        allow_turn = 1;
                        dec = NT_DECISION_ALLOW;
                    } else if (ar == NT_REPLY_COWBOY) {
                        st->cfg->approval_mode = NT_APPROVAL_COWBOY;
                        nt_ui_println(&st->ui, NT_COL_MAGENTA, "Switched to cowboy mode (all mutations auto-approved, /undo still active).");
                        dec = NT_DECISION_ALLOW;
                    } else {
                        dec = NT_DECISION_DENY;
                        snprintf(reason, sizeof(reason), "denied by user");
                    }
                }
            }

            char *result_json = NULL;
            if (dec == NT_DECISION_DENY) {
                yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
                yyjson_mut_val *r = yyjson_mut_obj(d);
                yyjson_mut_doc_set_root(d, r);
                yyjson_mut_obj_add_bool(d, r, "ok", false);
                yyjson_mut_obj_add_str(d, r, "error", reason[0] ? reason : "denied");
                result_json = yyjson_mut_write(d, 0, NULL);
                yyjson_mut_doc_free(d);
            } else {
                result_json = nt_tools_execute(&tctx, names[i], args[i]);
            }

            print_tool_result_summary(&st->ui, names[i], result_json);

            NtMessage *tm = nt_history_push(&st->hist, "tool", st->user_turn);
            if (tm) {
                snprintf(tm->tool_call_id, sizeof(tm->tool_call_id), "%s", ids[i]);
                nt_sb_append_str(&tm->content, result_json ? result_json : "{\"ok\":false}");
            }
            if (st->store) {
                nt_store_log_message(st->store, st->session_id, st->user_turn, "tool", result_json, NULL);
            }
            free(result_json);
        }

        for (size_t i = 0; i < ncalls; ++i) {
            free(ids[i]);
            free(names[i]);
            free(args[i]);
        }
        free(ids);
        free(names);
        free(args);

        /* If screen_capture produced a PNG data URL, attach it as a multimodal user turn. */
        if (tctx.attached_image_url.len > 0) {
            NtMessage *imgm = nt_history_push(&st->hist, "user", st->user_turn);
            if (imgm) {
                nt_sb_append_str(&imgm->content,
                                 tctx.attached_image_label[0] ? tctx.attached_image_label : "Attached screenshot.");
                nt_sb_append(&imgm->image_data_url, tctx.attached_image_url.data, tctx.attached_image_url.len);
            }
            nt_sb_clear(&tctx.attached_image_url);
            tctx.attached_image_label[0] = '\0';
        }
    }

    nt_sb_free(&tctx.attached_image_url);
    nt_ui_println(&st->ui, NT_COL_RED, "[ERROR] reached max_turns limit without final response");
    return -1;
}

static int handle_slash_command(AgentState *st, const char *line) {
    if (strcmp(line, "/quit") == 0 || strcmp(line, "/exit") == 0 || strcmp(line, "/q") == 0) {
        return 1; /* exit REPL */
    }
    if (strcmp(line, "/help") == 0) {
        nt_ui_println(&st->ui, NT_COL_CYAN,
            "Commands:\n"
            "  /help                  Show this help\n"
            "  /caps                  Show detected OS capabilities\n"
            "  /mode <audit|confirm|cowboy>\n"
            "  /model <name>          Switch active model\n"
            "  /effort <none|low|medium|high|xhigh>\n"
            "  /thinking              Toggle thinking token display\n"
            "  /undo                  Restore files/registry from last mutated turn\n"
            "  /usage                 Show cumulative token usage\n"
            "  /clear                 Reset conversation history\n"
            "  /quit                  Exit NTcode");
        return 0;
    }
    if (strcmp(line, "/caps") == 0) {
        nt_os_caps_print(st->caps, stdout);
        return 0;
    }
    if (strncmp(line, "/mode ", 6) == 0) {
        NtApprovalMode m;
        if (nt_config_parse_mode(line + 6, &m) == 0) {
            st->cfg->approval_mode = m;
            char msg[96];
            snprintf(msg, sizeof(msg), "Approval mode: %s", nt_config_mode_name(m));
            nt_ui_println(&st->ui, NT_COL_GREEN, msg);
        } else {
            nt_ui_println(&st->ui, NT_COL_RED, "Invalid mode. Use audit, confirm, or cowboy.");
        }
        return 0;
    }
    if (strncmp(line, "/model ", 7) == 0) {
        snprintf(st->cfg->model, sizeof(st->cfg->model), "%s", line + 7);
        char msg[160];
        snprintf(msg, sizeof(msg), "Model: %s", st->cfg->model);
        nt_ui_println(&st->ui, NT_COL_GREEN, msg);
        return 0;
    }
    if (strncmp(line, "/effort ", 8) == 0) {
        const char *ef = line + 8;
        if (nt_stricmp(ef, "none") == 0 || nt_stricmp(ef, "off") == 0) {
            st->cfg->reasoning_effort[0] = '\0';
        } else {
            snprintf(st->cfg->reasoning_effort, sizeof(st->cfg->reasoning_effort), "%s", ef);
        }
        char msg[96];
        snprintf(msg, sizeof(msg), "reasoning_effort: %s",
                 st->cfg->reasoning_effort[0] ? st->cfg->reasoning_effort : "(omitted)");
        nt_ui_println(&st->ui, NT_COL_GREEN, msg);
        return 0;
    }
    if (strcmp(line, "/thinking") == 0) {
        st->show_thinking = !st->show_thinking;
        nt_ui_println(&st->ui, NT_COL_GREEN,
                      st->show_thinking ? "Thinking display: on" : "Thinking display: hidden");
        return 0;
    }
    if (strcmp(line, "/undo") == 0) {
        if (!st->store) {
            nt_ui_println(&st->ui, NT_COL_RED, "Undo store unavailable.");
            return 0;
        }
        NtStrBuf sum;
        nt_sb_init(&sum);
        int restored = 0;
        int rc = nt_store_undo_last_turn(st->store, st->session_id,
                                         combined_restore_cb, (void *)st->caps,
                                         &sum, &restored);
        nt_ui_println(&st->ui, rc == 0 ? NT_COL_GREEN : NT_COL_RED, sum.data ? sum.data : "Nothing to undo.");
        nt_sb_free(&sum);
        return 0;
    }
    if (strcmp(line, "/usage") == 0) {
        if (!st->total_usage.has_usage) {
            nt_ui_println(&st->ui, NT_COL_DIM, "No usage reported yet.");
        } else {
            nt_ui_usage_line(&st->ui, &st->total_usage);
        }
        return 0;
    }
    if (strcmp(line, "/clear") == 0) {
        nt_history_clear(&st->hist);
        add_system_prompt(st);
        nt_ui_println(&st->ui, NT_COL_GREEN, "Conversation cleared.");
        return 0;
    }

    nt_ui_println(&st->ui, NT_COL_RED, "Unknown command. Type /help.");
    return 0;
}

int nt_agent_run(NtConfig *cfg, const NtOsCaps *caps, const char *one_shot_prompt) {
    AgentState st;
    memset(&st, 0, sizeof(st));
    st.cfg = cfg;
    st.caps = caps;
    st.show_thinking = 1;
    nt_ui_init(&st.ui, cfg->plain_ui);
    nt_history_init(&st.hist);
    make_session_id(st.session_id);
    if (nt_fs_get_cwd(st.cwd, sizeof(st.cwd)) != 0) {
        strcpy(st.cwd, ".");
    }

    /* Warm up .cmd shims (rg, curl, jq) up front. */
    nt_proc_ensure_shims(NULL, 0);

    /* Open SQLite session & /undo store. */
    ensure_db_parent_dir(cfg->db_path);
    char dberr[256] = {0};
    st.store = nt_store_open(cfg->db_path, dberr, sizeof(dberr));
    if (st.store) {
        nt_store_create_session(st.store, st.session_id, cfg->model, st.cwd, NULL, 0);
    } else if (!one_shot_prompt) {
        char warn[300];
        snprintf(warn, sizeof(warn), "[warn] SQLite store disabled: %s", dberr);
        nt_ui_println(&st.ui, NT_COL_YELLOW, warn);
    }

    add_system_prompt(&st);

    int exit_code = 0;
    if (one_shot_prompt) {
        int rc = run_user_turn(&st, one_shot_prompt, 0);
        exit_code = (rc == 0) ? 0 : 1;
    } else {
        nt_ui_set_title(&st.ui, "NTcode");
        nt_ui_banner(&st.ui, AGENT_VERSION, caps, cfg);
        for (;;) {
            char *line = nt_ui_read_line(&st.ui, "\nntcode> ");
            if (!line) {
                nt_ui_println(&st.ui, NT_COL_DEFAULT, "");
                break;
            }
            const char *p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p) {
                free(line);
                continue;
            }
            if (*p == '/') {
                int stop = handle_slash_command(&st, p);
                free(line);
                if (stop) break;
                continue;
            }
            run_user_turn(&st, p, st.ui.is_console_in);
            free(line);
        }
    }

    if (st.store) nt_store_close(st.store);
    nt_history_free(&st.hist);
    return exit_code;
}
