#include "tools/proc_tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "yyjson.h"

#include "core/bg_tasks.h"
#include "core/sec.h"
#include "core/strbuf.h"
#include "platform/utf.h"
#include "tools/fs_tools.h"

#define PROC_DEFAULT_TIMEOUT_MS 30000u
#define PROC_MAX_OUTPUT_BYTES   32768u

/* XP+ limit flag: never pass to SetInformationJobObject on NT 5.0 (Win2K). */
#ifndef NT_JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
#define NT_JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 0x00002000u
#endif

static char *make_proc_error(const char *msg) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    yyjson_mut_obj_add_str(doc, root, "error", msg ? msg : "proc_exec failed");
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

int nt_proc_ensure_shims(char *shim_dir_out, size_t shim_dir_len) {
    wchar_t wtemp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, wtemp);
    if (n == 0 || n >= MAX_PATH) return -1;

    char *temp_u = nt_utf16_to_utf8(wtemp);
    if (!temp_u) return -1;
    size_t tl = strlen(temp_u);
    while (tl > 0 && temp_u[tl - 1] == '\\') temp_u[--tl] = '\0';

    char shim_dir[MAX_PATH * 2];
    snprintf(shim_dir, sizeof(shim_dir), "%s\\ntcode-shims-%lu",
             temp_u, (unsigned long)GetCurrentProcessId());
    free(temp_u);

    if (nt_fs_mkdirs(shim_dir) != 0) return -1;
    wchar_t *wsd = nt_utf8_to_utf16(shim_dir);
    if (wsd) {
        DWORD attr = GetFileAttributesW(wsd);
        free(wsd);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            return -1;
        }
    }
    nt_sec_restrict_file_acl(shim_dir);

    char exe_path[MAX_PATH * 2];
    if (nt_fs_get_exe_path(exe_path, sizeof(exe_path)) != 0) return -1;

    NtStrBuf esc_exe;
    nt_sb_init(&esc_exe);
    for (const char *p = exe_path; *p; ++p) {
        if (*p == '%') nt_sb_append(&esc_exe, "%%", 2);
        else nt_sb_append_char(&esc_exe, *p);
    }

    static const char *const APPLETS[] = { "rg", "curl", "jq", "sha256sum", "sha1sum", "md5sum", "unzip", NULL };
    for (int i = 0; APPLETS[i]; ++i) {
        char cmd_path[MAX_PATH * 2 + 16];
        snprintf(cmd_path, sizeof(cmd_path), "%s\\%s.cmd", shim_dir, APPLETS[i]);
        NtStrBuf body;
        nt_sb_init(&body);
        nt_sb_appendf(&body, "@echo off\r\n\"%s\" --applet %s %%*\r\n",
                      esc_exe.data ? esc_exe.data : exe_path, APPLETS[i]);
        nt_fs_write_raw(cmd_path, body.data ? body.data : "", body.len);
        nt_sb_free(&body);
    }
    nt_sb_free(&esc_exe);

    if (shim_dir_out && shim_dir_len > 0) {
        snprintf(shim_dir_out, shim_dir_len, "%s", shim_dir);
    }
    return 0;
}

/* Build Unicode environment block with shim_dir prepended to PATH. */
wchar_t *nt_proc_build_shim_env(const char *shim_dir) {
    if (!shim_dir || !*shim_dir) return NULL;
    wchar_t *wshim = nt_utf8_to_utf16(shim_dir);
    if (!wshim) return NULL;

    wchar_t *orig = GetEnvironmentStringsW();
    if (!orig) {
        free(wshim);
        return NULL;
    }

    /* Compute total wchar_t size including trailing double NUL. */
    size_t orig_wchars = 0;
    const wchar_t *p = orig;
    while (*p) {
        size_t l = wcslen(p) + 1;
        orig_wchars += l;
        p += l;
    }

    size_t extra = wcslen(wshim) + 16;
    wchar_t *out = (wchar_t *)malloc((orig_wchars + extra + 2) * sizeof(wchar_t));
    if (!out) {
        FreeEnvironmentStringsW(orig);
        free(wshim);
        return NULL;
    }

    wchar_t *dst = out;
    int replaced_path = 0;
    p = orig;
    while (*p) {
        size_t l = wcslen(p);
        if (_wcsnicmp(p, L"NTCODE_API_KEY=", 15) == 0 ||
            _wcsnicmp(p, L"OPENAI_API_KEY=", 15) == 0 ||
            _wcsnicmp(p, L"ANTHROPIC_API_KEY=", 18) == 0 ||
            _wcsnicmp(p, L"OPENROUTER_API_KEY=", 19) == 0 ||
            _wcsnicmp(p, L"FIREWORKS_API_KEY=", 18) == 0 ||
            _wcsnicmp(p, L"GITHUB_TOKEN=", 13) == 0 ||
            _wcsnicmp(p, L"GH_TOKEN=", 9) == 0) {
            p += l + 1;
            continue;
        }
        if (_wcsnicmp(p, L"PATH=", 5) == 0 && !replaced_path) {
            replaced_path = 1;
            int w = swprintf(dst, extra + l + 1, L"PATH=%ls;%ls", wshim, p + 5);
            if (w > 0) dst += (size_t)w + 1;
        } else {
            memcpy(dst, p, (l + 1) * sizeof(wchar_t));
            dst += l + 1;
        }
        p += l + 1;
    }
    if (!replaced_path) {
        int w = swprintf(dst, extra, L"PATH=%ls", wshim);
        if (w > 0) dst += (size_t)w + 1;
    }
    *dst = L'\0';

    FreeEnvironmentStringsW(orig);
    free(wshim);
    return out;
}

