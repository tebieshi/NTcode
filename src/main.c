#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#endif

#define PCRE2_CODE_UNIT_WIDTH 8
#include "pcre2.h"
#include "sqlite3.h"
#include "yyjson.h"

#include "applets/applets.h"
#include "core/agent_loop.h"
#include "core/sec.h"
#include "core/config.h"
#include "net/tls_proxy.h"
#include "net/tls_sock.h"
#include "platform/install_helper.h"
#include "platform/os_caps.h"
#include "platform/utf.h"
#include "platform/win32_gui.h"
#include "tools/fs_tools.h"

#define NTCODE_VERSION "1.12.0 (i686-nt5.0)"

#ifdef _WIN32
typedef DWORD (WINAPI *PFN_GetConsoleProcessList)(LPDWORD, DWORD);

static int launched_by_double_click(int argc) {
    if (argc != 1) return 0;
    DWORD cm_in = 0, cm_out = 0;
    HANDLE hin = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(hin, &cm_in) || !GetConsoleMode(hout, &cm_out)) return 0;

    /* XP / Vista / Win7: single process attached to console == Explorer double-click. */
    HMODULE h_k32 = GetModuleHandleW(L"kernel32.dll");
    union { FARPROC fp; PFN_GetConsoleProcessList fn; } u;
    u.fp = h_k32 ? GetProcAddress(h_k32, "GetConsoleProcessList") : NULL;
    if (u.fn) {
        DWORD pids[4] = {0};
        DWORD n = u.fn(pids, 4);
        return (n == 1) ? 1 : 0;
    }

    /* Windows 2000 fallback: fresh (0,0) cursor or explorer.exe parent process. */
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(hout, &csbi) &&
        csbi.dwCursorPosition.X == 0 && csbi.dwCursorPosition.Y == 0) {
        return 1;
    }
    DWORD self_pid = GetCurrentProcessId();
    DWORD parent_pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe;
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (pe.th32ProcessID == self_pid) {
                    parent_pid = pe.th32ParentProcessID;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        if (parent_pid != 0) {
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (pe.th32ProcessID == parent_pid) {
                        const wchar_t *base = wcsrchr(pe.szExeFile, L'\\');
                        base = base ? (base + 1) : pe.szExeFile;
                        if (_wcsicmp(base, L"explorer.exe") == 0) {
                            CloseHandle(snap);
                            return 1;
                        }
                        break;
                    }
                } while (Process32NextW(snap, &pe));
            }
        }
        CloseHandle(snap);
    }
    return 0;
}
#endif

#ifdef _WIN32
static volatile LONG g_proxy_only_stop = 0;
static BOOL WINAPI proxy_only_ctrl_handler(DWORD ctrl_type) {
    (void)ctrl_type;
    InterlockedExchange(&g_proxy_only_stop, 1);
    return TRUE;
}
#endif

