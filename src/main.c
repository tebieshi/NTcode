#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PCRE2_CODE_UNIT_WIDTH 8
#include "pcre2.h"
#include "sqlite3.h"
#include "yyjson.h"

#include "applets/applets.h"
#include "core/agent_loop.h"
#include "core/config.h"
#include "net/tls_sock.h"
#include "platform/os_caps.h"
#include "platform/utf.h"
#include "platform/win32_gui.h"
#include "tools/fs_tools.h"

#define NTCODE_VERSION "0.1.0-m5.1 (i686-nt5.0)"

static void print_usage(FILE *out) {
    fprintf(out,
            "NTcode %s — Native AI coding harness for Windows 2000 SP4 - Windows 7\n\n"
            "Usage:\n"
            "  ntcode [options]                          Start interactive chat/coding session\n"
            "  ntcode --gui [options]                    Launch native Windows 2000 GUI\n"
            "  ntcode [options] -p \"<prompt>\"            Run one-shot prompt\n"
            "  ntcode --init-config [path]               Write starter ntcode.json\n"
            "  ntcode --caps [--json]                    Print OS capabilities\n"
            "  ntcode --self-test [--tls-host H] [--skip-net]\n"
            "  ntcode --applet <rg|curl|jq> [args...]    Run built-in CLI applet\n"
            "  ntcode --version | --help\n\n"
            "Options:\n"
            "  --config <path>            Config JSON path (default: ./ntcode.json)\n"
            "  --base-url <url>           OpenAI-compatible API base URL\n"
            "  --api-key <key>            API key (or NTCODE_API_KEY / OPENAI_API_KEY)\n"
            "  --model <name>             Model identifier\n"
            "  --reasoning-effort <lvl>   e.g. low, medium, high, xhigh\n"
            "  --mode <audit|confirm|cowboy>\n"
            "  --trust-cwd                Auto-allow edits inside current directory\n"
            "  --plain                    Disable Win32 console colors\n"
            "  --keep-console             Keep console attached when using --gui\n"
            "  --no-verify-tls            Disable TLS certificate verification\n",
            NTCODE_VERSION);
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
    const char *one_shot = NULL;
    const char *cli_base_url = NULL;
    const char *cli_api_key = NULL;
    const char *cli_model = NULL;
    const char *cli_effort = NULL;
    const char *cli_mode = NULL;
    int cli_trust_cwd = -1;
    int cli_plain = -1;
    int cli_verify_tls = -1;
    int cli_gui = 0;
    int cli_keep_console = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            config_path = argv[++i];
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
        } else if (strcmp(argv[i], "--keep-console") == 0) {
            cli_keep_console = 1;
        } else if (strcmp(argv[i], "--no-verify-tls") == 0) {
            cli_verify_tls = 0;
        } else {
            fprintf(stderr, "Unknown argument: %s\n\n", argv[i]);
            print_usage(stderr);
            return 2;
        }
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
    if (cli_api_key)  snprintf(cfg.api_key, sizeof(cfg.api_key), "%s", cli_api_key);
    if (cli_model)    snprintf(cfg.model, sizeof(cfg.model), "%s", cli_model);
    if (cli_effort)   snprintf(cfg.reasoning_effort, sizeof(cfg.reasoning_effort), "%s", cli_effort);
    if (cli_mode) {
        NtApprovalMode m;
        if (nt_config_parse_mode(cli_mode, &m) != 0) {
            fprintf(stderr, "Invalid --mode value: %s (use audit, confirm, or cowboy)\n", cli_mode);
            nt_config_free(&cfg);
            return 2;
        }
        cfg.approval_mode = m;
    }
    if (cli_trust_cwd >= 0)  cfg.trust_cwd = cli_trust_cwd;
    if (cli_plain >= 0)      cfg.plain_ui = cli_plain;
    if (cli_verify_tls >= 0) cfg.verify_tls = cli_verify_tls;

    NtOsCaps caps;
    nt_os_caps_probe(&caps);

    int rc = cli_gui
        ? nt_gui_run(&cfg, &caps, cli_keep_console)
        : nt_agent_run(&cfg, &caps, one_shot);
    nt_net_cleanup();
    nt_config_free(&cfg);
    return rc;
}
