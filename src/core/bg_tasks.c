#include "core/bg_tasks.h"
#include "core/config.h"
#include "core/sec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include "platform/utf.h"
#include "tools/fs_tools.h"
#include "tools/proc_tools.h"
#endif

/* Portable ring buffer implementation. */

int nt_proc_needs_temp_script(const char *command) {
    if (!command) return 0;
    for (const char *p = command; *p; ++p) {
        if (*p == '\n' || *p == '\r') return 1;
    }
    return 0;
}

int nt_proc_format_batch_script(const char *command, NtStrBuf *out) {
    if (!out) return -1;
    nt_sb_clear(out);
    if (nt_sb_append_str(out, "@echo off\r\n") != 0) return -1;
    if (command && command[0]) {
        if (nt_normalize_line_endings(command, strlen(command), 1, out) != 0) return -1;
    }
    if (out->len < 2 || out->data[out->len - 2] != '\r' || out->data[out->len - 1] != '\n') {
        if (nt_sb_append_str(out, "\r\n") != 0) return -1;
    }
    return 0;
}

int nt_ring_init(NtRingBuf *rb, size_t cap) {
    if (!rb || cap == 0) return -1;
    rb->buf = (char *)malloc(cap);
    if (!rb->buf) return -1;
    rb->cap = cap;
    rb->head = 0;
    rb->len = 0;
    rb->total_written = 0;
    return 0;
}

void nt_ring_free(NtRingBuf *rb) {
    if (!rb) return;
    free(rb->buf);
    rb->buf = NULL;
    rb->cap = 0;
    rb->head = 0;
    rb->len = 0;
    rb->total_written = 0;
}

void nt_ring_write(NtRingBuf *rb, const char *data, size_t len) {
    if (!rb || !rb->buf || rb->cap == 0 || !data || len == 0) return;
    rb->total_written += (uint64_t)len;

    if (len >= rb->cap) {
        memcpy(rb->buf, data + (len - rb->cap), rb->cap);
        rb->head = 0;
        rb->len = rb->cap;
        return;
    }

    size_t first = rb->cap - rb->head;
    if (first > len) first = len;
    memcpy(rb->buf + rb->head, data, first);
    size_t rem = len - first;
    if (rem > 0) {
        memcpy(rb->buf, data + first, rem);
    }
    rb->head = (rb->head + len) % rb->cap;
    rb->len += len;
    if (rb->len > rb->cap) rb->len = rb->cap;
}

size_t nt_ring_read_tail(const NtRingBuf *rb, char *out, size_t out_cap, size_t tail_bytes) {
    if (!out || out_cap == 0) return 0;
    out[0] = '\0';
    if (!rb || !rb->buf || rb->cap == 0 || rb->len == 0) return 0;

    size_t take = rb->len;
    if (tail_bytes > 0 && tail_bytes < take) take = tail_bytes;
    if (take >= out_cap) take = out_cap - 1;
    if (take == 0) return 0;

    size_t start;
    if (rb->head >= take) {
        start = rb->head - take;
    } else {
        start = rb->cap - (take - rb->head);
    }

    size_t first = rb->cap - start;
    if (first > take) first = take;
    memcpy(out, rb->buf + start, first);
    if (take > first) {
        memcpy(out + first, rb->buf, take - first);
    }
    out[take] = '\0';
    return take;
}

const char *nt_bg_state_name(NtBgTaskState st) {
    switch (st) {
        case NT_BG_RUNNING:   return "running";
        case NT_BG_EXITED:    return "exited";
        case NT_BG_FAILED:    return "failed";
        case NT_BG_TIMED_OUT: return "timed_out";
        case NT_BG_STOPPED:   return "stopped";
        default:              return "unknown";
    }
}

#ifdef _WIN32

#define BG_RING_CAPACITY        65536u
#define BG_DEFAULT_TIMEOUT_MS   300000u
#define BG_MAX_TIMEOUT_MS       3600000u
#define BG_MAX_TASKS            32u

#ifndef NT_JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
#define NT_JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 0x00002000u
#endif

static void copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= dst_sz) n = dst_sz - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