static void print_usage(FILE *out) {
    fprintf(out,
            "NTcode %s — Native AI coding harness for Windows 2000 SP4 - Windows 7\n\n"
            "Usage:\n"
            "  ntcode [options]                          Start interactive chat/coding session\n"
            "  ntcode --gui [options]                    Launch native Windows 2000 GUI\n"
            "  ntcode --cli [options]                    Force CLI mode (skip auto-GUI on double-click)\n"
            "  ntcode --setup [--gui]                    Run first-time setup wizard\n"
            "  ntcode [options] -p \"<prompt>\"            Run one-shot prompt\n"
            "  ntcode --init-config [path]               Write starter ntcode.json\n"
            "  ntcode --caps [--json]                    Print OS capabilities\n"
            "  ntcode --self-test [--tls-host H] [--skip-net]\n"
            "  ntcode --applet <rg|curl|jq|sha256sum|sha1sum|md5sum|unzip> [args...]\n"
            "  ntcode --version | --help\n\n"
            "Options:\n"
            "  --config <path>            Config JSON path (default: Documents\\NTcode\\config.json)\n"
            "  --cwd <dir>                Start in the specified workspace directory\n"
            "  --resume [session_id]      Resume a saved session (default: latest)\n"
            "  --ephemeral                In-memory session (:memory:, zero disk history)\n"
            "  --base-url <url>           OpenAI-compatible API base URL\n"
            "  --api-key <key>            API key (or NTCODE_API_KEY / OPENAI_API_KEY)\n"
            "  --model <name>             Model identifier\n"
            "  --reasoning-effort <lvl>   e.g. low, medium, high, xhigh\n"
            "  --mode <audit|confirm|yolo>\n"
            "  --yolo                     Auto-approve tool calls (same as --mode yolo)\n"
            "  --trust-cwd                Auto-allow edits inside current directory\n"
            "  --plain                    Disable Win32 console colors\n"
            "  --keep-console             Keep console attached when using --gui\n"
            "  --tls-proxy [port]         Enable loopback HTTP->TLS 1.3 proxy (default 8088)\n"
            "  --proxy-only [port]        Run standalone loopback TLS 1.3 proxy until Ctrl+C\n"
            "  --no-verify-tls            Disable TLS certificate verification\n\n"
            "Environment variables (override config file):\n"
            "  NTCODE_BASE_URL, NTCODE_API_KEY, OPENAI_API_KEY (fallback),\n"
            "  NTCODE_MODEL, NTCODE_REASONING_EFFORT, NTCODE_PROMPT_CACHE_KEY, NTCODE_MODE\n",
            NTCODE_VERSION);
}

static void prompt_line_buf(const char *label, const char *def_val, char *out, size_t out_len) {
    if (def_val && def_val[0]) {
        printf("%s [%s]: ", label, def_val);
    } else {
        printf("%s: ", label);
    }
    fflush(stdout);
    char line[512];
    if (!fgets(line, sizeof(line), stdin)) {
        if (def_val && def_val != out) snprintf(out, out_len, "%s", def_val);
        return;
    }
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\t')) {
        line[--n] = '\0';
    }
    if (n > 0) {
        snprintf(out, out_len, "%s", line);
    } else if (def_val && def_val != out) {
        snprintf(out, out_len, "%s", def_val);
    }
}

static int prompt_yes_no(const char *label, int default_yes) {
    printf("%s [%s]: ", label, default_yes ? "Y/n" : "y/N");
    fflush(stdout);
    char line[64];
    if (!fgets(line, sizeof(line), stdin)) return default_yes;
    if (line[0] == '\r' || line[0] == '\n' || line[0] == '\0') return default_yes;
    if (line[0] == 'y' || line[0] == 'Y') return 1;
    if (line[0] == 'n' || line[0] == 'N') return 0;
    return default_yes;
}

