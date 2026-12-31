#include "core/agent_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>

#include "yyjson.h"

#include "core/embed.h"
#include "core/judge.h"
#include "core/memory.h"
#include "core/policy.h"
#include "core/sec.h"
#include "core/skills.h"
#include "core/store.h"
#include "core/strbuf.h"
#include "core/tools_dispatch.h"
#include "net/llm_client.h"
#include "net/mcp_client.h"
#include "platform/console_ui.h"
#include "platform/install_helper.h"
#include "platform/utf.h"
#include "tools/fs_tools.h"
#include "tools/os_tools.h"
#include "tools/proc_tools.h"

#define AGENT_VERSION "1.12.1 (i686-nt5.0)"

const char *nt_session_version(void) {
    return AGENT_VERSION;
}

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

struct NtAgentSession {
    NtConfig *cfg;
    NtConfig base_cfg;
    const NtOsCaps *caps;
    NtAgentCallbacks cbs;
    NtStore *store;
    int owns_store;
    NtChatHistory hist;
    NtMcpRegistry mcp;
    NtMcpRegistry *mcp_ptr;
    CRITICAL_SECTION mcp_cs;
    CRITICAL_SECTION *mcp_cs_ptr;
    NtSkillList skills;
    const NtSkillList *skills_ptr;
    NtBgTaskMgr *bg_mgr;
    NtSubagentMgr *sub_mgr;
    NtTlsProxy *tls_proxy;
    NtStaticEmbedModel *embed_cache;
    char global_dir[MAX_PATH * 2];
    int owns_managers;
    int is_subagent;
    char subagent_role[16];
    NtStrBuf last_assistant_text;
    char session_id[48];
    char cwd[MAX_PATH * 2];
    int user_turn;
    int show_thinking;
    NtUsage total_usage;
};

static void session_bg_task_cb(void *user_ctx, int task_id, const char *label,
                               NtBgTaskState state, unsigned long exit_code,
                               int want_wakeup, const char *summary) {
    NtAgentSession *s = (NtAgentSession *)user_ctx;
    if (!s || !s->cbs.on_bg_event) return;
    s->cbs.on_bg_event(0, task_id, label, "", nt_bg_state_name(state),
                       exit_code, want_wakeup, summary, s->cbs.ctx);
}

static void session_subagent_cb(void *user_ctx, int sub_id, const char *label,
                                const char *role, NtSubagentState state,
                                int want_wakeup, const char *summary) {
    NtAgentSession *s = (NtAgentSession *)user_ctx;
    if (!s || !s->cbs.on_bg_event) return;
    s->cbs.on_bg_event(1, sub_id, label, role, nt_sub_state_name(state),
                       0, want_wakeup, summary, s->cbs.ctx);
}

static NtApprovalReply session_subagent_ask_cb(const char *tool_name,
                                               const char *args_preview,
                                               const char *reason,
                                               void *ctx) {
    NtAgentSession *s = (NtAgentSession *)ctx;
    if (!s || !s->cbs.on_ask_approval) return NT_REPLY_NO;
    return s->cbs.on_ask_approval(tool_name, args_preview, reason, s->cbs.ctx);
}

static void emit_write(NtAgentSession *s, NtColor color, const char *text, size_t len) {
    if (!s || !text || len == 0) return;
    if (s->cbs.on_text) {
        s->cbs.on_text(color, text, len, s->cbs.ctx);
    }
}

static void emit_print(NtAgentSession *s, NtColor color, const char *text) {
    if (!text || !text[0]) return;
    emit_write(s, color, text, strlen(text));
}

static void log_msg_redacted_ex(NtAgentSession *s, const char *role,
                                const char *content, const char *reasoning,
                                const char *tool_call_id, const char *tool_calls_json) {
    if (!s || !s->store) return;
    NtStrBuf rc, rr, rtc;
    nt_sb_init(&rc);
    nt_sb_init(&rr);
    nt_sb_init(&rtc);
    if (content && content[0]) nt_sec_redact_for_config(s->cfg, content, &rc);
    if (reasoning && reasoning[0]) nt_sec_redact_for_config(s->cfg, reasoning, &rr);
    if (tool_calls_json && tool_calls_json[0]) nt_sec_redact_for_config(s->cfg, tool_calls_json, &rtc);
    nt_store_log_message_ex(s->store, s->session_id, s->user_turn, role,
                            (content && content[0]) ? (rc.data ? rc.data : content) : "",
                            (reasoning && reasoning[0]) ? (rr.data ? rr.data : reasoning) : NULL,
                            tool_call_id,
                            (tool_calls_json && tool_calls_json[0]) ? (rtc.data ? rtc.data : tool_calls_json) : NULL);
    nt_sb_free(&rc);
    nt_sb_free(&rr);
    nt_sb_free(&rtc);
}

static void emit_println(NtAgentSession *s, NtColor color, const char *text) {
    if (text && text[0]) {
        emit_write(s, color, text, strlen(text));
    }
    emit_write(s, color, "\n", 1);
}

static void emit_status(NtAgentSession *s, const char *text) {
    if (s && s->cbs.on_status) {
        s->cbs.on_status(text ? text : "Ready", s->cbs.ctx);
    }
}

static int is_cancelled(NtAgentSession *s) {
    return (s && s->cbs.should_cancel && s->cbs.should_cancel(s->cbs.ctx)) ? 1 : 0;
}