typedef struct NtBgTaskSlot {
    int in_use;
    int id;
    char label[96];
    char command[256];
    char cwd[520];
    char log_path[580];
    NtBgTaskState state;
    int is_daemon;
    int notify_on_exit;
    int stop_req;
    unsigned long exit_code;
    unsigned long pid;
    DWORD start_tick;
    DWORD end_tick;
    uint32_t timeout_ms;
    NtRingBuf ring;

    HANDLE hProcess;
    HANDLE hJob;
    HANDLE hReadPipe;
    HANDLE hLogFile;
    HANDLE hThread;
    char temp_script[MAX_PATH];
    NtBgTaskMgr *mgr;
} NtBgTaskSlot;

struct NtBgTaskMgr {
    CRITICAL_SECTION cs;
    NtOsCaps caps;
    int has_caps;
    char default_cwd[520];
    NtBgTaskEventCb on_event;
    void *user_ctx;
    int next_id;
    int shutting_down;
    char **redact_secrets;
    size_t redact_count;
    NtBgTaskSlot slots[BG_MAX_TASKS];
};

static void bg_clear_secrets_locked(NtBgTaskMgr *mgr) {
    if (mgr->redact_secrets) {
        for (size_t i = 0; i < mgr->redact_count; ++i) {
            if (mgr->redact_secrets[i]) {
                nt_sec_zero(mgr->redact_secrets[i], strlen(mgr->redact_secrets[i]));
                free(mgr->redact_secrets[i]);
            }
        }
        free(mgr->redact_secrets);
        mgr->redact_secrets = NULL;
    }
    mgr->redact_count = 0;
}

void nt_bg_mgr_set_redact_config(NtBgTaskMgr *mgr, const struct NtConfig *cfg) {
    if (!mgr) return;
    EnterCriticalSection(&mgr->cs);
    bg_clear_secrets_locked(mgr);
    if (cfg) {
        size_t cap = 1u + cfg->provider_count + cfg->mcp_server_count;
        char **list = (char **)calloc(cap, sizeof(char *));
        size_t n = 0;
        if (list) {
            if (cfg->api_key[0] && strlen(cfg->api_key) >= 8u) {
                char *d = nt_strdup(cfg->api_key);
                if (d) list[n++] = d;
            }
            for (size_t i = 0; i < cfg->provider_count; ++i) {
                if (cfg->providers[i].api_key[0] && strlen(cfg->providers[i].api_key) >= 8u) {
                    char *d = nt_strdup(cfg->providers[i].api_key);
                    if (d) list[n++] = d;
                }
            }
            for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
                if (cfg->mcp_servers[i].api_key[0] && strlen(cfg->mcp_servers[i].api_key) >= 8u) {
                    char *d = nt_strdup(cfg->mcp_servers[i].api_key);
                    if (d) list[n++] = d;
                }
            }
            mgr->redact_secrets = list;
            mgr->redact_count = n;
        }
    }
    LeaveCriticalSection(&mgr->cs);
}

static void fill_info_locked(const NtBgTaskSlot *s, NtBgTaskInfo *out) {
    memset(out, 0, sizeof(*out));
    out->id = s->id;
    copy_str(out->label, sizeof(out->label), s->label);
    copy_str(out->command, sizeof(out->command), s->command);
    copy_str(out->cwd, sizeof(out->cwd), s->cwd);
    copy_str(out->log_path, sizeof(out->log_path), s->log_path);
    out->state = s->state;
    out->is_daemon = s->is_daemon;
    out->notify_on_exit = s->notify_on_exit;
    out->exit_code = s->exit_code;
    out->pid = s->pid;
    out->timeout_ms = s->timeout_ms;
    out->total_bytes = s->ring.total_written;
    DWORD now = (s->state == NT_BG_RUNNING) ? GetTickCount() : s->end_tick;
    out->elapsed_sec = (unsigned long)((DWORD)(now - s->start_tick) / 1000u);
}