static int run_cli_setup(NtConfig *cfg, const NtOsCaps *caps) {
    char global_dir[512] = {0};
    char global_cfg[512] = {0};
    nt_install_get_global_dir(global_dir, sizeof(global_dir));
    nt_install_get_global_config_path(global_cfg, sizeof(global_cfg));

    printf("\nNTcode %s First-Time Setup (%s)\n", NTCODE_VERSION, caps->os_name);
    printf("--------------------------------------------------\n");
    printf("Global config: %s\n\n", global_cfg[0] ? global_cfg : "ntcode.json");

    char buf[256];
    snprintf(buf, sizeof(buf), "%s", cfg->base_url);
    prompt_line_buf("Base URL", buf, cfg->base_url, sizeof(cfg->base_url));

    printf("API Key (leave blank for local endpoint)%s: ",
           cfg->api_key[0] ? " [keep existing]" : "");
    fflush(stdout);
    char key_in[256];
    if (fgets(key_in, sizeof(key_in), stdin)) {
        size_t kn = strlen(key_in);
        while (kn > 0 && (key_in[kn - 1] == '\r' || key_in[kn - 1] == '\n')) key_in[--kn] = '\0';
        if (kn > 0) {
            snprintf(cfg->api_key, sizeof(cfg->api_key), "%s", key_in);
            cfg->api_key_from_env = 0;
        }
    }

    snprintf(buf, sizeof(buf), "%s", cfg->model);
    prompt_line_buf("Model", buf, cfg->model, sizeof(cfg->model));

    char ebuf[32];
    snprintf(ebuf, sizeof(ebuf), "%s", cfg->reasoning_effort);
    prompt_line_buf("Reasoning effort (none/low/medium/high/xhigh)", ebuf, ebuf, sizeof(ebuf));
    if (nt_stricmp(ebuf, "none") == 0 || ebuf[0] == '\0') cfg->reasoning_effort[0] = '\0';
    else snprintf(cfg->reasoning_effort, sizeof(cfg->reasoning_effort), "%s", ebuf);

    char mbuf[32];
    snprintf(mbuf, sizeof(mbuf), "%s", nt_config_mode_name(cfg->approval_mode));
    prompt_line_buf("Default mode (confirm/audit/yolo)", mbuf, mbuf, sizeof(mbuf));
    NtApprovalMode parsed;
    if (nt_config_parse_mode(mbuf, &parsed) == 0) cfg->approval_mode = parsed;

    cfg->trust_cwd = prompt_yes_no("Trust current directory for file edits?", cfg->trust_cwd);

    int do_copy = prompt_yes_no("Copy ntcode.exe into Documents\\NTcode\\?", 1);
    int do_lnk = prompt_yes_no("Create \"NTcode\" shortcut on Desktop?", 1);
    int do_path = prompt_yes_no("Add NTcode folder to your user PATH?", 1);

    const char *save_path = global_cfg[0] ? global_cfg : "ntcode.json";
    char err[256] = {0};
    if (nt_config_save_file(cfg, save_path, err, sizeof(err)) == 0) {
        snprintf(cfg->config_path, sizeof(cfg->config_path), "%s", save_path);
        printf("[OK] Saved config: %s\n", save_path);
    } else {
        fprintf(stderr, "[WARN] Failed to save config: %s\n", err);
    }

    char target_exe[512] = {0};
#ifdef _WIN32
    wchar_t wself[MAX_PATH];
    if (GetModuleFileNameW(NULL, wself, MAX_PATH) > 0) {
        char *su = nt_utf16_to_utf8(wself);
        if (su) {
            snprintf(target_exe, sizeof(target_exe), "%s", su);
            free(su);
        }
    }
#endif
    if (do_copy) {
        char dest_exe[512] = {0};
        err[0] = '\0';
        if (nt_install_copy_exe_to_global(dest_exe, sizeof(dest_exe), err, sizeof(err)) == 0) {
            snprintf(target_exe, sizeof(target_exe), "%s", dest_exe);
            printf("[OK] Installed exe: %s\n", dest_exe);
        } else {
            fprintf(stderr, "[WARN] Failed to copy exe: %s\n", err);
        }
    }

    if (do_lnk && target_exe[0]) {
        char lnk_out[512] = {0};
        err[0] = '\0';
        if (nt_install_create_desktop_shortcut(target_exe, global_dir[0] ? global_dir : NULL,
                                               lnk_out, sizeof(lnk_out), err, sizeof(err)) == 0) {
            printf("[OK] Created shortcut: %s\n", lnk_out);
        } else {
            fprintf(stderr, "[WARN] Failed to create shortcut: %s\n", err);
        }
    }

    if (do_path) {
        char path_dir[512] = {0};
        if (do_copy && global_dir[0]) {
            snprintf(path_dir, sizeof(path_dir), "%s", global_dir);
        } else if (target_exe[0]) {
            snprintf(path_dir, sizeof(path_dir), "%s", target_exe);
            char *sep = strrchr(path_dir, '\\');
            if (sep) *sep = '\0';
        }
        if (path_dir[0]) {
            int already = 0;
            err[0] = '\0';
            if (nt_install_add_to_user_path(path_dir, &already, err, sizeof(err)) == 0) {
                if (already) printf("[OK] Already in user PATH: %s\n", path_dir);
                else printf("[OK] Added to user PATH (open a new cmd.exe to use): %s\n", path_dir);
            } else {
                fprintf(stderr, "[WARN] Failed to update user PATH: %s\n", err);
            }
        }
    }
    printf("--------------------------------------------------\n\n");
    return 0;
}