typedef struct StreamUiCtx {
    NtAgentSession *sess;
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
            emit_println(sc->sess, NT_COL_DIM, "[thinking]");
            emit_write(sc->sess, NT_COL_DIM, sc->reason_probe.data, sc->reason_probe.len);
            sc->reasoning_mode = 1;
        }
    }
    if (sc->reasoning_mode == 2) {
        char note[96];
        snprintf(note, sizeof(note), "[thinking: opaque token, %lu bytes]",
                 (unsigned long)sc->reasoning_bytes);
        emit_println(sc->sess, NT_COL_DIM, note);
    } else if (sc->reasoning_mode == 3) {
        char note[96];
        snprintf(note, sizeof(note), "[thinking: hidden, %lu bytes]",
                 (unsigned long)sc->reasoning_bytes);
        emit_println(sc->sess, NT_COL_DIM, note);
    } else if (sc->reasoning_mode == 1) {
        emit_println(sc->sess, NT_COL_DEFAULT, "");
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
        emit_write(sc->sess, NT_COL_DIM, delta, len);
        return;
    }

    nt_sb_append(&sc->reason_probe, delta, len);
    if (sc->reason_probe.len >= 64) {
        if (nt_is_opaque_reasoning(sc->reason_probe.data, sc->reason_probe.len)) {
            sc->reasoning_mode = 2;
            nt_sb_free(&sc->reason_probe);
        } else {
            emit_println(sc->sess, NT_COL_DIM, "[thinking]");
            emit_write(sc->sess, NT_COL_DIM, sc->reason_probe.data, sc->reason_probe.len);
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
    emit_write(sc->sess, NT_COL_BRIGHT, delta, len);
}

static void on_stream_tool_start(size_t index, const char *id, const char *name, void *ctx) {
    (void)index;
    (void)id;
    (void)name;
    StreamUiCtx *sc = (StreamUiCtx *)ctx;
    if (sc->in_reasoning) finish_reasoning_display(sc);
    if (sc->in_content) {
        emit_println(sc->sess, NT_COL_DEFAULT, "");
        sc->in_content = 0;
    }
}

static int on_stream_cancel(void *ctx) {
    StreamUiCtx *sc = (StreamUiCtx *)ctx;
    return is_cancelled(sc->sess);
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

static void build_system_prompt_text(NtAgentSession *s, NtStrBuf *out) {
    char *caps_json = nt_os_caps_to_json(s->caps);
    nt_sb_appendf(out,
        "You are NTcode, a native AI coding and legacy Windows automation agent running directly inside %s.\n"
        "Current working directory: %s\n"
        "Approval mode: %s\n\n"
        "Environment capabilities (OsCaps):\n%s\n\n"
        "Guidelines:\n"
        "- Prefer built-in JSON tools (fs_read, fs_edit, fs_write, fs_glob, fs_grep, reg_query, reg_write, svc_manage, sys_inspect, com_inspect, com_eval, win32_ui) over cmd.exe one-liners. fs_read also inspects local .png/.bmp/.jpg image files visually.\n"
        "- Legacy OS realities: stock Windows 2000/XP may lack timeout.exe, tasklist.exe, taskkill.exe, wmic.exe, reg.exe, sc.exe, and PowerShell (check has_powershell in OsCaps). Native Win2K HTTP stacks lack TLS 1.2/1.3, and stock Win2K often lacks MSXML2.XMLHTTP (fall back to Microsoft.XMLHTTP). Use ping -n <sec+1> 127.0.0.1 >nul or WScript.Sleep for delays.\n"
        "- All fs_edit, fs_write, and reg_write mutations are automatically backed up to SQLite for /undo. fs_write defaults to CRLF line endings for new/CRLF files so Win2K Notepad and cmd.exe scripts work cleanly.\n"
        "- Built-in shims for rg, curl (streaming TLS 1.2/1.3: -o, -C -, -I, -D, --retry, -w), jq, sha256sum, sha1sum, md5sum, and unzip are automatically on PATH inside proc_exec. For large curl -o downloads, omit -s so curl emits periodic progress lines to stderr.\n"
        "- Job Object / GUI launch rule: foreground proc_exec terminates its Job Object on exit, closing any child windows it started. To launch persistent GUI apps (.hta, notepad.exe) or servers, use proc_exec(background=true, is_daemon=true) or com_eval WScript.Shell.Run.\n"
        "- Inspect -> Act -> Verify: inspect current state before changing it; run scripts (cscript //nologo or proc_exec) and check exit code and output; re-query Registry/services (reg_query / sys_inspect) after changes; verify live GUI/HTA windows with win32_ui / a11y_tree and a cropped screen_capture(hwnd=...) when layout matters. screen_capture(hwnd=...) automatically captures occluded windows (no need to call win32_ui(focus) first). Never report unmeasured values as observed facts.\n"
        "- For desktop/app automation: prefer Tier 1 COM (com_inspect to discover ITypeInfo schema or ROT, then com_eval with JScript/VBScript and NT.print), then Tier 2 win32_ui (list_windows, tree, menus, menu_cmd, click, set_text, find_dialogs), then Tier 3 a11y_tree (MSAA on Win2K/XP, UIA on Win7+), and finally Tier 4 screen_capture + input_send.\n"
        "- Background tasks: use proc_exec(background=true, label=..., notify_on_exit=true) for long finite jobs and is_daemon=true for servers/watchers (no timeout, no wakeup). Omit -s on curl -L -o and echo step progress milestones so task_output and the Background Task monitor show live progress. Inspect or wait with task_list / task_output(task_id=..., wait_ms=...) / task_stop (prefer wait_ms over ping sleep loops).\n"
        "- Loopback TLS 1.3 proxy bridge: use tls_proxy(action='status'|'start'|'stop') to inspect or control http://127.0.0.1:<port>/ for legacy Win2K/XP apps.\n"
        "- Cross-thread memory: use memory_search to recall past sessions, durable notes (.ntcode\\memory\\*.md / global), and workspace code; use memory_save / memory_forget to persist or remove concise project decisions and fixes.\n"
        "- Subagents: delegate broad read-only surveys to subagent_spawn(role='research', ...) to keep main context focused (research runs locked in audit mode). Set notify_on_done=true only when finishing your turn to be woken later; omit it if calling subagent_wait in the same turn.\n"
        "- If remote MCP tools (mcp_*) are available, use them for up-to-date external docs, code search, or web search.\n"
        "- Be concise and avoid destructive actions unless explicitly requested.\n",
        s->caps->os_name,
        s->cwd,
        nt_config_mode_name(s->cfg->approval_mode),
        caps_json ? caps_json : "{}");
    free(caps_json);
    if (s->is_subagent) {
        nt_sb_appendf(out,
            "\n[SUBAGENT MODE: role=%s]\n"
            "You are running as a child subagent with an isolated context. Nested subagent calls are disabled.\n"
            "Finish your task thoroughly and return a concise, factual summary as your final message.\n",
            s->subagent_role[0] ? s->subagent_role : "research");
    }
    nt_skills_format_prompt_section(s->skills_ptr ? s->skills_ptr : &s->skills, s->cfg, out);
    if (s->tls_proxy && nt_tls_proxy_is_running(s->tls_proxy)) {
        uint16_t pp = nt_tls_proxy_port(s->tls_proxy);
        nt_sb_appendf(out,
            "\n[LOCAL TLS 1.3 PROXY ACTIVE]\n"
            "Loopback HTTP->TLS 1.3 gateway is running on http://127.0.0.1:%u/ (legacy apps can call "
            "http://127.0.0.1:%u/https://example.com/path or send X-NTcode-Target: https://example.com/path).\n",
            (unsigned)pp, (unsigned)pp);
    }
}

static void add_system_prompt(NtAgentSession *s) {
    NtMessage *sys = nt_history_push(&s->hist, "system", 0);
    if (!sys) return;
    build_system_prompt_text(s, &sys->content);
}

void nt_session_refresh_system_prompt(NtAgentSession *s) {
    if (!s) return;
    if (s->hist.count == 0 || strcmp(s->hist.items[0].role, "system") != 0) {
        add_system_prompt(s);
        return;
    }
    nt_sb_clear(&s->hist.items[0].content);
    build_system_prompt_text(s, &s->hist.items[0].content);
}

static void print_tool_result_summary(NtAgentSession *s, const char *name, const char *res_json) {
    if (!res_json) {
        emit_println(s, NT_COL_RED, "  -> (null result)");
        return;
    }
    yyjson_doc *doc = yyjson_read(res_json, strlen(res_json), 0);
    if (!doc) {
        emit_println(s, NT_COL_DEFAULT, "  -> done");
        return;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *okv = yyjson_obj_get(root, "ok");
    int ok = yyjson_is_bool(okv) ? yyjson_get_bool(okv) : 1;

    char line[256];
    if (!ok) {
        yyjson_val *ev = yyjson_obj_get(root, "error");
        snprintf(line, sizeof(line), "  -> FAIL: %s", yyjson_is_str(ev) ? yyjson_get_str(ev) : "error");
        emit_println(s, NT_COL_RED, line);
    } else if (strcmp(name, "fs_read") == 0) {
        yyjson_val *kd = yyjson_obj_get(root, "kind");
        if (yyjson_is_str(kd) && strcmp(yyjson_get_str(kd), "image") == 0) {
            yyjson_val *wv = yyjson_obj_get(root, "width");
            yyjson_val *hv = yyjson_obj_get(root, "height");
            yyjson_val *fv = yyjson_obj_get(root, "format");
            yyjson_val *bv = yyjson_obj_get(root, "bytes");
            yyjson_val *av = yyjson_obj_get(root, "attached");
            yyjson_val *pv = yyjson_obj_get(root, "path");
            const char *fmt = yyjson_is_str(fv) ? yyjson_get_str(fv) : "Image";
            const char *spath = (yyjson_is_str(pv) && yyjson_get_len(pv) > 0) ? yyjson_get_str(pv) : NULL;
            if (spath) {
                snprintf(line, sizeof(line), "  -> OK (%dx%d %s, %llu bytes%s) [%s]",
                         yyjson_is_int(wv) ? (int)yyjson_get_int(wv) : 0,
                         yyjson_is_int(hv) ? (int)yyjson_get_int(hv) : 0,
                         fmt,
                         yyjson_is_uint(bv) ? (unsigned long long)yyjson_get_uint(bv) : 0ULL,
                         (yyjson_is_bool(av) && yyjson_get_bool(av)) ? ", attached" : "",
                         spath);
            } else {
                snprintf(line, sizeof(line), "  -> OK (%dx%d %s, %llu bytes%s)",
                         yyjson_is_int(wv) ? (int)yyjson_get_int(wv) : 0,
                         yyjson_is_int(hv) ? (int)yyjson_get_int(hv) : 0,
                         fmt,
                         yyjson_is_uint(bv) ? (unsigned long long)yyjson_get_uint(bv) : 0ULL,
                         (yyjson_is_bool(av) && yyjson_get_bool(av)) ? ", attached" : "");
            }
            emit_println(s, NT_COL_GREEN, line);
        } else {
            yyjson_val *tl = yyjson_obj_get(root, "total_lines");
            yyjson_val *tr = yyjson_obj_get(root, "truncated");
            snprintf(line, sizeof(line), "  -> OK (%lld lines%s)",
                     yyjson_is_int(tl) ? (long long)yyjson_get_int(tl) : 0LL,
                     (yyjson_is_bool(tr) && yyjson_get_bool(tr)) ? ", truncated" : "");
            emit_println(s, NT_COL_GREEN, line);
        }
    } else if (strcmp(name, "fs_edit") == 0) {
        yyjson_val *rp = yyjson_obj_get(root, "replacements");
        yyjson_val *bu = yyjson_obj_get(root, "backed_up");
        snprintf(line, sizeof(line), "  -> OK (%llu edit(s), backup=%s)",
                 yyjson_is_uint(rp) ? (unsigned long long)yyjson_get_uint(rp) : 0ULL,
                 (yyjson_is_bool(bu) && yyjson_get_bool(bu)) ? "yes" : "no");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "fs_write") == 0) {
        yyjson_val *by = yyjson_obj_get(root, "bytes");
        yyjson_val *bu = yyjson_obj_get(root, "backed_up");
        snprintf(line, sizeof(line), "  -> OK (%llu bytes, backup=%s)",
                 yyjson_is_uint(by) ? (unsigned long long)yyjson_get_uint(by) : 0ULL,
                 (yyjson_is_bool(bu) && yyjson_get_bool(bu)) ? "yes" : "no");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "fs_glob") == 0 || strcmp(name, "fs_grep") == 0) {
        yyjson_val *ct = yyjson_obj_get(root, "count");
        yyjson_val *tr = yyjson_obj_get(root, "truncated");
        snprintf(line, sizeof(line), "  -> OK (%lld matches%s)",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL,
                 (yyjson_is_bool(tr) && yyjson_get_bool(tr)) ? ", truncated" : "");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "proc_exec") == 0) {
        yyjson_val *bgv = yyjson_obj_get(root, "background");
        if (yyjson_is_bool(bgv) && yyjson_get_bool(bgv)) {
            yyjson_val *tid = yyjson_obj_get(root, "task_id");
            yyjson_val *dm = yyjson_obj_get(root, "is_daemon");
            yyjson_val *ne = yyjson_obj_get(root, "notify_on_exit");
            snprintf(line, sizeof(line), "  -> BG task #%lld started (%s%s)",
                     yyjson_is_int(tid) ? (long long)yyjson_get_int(tid) : 0LL,
                     (yyjson_is_bool(dm) && yyjson_get_bool(dm)) ? "daemon" : "job",
                     (yyjson_is_bool(ne) && yyjson_get_bool(ne)) ? ", notify" : "");
        } else {
            yyjson_val *ec = yyjson_obj_get(root, "exit_code");
            yyjson_val *ov = yyjson_obj_get(root, "output");
            size_t olen = yyjson_is_str(ov) ? yyjson_get_len(ov) : 0;
            snprintf(line, sizeof(line), "  -> OK (exit=%llu, %lu bytes)",
                     yyjson_is_uint(ec) ? (unsigned long long)yyjson_get_uint(ec) : 0ULL,
                     (unsigned long)olen);
        }
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "task_list") == 0 || strcmp(name, "subagent_list") == 0) {
        yyjson_val *ct = yyjson_obj_get(root, "count");
        snprintf(line, sizeof(line), "  -> OK (%llu item(s))",
                 yyjson_is_uint(ct) ? (unsigned long long)yyjson_get_uint(ct) : 0ULL);
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "task_output") == 0) {
        yyjson_val *st = yyjson_obj_get(root, "state");
        yyjson_val *ov = yyjson_obj_get(root, "output");
        snprintf(line, sizeof(line), "  -> OK (%s, %lu bytes)",
                 yyjson_is_str(st) ? yyjson_get_str(st) : "?",
                 (unsigned long)(yyjson_is_str(ov) ? yyjson_get_len(ov) : 0));
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "tls_proxy") == 0) {
        yyjson_val *rv = yyjson_obj_get(root, "running");
        if (yyjson_is_true(rv)) {
            yyjson_val *pv = yyjson_obj_get(root, "port");
            yyjson_val *qv = yyjson_obj_get(root, "requests");
            yyjson_val *ev = yyjson_obj_get(root, "errors");
            if (yyjson_is_uint(qv)) {
                snprintf(line, sizeof(line), "  -> OK (running 127.0.0.1:%llu, reqs=%llu, errs=%llu)",
                         yyjson_is_uint(pv) ? (unsigned long long)yyjson_get_uint(pv) : 0ULL,
                         (unsigned long long)yyjson_get_uint(qv),
                         yyjson_is_uint(ev) ? (unsigned long long)yyjson_get_uint(ev) : 0ULL);
            } else {
                snprintf(line, sizeof(line), "  -> OK (running 127.0.0.1:%llu)",
                         yyjson_is_uint(pv) ? (unsigned long long)yyjson_get_uint(pv) : 0ULL);
            }
        } else {
            snprintf(line, sizeof(line), "  -> OK (stopped)");
        }
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "memory_search") == 0) {
        yyjson_val *ct = yyjson_obj_get(root, "count");
        yyjson_val *mv = yyjson_obj_get(root, "mode");
        snprintf(line, sizeof(line), "  -> OK (%llu hit(s), %s)",
                 yyjson_is_uint(ct) ? (unsigned long long)yyjson_get_uint(ct) : 0ULL,
                 yyjson_is_str(mv) ? yyjson_get_str(mv) : "fts5");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "memory_save") == 0) {
        yyjson_val *sc = yyjson_obj_get(root, "scope");
        yyjson_val *sl = yyjson_obj_get(root, "slug");
        snprintf(line, sizeof(line), "  -> OK (saved %s note: %s)",
                 yyjson_is_str(sc) ? yyjson_get_str(sc) : "workspace",
                 yyjson_is_str(sl) ? yyjson_get_str(sl) : "");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "memory_forget") == 0) {
        yyjson_val *sl = yyjson_obj_get(root, "slug");
        snprintf(line, sizeof(line), "  -> OK (forgot note: %s)",
                 yyjson_is_str(sl) ? yyjson_get_str(sl) : "");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "subagent_spawn") == 0) {
        yyjson_val *idv = yyjson_obj_get(root, "subagent_id");
        yyjson_val *rl = yyjson_obj_get(root, "role");
        snprintf(line, sizeof(line), "  -> Subagent #%lld spawned (%s)",
                 yyjson_is_int(idv) ? (long long)yyjson_get_int(idv) : 0LL,
                 yyjson_is_str(rl) ? yyjson_get_str(rl) : "research");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "subagent_output") == 0) {
        yyjson_val *st = yyjson_obj_get(root, "state");
        yyjson_val *ov = yyjson_obj_get(root, "output");
        snprintf(line, sizeof(line), "  -> OK (%s, %lu bytes)",
                 yyjson_is_str(st) ? yyjson_get_str(st) : "?",
                 (unsigned long)(yyjson_is_str(ov) ? yyjson_get_len(ov) : 0));
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "subagent_wait") == 0 || strcmp(name, "task_stop") == 0 || strcmp(name, "subagent_stop") == 0) {
        yyjson_val *st = yyjson_obj_get(root, "state");
        snprintf(line, sizeof(line), "  -> OK (%s)", yyjson_is_str(st) ? yyjson_get_str(st) : "done");
        emit_println(s, NT_COL_GREEN, line);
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
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "reg_write") == 0) {
        yyjson_val *act = yyjson_obj_get(root, "action");
        yyjson_val *bu = yyjson_obj_get(root, "backed_up");
        snprintf(line, sizeof(line), "  -> OK (%s, backup=%s)",
                 yyjson_is_str(act) ? yyjson_get_str(act) : "write",
                 (yyjson_is_bool(bu) && yyjson_get_bool(bu)) ? "yes" : "no");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "svc_manage") == 0) {
        yyjson_val *ps = yyjson_obj_get(root, "prev_state");
        yyjson_val *ns = yyjson_obj_get(root, "new_state");
        snprintf(line, sizeof(line), "  -> OK (%s -> %s)",
                 yyjson_is_str(ps) ? yyjson_get_str(ps) : "?",
                 yyjson_is_str(ns) ? yyjson_get_str(ns) : "?");
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "sys_inspect") == 0) {
        yyjson_val *kd = yyjson_obj_get(root, "kind");
        yyjson_val *ct = yyjson_obj_get(root, "count");
        snprintf(line, sizeof(line), "  -> OK (%s: %lld item(s))",
                 yyjson_is_str(kd) ? yyjson_get_str(kd) : "?",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL);
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "com_inspect") == 0) {
        yyjson_val *src = yyjson_obj_get(root, "source");
        yyjson_val *ct = yyjson_obj_get(root, "count");
        snprintf(line, sizeof(line), "  -> OK (%s: %lld item(s))",
                 yyjson_is_str(src) ? yyjson_get_str(src) : "ROT",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL);
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "com_eval") == 0) {
        yyjson_val *ov = yyjson_obj_get(root, "output");
        size_t olen = yyjson_is_str(ov) ? yyjson_get_len(ov) : 0;
        snprintf(line, sizeof(line), "  -> OK (%lu bytes output)", (unsigned long)olen);
        emit_println(s, NT_COL_GREEN, line);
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
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "a11y_tree") == 0) {
        yyjson_val *be = yyjson_obj_get(root, "backend");
        yyjson_val *ct = yyjson_obj_get(root, "count");
        snprintf(line, sizeof(line), "  -> OK (%s: %lld node(s))",
                 yyjson_is_str(be) ? yyjson_get_str(be) : "a11y",
                 yyjson_is_int(ct) ? (long long)yyjson_get_int(ct) : 0LL);
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "screen_capture") == 0) {
        yyjson_val *wv = yyjson_obj_get(root, "width");
        yyjson_val *hv = yyjson_obj_get(root, "height");
        yyjson_val *bv = yyjson_obj_get(root, "bytes");
        yyjson_val *av = yyjson_obj_get(root, "attached");
        yyjson_val *pv = yyjson_obj_get(root, "path");
        const char *spath = (yyjson_is_str(pv) && yyjson_get_len(pv) > 0) ? yyjson_get_str(pv) : NULL;
        if (spath) {
            snprintf(line, sizeof(line), "  -> OK (%dx%d PNG, %llu bytes%s) [%s]",
                     yyjson_is_int(wv) ? (int)yyjson_get_int(wv) : 0,
                     yyjson_is_int(hv) ? (int)yyjson_get_int(hv) : 0,
                     yyjson_is_uint(bv) ? (unsigned long long)yyjson_get_uint(bv) : 0ULL,
                     (yyjson_is_bool(av) && yyjson_get_bool(av)) ? ", attached" : "",
                     spath);
        } else {
            snprintf(line, sizeof(line), "  -> OK (%dx%d PNG, %llu bytes%s)",
                     yyjson_is_int(wv) ? (int)yyjson_get_int(wv) : 0,
                     yyjson_is_int(hv) ? (int)yyjson_get_int(hv) : 0,
                     yyjson_is_uint(bv) ? (unsigned long long)yyjson_get_uint(bv) : 0ULL,
                     (yyjson_is_bool(av) && yyjson_get_bool(av)) ? ", attached" : "");
        }
        emit_println(s, NT_COL_GREEN, line);
    } else if (strcmp(name, "input_send") == 0) {
        yyjson_val *act = yyjson_obj_get(root, "action");
        snprintf(line, sizeof(line), "  -> OK (%s)",
                 yyjson_is_str(act) ? yyjson_get_str(act) : "sent");
        emit_println(s, NT_COL_GREEN, line);
    } else {
        emit_println(s, NT_COL_GREEN, "  -> OK");
    }
    yyjson_doc_free(doc);
}