static void drain_pipe_once(NtBgTaskSlot *s, NtBgTaskMgr *mgr) {
    char buf[4096];
    DWORD avail = 0;
    while (PeekNamedPipe(s->hReadPipe, NULL, 0, NULL, &avail, NULL) && avail > 0) {
        DWORD to_read = (avail < sizeof(buf)) ? avail : (DWORD)sizeof(buf);
        DWORD got = 0;
        if (!ReadFile(s->hReadPipe, buf, to_read, &got, NULL) || got == 0) break;
        char zbuf[4097];
        memcpy(zbuf, buf, (size_t)got);
        zbuf[got] = '\0';
        NtStrBuf red;
        nt_sb_init(&red);
        EnterCriticalSection(&mgr->cs);
        nt_sec_redact_text((const char *const *)mgr->redact_secrets, mgr->redact_count, zbuf, &red);
        const char *out_ptr = (red.data && red.len > 0) ? red.data : zbuf;
        size_t out_len = (red.data && red.len > 0) ? red.len : (size_t)got;
        nt_ring_write(&s->ring, out_ptr, out_len);
        LeaveCriticalSection(&mgr->cs);
        if (s->hLogFile != INVALID_HANDLE_VALUE && s->hLogFile != NULL) {
            DWORD written = 0;
            WriteFile(s->hLogFile, out_ptr, (DWORD)out_len, &written, NULL);
        }
        nt_sb_free(&red);
    }
}

static void make_summary_tail(const NtRingBuf *ring, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    size_t got = nt_ring_read_tail(ring, out, out_sz, out_sz - 1);
    while (got > 0 && (out[got - 1] == '\r' || out[got - 1] == '\n' || out[got - 1] == ' ')) {
        out[--got] = '\0';
    }
    /* Keep summary single-line-ish and readable */
    for (size_t i = 0; i < got; ++i) {
        if (out[i] == '\r') out[i] = ' ';
        else if (out[i] == '\n') out[i] = ' ';
    }
}

static DWORD WINAPI bg_task_drain_thread(LPVOID param) {
    NtBgTaskSlot *s = (NtBgTaskSlot *)param;
    NtBgTaskMgr *mgr = s->mgr;

    int timed_out = 0;
    int stopped = 0;
    DWORD exit_code = 1;

    for (;;) {
        drain_pipe_once(s, mgr);

        int req_stop = 0;
        int shutting = 0;
        EnterCriticalSection(&mgr->cs);
        req_stop = s->stop_req;
        shutting = mgr->shutting_down;
        LeaveCriticalSection(&mgr->cs);

        if (req_stop || shutting) {
            stopped = 1;
            if (s->hJob) TerminateJobObject(s->hJob, 1);
            if (s->hProcess) {
                TerminateProcess(s->hProcess, 1);
                WaitForSingleObject(s->hProcess, 2000);
            }
            break;
        }

        DWORD wr = WaitForSingleObject(s->hProcess, 40);
        if (wr == WAIT_OBJECT_0) {
            drain_pipe_once(s, mgr);
            break;
        }

        if (!s->is_daemon && s->timeout_ms > 0) {
            if ((DWORD)(GetTickCount() - s->start_tick) >= s->timeout_ms) {
                timed_out = 1;
                if (s->hJob) TerminateJobObject(s->hJob, 1);
                if (s->hProcess) {
                    TerminateProcess(s->hProcess, 1);
                    WaitForSingleObject(s->hProcess, 2000);
                }
                drain_pipe_once(s, mgr);
                break;
            }
        }
    }

    if (s->hProcess) {
        GetExitCodeProcess(s->hProcess, &exit_code);
    }
    if (s->hJob) {
        /* Explicit Job Object termination ensures zero orphans on Win2K (NT 5.0). */
        TerminateJobObject(s->hJob, exit_code);
        CloseHandle(s->hJob);
        s->hJob = NULL;
    }
    if (s->hProcess) {
        CloseHandle(s->hProcess);
        s->hProcess = NULL;
    }
    if (s->hReadPipe) {
        CloseHandle(s->hReadPipe);
        s->hReadPipe = NULL;
    }
    if (s->hLogFile != INVALID_HANDLE_VALUE && s->hLogFile != NULL) {
        FlushFileBuffers(s->hLogFile);
        CloseHandle(s->hLogFile);
        s->hLogFile = NULL;
    }
    if (s->temp_script[0]) {
        nt_fs_delete_raw(s->temp_script);
        s->temp_script[0] = '\0';
    }

    NtBgTaskState final_st;
    if (stopped) final_st = NT_BG_STOPPED;
    else if (timed_out) final_st = NT_BG_TIMED_OUT;
    else if (exit_code == 0) final_st = NT_BG_EXITED;
    else final_st = NT_BG_FAILED;

    NtBgTaskEventCb cb = NULL;
    void *ctx = NULL;
    int task_id = 0;
    char label[96] = {0};
    char summary[320] = {0};
    int want_wakeup = 0;

    EnterCriticalSection(&mgr->cs);
    s->state = final_st;
    s->exit_code = exit_code;
    s->end_tick = GetTickCount();
    task_id = s->id;
    copy_str(label, sizeof(label), s->label);
    make_summary_tail(&s->ring, summary, sizeof(summary));
    want_wakeup = (!stopped && !s->is_daemon && s->notify_on_exit && !mgr->shutting_down);
    if (!mgr->shutting_down) {
        cb = mgr->on_event;
        ctx = mgr->user_ctx;
    }
    LeaveCriticalSection(&mgr->cs);

    if (cb) {
        cb(ctx, task_id, label, final_st, exit_code, want_wakeup, summary);
    }
    return 0;
}