static volatile LONG g_tmp_cmd_seq = 0;

int nt_proc_write_temp_cmd(const char *command, char *path_out, size_t path_cap) {
    if (!command || !path_out || path_cap == 0) return -1;
    path_out[0] = '\0';
    wchar_t wtmp[MAX_PATH];
    DWORD tlen = GetTempPathW(MAX_PATH, wtmp);
    if (tlen == 0 || tlen >= MAX_PATH) return -1;
    char *tmp_u8 = nt_utf16_to_utf8(wtmp);
    if (!tmp_u8) return -1;
    LONG seq = InterlockedIncrement(&g_tmp_cmd_seq);
    size_t tl = strlen(tmp_u8);
    int has_sep = (tl > 0 && (tmp_u8[tl - 1] == '\\' || tmp_u8[tl - 1] == '/'));
    int n = snprintf(path_out, path_cap, "%s%sntcode_cmd_%lu_%ld.cmd",
                     tmp_u8, has_sep ? "" : "\\",
                     (unsigned long)GetCurrentProcessId(), (long)seq);
    free(tmp_u8);
    if (n <= 0 || (size_t)n >= path_cap) {
        path_out[0] = '\0';
        return -1;
    }
    NtStrBuf script;
    nt_sb_init(&script);
    int ok = (nt_proc_format_batch_script(command, &script) == 0 &&
              nt_fs_write_raw(path_out, script.data ? script.data : "", script.len) == 0);
    nt_sb_free(&script);
    if (!ok) {
        nt_fs_delete_raw(path_out);
        path_out[0] = '\0';
        return -1;
    }
    nt_sec_restrict_file_acl(path_out);
    return 0;
}