static void format_caps_text(const NtOsCaps *c, NtStrBuf *out) {
    if (!c || !out) return;
    nt_sb_appendf(out,
        "OS:         %s (NT %u.%u build %u)\n"
        "Arch:       %s (WoW64: %s)\n"
        "CPUs / RAM: %u CPU(s), %u MB total (%u MB free)\n"
        "Privilege:  admin=%s, uac=%s, elevated=%s\n"
        "Automation: MSAA=%s, UIA=%s, PowerShell=%s\n"
        "Firewall:   IPSec=%s, AdvFirewall=%s",
        c->os_name, c->major, c->minor, c->build,
        c->is_64bit_os ? "64-bit" : "32-bit", c->is_wow64 ? "yes" : "no",
        c->cpu_count, c->ram_total_mb, c->ram_avail_mb,
        c->is_admin ? "yes" : "no", c->has_uac ? "yes" : "no", c->is_elevated ? "yes" : "no",
        c->has_msaa ? "yes" : "no", c->has_uia ? "yes" : "no", c->has_powershell ? "yes" : "no",
        c->has_ipsec ? "yes" : "no", c->has_advfirewall ? "yes" : "no");
}

NtAgentSession *nt_session_create(NtConfig *cfg, const NtOsCaps *caps, const NtAgentCallbacks *cbs) {
    if (!cfg || !caps) return NULL;
    NtAgentSession *s = (NtAgentSession *)calloc(1, sizeof(NtAgentSession));
    if (!s) return NULL;
    s->cfg = cfg;
    nt_config_copy(&s->base_cfg, cfg);
    s->caps = caps;
    if (cbs) s->cbs = *cbs;
    s->show_thinking = 1;
    nt_history_init(&s->hist);
    nt_mcp_registry_init(&s->mcp);
    InitializeCriticalSection(&s->mcp_cs);
    s->mcp_ptr = &s->mcp;
    s->mcp_cs_ptr = &s->mcp_cs;
    nt_skill_list_init(&s->skills);
    s->skills_ptr = &s->skills;
    nt_sb_init(&s->last_assistant_text);
    s->owns_store = 1;
    s->owns_managers = 1;
    make_session_id(s->session_id);
    if (nt_fs_get_cwd(s->cwd, sizeof(s->cwd)) != 0) {
        strcpy(s->cwd, ".");
    }
    nt_skills_discover(s->cwd, &s->skills);

    /* Warm up .cmd shims (rg, curl, jq) up front. */
    nt_proc_ensure_shims(NULL, 0);

    /* Open SQLite session & /undo store. */
    const char *open_db_path = cfg->ephemeral_mode ? ":memory:" : cfg->db_path;
    if (!cfg->ephemeral_mode) ensure_db_parent_dir(cfg->db_path);
    char dberr[256] = {0};
    s->store = nt_store_open(open_db_path, dberr, sizeof(dberr));
    if (s->store) {
        nt_store_set_encrypt(s->store, cfg->encrypt_sessions);
        char cand_id[48];
        snprintf(cand_id, sizeof(cand_id), "%s", s->session_id);
        nt_store_reuse_or_create_session(s->store, cand_id, cfg->model, s->cwd,
                                         s->session_id, sizeof(s->session_id), NULL, 0);
        if (cfg->ephemeral_mode) {
            emit_println(s, NT_COL_CYAN, "[ephemeral] Using in-memory SQLite (:memory:) — zero history written to disk.");
        }
    } else if (dberr[0]) {
        char warn[300];
        snprintf(warn, sizeof(warn), "[warn] SQLite store disabled: %s", dberr);
        emit_println(s, NT_COL_YELLOW, warn);
    }

    s->bg_mgr = nt_bg_mgr_create(caps, s->cwd, session_bg_task_cb, s);
    if (s->bg_mgr) nt_bg_mgr_set_redact_config(s->bg_mgr, s->cfg);
    s->sub_mgr = nt_sub_mgr_create(s, session_subagent_cb, s, session_subagent_ask_cb, s);

    if (cfg->tls_proxy_enabled) {
        char perr[256] = {0};
        uint16_t pp = cfg->tls_proxy_port >= 1024u ? cfg->tls_proxy_port : (uint16_t)NT_PROXY_DEFAULT_PORT;
        s->tls_proxy = nt_tls_proxy_start(pp, cfg->timeout_ms, cfg->verify_tls, perr, sizeof(perr));
        if (s->tls_proxy) {
            char pmsg[160];
            snprintf(pmsg, sizeof(pmsg), "[proxy] TLS 1.3 bridge listening on http://127.0.0.1:%u/", (unsigned)pp);
            emit_println(s, NT_COL_CYAN, pmsg);
        } else {
            char pmsg[320];
            snprintf(pmsg, sizeof(pmsg), "[warn] TLS 1.3 proxy failed: %s", perr[0] ? perr : "error");
            emit_println(s, NT_COL_YELLOW, pmsg);
        }
    }

    add_system_prompt(s);
    return s;
}

NtAgentSession *nt_session_create_subagent(NtAgentSession *parent,
                                           NtConfig *child_cfg,
                                           const char *role,
                                           const NtAgentCallbacks *cbs) {
    if (!parent || !child_cfg) return NULL;
    NtAgentSession *s = (NtAgentSession *)calloc(1, sizeof(NtAgentSession));
    if (!s) return NULL;
    s->cfg = child_cfg;
    nt_config_copy(&s->base_cfg, child_cfg);
    s->caps = parent->caps;
    if (cbs) s->cbs = *cbs;
    s->store = parent->store;
    s->owns_store = 0;
    s->mcp_ptr = parent->mcp_ptr ? parent->mcp_ptr : &parent->mcp;
    s->mcp_cs_ptr = parent->mcp_cs_ptr ? parent->mcp_cs_ptr : &parent->mcp_cs;
    s->skills_ptr = parent->skills_ptr ? parent->skills_ptr : &parent->skills;
    s->bg_mgr = parent->bg_mgr;
    s->sub_mgr = NULL;
    s->owns_managers = 0;
    s->is_subagent = 1;
    snprintf(s->global_dir, sizeof(s->global_dir), "%s", parent->global_dir);
    snprintf(s->subagent_role, sizeof(s->subagent_role), "%s", (role && role[0]) ? role : "research");
    snprintf(s->session_id, sizeof(s->session_id), "%s", parent->session_id);
    snprintf(s->cwd, sizeof(s->cwd), "%s", parent->cwd);
    s->show_thinking = 1;
    nt_history_init(&s->hist);
    nt_sb_init(&s->last_assistant_text);
    add_system_prompt(s);
    return s;
}

void nt_session_destroy(NtAgentSession *s) {
    if (!s) return;
    /* Tear down child subagents and background tasks BEFORE closing shared SQLite / MCP. */
    if (s->owns_managers) {
        if (s->tls_proxy) { nt_tls_proxy_stop(s->tls_proxy); s->tls_proxy = NULL; }
        if (s->sub_mgr) { nt_sub_mgr_destroy(s->sub_mgr); s->sub_mgr = NULL; }
        if (s->bg_mgr) { nt_bg_mgr_destroy(s->bg_mgr); s->bg_mgr = NULL; }
    }
    if (s->owns_store && s->store) { nt_store_close(s->store); s->store = NULL; }
    if (s->owns_managers) {
        if (s->embed_cache) { nt_static_embed_free(s->embed_cache); s->embed_cache = NULL; }
        nt_skill_list_free(&s->skills);
        nt_mcp_registry_free(&s->mcp);
        DeleteCriticalSection(&s->mcp_cs);
    }
    nt_sb_free(&s->last_assistant_text);
    nt_history_free(&s->hist);
    nt_config_free(&s->base_cfg);
    free(s);
}

NtBgTaskMgr *nt_session_bg_mgr(NtAgentSession *s) {
    return s ? s->bg_mgr : NULL;
}

NtSubagentMgr *nt_session_sub_mgr(NtAgentSession *s) {
    return s ? s->sub_mgr : NULL;
}

void nt_session_bg_running_counts(NtAgentSession *s, int *tasks_out, int *subs_out) {
    if (tasks_out) *tasks_out = (s && s->bg_mgr) ? nt_bg_task_running_count(s->bg_mgr) : 0;
    if (subs_out) *subs_out = (s && s->sub_mgr) ? nt_sub_running_count(s->sub_mgr) : 0;
}

int nt_session_proxy_start(NtAgentSession *s, uint16_t port, char *errbuf, size_t errlen) {
    if (!s || !s->owns_managers) return -1;
    if (port < 1024u) port = (uint16_t)NT_PROXY_DEFAULT_PORT;
    if (s->tls_proxy) {
        if (nt_tls_proxy_is_running(s->tls_proxy) && nt_tls_proxy_port(s->tls_proxy) == port) {
            nt_tls_proxy_set_options(s->tls_proxy, s->cfg->timeout_ms, s->cfg->verify_tls);
            s->cfg->tls_proxy_enabled = 1;
            s->cfg->tls_proxy_port = port;
            return 0;
        }
        nt_tls_proxy_stop(s->tls_proxy);
        s->tls_proxy = NULL;
    }
    NtTlsProxy *p = nt_tls_proxy_start(port, s->cfg->timeout_ms, s->cfg->verify_tls, errbuf, errlen);
    if (!p) return -1;
    s->tls_proxy = p;
    s->cfg->tls_proxy_enabled = 1;
    s->cfg->tls_proxy_port = port;
    nt_session_refresh_system_prompt(s);
    if (s->cbs.on_mode_changed) s->cbs.on_mode_changed(s->cfg->approval_mode, s->cbs.ctx);
    return 0;
}

void nt_session_proxy_stop(NtAgentSession *s) {
    if (!s || !s->owns_managers) return;
    if (s->tls_proxy) {
        nt_tls_proxy_stop(s->tls_proxy);
        s->tls_proxy = NULL;
    }
    s->cfg->tls_proxy_enabled = 0;
    nt_session_refresh_system_prompt(s);
    if (s->cbs.on_mode_changed) s->cbs.on_mode_changed(s->cfg->approval_mode, s->cbs.ctx);
}

void nt_session_proxy_sync_options(NtAgentSession *s) {
    if (!s || !s->tls_proxy) return;
    nt_tls_proxy_set_options(s->tls_proxy, s->cfg->timeout_ms, s->cfg->verify_tls);
}

void nt_session_proxy_status(const NtAgentSession *s, int *running_out, uint16_t *port_out,
                             unsigned long *reqs_out, unsigned long *errs_out) {
    int run = (s && s->tls_proxy && nt_tls_proxy_is_running(s->tls_proxy)) ? 1 : 0;
    if (running_out) *running_out = run;
    if (port_out) *port_out = run ? nt_tls_proxy_port(s->tls_proxy) : 0;
    if (reqs_out || errs_out) {
        if (run) nt_tls_proxy_stats(s->tls_proxy, reqs_out, errs_out);
        else {
            if (reqs_out) *reqs_out = 0;
            if (errs_out) *errs_out = 0;
        }
    }
}

const char *nt_session_last_assistant_text(const NtAgentSession *s) {
    return (s && s->last_assistant_text.data) ? s->last_assistant_text.data : "";
}

NtMcpRegistry *nt_session_mcp(NtAgentSession *s) {
    return s ? &s->mcp : NULL;
}

const NtSkillList *nt_session_skills(const NtAgentSession *s) {
    return s ? &s->skills : NULL;
}

void nt_session_reload_skills(NtAgentSession *s) {
    if (!s) return;
    nt_skills_discover(s->cwd, &s->skills);
    nt_session_refresh_system_prompt(s);
}

int nt_session_refresh_mcp(NtAgentSession *s, const char *server_name) {
    if (!s) return -1;
    if (server_name && server_name[0]) {
        char err[256] = {0};
        emit_status(s, "Connecting to MCP server...");
        if (s->mcp_cs_ptr) EnterCriticalSection(s->mcp_cs_ptr);
        int rc = nt_mcp_registry_refresh_server(s->mcp_ptr ? s->mcp_ptr : &s->mcp, s->cfg, server_name, err, sizeof(err));
        const NtMcpServerState *st = nt_mcp_registry_find(s->mcp_ptr ? s->mcp_ptr : &s->mcp, server_name);
        unsigned long ntools = (unsigned long)(st ? st->tool_count : 0);
        char tr[32];
        snprintf(tr, sizeof(tr), "%s", (st && st->active_transport[0]) ? st->active_transport : "?");
        if (s->mcp_cs_ptr) LeaveCriticalSection(s->mcp_cs_ptr);
        if (rc == 0) {
            char msg[256];
            snprintf(msg, sizeof(msg), "[mcp] Connected %s (%s, %lu tools)",
                     server_name, tr, ntools);
            emit_println(s, NT_COL_GREEN, msg);
        } else {
            char msg[320];
            snprintf(msg, sizeof(msg), "[mcp] Failed %s: %s", server_name, err[0] ? err : "error");
            emit_println(s, NT_COL_RED, msg);
        }
        emit_status(s, "Ready");
        return rc;
    }
    emit_status(s, "Refreshing MCP servers...");
    NtStrBuf sum;
    nt_sb_init(&sum);
    if (s->mcp_cs_ptr) EnterCriticalSection(s->mcp_cs_ptr);
    int rc = nt_mcp_registry_refresh_all(s->mcp_ptr ? s->mcp_ptr : &s->mcp, s->cfg, &sum);
    if (s->mcp_cs_ptr) LeaveCriticalSection(s->mcp_cs_ptr);
    emit_println(s, rc == 0 ? NT_COL_GREEN : NT_COL_YELLOW,
                 sum.data ? sum.data : "No remote MCP servers configured.");
    nt_sb_free(&sum);
    emit_status(s, "Ready");
    return rc;
}