NtBgTaskMgr *nt_bg_mgr_create(const NtOsCaps *caps, const char *default_cwd,
                              NtBgTaskEventCb on_event, void *user_ctx) {
    NtBgTaskMgr *mgr = (NtBgTaskMgr *)calloc(1, sizeof(NtBgTaskMgr));
    if (!mgr) return NULL;
    InitializeCriticalSection(&mgr->cs);
    if (caps) {
        mgr->caps = *caps;
        mgr->has_caps = 1;
    }
    if (default_cwd && default_cwd[0]) {
        copy_str(mgr->default_cwd, sizeof(mgr->default_cwd), default_cwd);
    }
    mgr->on_event = on_event;
    mgr->user_ctx = user_ctx;
    mgr->next_id = 1;
    return mgr;
}

void nt_bg_mgr_set_cwd(NtBgTaskMgr *mgr, const char *cwd) {
    if (!mgr) return;
    EnterCriticalSection(&mgr->cs);
    copy_str(mgr->default_cwd, sizeof(mgr->default_cwd), cwd ? cwd : "");
    LeaveCriticalSection(&mgr->cs);
}

void nt_bg_mgr_set_callback(NtBgTaskMgr *mgr, NtBgTaskEventCb on_event, void *user_ctx) {
    if (!mgr) return;
    EnterCriticalSection(&mgr->cs);
    mgr->on_event = on_event;
    mgr->user_ctx = user_ctx;
    LeaveCriticalSection(&mgr->cs);
}

void nt_bg_mgr_destroy(NtBgTaskMgr *mgr) {
    if (!mgr) return;

    HANDLE threads[BG_MAX_TASKS];
    size_t nthreads = 0;

    EnterCriticalSection(&mgr->cs);
    mgr->shutting_down = 1;
    mgr->on_event = NULL;
    mgr->user_ctx = NULL;
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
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
        WaitForSingleObject(threads[i], 5000);
        CloseHandle(threads[i]);
    }

    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        if (mgr->slots[i].in_use) {
            nt_ring_free(&mgr->slots[i].ring);
            mgr->slots[i].in_use = 0;
        }
    }
    bg_clear_secrets_locked(mgr);

    DeleteCriticalSection(&mgr->cs);
    free(mgr);
}

static void build_default_label(const char *command, char *out, size_t out_sz) {
    if (!command || !command[0]) {
        copy_str(out, out_sz, "task");
        return;
    }
    while (*command == ' ' || *command == '\t') command++;
    copy_str(out, out_sz, command);
    for (char *p = out; *p; ++p) {
        if (*p == '\r' || *p == '\n' || *p == '\t') *p = ' ';
    }
    if (strlen(out) > 48 && out_sz > 48) {
        out[45] = '.';
        out[46] = '.';
        out[47] = '.';
        out[48] = '\0';
    }
}