char *nt_tool_proc_exec(const char *args_json, const NtOsCaps *caps) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_proc_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *cv = yyjson_obj_get(root, "command");
    if (!yyjson_is_str(cv)) {
        yyjson_doc_free(doc);
        return make_proc_error("missing required string parameter: command");
    }
    const char *command = yyjson_get_str(cv);
    yyjson_val *dv = yyjson_obj_get(root, "cwd");
    const char *cwd = yyjson_is_str(dv) ? yyjson_get_str(dv) : NULL;
    yyjson_val *tv = yyjson_obj_get(root, "timeout_ms");
    uint64_t raw_timeout = (yyjson_is_uint(tv) && yyjson_get_uint(tv) > 0)
        ? yyjson_get_uint(tv)
        : PROC_DEFAULT_TIMEOUT_MS;
    if (raw_timeout > 300000u) raw_timeout = 300000u;
    DWORD timeout_ms = (DWORD)raw_timeout;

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
        yyjson_doc_free(doc);
        return make_proc_error("CreatePipe failed");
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
    if (nt_proc_needs_temp_script(command)) {
        if (nt_proc_write_temp_cmd(command, tmp_cmd, sizeof(tmp_cmd)) == 0) {
            use_tmp = 1;
        }
    }

    NtStrBuf cmdline;
    nt_sb_init(&cmdline);
    wchar_t wcmd_exe[MAX_PATH];
    if (nt_sec_resolve_system_exe(L"cmd.exe", 0, wcmd_exe, MAX_PATH) == 0) {
        char *cmd_u8 = nt_utf16_to_utf8(wcmd_exe);
        if (use_tmp) {
            nt_sb_appendf(&cmdline, "\"%s\" /D /C call \"%s\"", cmd_u8 ? cmd_u8 : "cmd.exe", tmp_cmd);
        } else {
            nt_sb_appendf(&cmdline, "\"%s\" /D /C \"%s\"", cmd_u8 ? cmd_u8 : "cmd.exe", command);
        }
        free(cmd_u8);
    } else {
        if (use_tmp) nt_sb_appendf(&cmdline, "cmd.exe /D /C call \"%s\"", tmp_cmd);
        else nt_sb_appendf(&cmdline, "cmd.exe /D /C \"%s\"", command);
    }
    wchar_t *wcmd = nt_utf8_to_utf16(cmdline.data);
    nt_sb_free(&cmdline);
    wchar_t *wcwd = (cwd && *cwd) ? nt_utf8_to_utf16(cwd) : NULL;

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
        yyjson_doc_free(doc);
        char ebuf[128];
        snprintf(ebuf, sizeof(ebuf), "CreateProcessW failed (err %lu)", (unsigned long)err);
        return make_proc_error(ebuf);
    }

    /* Job Object for tree cleanup (Win2K-safe: never set KILL_ON_JOB_CLOSE on NT 5.0). */
    HANDLE hJob = CreateJobObjectW(NULL, NULL);
    if (hJob) {
        if (caps && (caps->major > 5 || caps->minor >= 1)) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
            memset(&jeli, 0, sizeof(jeli));
            jeli.BasicLimitInformation.LimitFlags = NT_JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        }
        AssignProcessToJobObject(hJob, pi.hProcess);
    }

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    NtStrBuf out;
    nt_sb_init(&out);
    int truncated = 0;
    int timed_out = 0;
    DWORD start_tick = GetTickCount();
    char buf[4096];

    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(read_pipe, NULL, 0, NULL, &avail, NULL) && avail > 0) {
            DWORD to_read = (avail < sizeof(buf)) ? avail : (DWORD)sizeof(buf);
            DWORD got = 0;
            if (ReadFile(read_pipe, buf, to_read, &got, NULL) && got > 0) {
                if (out.len < PROC_MAX_OUTPUT_BYTES) {
                    size_t take = got;
                    if (out.len + take > PROC_MAX_OUTPUT_BYTES) {
                        take = PROC_MAX_OUTPUT_BYTES - out.len;
                        truncated = 1;
                    }
                    nt_sb_append(&out, buf, take);
                } else {
                    truncated = 1;
                }
                continue;
            }
        }

        DWORD wr = WaitForSingleObject(pi.hProcess, 25);
        if (wr == WAIT_OBJECT_0) {
            /* Drain any remaining bytes after process exit. */
            while (PeekNamedPipe(read_pipe, NULL, 0, NULL, &avail, NULL) && avail > 0) {
                DWORD to_read = (avail < sizeof(buf)) ? avail : (DWORD)sizeof(buf);
                DWORD got = 0;
                if (!ReadFile(read_pipe, buf, to_read, &got, NULL) || got == 0) break;
                if (out.len < PROC_MAX_OUTPUT_BYTES) {
                    size_t take = got;
                    if (out.len + take > PROC_MAX_OUTPUT_BYTES) {
                        take = PROC_MAX_OUTPUT_BYTES - out.len;
                        truncated = 1;
                    }
                    nt_sb_append(&out, buf, take);
                } else {
                    truncated = 1;
                }
            }
            break;
        }

        if ((DWORD)(GetTickCount() - start_tick) >= timeout_ms) {
            timed_out = 1;
            break;
        }
    }

    if (timed_out) {
        if (hJob) TerminateJobObject(hJob, 1);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 2000);
    }

    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    if (hJob) {
        /* Explicit cleanup ensures no orphaned child processes on Win2K (NT 5.0). */
        TerminateJobObject(hJob, exit_code);
        CloseHandle(hJob);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(read_pipe);
    if (tmp_cmd[0]) nt_fs_delete_raw(tmp_cmd);

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", !timed_out);
    yyjson_mut_obj_add_uint(mdoc, mroot, "exit_code", exit_code);
    yyjson_mut_obj_add_bool(mdoc, mroot, "timed_out", timed_out != 0);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", truncated != 0);
    yyjson_mut_obj_add_str(mdoc, mroot, "output", out.data ? out.data : "");

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    nt_sb_free(&out);
    yyjson_doc_free(doc);
    return res;
}