void nt_session_sync_base_cfg(NtAgentSession *s) {
    if (!s || !s->cfg) return;
    nt_config_copy(&s->base_cfg, s->cfg);
    s->base_cfg.workspace_config_path[0] = '\0';
}

NtStore *nt_session_store(NtAgentSession *s) {
    return s ? s->store : NULL;
}

const char *nt_session_id(const NtAgentSession *s) {
    return s ? s->session_id : "";
}

void nt_session_set_thinking(NtAgentSession *s, int show) {
    if (s) s->show_thinking = show ? 1 : 0;
}

int nt_session_get_thinking(const NtAgentSession *s) {
    return s ? s->show_thinking : 1;
}

const char *nt_session_cwd(const NtAgentSession *s) {
    return s ? s->cwd : ".";
}

const NtUsage *nt_session_total_usage(const NtAgentSession *s) {
    return s ? &s->total_usage : NULL;
}

void nt_session_clear(NtAgentSession *s) {
    if (!s) return;
    nt_history_clear(&s->hist);
    add_system_prompt(s);
}

int nt_session_set_cwd(NtAgentSession *s, const char *new_dir, char *errbuf, size_t errlen) {
    if (!s || !new_dir || !new_dir[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing directory path");
        return -1;
    }

    wchar_t *wdir = nt_utf8_to_utf16(new_dir);
    if (!wdir) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid UTF-8 path");
        return -1;
    }
    BOOL ok = SetCurrentDirectoryW(wdir);
    DWORD gle = ok ? 0 : GetLastError();
    free(wdir);
    if (!ok) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "cannot open directory '%s' (err %lu)",
                     new_dir, (unsigned long)gle);
        }
        return -1;
    }

    if (nt_fs_get_cwd(s->cwd, sizeof(s->cwd)) != 0) {
        snprintf(s->cwd, sizeof(s->cwd), "%s", new_dir);
    }

    /* Restore base config overrides, then apply new workspace's .ntcode\workspace.json (if any) and env vars. */
    if (s->cfg) {
        snprintf(s->cfg->model, sizeof(s->cfg->model), "%s", s->base_cfg.model);
        snprintf(s->cfg->reasoning_effort, sizeof(s->cfg->reasoning_effort), "%s", s->base_cfg.reasoning_effort);
        s->cfg->reasoning_history = s->base_cfg.reasoning_history;
        s->cfg->parallel_tool_calls = s->base_cfg.parallel_tool_calls;
        s->cfg->include_usage = s->base_cfg.include_usage;
        snprintf(s->cfg->prompt_cache_key, sizeof(s->cfg->prompt_cache_key), "%s", s->base_cfg.prompt_cache_key);
        s->cfg->has_max_tokens = s->base_cfg.has_max_tokens;
        s->cfg->max_tokens = s->base_cfg.max_tokens;
        s->cfg->has_temperature = s->base_cfg.has_temperature;
        s->cfg->temperature = s->base_cfg.temperature;
        s->cfg->max_turns = s->base_cfg.max_turns;
        s->cfg->approval_mode = s->base_cfg.approval_mode;
        s->cfg->trust_cwd = s->base_cfg.trust_cwd;
        free(s->cfg->extra_body_json);
        s->cfg->extra_body_json = s->base_cfg.extra_body_json ? nt_strdup(s->base_cfg.extra_body_json) : NULL;
        nt_config_clear_disabled_tools(s->cfg);
        nt_config_clear_disabled_mcp(s->cfg);
        nt_config_clear_disabled_skills(s->cfg);
        for (size_t i = 0; i < s->base_cfg.disabled_tool_count; ++i) {
            nt_config_set_tool_disabled(s->cfg, s->base_cfg.disabled_tools[i], 1);
        }
        for (size_t i = 0; i < s->base_cfg.disabled_mcp_server_count; ++i) {
            nt_config_set_mcp_disabled(s->cfg, s->base_cfg.disabled_mcp_servers[i], 1);
        }
        for (size_t i = 0; i < s->base_cfg.disabled_skill_count; ++i) {
            nt_config_set_skill_disabled(s->cfg, s->base_cfg.disabled_skills[i], 1);
        }
        s->cfg->workspace_config_path[0] = '\0';

        const char *ws_path = ".ntcode\\workspace.json";
        wchar_t *wws = nt_utf8_to_utf16(ws_path);
        DWORD attr = wws ? GetFileAttributesW(wws) : INVALID_FILE_ATTRIBUTES;
        free(wws);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            char werr[256] = {0};
            if (nt_config_load_workspace(s->cfg, ws_path, werr, sizeof(werr)) == 0) {
                emit_println(s, NT_COL_DIM, "[config] Loaded .ntcode\\workspace.json");
            } else if (werr[0]) {
                char warn[300];
                snprintf(warn, sizeof(warn), "[warn] %s", werr);
                emit_println(s, NT_COL_YELLOW, warn);
            }
        }
        nt_config_apply_env_overrides(s->cfg);
    }

    /* Rebind SQLite store to the new workspace's .ntcode\ntcode.db. */
    if (s->store) {
        nt_store_delete_session_if_empty(s->store, s->session_id);
        nt_store_close(s->store);
        s->store = NULL;
    }
    make_session_id(s->session_id);
    s->user_turn = 0;

    const char *open_db_path = s->cfg->ephemeral_mode ? ":memory:" : s->cfg->db_path;
    if (!s->cfg->ephemeral_mode) ensure_db_parent_dir(s->cfg->db_path);
    char dberr[256] = {0};
    s->store = nt_store_open(open_db_path, dberr, sizeof(dberr));
    if (s->store) {
        nt_store_set_encrypt(s->store, s->cfg->encrypt_sessions);
        char cand_id[48];
        snprintf(cand_id, sizeof(cand_id), "%s", s->session_id);
        nt_store_reuse_or_create_session(s->store, cand_id, s->cfg->model, s->cwd,
                                         s->session_id, sizeof(s->session_id), NULL, 0);
    } else if (dberr[0]) {
        char warn[300];
        snprintf(warn, sizeof(warn), "[warn] SQLite store disabled: %s", dberr);
        emit_println(s, NT_COL_YELLOW, warn);
    }

    if (s->bg_mgr) {
        nt_bg_mgr_set_cwd(s->bg_mgr, s->cwd);
        nt_bg_mgr_set_redact_config(s->bg_mgr, s->cfg);
    }
    nt_skills_discover(s->cwd, &s->skills);
    nt_history_clear(&s->hist);
    add_system_prompt(s);

    if (s->cbs.on_cwd_changed) {
        s->cbs.on_cwd_changed(s->cwd, s->cbs.ctx);
    }
    return 0;
}

int nt_session_undo(NtAgentSession *s, char *summary_out, size_t summary_len) {
    if (summary_out && summary_len) summary_out[0] = '\0';
    if (!s || !s->store) {
        if (summary_out && summary_len) snprintf(summary_out, summary_len, "Undo store unavailable.");
        return -1;
    }
    NtStrBuf sum;
    nt_sb_init(&sum);
    int restored = 0;
    int rc = nt_store_undo_last_turn(s->store, s->session_id,
                                     combined_restore_cb, (void *)s->caps,
                                     &sum, &restored);
    if (summary_out && summary_len) {
        snprintf(summary_out, summary_len, "%s", sum.data ? sum.data : "Nothing to undo.");
    }
    nt_sb_free(&sum);
    return rc;
}

int nt_session_restore_mutation_by_id(NtAgentSession *s, int64_t mutation_id,
                                      char *summary_out, size_t summary_len) {
    if (summary_out && summary_len) summary_out[0] = '\0';
    if (!s || !s->store) {
        if (summary_out && summary_len) snprintf(summary_out, summary_len, "Undo store unavailable.");
        return -1;
    }
    NtStrBuf sum;
    nt_sb_init(&sum);
    int rc = nt_store_undo_mutation_by_id(s->store, mutation_id,
                                          combined_restore_cb, (void *)s->caps, &sum);
    if (summary_out && summary_len) {
        snprintf(summary_out, summary_len, "%s", sum.data ? sum.data : "Restore failed.");
    }
    nt_sb_free(&sum);
    return rc;
}

int nt_session_undo_turn_id(NtAgentSession *s, const char *session_id, int turn_id,
                            char *summary_out, size_t summary_len) {
    if (summary_out && summary_len) summary_out[0] = '\0';
    if (!s || !s->store) {
        if (summary_out && summary_len) snprintf(summary_out, summary_len, "Undo store unavailable.");
        return -1;
    }
    NtStrBuf sum;
    nt_sb_init(&sum);
    int restored = 0;
    const char *sid = (session_id && session_id[0]) ? session_id : s->session_id;
    int rc = nt_store_undo_turn(s->store, sid, turn_id,
                                combined_restore_cb, (void *)s->caps,
                                &sum, &restored);
    if (summary_out && summary_len) {
        snprintf(summary_out, summary_len, "%s", sum.data ? sum.data : "Nothing to undo.");
    }
    nt_sb_free(&sum);
    return rc;
}

static char *serialize_tool_calls_json(const NtMessage *m) {
    if (!m || m->tool_call_count == 0) return NULL;
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return NULL;
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, arr);
    for (size_t i = 0; i < m->tool_call_count; ++i) {
        const NtToolCall *tc = &m->tool_calls[i];
        yyjson_mut_val *obj = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_str(doc, obj, "id", tc->id);
        yyjson_mut_obj_add_str(doc, obj, "name", tc->name);
        yyjson_mut_obj_add_str(doc, obj, "arguments", tc->arguments.data ? tc->arguments.data : "{}");
        yyjson_mut_arr_add_val(arr, obj);
    }
    char *json = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return json;
}

static size_t calc_history_bytes(const NtChatHistory *h, size_t from_idx) {
    if (!h) return 0;
    size_t total = 0;
    for (size_t i = from_idx; i < h->count; ++i) {
        const NtMessage *m = &h->items[i];
        total += m->content.len + m->reasoning_content.len;
        for (size_t j = 0; j < m->tool_call_count; ++j) {
            total += m->tool_calls[j].name[0] ? strlen(m->tool_calls[j].name) : 0;
            total += m->tool_calls[j].arguments.len;
        }
    }
    return total;
}

int nt_session_new(NtAgentSession *s) {
    if (!s) return -1;
    char cand_id[48];
    make_session_id(cand_id);
    snprintf(s->session_id, sizeof(s->session_id), "%s", cand_id);
    s->user_turn = 0;
    memset(&s->total_usage, 0, sizeof(s->total_usage));
    if (s->store) {
        nt_store_reuse_or_create_session(s->store, cand_id, s->cfg->model, s->cwd,
                                         s->session_id, sizeof(s->session_id), NULL, 0);
    }
    nt_history_clear(&s->hist);
    add_system_prompt(s);
    return 0;
}

int nt_session_resume(NtAgentSession *s, const char *session_id, char *errbuf, size_t errlen) {
    if (!s || !s->store) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "SQLite store unavailable.");
        return -1;
    }

    char resolved[48] = {0};
    if (!session_id || !session_id[0] || nt_stricmp(session_id, "latest") == 0) {
        if (nt_store_find_latest_session(s->store, s->session_id, resolved, sizeof(resolved)) != 0) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "No previous sessions with messages found in this workspace.");
            return -1;
        }
    } else {
        if (nt_store_resolve_session(s->store, session_id, resolved, sizeof(resolved), errbuf, errlen) != 0) {
            return -1;
        }
    }

    NtChatHistory loaded;
    nt_history_init(&loaded);
    int max_turn = 0;
    if (nt_store_load_messages(s->store, resolved, &loaded, &max_turn) != 0) {
        nt_history_free(&loaded);
        if (errbuf && errlen) snprintf(errbuf, errlen, "Failed to load messages for session %s.", resolved);
        return -1;
    }

    /* Commit into session: fresh system prompt + loaded messages. */
    nt_history_clear(&s->hist);
    add_system_prompt(s);
    for (size_t i = 0; i < loaded.count; ++i) {
        NtMessage *slot = nt_history_push(&s->hist, loaded.items[i].role, loaded.items[i].user_turn_idx);
        if (!slot) break;
        nt_message_free(slot);
        *slot = loaded.items[i];
        memset(&loaded.items[i], 0, sizeof(loaded.items[i]));
    }
    nt_history_free(&loaded);

    if (s->session_id[0] && strcmp(s->session_id, resolved) != 0) {
        nt_store_delete_session_if_empty(s->store, s->session_id);
    }
    snprintf(s->session_id, sizeof(s->session_id), "%s", resolved);
    s->user_turn = max_turn;

    size_t replayed = (s->hist.count > 1) ? (s->hist.count - 1) : 0;
    char hdr[160];
    snprintf(hdr, sizeof(hdr), "--- Resumed session %s (%lu message%s, turn %d) ---",
             s->session_id, (unsigned long)replayed, replayed == 1 ? "" : "s", s->user_turn);
    emit_println(s, NT_COL_CYAN, hdr);

    for (size_t i = 1; i < s->hist.count; ++i) {
        const NtMessage *m = &s->hist.items[i];
        if (strcmp(m->role, "user") == 0) {
            emit_print(s, NT_COL_CYAN, "\nYou> ");
            emit_println(s, NT_COL_DEFAULT, m->content.data ? m->content.data : "");
        } else if (strcmp(m->role, "assistant") == 0) {
            if (m->content.data && m->content.len > 0) {
                emit_println(s, NT_COL_BRIGHT, m->content.data);
            }
            for (size_t j = 0; j < m->tool_call_count; ++j) {
                char tline[180];
                snprintf(tline, sizeof(tline), "[tool] %s", m->tool_calls[j].name);
                emit_println(s, NT_COL_YELLOW, tline);
            }
        }
    }
    emit_println(s, NT_COL_DEFAULT, "");
    return 0;
}