int nt_bg_task_start(NtBgTaskMgr *mgr, const NtBgTaskStartOpts *opts,
                     NtBgTaskInfo *out_info, char *errbuf, size_t errlen) {
    if (!mgr || !opts || !opts->command || !opts->command[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing command");
        return -1;
    }

    char base_cwd[520] = {0};
    int task_id = 0;
    size_t slot_idx = BG_MAX_TASKS;

    EnterCriticalSection(&mgr->cs);
    if (mgr->shutting_down) {
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "task manager shutting down");
        return -1;
    }
    /* Find free slot; if full, recycle oldest finished slot. */
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        if (!mgr->slots[i].in_use) { slot_idx = i; break; }
    }
    if (slot_idx == BG_MAX_TASKS) {
        int oldest_id = 0x7fffffff;
        for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
            if (mgr->slots[i].in_use && mgr->slots[i].state != NT_BG_RUNNING &&
                mgr->slots[i].id < oldest_id) {
                oldest_id = mgr->slots[i].id;
                slot_idx = i;
            }
        }
        if (slot_idx < BG_MAX_TASKS) {
            if (mgr->slots[slot_idx].hThread) {
                HANDLE ht = mgr->slots[slot_idx].hThread;
                mgr->slots[slot_idx].hThread = NULL;
                CloseHandle(ht);
            }
            nt_ring_free(&mgr->slots[slot_idx].ring);
            memset(&mgr->slots[slot_idx], 0, sizeof(mgr->slots[slot_idx]));
        }
    }
    if (slot_idx == BG_MAX_TASKS) {
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "too many active background tasks (max %u)", (unsigned)BG_MAX_TASKS);
        return -1;
    }

    if (opts->cwd && opts->cwd[0]) copy_str(base_cwd, sizeof(base_cwd), opts->cwd);
    else copy_str(base_cwd, sizeof(base_cwd), mgr->default_cwd);
    task_id = mgr->next_id++;

    NtBgTaskSlot *s = &mgr->slots[slot_idx];
    memset(s, 0, sizeof(*s));
    s->in_use = 1;
    s->id = task_id;
    s->state = NT_BG_RUNNING;
    s->mgr = mgr;
    if (nt_ring_init(&s->ring, BG_RING_CAPACITY) != 0) {
        s->in_use = 0;
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory allocating task buffer");
        return -1;
    }
    LeaveCriticalSection(&mgr->cs);

    /* Ensure log directory .ntcode\tasks */
    char tasks_dir[560];
    if (base_cwd[0]) {
        size_t bl = strlen(base_cwd);
        while (bl > 0 && (base_cwd[bl - 1] == '\\' || base_cwd[bl - 1] == '/')) base_cwd[--bl] = '\0';
        snprintf(tasks_dir, sizeof(tasks_dir), "%s\\.ntcode\\tasks", base_cwd);
    } else {
        snprintf(tasks_dir, sizeof(tasks_dir), ".ntcode\\tasks");
    }
    nt_fs_mkdirs(tasks_dir);

    char log_path[580];
    snprintf(log_path, sizeof(log_path), "%s\\task_%d.log", tasks_dir, task_id);

    wchar_t *wlog = nt_utf8_to_utf16(log_path);
    HANDLE hLog = INVALID_HANDLE_VALUE;
    if (wlog) {
        hLog = CreateFileW(wlog, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        free(wlog);
        if (hLog != INVALID_HANDLE_VALUE) {
            nt_sec_restrict_file_acl(log_path);
        }
    }

    char shim_dir[MAX_PATH * 2] = {0};
    nt_proc_ensure_shims(shim_dir, sizeof(shim_dir));
    wchar_t *env_block = nt_proc_build_shim_env(shim_dir);

    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = NULL, write_pipe = NULL;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        free(env_block);
        if (hLog != INVALID_HANDLE_VALUE) CloseHandle(hLog);
        EnterCriticalSection(&mgr->cs);
        nt_ring_free(&s->ring);
        s->in_use = 0;
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CreatePipe failed");
        return -1;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                &sa, OPEN_EXISTING, 0, NULL);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = (nul_in != INVALID_HANDLE_VALUE) ? nul_in : GetStdHandle(STD_INPUT_HANDLE);

    char tmp_cmd[MAX_PATH] = {0};
    int use_tmp = 0;
    if (nt_proc_needs_temp_script(opts->command)) {
        if (nt_proc_write_temp_cmd(opts->command, tmp_cmd, sizeof(tmp_cmd)) == 0) {
            use_tmp = 1;
        }
    }

    NtStrBuf cmdline;
    nt_sb_init(&cmdline);
    wchar_t wcmd_exe[MAX_PATH];
    if (nt_sec_resolve_system_exe(L"cmd.exe", 0, wcmd_exe, MAX_PATH) == 0) {
        char *cmd_u8 = nt_utf16_to_utf8(wcmd_exe);
        if (use_tmp) {
            nt_sb_appendf(&cmdline, "\"%s\" /D /C call \"%s\"",
                          cmd_u8 ? cmd_u8 : "cmd.exe", tmp_cmd);
        } else {
            nt_sb_appendf(&cmdline, "\"%s\" /D /C \"%s\"",
                          cmd_u8 ? cmd_u8 : "cmd.exe", opts->command);
        }
        free(cmd_u8);
    } else {
        if (use_tmp) nt_sb_appendf(&cmdline, "cmd.exe /D /C call \"%s\"", tmp_cmd);
        else nt_sb_appendf(&cmdline, "cmd.exe /D /C \"%s\"", opts->command);
    }
    wchar_t *wcmd = nt_utf8_to_utf16(cmdline.data);
    nt_sb_free(&cmdline);
    wchar_t *wcwd = base_cwd[0] ? nt_utf8_to_utf16(base_cwd) : NULL;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    DWORD flags = CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | CREATE_NO_WINDOW;
    BOOL created = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, flags, env_block, wcwd, &si, &pi);
    free(wcmd);
    free(wcwd);
    free(env_block);
    CloseHandle(write_pipe);
    if (nul_in != INVALID_HANDLE_VALUE) CloseHandle(nul_in);

    if (!created) {
        DWORD err = GetLastError();
        if (tmp_cmd[0]) nt_fs_delete_raw(tmp_cmd);
        CloseHandle(read_pipe);
        if (hLog != INVALID_HANDLE_VALUE) CloseHandle(hLog);
        EnterCriticalSection(&mgr->cs);
        nt_ring_free(&s->ring);
        s->in_use = 0;
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CreateProcessW failed (err %lu)", (unsigned long)err);
        return -1;
    }

    HANDLE hJob = CreateJobObjectW(NULL, NULL);
    if (hJob) {
        if (mgr->has_caps && (mgr->caps.major > 5 || mgr->caps.minor >= 1)) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
            memset(&jeli, 0, sizeof(jeli));
            jeli.BasicLimitInformation.LimitFlags = NT_JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        }
        AssignProcessToJobObject(hJob, pi.hProcess);
    }

    uint32_t timeout_ms = 0;
    if (!opts->is_daemon) {
        timeout_ms = (opts->timeout_ms > 0) ? opts->timeout_ms : BG_DEFAULT_TIMEOUT_MS;
        if (timeout_ms > BG_MAX_TIMEOUT_MS) timeout_ms = BG_MAX_TIMEOUT_MS;
    }

    EnterCriticalSection(&mgr->cs);
    if (opts->label && opts->label[0]) copy_str(s->label, sizeof(s->label), opts->label);
    else build_default_label(opts->command, s->label, sizeof(s->label));
    copy_str(s->command, sizeof(s->command), opts->command);
    copy_str(s->cwd, sizeof(s->cwd), base_cwd);
    copy_str(s->log_path, sizeof(s->log_path), log_path);
    s->is_daemon = opts->is_daemon ? 1 : 0;
    s->notify_on_exit = (opts->notify_on_exit && !opts->is_daemon) ? 1 : 0;
    s->timeout_ms = timeout_ms;
    s->pid = (unsigned long)pi.dwProcessId;
    s->start_tick = GetTickCount();
    s->end_tick = s->start_tick;
    s->hProcess = pi.hProcess;
    s->hJob = hJob;
    if (tmp_cmd[0]) copy_str(s->temp_script, sizeof(s->temp_script), tmp_cmd);
    s->hReadPipe = read_pipe;
    s->hLogFile = (hLog != INVALID_HANDLE_VALUE) ? hLog : NULL;

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    HANDLE hThread = CreateThread(NULL, 0, bg_task_drain_thread, s, 0, NULL);
    if (!hThread) {
        if (s->hJob) { TerminateJobObject(s->hJob, 1); CloseHandle(s->hJob); s->hJob = NULL; }
        TerminateProcess(s->hProcess, 1);
        CloseHandle(s->hProcess); s->hProcess = NULL;
        CloseHandle(s->hReadPipe); s->hReadPipe = NULL;
        if (s->hLogFile) { CloseHandle(s->hLogFile); s->hLogFile = NULL; }
        nt_ring_free(&s->ring);
        s->in_use = 0;
        LeaveCriticalSection(&mgr->cs);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CreateThread failed for background task");
        return -1;
    }
    s->hThread = hThread;

    if (out_info) fill_info_locked(s, out_info);
    LeaveCriticalSection(&mgr->cs);
    return task_id;
}