static int test_os_caps(void) {
    NtOsCaps caps;
    nt_os_caps_probe(&caps);
    if (caps.major < 5) {
        printf("[FAIL] os_caps: unexpected NT version %u.%u\n", caps.major, caps.minor);
        return 1;
    }
    char *json = nt_os_caps_to_json(&caps);
    if (!json || !strstr(json, "\"os_name\"")) {
        free(json);
        printf("[FAIL] os_caps: JSON serialization failed\n");
        return 1;
    }
    free(json);
    printf("[PASS] os_caps: %s (NT %u.%u.%u, %u CPU, %u MB RAM, admin=%d, wow64=%d)\n",
           caps.os_name, caps.major, caps.minor, caps.build,
           caps.cpu_count, caps.ram_total_mb, caps.is_admin, caps.is_wow64);
    return 0;
}

static int test_utf(void) {
    const char *sample = "C:\\WINNT\\System32\\config — NTcode Ω ✓";
    wchar_t *w = nt_utf8_to_utf16(sample);
    if (!w) {
        printf("[FAIL] utf: nt_utf8_to_utf16 returned NULL\n");
        return 1;
    }
    char *back = nt_utf16_to_utf8(w);
    free(w);
    if (!back || strcmp(back, sample) != 0) {
        printf("[FAIL] utf: round-trip mismatch\n");
        free(back);
        return 1;
    }
    free(back);
    printf("[PASS] utf: UTF-8 <-> UTF-16LE round-trip OK\n");
    return 0;
}