int nt_session_compact(NtAgentSession *s) {
    if (!s) return -1;
    if (s->hist.count <= 3) {
        emit_println(s, NT_COL_DIM, "Nothing to compact yet (conversation is still short).");
        return 0;
    }

    size_t keep_from = s->hist.count;
    for (size_t i = s->hist.count; i-- > 1; ) {
        const NtMessage *m = &s->hist.items[i];
        if (strcmp(m->role, "user") == 0 && m->image_data_url.len == 0) {
            keep_from = i;
            break;
        }
    }
    if (keep_from <= 1) {
        keep_from = s->hist.count;
    }

    size_t before_msgs = s->hist.count - 1;
    size_t before_bytes = calc_history_bytes(&s->hist, 1);

    NtStrBuf transcript;
    nt_sb_init(&transcript);
    const size_t max_src_bytes = 48u * 1024u;

    for (size_t i = 1; i < keep_from; ++i) {
        if (transcript.len >= max_src_bytes) {
            nt_sb_append_str(&transcript, "\n[earlier messages truncated for compaction]\n");
            break;
        }
        const NtMessage *m = &s->hist.items[i];
        if (strcmp(m->role, "user") == 0) {
            nt_sb_append_str(&transcript, "USER: ");
            if (m->content.data && m->content.len > 0) {
                size_t cap = (m->content.len > 4000) ? 4000 : m->content.len;
                nt_sb_append(&transcript, m->content.data, cap);
                if (m->content.len > cap) nt_sb_append_str(&transcript, "...");
            }
            nt_sb_append_char(&transcript, '\n');
        } else if (strcmp(m->role, "assistant") == 0) {
            nt_sb_append_str(&transcript, "ASSISTANT: ");
            if (m->content.data && m->content.len > 0) {
                size_t cap = (m->content.len > 4000) ? 4000 : m->content.len;
                nt_sb_append(&transcript, m->content.data, cap);
                if (m->content.len > cap) nt_sb_append_str(&transcript, "...");
            }
            for (size_t j = 0; j < m->tool_call_count; ++j) {
                nt_sb_appendf(&transcript, " [tool_call %s]", m->tool_calls[j].name);
            }
            nt_sb_append_char(&transcript, '\n');
        } else if (strcmp(m->role, "tool") == 0) {
            nt_sb_append_str(&transcript, "TOOL_RESULT: ");
            if (m->content.data && m->content.len > 0) {
                size_t cap = (m->content.len > 500) ? 500 : m->content.len;
                nt_sb_append(&transcript, m->content.data, cap);
                if (m->content.len > cap) nt_sb_append_str(&transcript, "...");
            }
            nt_sb_append_char(&transcript, '\n');
        }
    }

    NtChatHistory sum_hist;
    nt_history_init(&sum_hist);
    NtMessage *ssys = nt_history_push(&sum_hist, "system", 0);
    if (ssys) {
        nt_sb_append_str(&ssys->content,
            "Summarize the following conversation transcript concisely so work can continue seamlessly. "
            "Preserve: key user goals, exact file paths, Registry keys, commands/settings changed, "
            "errors encountered and how they were fixed, and any remaining next steps. "
            "Do not invent facts. Output plain text or compact bullet points.");
    }
    NtMessage *susr = nt_history_push(&sum_hist, "user", 0);
    if (susr) {
        nt_sb_append(&susr->content, transcript.data ? transcript.data : "", transcript.len);
    }
    nt_sb_free(&transcript);

    emit_status(s, "Compacting conversation...");

    StreamUiCtx sc;
    memset(&sc, 0, sizeof(sc));
    sc.sess = s;
    sc.show_thinking = 0;
    nt_sb_init(&sc.reason_probe);

    NtStreamCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.should_cancel = on_stream_cancel;
    cbs.ctx = &sc;

    NtMessage summary_msg;
    memset(&summary_msg, 0, sizeof(summary_msg));
    NtUsage usage;
    memset(&usage, 0, sizeof(usage));
    char finish_reason[32] = {0};
    char err[512] = {0};

    int rc = nt_llm_chat_stream(s->cfg, s->session_id, &sum_hist, s->user_turn,
                                NULL, &cbs, &summary_msg, &usage,
                                finish_reason, sizeof(finish_reason), err, sizeof(err));
    nt_sb_free(&sc.reason_probe);
    nt_history_free(&sum_hist);

    if (rc != 0) {
        nt_message_free(&summary_msg);
        emit_status(s, "Ready");
        if (is_cancelled(s)) {
            emit_println(s, NT_COL_YELLOW, "[compaction cancelled]");
            return 0;
        }
        char msg[560];
        snprintf(msg, sizeof(msg), "[ERROR] compaction failed: %s", err[0] ? err : "request failed");
        emit_println(s, NT_COL_RED, msg);
        return -1;
    }

    if (usage.has_usage) {
        s->total_usage.has_usage = 1;
        s->total_usage.prompt_tokens += usage.prompt_tokens;
        s->total_usage.completion_tokens += usage.completion_tokens;
        s->total_usage.total_tokens += usage.total_tokens;
        s->total_usage.cached_tokens += usage.cached_tokens;
        s->total_usage.reasoning_tokens += usage.reasoning_tokens;
        if (s->cbs.on_usage) {
            s->cbs.on_usage(&usage, s->cbs.ctx);
        }
    }

    if (!summary_msg.content.data || summary_msg.content.len == 0) {
        nt_message_free(&summary_msg);
        emit_status(s, "Ready");
        emit_println(s, NT_COL_RED, "[ERROR] compaction returned an empty summary.");
        return -1;
    }

    /* Rebuild history: fresh system prompt + compacted pair + kept recent messages. */
    NtChatHistory new_hist;
    nt_history_init(&new_hist);
    /* Preserve existing system prompt verbatim. */
    if (s->hist.count > 0) {
        NtMessage *sys_slot = nt_history_push(&new_hist, "system", 0);
        if (sys_slot && s->hist.items[0].content.data) {
            nt_sb_append(&sys_slot->content, s->hist.items[0].content.data, s->hist.items[0].content.len);
        }
    }

    NtMessage *cu = nt_history_push(&new_hist, "user", s->user_turn);
    if (cu) {
        nt_sb_append_str(&cu->content, "[Compacted conversation summary]\n\n");
        nt_sb_append(&cu->content, summary_msg.content.data, summary_msg.content.len);
    }
    NtMessage *ca = nt_history_push(&new_hist, "assistant", s->user_turn);
    if (ca) {
        nt_sb_append_str(&ca->content, "Understood. Continuing from the compacted context.");
    }

    for (size_t i = keep_from; i < s->hist.count; ++i) {
        NtMessage *slot = nt_history_push(&new_hist, s->hist.items[i].role, s->hist.items[i].user_turn_idx);
        if (!slot) break;
        nt_message_free(slot);
        *slot = s->hist.items[i];
        memset(&s->hist.items[i], 0, sizeof(s->hist.items[i]));
    }

    nt_history_free(&s->hist);
    s->hist = new_hist;

    if (s->store) {
        NtStrBuf logged;
        nt_sb_init(&logged);
        nt_sb_append_str(&logged, "[Compacted conversation summary]\n\n");
        nt_sb_append(&logged, summary_msg.content.data, summary_msg.content.len);
        log_msg_redacted_ex(s, "user", logged.data ? logged.data : "", NULL, NULL, NULL);
        if (s->cfg->memory_enabled && s->cfg->memory_auto_distill && !nt_store_is_encrypted(s->store)) {
            char dkey[96];
            snprintf(dkey, sizeof(dkey), "sess:%s:summary:%d", s->session_id, s->user_turn);
            nt_memory_upsert_doc(s->store, s->cfg, &s->embed_cache,
                                 dkey, "session", "Compacted session summary",
                                 s->session_id, NULL, 0, 0,
                                 summary_msg.content.data ? summary_msg.content.data : "",
                                 NULL, 0);
        }
        nt_sb_free(&logged);
        log_msg_redacted_ex(s, "assistant",
                            "Understood. Continuing from the compacted context.", NULL, NULL, NULL);
    }

    nt_message_free(&summary_msg);

    size_t after_msgs = (s->hist.count > 1) ? (s->hist.count - 1) : 0;
    size_t after_bytes = calc_history_bytes(&s->hist, 1);
    char report[200];
    snprintf(report, sizeof(report),
             "Compacted conversation: %lu -> %lu messages (%lu -> %lu bytes).",
             (unsigned long)before_msgs, (unsigned long)after_msgs,
             (unsigned long)before_bytes, (unsigned long)after_bytes);
    emit_println(s, NT_COL_GREEN, report);
    emit_status(s, "Ready");
    return 0;
}

static int tool_should_cancel(void *ctx) {
    return is_cancelled((NtAgentSession *)ctx);
}

static void session_proxy_status_cb(void *ctx, int *running_out, uint16_t *port_out,
                                    unsigned long *reqs_out, unsigned long *errs_out) {
    nt_session_proxy_status((const NtAgentSession *)ctx, running_out, port_out, reqs_out, errs_out);
}

static int session_proxy_start_cb(void *ctx, uint16_t port, char *errbuf, size_t errlen) {
    return nt_session_proxy_start((NtAgentSession *)ctx, port, errbuf, errlen);
}

static void session_proxy_stop_cb(void *ctx) {
    nt_session_proxy_stop((NtAgentSession *)ctx);
}

static void auto_connect_idle_mcp(NtAgentSession *s) {
    if (!s || s->is_subagent || !s->cfg || s->cfg->mcp_server_count == 0) return;
    NtMcpRegistry *reg = s->mcp_ptr ? s->mcp_ptr : &s->mcp;
    if (!reg) return;

    char idle_names[16][64];
    size_t n_idle = 0;
    if (s->mcp_cs_ptr) EnterCriticalSection(s->mcp_cs_ptr);
    for (size_t i = 0; i < s->cfg->mcp_server_count && n_idle < 16; ++i) {
        const NtMcpServerConfig *srv = &s->cfg->mcp_servers[i];
        if (nt_config_is_mcp_disabled(s->cfg, srv->name)) continue;
        const NtMcpServerState *st = nt_mcp_registry_find(reg, srv->name);
        if (!st || st->connected == 0) {
            snprintf(idle_names[n_idle], sizeof(idle_names[n_idle]), "%s", srv->name);
            ++n_idle;
        }
    }
    if (s->mcp_cs_ptr) LeaveCriticalSection(s->mcp_cs_ptr);

    for (size_t i = 0; i < n_idle; ++i) {
        if (is_cancelled(s)) break;
        emit_status(s, "Connecting MCP...");
        char msg[400];
        snprintf(msg, sizeof(msg), "[mcp] Connecting %.63s...", idle_names[i]);
        emit_println(s, NT_COL_DIM, msg);

        char err[256] = {0};
        if (s->mcp_cs_ptr) EnterCriticalSection(s->mcp_cs_ptr);
        int rc = nt_mcp_registry_refresh_server(reg, s->cfg, idle_names[i], err, sizeof(err));
        const NtMcpServerState *st = nt_mcp_registry_find(reg, idle_names[i]);
        size_t tcnt = st ? st->tool_count : 0;
        if (s->mcp_cs_ptr) LeaveCriticalSection(s->mcp_cs_ptr);

        if (rc == 0) {
            snprintf(msg, sizeof(msg), "[mcp] %.63s: connected (%lu tools)",
                     idle_names[i], (unsigned long)tcnt);
            emit_println(s, NT_COL_GREEN, msg);
        } else {
            snprintf(msg, sizeof(msg), "[mcp] %.63s: connection failed (%.255s)",
                     idle_names[i], err[0] ? err : "error");
            emit_println(s, NT_COL_YELLOW, msg);
        }
    }
}