int nt_bg_task_list(NtBgTaskMgr *mgr, NtBgTaskInfo **out_items, size_t *out_count) {
    if (!out_items || !out_count) return -1;
    *out_items = NULL;
    *out_count = 0;
    if (!mgr) return 0;

    EnterCriticalSection(&mgr->cs);
    size_t n = 0;
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        if (mgr->slots[i].in_use) n++;
    }
    if (n == 0) {
        LeaveCriticalSection(&mgr->cs);
        return 0;
    }
    NtBgTaskInfo *arr = (NtBgTaskInfo *)calloc(n, sizeof(NtBgTaskInfo));
    if (!arr) {
        LeaveCriticalSection(&mgr->cs);
        return -1;
    }
    size_t k = 0;
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        if (mgr->slots[i].in_use) fill_info_locked(&mgr->slots[i], &arr[k++]);
    }
    LeaveCriticalSection(&mgr->cs);

    *out_items = arr;
    *out_count = k;
    return 0;
}

int nt_bg_task_get_info(NtBgTaskMgr *mgr, int task_id, NtBgTaskInfo *out_info) {
    if (!mgr || !out_info || task_id <= 0) return -1;
    int rc = -1;
    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].id == task_id) {
            fill_info_locked(&mgr->slots[i], out_info);
            rc = 0;
            break;
        }
    }
    LeaveCriticalSection(&mgr->cs);
    return rc;
}