static int test_yyjson(void) {
    const char *input = "{\"tool\":\"reg_query\",\"args\":{\"key\":\"HKLM\\\\SYSTEM\",\"view\":\"default\"}}";
    yyjson_doc *doc = yyjson_read(input, strlen(input), 0);
    if (!doc) {
        printf("[FAIL] yyjson: parse failed\n");
        return 1;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *tool = yyjson_obj_get(root, "tool");
    yyjson_val *args = yyjson_obj_get(root, "args");
    yyjson_val *key = yyjson_obj_get(args, "key");
    if (!yyjson_is_str(tool) || strcmp(yyjson_get_str(tool), "reg_query") != 0 ||
        !yyjson_is_str(key) || strcmp(yyjson_get_str(key), "HKLM\\SYSTEM") != 0) {
        yyjson_doc_free(doc);
        printf("[FAIL] yyjson: unexpected field values\n");
        return 1;
    }
    char *out = yyjson_write(doc, 0, NULL);
    yyjson_doc_free(doc);
    if (!out) {
        printf("[FAIL] yyjson: serialize failed\n");
        return 1;
    }
    free(out);
    printf("[PASS] yyjson: tool-call JSON parse & serialize OK\n");
    return 0;
}

static int test_pcre2(void) {
    const char *pattern = "HKEY_LOCAL_MACHINE\\\\([A-Za-z0-9_]+)";
    const char *subject = "Auditing HKEY_LOCAL_MACHINE\\SOFTWARE for Win2K hardening";
    int errcode = 0;
    PCRE2_SIZE erroffset = 0;

    pcre2_code *re = pcre2_compile(
        (PCRE2_SPTR)pattern, PCRE2_ZERO_TERMINATED,
        PCRE2_UTF, &errcode, &erroffset, NULL);
    if (!re) {
        printf("[FAIL] pcre2: compile failed (code %d at %lu)\n",
               errcode, (unsigned long)erroffset);
        return 1;
    }

    pcre2_match_data *md = pcre2_match_data_create_from_pattern(re, NULL);
    int rc = pcre2_match(re, (PCRE2_SPTR)subject, strlen(subject), 0, 0, md, NULL);
    if (rc < 2) {
        pcre2_match_data_free(md);
        pcre2_code_free(re);
        printf("[FAIL] pcre2: match failed (rc=%d)\n", rc);
        return 1;
    }

    PCRE2_SIZE *ov = pcre2_get_ovector_pointer(md);
    int cap_len = (int)(ov[3] - ov[2]);
    const char *cap = subject + ov[2];
    int ok = (cap_len == 8 && memcmp(cap, "SOFTWARE", 8) == 0);
    pcre2_match_data_free(md);
    pcre2_code_free(re);

    if (!ok) {
        printf("[FAIL] pcre2: capture mismatch\n");
        return 1;
    }
    printf("[PASS] pcre2: UTF-8 regex compile & capture OK\n");
    return 0;
}

static int test_sqlite3(void) {
    sqlite3 *db = NULL;
    if (sqlite3_open(":memory:", &db) != SQLITE_OK) {
        printf("[FAIL] sqlite3: open(:memory:) failed\n");
        if (db) sqlite3_close(db);
        return 1;
    }

    char *errmsg = NULL;
    const char *ddl =
        "CREATE TABLE mutations ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  turn_id INTEGER NOT NULL,"
        "  kind TEXT NOT NULL,"
        "  target_path TEXT NOT NULL,"
        "  before_sha256 TEXT"
        ");"
        "INSERT INTO mutations (turn_id, kind, target_path, before_sha256) "
        "VALUES (1, 'reg_write', 'HKLM\\SYSTEM\\CurrentControlSet\\Control\\Lsa', 'deadbeef');";

    if (sqlite3_exec(db, ddl, NULL, NULL, &errmsg) != SQLITE_OK) {
        printf("[FAIL] sqlite3: exec failed: %s\n", errmsg ? errmsg : "unknown");
        sqlite3_free(errmsg);
        sqlite3_close(db);
        return 1;
    }

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, "SELECT COUNT(*), kind FROM mutations GROUP BY kind;", -1, &stmt, NULL);
    int count = 0;
    const unsigned char *kind = NULL;
    if (rc == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
        count = sqlite3_column_int(stmt, 0);
        kind = sqlite3_column_text(stmt, 1);
    }
    int ok = (count == 1 && kind && strcmp((const char *)kind, "reg_write") == 0);
    sqlite3_finalize(stmt);
    sqlite3_close(db);

    if (!ok) {
        printf("[FAIL] sqlite3: query verification failed\n");
        return 1;
    }
    printf("[PASS] sqlite3: %s in-memory mutations ledger OK\n", sqlite3_libversion());
    return 0;
}

static int test_mbedtls(const char *tls_host, int skip_net) {
    size_t cert_count = 0;
    unsigned char rng[16];
    memset(rng, 0, sizeof(rng));
    char err[256];
    err[0] = '\0';

    if (nt_tls_probe_local(&cert_count, rng, err, sizeof(err)) != 0) {
        printf("[FAIL] mbedtls: local probe failed: %s\n", err);
        return 1;
    }

    int all_zero = 1;
    for (size_t i = 0; i < sizeof(rng); ++i) {
        if (rng[i] != 0) {
            all_zero = 0;
            break;
        }
    }
    if (all_zero) {
        printf("[FAIL] mbedtls: CryptGenRandom returned all zeros\n");
        return 1;
    }

    if (skip_net) {
        printf("[PASS] mbedtls: %lu embedded root CAs + CryptGenRandom OK (network skipped)\n",
               (unsigned long)cert_count);
        return 0;
    }

    int status = 0;
    char proto[64] = {0};
    char cipher[128] = {0};
    if (nt_http_get_probe(tls_host, 443, "/",
                          &status, proto, sizeof(proto), cipher, sizeof(cipher),
                          err, sizeof(err)) != 0) {
        printf("[FAIL] mbedtls: live HTTPS probe to %s:443 failed: %s\n", tls_host, err);
        return 1;
    }

    printf("[PASS] mbedtls: %lu CAs, %s (%s), https://%s/ -> HTTP %d\n",
           (unsigned long)cert_count, proto, cipher, tls_host, status);
    return 0;
}