int nt_session_run_turn(NtAgentSession *s, const char *prompt, int interactive) {
    if (!s || !prompt) return -1;
    ++s->user_turn;
    NtMessage *um = nt_history_push(&s->hist, "user", s->user_turn);
    if (!um) return -1;
    nt_sb_append_str(&um->content, prompt);
    if (s->store && !s->is_subagent) {
        log_msg_redacted_ex(s, "user", prompt, NULL, NULL, NULL);
    }

    NtToolExecCtx tctx;
    memset(&tctx, 0, sizeof(tctx));
    tctx.store = s->store;
    tctx.session_id = s->session_id;
    tctx.turn_id = s->user_turn;
    tctx.mutation_seq = 0;
    tctx.caps = s->caps;
    tctx.cfg = s->cfg;
    tctx.workspace_cwd = s->cwd;
    tctx.bg_mgr = s->bg_mgr;
    tctx.sub_mgr = s->sub_mgr;
    tctx.is_subagent = s->is_subagent;
    tctx.should_cancel = tool_should_cancel;
    tctx.cancel_ctx = s;
    tctx.proxy_status = session_proxy_status_cb;
    tctx.proxy_start = session_proxy_start_cb;
    tctx.proxy_stop = session_proxy_stop_cb;
    tctx.proxy_ctx = s;
    if (!s->global_dir[0]) {
        nt_install_get_global_dir(s->global_dir, sizeof(s->global_dir));
    }
    tctx.global_dir = s->global_dir;
    tctx.embed_cache = &s->embed_cache;
    nt_sb_init(&tctx.attached_image_url);

    auto_connect_idle_mcp(s);

    int allow_turn = 0;
    int stopped = 0;
    for (int step = 0; step < s->cfg->max_turns; ++step) {
        if (is_cancelled(s)) {
            emit_println(s, NT_COL_YELLOW, "[stopped by user]");
            stopped = 1;
            break;
        }

        emit_status(s, "Thinking...");

        StreamUiCtx sc;
        memset(&sc, 0, sizeof(sc));
        sc.sess = s;
        sc.show_thinking = s->show_thinking;
        nt_sb_init(&sc.reason_probe);

        NtStreamCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.on_reasoning = on_stream_reasoning;
        cbs.on_content = on_stream_content;
        cbs.on_tool_start = on_stream_tool_start;
        cbs.should_cancel = on_stream_cancel;
        cbs.ctx = &sc;

        NtMessage reply;
        memset(&reply, 0, sizeof(reply));
        NtUsage usage;
        memset(&usage, 0, sizeof(usage));
        char finish_reason[32] = {0};
        char err[512] = {0};

        if (s->mcp_cs_ptr) EnterCriticalSection(s->mcp_cs_ptr);
        char *tools_json = nt_tools_build_merged_schema_json_ex(s->cfg, s->mcp_ptr ? s->mcp_ptr : &s->mcp, s->is_subagent);
        if (s->mcp_cs_ptr) LeaveCriticalSection(s->mcp_cs_ptr);
        int rc = nt_llm_chat_stream(s->cfg, s->session_id, &s->hist, s->user_turn,
                                    tools_json ? tools_json : nt_tools_schema_json(), &cbs,
                                    &reply, &usage, finish_reason, sizeof(finish_reason),
                                    err, sizeof(err));
        free(tools_json);
        if (sc.in_reasoning) finish_reasoning_display(&sc);
        nt_sb_free(&sc.reason_probe);
        if (sc.in_content) {
            emit_println(s, NT_COL_DEFAULT, "");
        }
        if (rc != 0) {
            if (is_cancelled(s)) {
                emit_println(s, NT_COL_YELLOW, "[stopped by user]");
                nt_message_free(&reply);
                nt_sb_free(&tctx.attached_image_url);
                emit_status(s, "Ready");
                return 0;
            }
            char msg[560];
            snprintf(msg, sizeof(msg), "[ERROR] %s", err[0] ? err : "request failed");
            emit_println(s, NT_COL_RED, msg);
            nt_message_free(&reply);
            nt_sb_free(&tctx.attached_image_url);
            emit_status(s, "Error");
            return -1;
        }

        if (usage.has_usage) {
            s->total_usage.has_usage = 1;
            s->total_usage.prompt_tokens += usage.prompt_tokens;
            s->total_usage.completion_tokens += usage.completion_tokens;
            s->total_usage.total_tokens += usage.total_tokens;
            s->total_usage.cached_tokens += usage.cached_tokens;
            s->total_usage.reasoning_tokens += usage.reasoning_tokens;
            if (s->cbs.on_usage) {
                s->cbs.on_usage(&usage, s->cbs.ctx);
            }
        }

        /* Append assistant message to history (preserving reasoning_content & tool_calls). */
        NtMessage *slot = nt_history_push(&s->hist, "assistant", s->user_turn);
        if (!slot) {
            nt_message_free(&reply);
            nt_sb_free(&tctx.attached_image_url);
            emit_status(s, "Ready");
            return -1;
        }
        nt_message_free(slot);
        *slot = reply;
        slot->user_turn_idx = s->user_turn;

        if (s->store && !s->is_subagent) {
            char *tc_json = serialize_tool_calls_json(slot);
            log_msg_redacted_ex(s, "assistant", slot->content.data,
                                slot->reasoning_content.data, NULL, tc_json);
            free(tc_json);
        }

        if (slot->content.data && slot->content.len > 0) {
            nt_sb_clear(&s->last_assistant_text);
            nt_sb_append(&s->last_assistant_text, slot->content.data, slot->content.len);
        }

        if (slot->tool_call_count == 0) {
            nt_sb_free(&tctx.attached_image_url);
            emit_status(s, "Ready");
            return 0;
        }

        /* Execute all tool calls in this parallel batch before next API call. */
        size_t ncalls = slot->tool_call_count;
        /* Copy ids/names/args before pushing tool messages (realloc invalidates slot pointer!). */
        char **ids = (char **)calloc(ncalls, sizeof(char *));
        char **names = (char **)calloc(ncalls, sizeof(char *));
        char **args = (char **)calloc(ncalls, sizeof(char *));
        int alloc_ok = (ids && names && args);
        if (alloc_ok) {
            for (size_t i = 0; i < ncalls; ++i) {
                ids[i] = nt_strdup(slot->tool_calls[i].id);
                names[i] = nt_strdup(slot->tool_calls[i].name);
                args[i] = nt_strdup(slot->tool_calls[i].arguments.data ? slot->tool_calls[i].arguments.data : "{}");
                if (!ids[i] || !names[i] || !args[i]) {
                    alloc_ok = 0;
                    break;
                }
            }
        }
        if (!alloc_ok) {
            if (ids) { for (size_t i = 0; i < ncalls; ++i) free(ids[i]); free(ids); }
            if (names) { for (size_t i = 0; i < ncalls; ++i) free(names[i]); free(names); }
            if (args) { for (size_t i = 0; i < ncalls; ++i) free(args[i]); free(args); }
            emit_println(s, NT_COL_RED, "[ERROR] out of memory preparing tool calls");
            nt_sb_free(&tctx.attached_image_url);
            emit_status(s, "Error");
            return -1;
        }

        for (size_t i = 0; i < ncalls; ++i) {
            if (stopped || is_cancelled(s)) {
                if (!stopped) {
                    emit_println(s, NT_COL_YELLOW, "[stopped by user]");
                    stopped = 1;
                }
                const char *stop_json = "{\"ok\":false,\"error\":\"stopped by user\"}";
                NtMessage *tm = nt_history_push(&s->hist, "tool", s->user_turn);
                if (tm) {
                    snprintf(tm->tool_call_id, sizeof(tm->tool_call_id), "%s", ids[i]);
                    nt_sb_append_str(&tm->content, stop_json);
                }
                if (s->store && !s->is_subagent) {
                    log_msg_redacted_ex(s, "tool", stop_json, NULL, ids[i], NULL);
                }
                continue;
            }

            char stbuf[160];
            snprintf(stbuf, sizeof(stbuf), "Running %s...", names[i] ? names[i] : "tool");
            emit_status(s, stbuf);

            char header[256];
            snprintf(header, sizeof(header), "[tool] %s", names[i]);
            emit_print(s, NT_COL_YELLOW, header);
            if (args[i] && args[i][0]) {
                size_t pl = strlen(args[i]);
                if (pl > 140) pl = 140;
                emit_print(s, NT_COL_DIM, " ");
                emit_write(s, NT_COL_DIM, args[i], pl);
                if (strlen(args[i]) > 140) emit_print(s, NT_COL_DIM, "...");
            }
            emit_println(s, NT_COL_DEFAULT, "");

            char reason[384] = {0};
            NtPolicyDecision dec;
            if (nt_config_is_tool_disabled(s->cfg, names[i])) {
                dec = NT_DECISION_DENY;
                snprintf(reason, sizeof(reason), "tool disabled in workspace.json");
            } else {
                dec = nt_policy_check(s->cfg, s->cwd, names[i], args[i], reason, sizeof(reason));
            }
            if (dec == NT_DECISION_ASK && allow_turn &&
                !nt_policy_is_hard_danger(s->cwd, names[i], args[i])) {
                dec = NT_DECISION_ALLOW;
            }
            if (dec == NT_DECISION_ASK && s->cfg->approval_judge && !s->is_subagent &&
                !nt_policy_is_hard_danger(s->cwd, names[i], args[i])) {
                emit_status(s, "Judging tool call...");
                NtPolicyDecision jdec = NT_DECISION_ASK;
                char jreason[384] = {0};
                nt_judge_evaluate(s->cfg, s->caps, s->cwd, prompt, names[i], args[i], reason,
                                  s->cbs.should_cancel, s->cbs.ctx,
                                  &jdec, jreason, sizeof(jreason));
                const char *jlbl = (jdec == NT_DECISION_ALLOW) ? "allow" : (jdec == NT_DECISION_DENY ? "deny" : "ask");
                NtColor jcol = (jdec == NT_DECISION_ALLOW) ? NT_COL_GREEN : (jdec == NT_DECISION_DENY ? NT_COL_RED : NT_COL_CYAN);
                char jline[440];
                snprintf(jline, sizeof(jline), "  [judge -> %s] %s", jlbl, jreason[0] ? jreason : "");
                emit_println(s, jcol, jline);
                dec = jdec;
                if (jreason[0]) snprintf(reason, sizeof(reason), "%s", jreason);
                emit_status(s, stbuf);
            }
            if (dec == NT_DECISION_ASK) {
                if (!interactive || !s->cbs.on_ask_approval) {
                    dec = NT_DECISION_DENY;
                    snprintf(reason, sizeof(reason), "denied in non-interactive confirm mode (use --mode yolo or --trust-cwd)");
                } else {
                    NtApprovalReply ar = s->cbs.on_ask_approval(names[i], args[i], reason, s->cbs.ctx);
                    if (ar == NT_REPLY_YES) {
                        dec = NT_DECISION_ALLOW;
                    } else if (ar == NT_REPLY_ALLOW_TURN) {
                        allow_turn = 1;
                        dec = NT_DECISION_ALLOW;
                    } else if (ar == NT_REPLY_YOLO) {
                        s->cfg->approval_mode = NT_APPROVAL_YOLO;
                        if (s->cbs.on_mode_changed) {
                            s->cbs.on_mode_changed(s->cfg->approval_mode, s->cbs.ctx);
                        }
                        emit_println(s, NT_COL_MAGENTA, "Switched to yolo mode (all mutations auto-approved, /undo still active).");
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
            } else if (strncmp(names[i], "mcp_", 4) == 0) {
                if (s->mcp_cs_ptr) EnterCriticalSection(s->mcp_cs_ptr);
                result_json = nt_mcp_registry_call_tool(s->mcp_ptr ? s->mcp_ptr : &s->mcp, s->cfg, names[i], args[i]);
                if (s->mcp_cs_ptr) LeaveCriticalSection(s->mcp_cs_ptr);
            } else {
                result_json = nt_tools_execute(&tctx, names[i], args[i]);
            }

            print_tool_result_summary(s, names[i], result_json);

            NtMessage *tm = nt_history_push(&s->hist, "tool", s->user_turn);
            if (tm) {
                snprintf(tm->tool_call_id, sizeof(tm->tool_call_id), "%s", ids[i]);
                nt_sb_append_str(&tm->content, result_json ? result_json : "{\"ok\":false}");
            }
            if (s->store && !s->is_subagent) {
                log_msg_redacted_ex(s, "tool", result_json, NULL, ids[i], NULL);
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

        if (stopped) {
            break;
        }

        /* If screen_capture produced a PNG data URL, attach it as a multimodal user turn. */
        if (tctx.attached_image_url.len > 0) {
            NtMessage *imgm = nt_history_push(&s->hist, "user", s->user_turn);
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
    emit_status(s, "Ready");
    if (stopped) return 0;

    char lmsg[128];
    snprintf(lmsg, sizeof(lmsg), "[ERROR] reached max_turns limit (%d tool steps) without final response", s->cfg->max_turns);
    emit_println(s, NT_COL_RED, lmsg);
    return -1;
}

int nt_session_handle_slash(NtAgentSession *s, const char *line) {
    if (!s || !line) return 0;
    if (strcmp(line, "/quit") == 0 || strcmp(line, "/exit") == 0 || strcmp(line, "/q") == 0) {
        return 1; /* exit REPL */
    }
    if (strcmp(line, "/help") == 0) {
        emit_println(s, NT_COL_CYAN,
            "Commands:\n"
            "  /help                  Show this help\n"
            "  /cd <dir>              Switch workspace folder (resets conversation)\n"
            "  /sessions [delete <id>|purge|vacuum]  Manage SQLite sessions\n"
            "  /resume [id]           Resume a saved session (default: latest)\n"
            "  /compact               Summarize older turns to shrink context\n"
            "  /remember [global] <note>  Save a Markdown memory note\n"
            "  /recall <query>        Hybrid search across past sessions, notes & workspace\n"
            "  /memory [status|reindex]   Show memory index stats or reindex workspace\n"
            "  /mcp [refresh [name]]  List or connect remote hosted MCP servers\n"
            "  /skills [reload|install [all|<name>] [global]]\n"
            "  /judge [on|off|status] Toggle Stage-2 LLM approval judge (confirm mode)\n"
            "  /tasks                 List background tasks\n"
            "  /subagents             List subagents\n"
            "  /proxy [start [port]|stop|status]\n"
            "  /caps                  Show detected OS capabilities\n"
            "  /mode <audit|confirm|yolo>\n"
            "  /model <name>          Switch active model\n"
            "  /effort <none|low|medium|high|xhigh>\n"
            "  /thinking              Toggle thinking token display\n"
            "  /undo                  Restore files/registry from last mutated turn\n"
            "  /usage                 Show cumulative token usage\n"
            "  /clear                 Reset conversation history\n"
            "  /quit                  Exit NTcode");
        return 0;
    }
    if (strncmp(line, "/cd ", 4) == 0) {
        const char *dir = line + 4;
        while (*dir == ' ' || *dir == '\t') ++dir;
        char err[256] = {0};
        if (nt_session_set_cwd(s, dir, err, sizeof(err)) == 0) {
            char msg[MAX_PATH * 2 + 64];
            snprintf(msg, sizeof(msg), "Workspace: %s (conversation reset)", s->cwd);
            emit_println(s, NT_COL_CYAN, msg);
        } else {
            emit_println(s, NT_COL_RED, err[0] ? err : "Failed to switch workspace.");
        }
        return 0;
    }
    if (strcmp(line, "/sessions") == 0 || strncmp(line, "/sessions ", 10) == 0) {
        if (!s->store) {
            emit_println(s, NT_COL_RED, "SQLite store unavailable.");
            return 0;
        }
        const char *sub = (strncmp(line, "/sessions ", 10) == 0) ? (line + 10) : "";
        while (*sub == ' ' || *sub == '\t') ++sub;
        if (strcmp(sub, "vacuum") == 0) {
            if (nt_store_vacuum(s->store) == 0) {
                emit_println(s, NT_COL_GREEN, "Vacuumed SQLite database (free pages zeroed).");
            } else {
                emit_println(s, NT_COL_RED, "Failed to vacuum SQLite database.");
            }
            return 0;
        }
        if (strcmp(sub, "purge") == 0) {
            if (nt_store_purge_sessions(s->store, s->session_id) == 0) {
                emit_println(s, NT_COL_GREEN, "Purged all other sessions, GC'd orphan blobs, and vacuumed DB.");
            } else {
                emit_println(s, NT_COL_RED, "Failed to purge sessions.");
            }
            return 0;
        }
        if (strncmp(sub, "delete ", 7) == 0) {
            const char *arg = sub + 7;
            while (*arg == ' ' || *arg == '\t') ++arg;
            char resolved[48] = {0}, rerr[160] = {0};
            if (!arg[0] || nt_store_resolve_session(s->store, arg, resolved, sizeof(resolved), rerr, sizeof(rerr)) != 0) {
                emit_println(s, NT_COL_RED, rerr[0] ? rerr : "Usage: /sessions delete <id>");
                return 0;
            }
            if (strcmp(resolved, s->session_id) == 0) {
                emit_println(s, NT_COL_YELLOW, "Cannot delete the currently active session. Use /clear or switch sessions first.");
                return 0;
            }
            if (nt_store_delete_session(s->store, resolved) == 0) {
                char msg[128];
                snprintf(msg, sizeof(msg), "Deleted session %s (and GC'd orphan blobs).", resolved);
                emit_println(s, NT_COL_GREEN, msg);
            } else {
                emit_println(s, NT_COL_RED, "Failed to delete session.");
            }
            return 0;
        }
        NtSessionSummary *list = NULL;
        size_t count = 0;
        if (nt_store_list_sessions(s->store, &list, &count, 15) != 0 || count == 0) {
            free(list);
            emit_println(s, NT_COL_DIM, "No saved sessions found in this workspace.");
            return 0;
        }
        NtStrBuf out;
        nt_sb_init(&out);
        nt_sb_appendf(&out, "Recent workspace sessions (%lu):\n", (unsigned long)count);
        for (size_t i = 0; i < count; ++i) {
            time_t t = (time_t)list[i].created_at;
            struct tm *tmv = localtime(&t);
            char dt[32] = "unknown";
            if (tmv) strftime(dt, sizeof(dt), "%Y-%m-%d %H:%M", tmv);
            const char *mark = (strcmp(list[i].id, s->session_id) == 0) ? "*" : " ";
            nt_sb_appendf(&out, "%s %s  %s  msgs=%d muts=%d  %s\n",
                          mark, list[i].id, dt,
                          list[i].message_count, list[i].mutation_count,
                          list[i].preview[0] ? list[i].preview : "(empty)");
        }
        nt_sb_append_str(&out, "Use /resume <id>, /sessions delete <id>, /sessions purge, or /sessions vacuum.");
        emit_println(s, NT_COL_CYAN, out.data ? out.data : "");
        nt_sb_free(&out);
        free(list);
        return 0;
    }
    if (strcmp(line, "/resume") == 0 || strncmp(line, "/resume ", 8) == 0) {
        const char *id = (strncmp(line, "/resume ", 8) == 0) ? (line + 8) : "latest";
        while (*id == ' ' || *id == '\t') ++id;
        char err[256] = {0};
        if (nt_session_resume(s, id[0] ? id : "latest", err, sizeof(err)) != 0) {
            emit_println(s, NT_COL_RED, err[0] ? err : "Failed to resume session.");
        }
        return 0;
    }
    if (strcmp(line, "/compact") == 0) {
        nt_session_compact(s);
        return 0;
    }
    if (strncmp(line, "/remember ", 10) == 0) {
        const char *text = line + 10;
        while (*text == ' ' || *text == '\t') ++text;
        int is_global = 0;
        if (strncmp(text, "global ", 7) == 0) {
            is_global = 1;
            text += 7;
            while (*text == ' ' || *text == '\t') ++text;
        }
        if (!*text) {
            emit_println(s, NT_COL_YELLOW, "Usage: /remember [global] <note>");
            return 0;
        }
        if (!s->global_dir[0]) nt_install_get_global_dir(s->global_dir, sizeof(s->global_dir));
        char slug[64];
        snprintf(slug, sizeof(slug), "note-%lu", (unsigned long)time(NULL));
        char title[96];
        snprintf(title, sizeof(title), "%.80s", text);
        char saved[520] = {0};
        char err[256] = {0};
        if (nt_memory_save_note(s->store, s->cfg, &s->embed_cache,
                                s->cwd, s->global_dir, is_global,
                                slug, title, NULL, text,
                                saved, sizeof(saved), err, sizeof(err)) == 0) {
            char msg[600];
            snprintf(msg, sizeof(msg), "Saved %s memory note: %s",
                     is_global ? "global" : "workspace", saved);
            emit_println(s, NT_COL_GREEN, msg);
        } else {
            emit_println(s, NT_COL_RED, err[0] ? err : "Failed to save memory note.");
        }
        return 0;
    }
    if (strncmp(line, "/recall ", 8) == 0) {
        const char *q = line + 8;
        while (*q == ' ' || *q == '\t') ++q;
        if (!*q) {
            emit_println(s, NT_COL_YELLOW, "Usage: /recall <query>");
            return 0;
        }
        if (!s->global_dir[0]) nt_install_get_global_dir(s->global_dir, sizeof(s->global_dir));
        if (s->cfg->memory_enabled) {
            nt_memory_sync_notes(s->store, s->cfg, &s->embed_cache, s->cwd, s->global_dir, NULL);
        }
        NtMemoryHit *hits = NULL;
        size_t count = 0;
        const char *mode = "fts5";
        char err[256] = {0};
        if (nt_memory_search(s->store, s->cfg, &s->embed_cache,
                             q, "all", 8, &hits, &count, &mode, err, sizeof(err)) != 0) {
            emit_println(s, NT_COL_RED, err[0] ? err : "Memory search failed.");
            return 0;
        }
        if (count == 0) {
            emit_println(s, NT_COL_DIM, "No matching memory entries found.");
            free(hits);
            return 0;
        }
        NtStrBuf out;
        nt_sb_init(&out);
        nt_sb_appendf(&out, "Memory recall (%lu hit(s), mode=%s):\n", (unsigned long)count, mode);
        for (size_t i = 0; i < count; ++i) {
            nt_sb_appendf(&out, "  [%s] %s (score=%.3f)\n    %s\n",
                          hits[i].source,
                          hits[i].title[0] ? hits[i].title : hits[i].doc_key,
                          hits[i].score,
                          hits[i].snippet);
        }
        emit_println(s, NT_COL_CYAN, out.data ? out.data : "");
        nt_sb_free(&out);
        free(hits);
        return 0;
    }
    if (strcmp(line, "/memory") == 0 || strncmp(line, "/memory ", 8) == 0) {
        const char *arg = (strncmp(line, "/memory ", 8) == 0) ? (line + 8) : "status";
        while (*arg == ' ' || *arg == '\t') ++arg;
        if (!s->global_dir[0]) nt_install_get_global_dir(s->global_dir, sizeof(s->global_dir));
        if (strcmp(arg, "reindex") == 0) {
            if (!s->cfg->memory_enabled) {
                emit_println(s, NT_COL_YELLOW, "Memory indexing is disabled in Settings > Memory.");
                return 0;
            }
            emit_status(s, "Indexing memory...");
            int n_notes = 0, n_ws = 0, n_vecs = 0;
            nt_memory_sync_notes(s->store, s->cfg, &s->embed_cache, s->cwd, s->global_dir, &n_notes);
            if (s->cfg->memory_index_workspace) {
                nt_memory_sync_workspace(s->store, s->cfg, &s->embed_cache, s->cwd, 200, &n_ws);
            }
            char embed_err[256] = {0};
            int brc = nt_memory_backfill_vectors(s->store, s->cfg, &s->embed_cache, 500,
                                                 &n_vecs, embed_err, sizeof(embed_err));
            char msg[320];
            if (brc == 0) {
                snprintf(msg, sizeof(msg),
                         "Memory reindexed: %d note(s), %d workspace file(s), %d vector(s) updated.",
                         n_notes, n_ws, n_vecs);
            } else {
                snprintf(msg, sizeof(msg),
                         "Memory reindexed: %d note(s), %d workspace file(s) updated.",
                         n_notes, n_ws);
            }
            emit_println(s, NT_COL_GREEN, msg);
            if (brc < 0) {
                snprintf(msg, sizeof(msg), "Embedding backfill failed: %.240s",
                         embed_err[0] ? embed_err : "unknown error");
                emit_println(s, NT_COL_YELLOW, msg);
            }
            emit_status(s, "Ready");
            return 0;
        }
        NtMemoryStats st;
        memset(&st, 0, sizeof(st));
        nt_memory_stats(s->store, s->cfg, &st);
        char msg[260];
        snprintf(msg, sizeof(msg),
                 "Memory stats (fts5=%s, embed=%s):\n"
                 "  sessions: %d | notes (ws/global): %d/%d | workspace: %d | vectors: %d",
                 st.fts_available ? "on" : "off",
                 st.embed_mode[0] ? st.embed_mode : "none",
                 st.session_docs, st.note_ws_docs, st.note_global_docs,
                 st.workspace_docs, st.vector_docs);
        emit_println(s, NT_COL_CYAN, msg);
        return 0;
    }
    if (strcmp(line, "/mcp") == 0) {
        if (s->cfg->mcp_server_count == 0) {
            emit_println(s, NT_COL_DIM, "No remote MCP servers configured. Right-click MCP Servers in the GUI Capabilities tree to add one.");
            return 0;
        }
        NtStrBuf out;
        nt_sb_init(&out);
        nt_sb_appendf(&out, "Remote MCP servers (%lu):\n", (unsigned long)s->cfg->mcp_server_count);
        for (size_t i = 0; i < s->cfg->mcp_server_count; ++i) {
            const NtMcpServerConfig *mc = &s->cfg->mcp_servers[i];
            const NtMcpServerState *st = nt_mcp_registry_find(&s->mcp, mc->name);
            int dis = nt_config_is_mcp_disabled(s->cfg, mc->name);
            const char *state_s = dis ? "disabled" : (st && st->connected == 1 ? "connected" : (st && st->connected == -1 ? "error" : "idle"));
            nt_sb_appendf(&out, "  %s [%s] %s (%lu tools)%s%s\n",
                          mc->name, state_s, mc->url,
                          (unsigned long)(st ? st->tool_count : 0),
                          (st && st->connected == -1 && st->last_error[0]) ? " - " : "",
                          (st && st->connected == -1 && st->last_error[0]) ? st->last_error : "");
        }
        emit_println(s, NT_COL_CYAN, out.data ? out.data : "");
        nt_sb_free(&out);
        return 0;
    }
    if (strcmp(line, "/mcp refresh") == 0 || strncmp(line, "/mcp refresh ", 13) == 0) {
        const char *name = (strncmp(line, "/mcp refresh ", 13) == 0) ? (line + 13) : NULL;
        if (name) { while (*name == ' ' || *name == '\t') ++name; }
        nt_session_refresh_mcp(s, (name && name[0]) ? name : NULL);
        return 0;
    }
    if (strcmp(line, "/skills") == 0) {
        if (s->skills.count == 0) {
            emit_println(s, NT_COL_DIM, "No agent skills found in .ntcode\\skills or Documents\\NTcode\\skills.");
            return 0;
        }
        NtStrBuf out;
        nt_sb_init(&out);
        nt_sb_appendf(&out, "Agent skills (%lu):\n", (unsigned long)s->skills.count);
        for (size_t i = 0; i < s->skills.count; ++i) {
            const NtSkill *sk = &s->skills.items[i];
            int dis = nt_config_is_skill_disabled(s->cfg, sk->name);
            nt_sb_appendf(&out, "  [%s] %s (%s)%s%s\n",
                          dis ? "off" : "on", sk->name,
                          sk->is_workspace ? "workspace" : "global",
                          sk->description[0] ? " - " : "",
                          sk->description[0] ? sk->description : "");
        }
        emit_println(s, NT_COL_CYAN, out.data ? out.data : "");
        nt_sb_free(&out);
        return 0;
    }
    if (strcmp(line, "/skills reload") == 0) {
        nt_session_reload_skills(s);
        char msg[96];
        snprintf(msg, sizeof(msg), "Reloaded %lu skill(s).", (unsigned long)s->skills.count);
        emit_println(s, NT_COL_GREEN, msg);
        return 0;
    }
    if (strncmp(line, "/skills install", 15) == 0) {
        const char *rest = line + 15;
        while (*rest == ' ' || *rest == '\t') ++rest;
        char target[64] = "all";
        int global_scope = 0;
        if (*rest) {
            const char *sp = strpbrk(rest, " \t");
            size_t tl = sp ? (size_t)(sp - rest) : strlen(rest);
            if (tl > 0 && tl < sizeof(target)) {
                memcpy(target, rest, tl);
                target[tl] = '\0';
            }
            if (sp) {
                while (*sp == ' ' || *sp == '\t') ++sp;
                if (nt_stricmp(sp, "global") == 0) global_scope = 1;
            }
        }
        int installed = 0;
        char perr[256] = {0};
        if (nt_skills_install_playbook(s->cwd, target, global_scope, &installed, perr, sizeof(perr)) == 0) {
            nt_session_reload_skills(s);
            char msg[160];
            snprintf(msg, sizeof(msg), "Installed %d built-in playbook(s) to %s skills folder.",
                     installed, global_scope ? "global" : "workspace");
            emit_println(s, NT_COL_GREEN, msg);
        } else {
            emit_println(s, NT_COL_RED, perr[0] ? perr : "Failed to install playbook.");
        }
        return 0;
    }
    if (strcmp(line, "/judge") == 0 || strncmp(line, "/judge ", 7) == 0) {
        const char *arg = (strncmp(line, "/judge ", 7) == 0) ? (line + 7) : "status";
        while (*arg == ' ' || *arg == '\t') ++arg;
        if (nt_stricmp(arg, "on") == 0) {
            s->cfg->approval_judge = 1;
            nt_session_sync_base_cfg(s);
        } else if (nt_stricmp(arg, "off") == 0) {
            s->cfg->approval_judge = 0;
            nt_session_sync_base_cfg(s);
        }
        char jp[64] = {0}, jm[128] = {0};
        nt_judge_resolve_model(s->cfg, jp, sizeof(jp), jm, sizeof(jm));
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "Stage-2 LLM Approval Judge: %s (model=%s%s%s; hard-danger calls always ask)",
                 s->cfg->approval_judge ? "ON" : "OFF",
                 jp[0] ? jp : "", jp[0] ? "/" : "", jm[0] ? jm : s->cfg->model);
        emit_println(s, s->cfg->approval_judge ? NT_COL_GREEN : NT_COL_DIM, msg);
        return 0;
    }
    if (strcmp(line, "/tasks") == 0) {
        NtBgTaskInfo *items = NULL;
        size_t count = 0;
        if (!s->bg_mgr || nt_bg_task_list(s->bg_mgr, &items, &count) != 0 || count == 0) {
            free(items);
            emit_println(s, NT_COL_DIM, "No background tasks.");
            return 0;
        }
        NtStrBuf out;
        nt_sb_init(&out);
        nt_sb_appendf(&out, "Background tasks (%lu):\n", (unsigned long)count);
        for (size_t i = 0; i < count; ++i) {
            nt_sb_appendf(&out, "  #%d [%s%s] %lus %lluB  %s\n",
                          items[i].id, nt_bg_state_name(items[i].state),
                          items[i].is_daemon ? ",daemon" : "",
                          items[i].elapsed_sec,
                          (unsigned long long)items[i].total_bytes,
                          items[i].label);
        }
        emit_println(s, NT_COL_CYAN, out.data ? out.data : "");
        nt_sb_free(&out);
        free(items);
        return 0;
    }
    if (strcmp(line, "/subagents") == 0) {
        NtSubagentInfo *items = NULL;
        size_t count = 0;
        if (!s->sub_mgr || nt_sub_list(s->sub_mgr, &items, &count) != 0 || count == 0) {
            free(items);
            emit_println(s, NT_COL_DIM, "No subagents.");
            return 0;
        }
        NtStrBuf out;
        nt_sb_init(&out);
        nt_sb_appendf(&out, "Subagents (%lu):\n", (unsigned long)count);
        for (size_t i = 0; i < count; ++i) {
            nt_sb_appendf(&out, "  #%d [%s] (%s) %lus %utok  %s\n",
                          items[i].id, nt_sub_state_name(items[i].state),
                          items[i].role, items[i].elapsed_sec, items[i].total_tokens,
                          items[i].label);
        }
        emit_println(s, NT_COL_CYAN, out.data ? out.data : "");
        nt_sb_free(&out);
        free(items);
        return 0;
    }
    if (strcmp(line, "/proxy") == 0 || strncmp(line, "/proxy ", 7) == 0) {
        const char *arg = (strncmp(line, "/proxy ", 7) == 0) ? (line + 7) : "status";
        while (*arg == ' ' || *arg == '\t') ++arg;
        if (strncmp(arg, "start", 5) == 0) {
            uint16_t port = s->cfg->tls_proxy_port >= 1024u ? s->cfg->tls_proxy_port : (uint16_t)NT_PROXY_DEFAULT_PORT;
            const char *pp = arg + 5;
            while (*pp == ' ' || *pp == '\t') ++pp;
            if (*pp) {
                int pv = atoi(pp);
                if (pv >= 1024 && pv <= 65535) port = (uint16_t)pv;
                else {
                    emit_println(s, NT_COL_RED, "Invalid port. Use 1024-65535.");
                    return 0;
                }
            }
            char perr[256] = {0};
            if (nt_session_proxy_start(s, port, perr, sizeof(perr)) == 0) {
                char msg[192];
                snprintf(msg, sizeof(msg),
                         "TLS 1.3 Proxy Bridge listening on http://127.0.0.1:%u/\n"
                         "Usage: http://127.0.0.1:%u/https://example.com/path  or  X-NTcode-Target header",
                         (unsigned)port, (unsigned)port);
                emit_println(s, NT_COL_GREEN, msg);
            } else {
                emit_println(s, NT_COL_RED, perr[0] ? perr : "Failed to start TLS proxy.");
            }
            return 0;
        }
        if (strcmp(arg, "stop") == 0) {
            nt_session_proxy_stop(s);
            emit_println(s, NT_COL_GREEN, "TLS 1.3 Proxy Bridge stopped.");
            return 0;
        }
        int run = 0;
        uint16_t port = 0;
        unsigned long reqs = 0, errs = 0;
        nt_session_proxy_status(s, &run, &port, &reqs, &errs);
        if (run) {
            char msg[192];
            snprintf(msg, sizeof(msg),
                     "TLS 1.3 Proxy Bridge: RUNNING on http://127.0.0.1:%u/ (requests=%lu, errors=%lu)",
                     (unsigned)port, reqs, errs);
            emit_println(s, NT_COL_CYAN, msg);
        } else {
            char msg[128];
            snprintf(msg, sizeof(msg),
                     "TLS 1.3 Proxy Bridge: stopped (default port %u). Use /proxy start [port].",
                     (unsigned)(s->cfg->tls_proxy_port >= 1024u ? s->cfg->tls_proxy_port : NT_PROXY_DEFAULT_PORT));
            emit_println(s, NT_COL_DIM, msg);
        }
        return 0;
    }
    if (strcmp(line, "/caps") == 0) {
        NtStrBuf buf;
        nt_sb_init(&buf);
        format_caps_text(s->caps, &buf);
        emit_println(s, NT_COL_CYAN, buf.data ? buf.data : "");
        nt_sb_free(&buf);
        return 0;
    }
    if (strncmp(line, "/mode ", 6) == 0) {
        NtApprovalMode m;
        if (nt_config_parse_mode(line + 6, &m) == 0) {
            s->cfg->approval_mode = m;
            if (s->cbs.on_mode_changed) {
                s->cbs.on_mode_changed(m, s->cbs.ctx);
            }
            char msg[96];
            snprintf(msg, sizeof(msg), "Approval mode: %s", nt_config_mode_name(m));
            emit_println(s, NT_COL_GREEN, msg);
        } else {
            emit_println(s, NT_COL_RED, "Invalid mode. Use audit, confirm, or yolo.");
        }
        return 0;
    }
    if (strncmp(line, "/model ", 7) == 0) {
        snprintf(s->cfg->model, sizeof(s->cfg->model), "%s", line + 7);
        char msg[160];
        snprintf(msg, sizeof(msg), "Model: %s", s->cfg->model);
        emit_println(s, NT_COL_GREEN, msg);
        return 0;
    }
    if (strncmp(line, "/effort ", 8) == 0) {
        const char *ef = line + 8;
        if (nt_stricmp(ef, "none") == 0 || nt_stricmp(ef, "off") == 0) {
            s->cfg->reasoning_effort[0] = '\0';
        } else {
            snprintf(s->cfg->reasoning_effort, sizeof(s->cfg->reasoning_effort), "%s", ef);
        }
        char msg[96];
        snprintf(msg, sizeof(msg), "reasoning_effort: %s",
                 s->cfg->reasoning_effort[0] ? s->cfg->reasoning_effort : "(omitted)");
        emit_println(s, NT_COL_GREEN, msg);
        return 0;
    }
    if (strcmp(line, "/thinking") == 0) {
        s->show_thinking = !s->show_thinking;
        emit_println(s, NT_COL_GREEN,
                     s->show_thinking ? "Thinking display: on" : "Thinking display: hidden");
        return 0;
    }
    if (strcmp(line, "/undo") == 0) {
        char sum[512];
        int rc = nt_session_undo(s, sum, sizeof(sum));
        emit_println(s, rc == 0 ? NT_COL_GREEN : NT_COL_RED, sum[0] ? sum : "Nothing to undo.");
        return 0;
    }
    if (strcmp(line, "/usage") == 0) {
        if (!s->total_usage.has_usage) {
            emit_println(s, NT_COL_DIM, "No usage reported yet.");
        } else {
            char uline[192];
            snprintf(uline, sizeof(uline),
                     "[usage: in=%u (cached=%u) out=%u (reason=%u) total=%u]",
                     s->total_usage.prompt_tokens, s->total_usage.cached_tokens,
                     s->total_usage.completion_tokens, s->total_usage.reasoning_tokens,
                     s->total_usage.total_tokens);
            emit_println(s, NT_COL_CYAN, uline);
        }
        return 0;
    }
    if (strcmp(line, "/clear") == 0) {
        nt_session_clear(s);
        emit_println(s, NT_COL_GREEN, "Conversation cleared.");
        return 0;
    }

    emit_println(s, NT_COL_RED, "Unknown command. Type /help.");
    return 0;
}

/* --- Console REPL wrapper --- */

static void console_on_text(NtColor color, const char *text, size_t len, void *ctx) {
    nt_ui_write((NtConsoleUI *)ctx, color, text, len);
}

static void console_on_usage(const NtUsage *u, void *ctx) {
    nt_ui_usage_line((NtConsoleUI *)ctx, u);
}

static NtApprovalReply console_on_ask_approval(const char *tool_name,
                                               const char *args_preview,
                                               const char *reason,
                                               void *ctx) {
    return nt_ui_ask_approval((NtConsoleUI *)ctx, tool_name, args_preview, reason);
}

int nt_agent_run(NtConfig *cfg, const NtOsCaps *caps,
                 const char *one_shot_prompt, const char *resume_id) {
    NtConsoleUI ui;
    nt_ui_init(&ui, cfg->plain_ui);

    NtAgentCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.on_text = console_on_text;
    cbs.on_usage = console_on_usage;
    cbs.on_ask_approval = console_on_ask_approval;
    cbs.ctx = &ui;

    NtAgentSession *s = nt_session_create(cfg, caps, &cbs);
    if (!s) {
        nt_ui_println(&ui, NT_COL_RED, "[ERROR] failed to initialize agent session");
        return 1;
    }

    if (resume_id && resume_id[0]) {
        char rerr[256] = {0};
        if (nt_session_resume(s, resume_id, rerr, sizeof(rerr)) != 0) {
            nt_ui_println(&ui, NT_COL_RED, rerr[0] ? rerr : "[ERROR] failed to resume session");
        }
    }

    int exit_code = 0;
    if (one_shot_prompt) {
        int rc = nt_session_run_turn(s, one_shot_prompt, 0);
        exit_code = (rc == 0) ? 0 : 1;
    } else {
        nt_ui_set_title(&ui, "NTcode");
        nt_ui_banner(&ui, AGENT_VERSION, caps, cfg);
        for (;;) {
            char *line = nt_ui_read_line(&ui, "\nntcode> ");
            if (!line) {
                nt_ui_println(&ui, NT_COL_DEFAULT, "");
                break;
            }
            const char *p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p) {
                free(line);
                continue;
            }
            if (*p == '/') {
                int stop = nt_session_handle_slash(s, p);
                free(line);
                if (stop) break;
                continue;
            }
            nt_session_run_turn(s, p, ui.is_console_in);
            free(line);
        }
    }

    nt_session_destroy(s);
    return exit_code;
}