int nt_bg_task_read_output(NtBgTaskMgr *mgr, int task_id, size_t tail_bytes,
                           NtStrBuf *out, uint64_t *total_bytes_out,
                           int *truncated_out, NtBgTaskState *state_out,
                           unsigned long *exit_code_out) {
    if (!mgr || !out || task_id <= 0) return -1;
    if (tail_bytes == 0 || tail_bytes > BG_RING_CAPACITY) tail_bytes = BG_RING_CAPACITY;

    char *tmp = (char *)malloc(tail_bytes + 1);
    if (!tmp) return -1;

    int found = 0;
    size_t got = 0;
    uint64_t total = 0;
    NtBgTaskState st = NT_BG_FAILED;
    unsigned long ec = 0;

    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        NtBgTaskSlot *s = &mgr->slots[i];
        if (s->in_use && s->id == task_id) {
            found = 1;
            got = nt_ring_read_tail(&s->ring, tmp, tail_bytes + 1, tail_bytes);
            total = s->ring.total_written;
            st = s->state;
            ec = s->exit_code;
            break;
        }
    }
    LeaveCriticalSection(&mgr->cs);

    if (!found) {
        free(tmp);
        return -1;
    }

    nt_sb_append(out, tmp, got);
    free(tmp);
    if (total_bytes_out) *total_bytes_out = total;
    if (truncated_out) *truncated_out = (total > (uint64_t)got) ? 1 : 0;
    if (state_out) *state_out = st;
    if (exit_code_out) *exit_code_out = ec;
    return 0;
}

int nt_bg_task_wait(NtBgTaskMgr *mgr, int task_id, uint32_t wait_ms,
                    int (*should_cancel)(void *ctx), void *cancel_ctx,
                    uint32_t *waited_ms_out) {
    if (waited_ms_out) *waited_ms_out = 0;
    if (!mgr || task_id <= 0 || wait_ms == 0) return -1;
    DWORD start = GetTickCount();
    int found = 0;
    for (;;) {
        NtBgTaskState st = NT_BG_FAILED;
        found = 0;
        EnterCriticalSection(&mgr->cs);
        for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
            if (mgr->slots[i].in_use && mgr->slots[i].id == task_id) {
                found = 1;
                st = mgr->slots[i].state;
                break;
            }
        }
        LeaveCriticalSection(&mgr->cs);
        if (!found) return -1;
        if (st != NT_BG_RUNNING) break;
        if (should_cancel && should_cancel(cancel_ctx)) break;
        DWORD elapsed = GetTickCount() - start;
        if (elapsed >= wait_ms) break;
        DWORD remain = wait_ms - elapsed;
        Sleep(remain < 50u ? remain : 50u);
    }
    if (waited_ms_out) *waited_ms_out = (uint32_t)(GetTickCount() - start);
    return 0;
}