static int run_self_test(const char *tls_host, int skip_net) {
    printf("NTcode %s self-test\n", NTCODE_VERSION);
    printf("----------------------------------------\n");

    int failures = 0;
    failures += test_os_caps();
    failures += test_utf();
    failures += test_yyjson();
    failures += test_pcre2();
    failures += test_sqlite3();
    failures += test_mbedtls(tls_host, skip_net);

    printf("----------------------------------------\n");
    if (failures == 0) {
        printf("All 6 self-tests PASSED.\n");
        return 0;
    }
    printf("%d self-test(s) FAILED.\n", failures);
    return 1;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    nt_sec_harden_dll_search();
#endif
    if (argc > 1) {
        const char *cmd = argv[1];
        if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
            printf("NTcode %s\n", NTCODE_VERSION);
            return 0;
        }
        if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
            print_usage(stdout);
            return 0;
        }
        if (strcmp(cmd, "--caps") == 0) {
            NtOsCaps caps;
            nt_os_caps_probe(&caps);
            int as_json = (argc > 2 && strcmp(argv[2], "--json") == 0);
            if (as_json) {
                char *json = nt_os_caps_to_json(&caps);
                if (!json) {
                    fprintf(stderr, "Failed to serialize OsCaps JSON\n");
                    return 1;
                }
                puts(json);
                free(json);
            } else {
                nt_os_caps_print(&caps, stdout);
            }
            return 0;
        }
        if (strcmp(cmd, "--self-test") == 0) {
            const char *tls_host = "example.com";
            int skip_net = 0;
            for (int i = 2; i < argc; ++i) {
                if (strcmp(argv[i], "--skip-net") == 0) {
                    skip_net = 1;
                } else if (strcmp(argv[i], "--tls-host") == 0 && i + 1 < argc) {
                    tls_host = argv[++i];
                } else {
                    fprintf(stderr, "Unknown --self-test option: %s\n", argv[i]);
                    return 2;
                }
            }
            int rc = run_self_test(tls_host, skip_net);
            nt_net_cleanup();
            return rc;
        }
        if (strcmp(cmd, "--applet") == 0) {
            const char *name = (argc > 2) ? argv[2] : NULL;
            return nt_applet_main(name, (argc > 3) ? argc - 3 : 0, (argc > 3) ? argv + 3 : NULL);
        }
        if (strcmp(cmd, "--init-config") == 0) {
            const char *path = (argc > 2) ? argv[2] : "ntcode.json";
            char err[256] = {0};
            if (nt_config_write_starter(path, err, sizeof(err)) != 0) {
                fprintf(stderr, "Failed: %s\n", err);
                return 1;
            }
            printf("Wrote starter config to %s\n", path);
            return 0;
        }
    }

    /* Parse agent session flags */
    const char *config_path = NULL;
    const char *cli_cwd = NULL;
    const char *cli_resume = NULL;
    const char *one_shot = NULL;
    const char *cli_base_url = NULL;
    const char *cli_api_key = NULL;
    const char *cli_model = NULL;
    const char *cli_effort = NULL;
    const char *cli_mode = NULL;
    int cli_trust_cwd = -1;
    int cli_plain = -1;
    int cli_verify_tls = -1;
    int cli_ephemeral = 0;
    int cli_gui = 0;
    int cli_force_cli = 0;
    int cli_keep_console = 0;
    int cli_setup = 0;
    int cli_proxy = -1;
    int cli_proxy_only = 0;
    uint16_t cli_proxy_port = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            config_path = argv[++i];
        } else if (strcmp(argv[i], "--cwd") == 0 && i + 1 < argc) {
            cli_cwd = argv[++i];
        } else if (strcmp(argv[i], "--resume") == 0) {
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                cli_resume = argv[++i];
            } else {
                cli_resume = "latest";
            }
        } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            one_shot = argv[++i];
        } else if (strcmp(argv[i], "--base-url") == 0 && i + 1 < argc) {
            cli_base_url = argv[++i];
        } else if (strcmp(argv[i], "--api-key") == 0 && i + 1 < argc) {
            cli_api_key = argv[++i];
        } else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
            cli_model = argv[++i];
        } else if (strcmp(argv[i], "--reasoning-effort") == 0 && i + 1 < argc) {
            cli_effort = argv[++i];
        } else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            cli_mode = argv[++i];
        } else if (strcmp(argv[i], "--trust-cwd") == 0) {
            cli_trust_cwd = 1;
        } else if (strcmp(argv[i], "--plain") == 0) {
            cli_plain = 1;
        } else if (strcmp(argv[i], "--gui") == 0) {
            cli_gui = 1;
        } else if (strcmp(argv[i], "--cli") == 0) {
            cli_force_cli = 1;
        } else if (strcmp(argv[i], "--setup") == 0) {
            cli_setup = 1;
        } else if (strcmp(argv[i], "--yolo") == 0 || strcmp(argv[i], "--cowboy") == 0) {
            /* --cowboy intentionally kept undocumented as a legacy easter egg. */
            cli_mode = "yolo";
        } else if (strcmp(argv[i], "--keep-console") == 0) {
            cli_keep_console = 1;
        } else if (strcmp(argv[i], "--no-verify-tls") == 0) {
            cli_verify_tls = 0;
        } else if (strcmp(argv[i], "--ephemeral") == 0) {
            cli_ephemeral = 1;
        } else if (strcmp(argv[i], "--tls-proxy") == 0 || strcmp(argv[i], "--proxy-only") == 0) {
            int is_only = (strcmp(argv[i], "--proxy-only") == 0);
            cli_proxy = 1;
            if (is_only) cli_proxy_only = 1;
            if (i + 1 < argc && argv[i + 1][0] >= '1' && argv[i + 1][0] <= '9') {
                int pv = atoi(argv[++i]);
                if (pv >= 1024 && pv <= 65535) cli_proxy_port = (uint16_t)pv;
                else {
                    fprintf(stderr, "Invalid proxy port: %d (must be 1024-65535)\n", pv);
                    return 2;
                }
            }
        } else {
            fprintf(stderr, "Unknown argument: %s\n\n", argv[i]);
            print_usage(stderr);
            return 2;
        }
    }

    if (cli_cwd && cli_cwd[0]) {
#ifdef _WIN32
        wchar_t *wcwd = nt_utf8_to_utf16(cli_cwd);
        if (!wcwd || !SetCurrentDirectoryW(wcwd)) {
            free(wcwd);
            fprintf(stderr, "Cannot open --cwd directory: %s\n", cli_cwd);
            return 2;
        }
        free(wcwd);
#endif
    }

    char exe_dir[512] = {0};
    nt_fs_get_exe_dir(exe_dir, sizeof(exe_dir));

    NtConfig cfg;
    char cerr[256] = {0};
    if (nt_config_load_defaults(&cfg, config_path, exe_dir, cerr, sizeof(cerr)) != 0) {
        fprintf(stderr, "Config error: %s\n", cerr);
        return 2;
    }

    if (cli_base_url) snprintf(cfg.base_url, sizeof(cfg.base_url), "%s", cli_base_url);
    if (cli_api_key) {
        snprintf(cfg.api_key, sizeof(cfg.api_key), "%s", cli_api_key);
        cfg.api_key_from_env = 0;
    }
    if (cli_model)    snprintf(cfg.model, sizeof(cfg.model), "%s", cli_model);
    if (cli_effort)   snprintf(cfg.reasoning_effort, sizeof(cfg.reasoning_effort), "%s", cli_effort);
    if (cli_mode) {
        NtApprovalMode m;
        if (nt_config_parse_mode(cli_mode, &m) != 0) {
            fprintf(stderr, "Invalid --mode value: %s (use audit, confirm, or yolo)\n", cli_mode);
            nt_config_free(&cfg);
            return 2;
        }
        cfg.approval_mode = m;
    }
    if (cli_trust_cwd >= 0)  cfg.trust_cwd = cli_trust_cwd;
    if (cli_plain >= 0)      cfg.plain_ui = cli_plain;
    if (cli_verify_tls >= 0) cfg.verify_tls = cli_verify_tls;
    if (cli_ephemeral) {
        cfg.ephemeral_mode = 1;
        snprintf(cfg.db_path, sizeof(cfg.db_path), ":memory:");
    }
    if (cli_proxy > 0)       cfg.tls_proxy_enabled = 1;
    if (cli_proxy_port >= 1024u) cfg.tls_proxy_port = cli_proxy_port;

    if (cli_proxy_only) {
        uint16_t port = cfg.tls_proxy_port >= 1024u ? cfg.tls_proxy_port : (uint16_t)NT_PROXY_DEFAULT_PORT;
        char perr[256] = {0};
        NtTlsProxy *px = nt_tls_proxy_start(port, cfg.timeout_ms, cfg.verify_tls, perr, sizeof(perr));
        if (!px) {
            fprintf(stderr, "[ERROR] TLS 1.3 proxy failed: %s\n", perr[0] ? perr : "unknown error");
            nt_net_cleanup();
            nt_config_free(&cfg);
            return 1;
        }
        printf("NTcode %s — Loopback TLS 1.3 Proxy Bridge\n", NTCODE_VERSION);
        printf("Listening: http://127.0.0.1:%u/ (verify_tls=%d)\n", (unsigned)port, cfg.verify_tls);
        printf("Usage:     http://127.0.0.1:%u/https://example.com/path\n", (unsigned)port);
        printf("           or header X-NTcode-Target: https://example.com/path\n");
        printf("Status:    http://127.0.0.1:%u/_ntcode/status\n", (unsigned)port);
        printf("Press Ctrl+C to stop.\n");
        fflush(stdout);
#ifdef _WIN32
        SetConsoleCtrlHandler(proxy_only_ctrl_handler, TRUE);
        while (InterlockedCompareExchange(&g_proxy_only_stop, 0, 0) == 0) {
            Sleep(200);
        }
#endif
        nt_tls_proxy_stop(px);
        nt_net_cleanup();
        nt_config_free(&cfg);
        return 0;
    }

    NtOsCaps caps;
    nt_os_caps_probe(&caps);