int nt_bg_task_stop(NtBgTaskMgr *mgr, int task_id) {
    if (!mgr || task_id <= 0) return -1;
    int found = 0;
    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        NtBgTaskSlot *s = &mgr->slots[i];
        if (s->in_use && s->id == task_id) {
            found = 1;
            if (s->state == NT_BG_RUNNING) {
                s->stop_req = 1;
                if (s->hJob) TerminateJobObject(s->hJob, 1);
                if (s->hProcess) TerminateProcess(s->hProcess, 1);
            }
            break;
        }
    }
    LeaveCriticalSection(&mgr->cs);
    return found ? 0 : -1;
}

int nt_bg_task_clear_finished(NtBgTaskMgr *mgr) {
    if (!mgr) return 0;
    int cleared = 0;
    HANDLE to_close[BG_MAX_TASKS];
    size_t nc = 0;

    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        NtBgTaskSlot *s = &mgr->slots[i];
        if (s->in_use && s->state != NT_BG_RUNNING) {
            if (s->hThread) {
                to_close[nc++] = s->hThread;
                s->hThread = NULL;
            }
            nt_ring_free(&s->ring);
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

int nt_bg_task_running_count(NtBgTaskMgr *mgr) {
    if (!mgr) return 0;
    int cnt = 0;
    EnterCriticalSection(&mgr->cs);
    for (size_t i = 0; i < BG_MAX_TASKS; ++i) {
        if (mgr->slots[i].in_use && mgr->slots[i].state == NT_BG_RUNNING) cnt++;
    }
    LeaveCriticalSection(&mgr->cs);
    return cnt;
}

#else /* Non-Windows host stub for unit testing NtRingBuf */

NtBgTaskMgr *nt_bg_mgr_create(const NtOsCaps *caps, const char *default_cwd,
                              NtBgTaskEventCb on_event, void *user_ctx) {
    (void)caps; (void)default_cwd; (void)on_event; (void)user_ctx;
    return NULL;
}
void nt_bg_mgr_destroy(NtBgTaskMgr *mgr) { (void)mgr; }
void nt_bg_mgr_set_cwd(NtBgTaskMgr *mgr, const char *cwd) { (void)mgr; (void)cwd; }
void nt_bg_mgr_set_redact_config(NtBgTaskMgr *mgr, const struct NtConfig *cfg) { (void)mgr; (void)cfg; }
void nt_bg_mgr_set_callback(NtBgTaskMgr *mgr, NtBgTaskEventCb on_event, void *user_ctx) {
    (void)mgr; (void)on_event; (void)user_ctx;
}
int nt_bg_task_start(NtBgTaskMgr *mgr, const NtBgTaskStartOpts *opts,
                     NtBgTaskInfo *out_info, char *errbuf, size_t errlen) {
    (void)mgr; (void)opts; (void)out_info;
    if (errbuf && errlen) snprintf(errbuf, errlen, "not supported on host");
    return -1;
}
int nt_bg_task_list(NtBgTaskMgr *mgr, NtBgTaskInfo **out_items, size_t *out_count) {
    (void)mgr;
    if (out_items) *out_items = NULL;
    if (out_count) *out_count = 0;
    return 0;
}
int nt_bg_task_get_info(NtBgTaskMgr *mgr, int task_id, NtBgTaskInfo *out_info) {
    (void)mgr; (void)task_id; (void)out_info;
    return -1;
}
int nt_bg_task_read_output(NtBgTaskMgr *mgr, int task_id, size_t tail_bytes,
                           NtStrBuf *out, uint64_t *total_bytes_out,
                           int *truncated_out, NtBgTaskState *state_out,
                           unsigned long *exit_code_out) {
    (void)mgr; (void)task_id; (void)tail_bytes; (void)out;
    (void)total_bytes_out; (void)truncated_out; (void)state_out; (void)exit_code_out;
    return -1;
}
int nt_bg_task_wait(NtBgTaskMgr *mgr, int task_id, uint32_t wait_ms,
                    int (*should_cancel)(void *ctx), void *cancel_ctx,
                    uint32_t *waited_ms_out) {
    (void)mgr; (void)task_id; (void)wait_ms; (void)should_cancel; (void)cancel_ctx;
    if (waited_ms_out) *waited_ms_out = 0;
    return 0;
}
int nt_bg_task_stop(NtBgTaskMgr *mgr, int task_id) { (void)mgr; (void)task_id; return -1; }
int nt_bg_task_clear_finished(NtBgTaskMgr *mgr) { (void)mgr; return 0; }
int nt_bg_task_running_count(NtBgTaskMgr *mgr) { (void)mgr; return 0; }

#endif /* _WIN32 */