#ifdef _WIN32
    if (!cli_gui && !cli_force_cli && !cli_setup && !one_shot && !cli_proxy_only &&
        launched_by_double_click(argc)) {
        cli_gui = 1;
    }
#endif

    int had_config_file = (cfg.config_path[0] != '\0');
    int had_explicit_conn = (cli_base_url != NULL || cli_api_key != NULL ||
                             getenv("NTCODE_API_KEY") != NULL ||
                             getenv("OPENAI_API_KEY") != NULL);

    int rc = 0;
    if (cli_setup) {
        if (cli_gui) {
            int wrc = nt_gui_run_setup_wizard(&cfg, &caps, 0, cli_keep_console);
            rc = (wrc == 1) ? nt_gui_run(&cfg, &caps, cli_keep_console, cli_resume) : 0;
        } else {
            rc = run_cli_setup(&cfg, &caps);
        }
    } else if (!had_config_file && !had_explicit_conn && !one_shot) {
        if (cli_gui) {
            int wrc = nt_gui_run_setup_wizard(&cfg, &caps, 1, cli_keep_console);
            rc = (wrc == 1) ? nt_gui_run(&cfg, &caps, cli_keep_console, cli_resume) : 0;
        } else {
#ifdef _WIN32
            DWORD cm = 0;
            if (GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &cm)) {
                run_cli_setup(&cfg, &caps);
            }
#endif
            rc = nt_agent_run(&cfg, &caps, one_shot, cli_resume);
        }
    } else {
        rc = cli_gui
            ? nt_gui_run(&cfg, &caps, cli_keep_console, cli_resume)
            : nt_agent_run(&cfg, &caps, one_shot, cli_resume);
    }
    nt_net_cleanup();
    nt_config_free(&cfg);
    return rc;
}
