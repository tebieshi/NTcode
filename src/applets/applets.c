#include "applets/applets.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define PCRE2_CODE_UNIT_WIDTH 8
#include "pcre2.h"
#include "yyjson.h"

#include "core/sec.h"
#include "core/strbuf.h"
#include "net/http_sse.h"
#include "net/tls_sock.h"
#include "tools/fs_tools.h"

/* --- rg applet: PCRE2 recursive grep + piped stdin search --- */

typedef struct RgOpts {
    int max_count;        /* 0 = unlimited (per file / stdin total) */
    int only_matching;    /* -o */
    int show_line_no;     /* 1 by default; -N disables */
    int show_filename;    /* 1 for multi-file walk; 0 for stdin */
    int count_only;       /* -c */
    int max_columns;      /* 0 = unlimited */
    pcre2_code *re;
    pcre2_match_data *md;
    char cur_file[520];
    int cur_file_matches;
    int total_matches;
} RgOpts;

static void rg_print_line(const RgOpts *o, const char *path, int line_no, const char *text, size_t len) {
    size_t out_len = len;
    int trunc = 0;
    if (o->max_columns > 0 && out_len > (size_t)o->max_columns) {
        out_len = (size_t)o->max_columns;
        trunc = 1;
    }
    if (o->show_filename && path && path[0]) printf("%s:", path);
    if (o->show_line_no && line_no > 0) printf("%d:", line_no);
    printf("%.*s%s\n", (int)out_len, text, trunc ? "..." : "");
}

static int rg_emit_matches_on_line(RgOpts *o, const char *path, int line_no, const char *line, size_t line_len) {
    if (o->max_count > 0 && o->cur_file_matches >= o->max_count) return 1;
    if (!o->only_matching) {
        o->cur_file_matches++;
        o->total_matches++;
        if (!o->count_only) rg_print_line(o, path, line_no, line, line_len);
        return (o->max_count > 0 && o->cur_file_matches >= o->max_count) ? 1 : 0;
    }
    size_t offset = 0;
    while (offset <= line_len) {
        if (o->max_count > 0 && o->cur_file_matches >= o->max_count) return 1;
        int rc = pcre2_match(o->re, (PCRE2_SPTR)line, line_len, offset, 0, o->md, NULL);
        if (rc < 0) break;
        PCRE2_SIZE *ov = pcre2_get_ovector_pointer(o->md);
        size_t ms = (size_t)ov[0];
        size_t me = (size_t)ov[1];
        o->cur_file_matches++;
        o->total_matches++;
        if (!o->count_only && me >= ms) rg_print_line(o, path, line_no, line + ms, me - ms);
        if (me == offset) {
            if (offset >= line_len) break;
            offset++;
        } else {
            offset = me;
        }
    }
    return (o->max_count > 0 && o->cur_file_matches >= o->max_count) ? 1 : 0;
}

static int rg_print_cb(const char *path, int line_no, const char *line, size_t line_len, void *ctx) {
    RgOpts *o = (RgOpts *)ctx;
    if (!o) {
        printf("%s:%d:%.*s\n", path, line_no, (int)line_len, line);
        return 0;
    }
    if (strcmp(o->cur_file, path) != 0) {
        snprintf(o->cur_file, sizeof(o->cur_file), "%s", path);
        o->cur_file_matches = 0;
    }
    if (o->max_count > 0 && o->cur_file_matches >= o->max_count) return 0;
    rg_emit_matches_on_line(o, path, line_no, line, line_len);
    return 0;
}

static int rg_parse_pos_int(const char *s, int *out) {
    if (!s || !*s || !out) return -1;
    char *ep = NULL;
    long v = strtol(s, &ep, 10);
    if (ep == s || *ep != '\0' || v < 0 || v > 1000000) return -1;
    *out = (int)v;
    return 0;
}

static int applet_rg(int argc, char **argv) {
    int ci = 0;
    const char *glob_f = NULL;
    const char *pattern = NULL;
    const char *root = ".";
    int has_path = 0;
    int end_opts = 0;
    RgOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.show_line_no = 1;
    opts.show_filename = 1;

    for (int i = 0; i < argc; ++i) {
        const char *a = argv[i];
        if (!end_opts && strcmp(a, "--") == 0) {
            end_opts = 1;
            continue;
        }
        if (!end_opts && a[0] == '-' && a[1] != '\0') {
            if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
                printf("Usage: rg [-i] [-g <glob>] [-m N] [-o] [-n|-N] [-c] [--max-columns N] [-e <pat>] [pattern] [path|-]\n");
                return 0;
            } else if (strcmp(a, "-i") == 0 || strcmp(a, "--ignore-case") == 0) {
                ci = 1;
            } else if (strcmp(a, "-o") == 0 || strcmp(a, "--only-matching") == 0) {
                opts.only_matching = 1;
            } else if (strcmp(a, "-n") == 0 || strcmp(a, "--line-number") == 0) {
                opts.show_line_no = 1;
            } else if (strcmp(a, "-N") == 0 || strcmp(a, "--no-line-number") == 0) {
                opts.show_line_no = 0;
            } else if (strcmp(a, "-c") == 0 || strcmp(a, "--count") == 0) {
                opts.count_only = 1;
            } else if (strcmp(a, "-H") == 0 || strcmp(a, "--with-filename") == 0) {
                opts.show_filename = 1;
            } else if (strcmp(a, "--no-filename") == 0) {
                opts.show_filename = 0;
            } else if (strcmp(a, "--no-heading") == 0 || strncmp(a, "--color=", 8) == 0 ||
                       strcmp(a, "--color") == 0) {
                if (strcmp(a, "--color") == 0 && i + 1 < argc) ++i;
            } else if ((strcmp(a, "-g") == 0 || strcmp(a, "--glob") == 0) && i + 1 < argc) {
                glob_f = argv[++i];
            } else if (strncmp(a, "--glob=", 7) == 0) {
                glob_f = a + 7;
            } else if ((strcmp(a, "-e") == 0 || strcmp(a, "--regexp") == 0) && i + 1 < argc) {
                pattern = argv[++i];
            } else if (strncmp(a, "--regexp=", 9) == 0) {
                pattern = a + 9;
            } else if ((strcmp(a, "-m") == 0 || strcmp(a, "--max-count") == 0) && i + 1 < argc) {
                if (rg_parse_pos_int(argv[++i], &opts.max_count) != 0) {
                    fprintf(stderr, "rg: invalid max-count: %s\n", argv[i]);
                    return 2;
                }
            } else if (strncmp(a, "--max-count=", 12) == 0) {
                if (rg_parse_pos_int(a + 12, &opts.max_count) != 0) {
                    fprintf(stderr, "rg: invalid max-count: %s\n", a + 12);
                    return 2;
                }
            } else if (strcmp(a, "--max-columns") == 0 && i + 1 < argc) {
                if (rg_parse_pos_int(argv[++i], &opts.max_columns) != 0) {
                    fprintf(stderr, "rg: invalid max-columns: %s\n", argv[i]);
                    return 2;
                }
            } else if (strncmp(a, "--max-columns=", 14) == 0) {
                if (rg_parse_pos_int(a + 14, &opts.max_columns) != 0) {
                    fprintf(stderr, "rg: invalid max-columns: %s\n", a + 14);
                    return 2;
                }
            } else if (a[1] != '-') {
                for (const char *c = a + 1; *c; ++c) {
                    if (*c == 'i') ci = 1;
                    else if (*c == 'o') opts.only_matching = 1;
                    else if (*c == 'n') opts.show_line_no = 1;
                    else if (*c == 'N') opts.show_line_no = 0;
                    else if (*c == 'c') opts.count_only = 1;
                    else if (*c == 'H') opts.show_filename = 1;
                    else {
                        fprintf(stderr, "rg: unsupported flag: -%c\n", *c);
                        return 2;
                    }
                }
            } else {
                fprintf(stderr, "rg: unsupported flag: %s\n", a);
                return 2;
            }
        } else if (!pattern) {
            pattern = a;
        } else {
            root = a;
            has_path = 1;
        }
    }

    if (!pattern) {
        fprintf(stderr, "rg: missing pattern (use -h for help)\n");
        return 2;
    }

    int errcode = 0;
    PCRE2_SIZE erroff = 0;
    uint32_t re_opts = PCRE2_UTF | (ci ? PCRE2_CASELESS : 0u);
    opts.re = pcre2_compile((PCRE2_SPTR)pattern, PCRE2_ZERO_TERMINATED, re_opts, &errcode, &erroff, NULL);
    if (!opts.re) {
        PCRE2_UCHAR ebuf[128];
        pcre2_get_error_message(errcode, ebuf, sizeof(ebuf));
        fprintf(stderr, "rg: regex error: %s\n", (const char *)ebuf);
        return 2;
    }
    opts.md = pcre2_match_data_create_from_pattern(opts.re, NULL);
    if (!opts.md) {
        pcre2_code_free(opts.re);
        fprintf(stderr, "rg: out of memory\n");
        return 2;
    }

    int use_stdin = (has_path && strcmp(root, "-") == 0);
#ifdef _WIN32
    if (!has_path && !_isatty(_fileno(stdin))) use_stdin = 1;
#endif

    if (use_stdin) {
        opts.show_filename = 0;
        if (opts.only_matching || opts.max_count > 0 || opts.count_only) {
            /* keep defaults consistent with ripgrep piped stdin */
        }
        NtStrBuf line;
        nt_sb_init(&line);
        int ch = 0;
        int line_no = 1;
        for (;;) {
            nt_sb_clear(&line);
            while ((ch = fgetc(stdin)) != EOF && ch != '\n') {
                if (line.len < 262144u) nt_sb_append_char(&line, (char)ch);
            }
            if (ch == EOF && line.len == 0) break;
            size_t len = line.len;
            while (len > 0 && line.data[len - 1] == '\r') --len;
            int mrc = pcre2_match(opts.re, (PCRE2_SPTR)(line.data ? line.data : ""), len, 0, 0, opts.md, NULL);
            if (mrc >= 0) {
                if (rg_emit_matches_on_line(&opts, "", line_no, line.data ? line.data : "", len) != 0) {
                    break;
                }
            }
            line_no++;
            if (ch == EOF) break;
        }
        nt_sb_free(&line);
        if (opts.count_only) printf("%d\n", opts.total_matches);
        pcre2_match_data_free(opts.md);
        pcre2_code_free(opts.re);
        return (opts.total_matches > 0) ? 0 : 1;
    }

    int count = 0, truncated = 0;
    char err[256] = {0};
    if (nt_fs_grep_walk(root, pattern, glob_f, ci, 0, rg_print_cb, &opts, &count, &truncated, err, sizeof(err)) != 0) {
        pcre2_match_data_free(opts.md);
        pcre2_code_free(opts.re);
        fprintf(stderr, "rg: %s\n", err[0] ? err : "search failed");
        return 2;
    }
    if (opts.count_only) printf("%d\n", opts.total_matches);
    pcre2_match_data_free(opts.md);
    pcre2_code_free(opts.re);
    return (opts.total_matches > 0) ? 0 : 1;
}

/* --- curl applet: HTTP/1.1 + mbedTLS TLS 1.3 client --- */

static int ascii_eq_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static int parse_timeout_ms(const char *val, int *out_ms) {
    if (!val || !*val || !out_ms) return -1;
    char *endp = NULL;
    double sec = strtod(val, &endp);
    if (endp == val || (endp && *endp != '\0') || sec <= 0.0) return -1;
    double ms = sec * 1000.0;
    if (ms < 1000.0) ms = 1000.0;
    if (ms > 600000.0) ms = 600000.0;
    *out_ms = (int)ms;
    return 0;
}

static int applet_curl(int argc, char **argv) {
    const char *method = "GET";
    const char *url = NULL;
    const char *data = NULL;
    const char *out_path = NULL;
    const char *user_agent = NULL;
    int include_headers = 0;
    int verify_tls = 1;
    int follow_redirects = 0;
    int timeout_ms = 30000;
    int has_max_time = 0;
    NtHttpHeader headers[16];
    char *hdr_dups[16];
    size_t hcount = 0;
    size_t dcount = 0;

    for (int i = 0; i < argc; ++i) {
        if ((strcmp(argv[i], "-X") == 0 || strcmp(argv[i], "--request") == 0) && i + 1 < argc) {
            method = argv[++i];
            if (!nt_sec_valid_method(method)) {
                fprintf(stderr, "curl: invalid HTTP method: %s\n", method);
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
        } else if ((strcmp(argv[i], "-A") == 0 || strcmp(argv[i], "--user-agent") == 0) && i + 1 < argc) {
            user_agent = argv[++i];
            if (nt_sec_has_ctl(user_agent, 0)) {
                fprintf(stderr, "curl: invalid control character in user-agent\n");
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
        } else if (strncmp(argv[i], "--user-agent=", 13) == 0) {
            user_agent = argv[i] + 13;
            if (nt_sec_has_ctl(user_agent, 0)) {
                fprintf(stderr, "curl: invalid control character in user-agent\n");
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
        } else if ((strcmp(argv[i], "-m") == 0 || strcmp(argv[i], "--max-time") == 0) && i + 1 < argc) {
            const char *tv = argv[++i];
            if (parse_timeout_ms(tv, &timeout_ms) != 0) {
                fprintf(stderr, "curl: invalid --max-time value: %s\n", tv);
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
            has_max_time = 1;
        } else if (strncmp(argv[i], "--max-time=", 11) == 0) {
            const char *tv = argv[i] + 11;
            if (parse_timeout_ms(tv, &timeout_ms) != 0) {
                fprintf(stderr, "curl: invalid --max-time value: %s\n", tv);
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
            has_max_time = 1;
        } else if (strcmp(argv[i], "--connect-timeout") == 0 && i + 1 < argc) {
            const char *tv = argv[++i];
            int ct_ms = 0;
            if (parse_timeout_ms(tv, &ct_ms) != 0) {
                fprintf(stderr, "curl: invalid --connect-timeout value: %s\n", tv);
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
            if (!has_max_time) timeout_ms = ct_ms;
        } else if (strncmp(argv[i], "--connect-timeout=", 18) == 0) {
            const char *tv = argv[i] + 18;
            int ct_ms = 0;
            if (parse_timeout_ms(tv, &ct_ms) != 0) {
                fprintf(stderr, "curl: invalid --connect-timeout value: %s\n", tv);
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
            if (!has_max_time) timeout_ms = ct_ms;
        } else if ((strcmp(argv[i], "-H") == 0 || strcmp(argv[i], "--header") == 0) && i + 1 < argc) {
            if (hcount < 16 && dcount < 16) {
                char *copy = nt_strdup(argv[++i]);
                if (copy) {
                    char *colon = strchr(copy, ':');
                    if (colon) {
                        *colon = '\0';
                        char *val = colon + 1;
                        while (*val == ' ' || *val == '\t') ++val;
                        if (!nt_sec_valid_header_name(copy) || nt_sec_has_ctl(val, 1)) {
                            fprintf(stderr, "curl: invalid header name or control character\n");
                            free(copy);
                            for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                            return 2;
                        }
                        hdr_dups[dcount++] = copy;
                        headers[hcount].name = copy;
                        headers[hcount].value = val;
                        ++hcount;
                    } else {
                        free(copy);
                    }
                }
            } else {
                ++i;
            }
        } else if ((strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--data") == 0) && i + 1 < argc) {
            data = argv[++i];
            if (strcmp(method, "GET") == 0) method = "POST";
        } else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "-i") == 0) {
            include_headers = 1;
        } else if (strcmp(argv[i], "-k") == 0 || strcmp(argv[i], "--insecure") == 0) {
            verify_tls = 0;
        } else if (strcmp(argv[i], "-L") == 0 || strcmp(argv[i], "--location") == 0) {
            follow_redirects = 1;
        } else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--silent") == 0 ||
                   strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--fail") == 0 ||
                   strcmp(argv[i], "-S") == 0 || strcmp(argv[i], "--show-error") == 0) {
            /* Already quiet by default; HTTP >= 400 returns exit 22. */
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: curl [-X METHOD] [-A UA] [-H \"K: V\"] [-d DATA] [-o FILE] [-m SEC] [-f] [-s] [-S] [-L] [-i] [-k] <url>\n"
                   "  -A, --user-agent UA   Set User-Agent request header.\n"
                   "  -m, --max-time SEC    Request timeout in seconds (1..600; default 30).\n"
                   "  --connect-timeout SEC Accepted for compatibility (used if -m is unset).\n"
                   "  -L, --location        Follow HTTP 3xx redirects (up to 5 hops).\n");
            for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
            return 0;
        } else if (argv[i][0] == '-' && argv[i][1] != '-' && argv[i][1] != '\0') {
            /* Handle combined short-flag clusters such as -fsS, -fsSL, -sSL, -ik. */
            const char *fp = argv[i] + 1;
            int all_known = 1;
            for (const char *c = fp; *c; ++c) {
                if (*c != 'f' && *c != 's' && *c != 'S' && *c != 'L' && *c != 'i' && *c != 'k') {
                    all_known = 0;
                    break;
                }
            }
            if (all_known) {
                for (const char *c = fp; *c; ++c) {
                    if (*c == 'i') include_headers = 1;
                    else if (*c == 'k') verify_tls = 0;
                    else if (*c == 'L') follow_redirects = 1;
                }
            } else {
                fprintf(stderr, "curl: unsupported flag: %s\n", argv[i]);
                for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
                return 2;
            }
        } else if (argv[i][0] != '-' && !url) {
            url = argv[i];
        }
    }

    if (!url) {
        fprintf(stderr, "curl: missing URL (use -h for help)\n");
        for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
        return 2;
    }

    if (user_agent) {
        int found_ua = 0;
        for (size_t k = 0; k < hcount; ++k) {
            if (ascii_eq_ci(headers[k].name, "User-Agent")) {
                headers[k].value = user_agent;
                found_ua = 1;
                break;
            }
        }
        if (!found_ua && hcount < 16) {
            headers[hcount].name = "User-Agent";
            headers[hcount].value = user_agent;
            ++hcount;
        }
    }

    NtHttpHeader active_headers[16];
    size_t active_hcount = hcount;
    for (size_t k = 0; k < hcount; ++k) active_headers[k] = headers[k];

    char cur_url[2048];
    snprintf(cur_url, sizeof(cur_url), "%s", url);
    const char *cur_method = method;
    const char *cur_data = data;
    size_t cur_data_len = data ? strlen(data) : 0;

    NtHttpResponse resp;
    char err[256] = {0};
    int rc = 0;
    for (int hops = 0; ; ++hops) {
        rc = nt_http_request(cur_method, cur_url, active_headers, active_hcount,
                             cur_data, cur_data_len,
                             timeout_ms, verify_tls, &resp, err, sizeof(err));
        if (rc != 0 || !follow_redirects) break;
        if (resp.status_code != 301 && resp.status_code != 302 && resp.status_code != 303 &&
            resp.status_code != 307 && resp.status_code != 308) {
            break;
        }
        char loc[2048];
        if (nt_http_extract_header(resp.headers.data, "Location", loc, sizeof(loc)) != 0) {
            break;
        }
        if (hops >= 5) {
            nt_http_response_free(&resp);
            snprintf(err, sizeof(err), "too many redirects (max 5)");
            rc = -1;
            break;
        }
        char next_url[2048];
        if (nt_http_resolve_redirect_url(cur_url, loc, next_url, sizeof(next_url)) != 0) {
            nt_http_response_free(&resp);
            snprintf(err, sizeof(err), "invalid or unsupported redirect Location");
            rc = -1;
            break;
        }
        if (!nt_http_same_origin(cur_url, next_url)) {
            size_t out_n = 0;
            for (size_t k = 0; k < active_hcount; ++k) {
                const char *hn = active_headers[k].name;
                if (ascii_eq_ci(hn, "Authorization") ||
                    ascii_eq_ci(hn, "Cookie") ||
                    ascii_eq_ci(hn, "Proxy-Authorization")) {
                    continue;
                }
                active_headers[out_n++] = active_headers[k];
            }
            active_hcount = out_n;
        }
        if ((resp.status_code == 303 && !ascii_eq_ci(cur_method, "HEAD")) ||
            ((resp.status_code == 301 || resp.status_code == 302) && ascii_eq_ci(cur_method, "POST"))) {
            cur_method = "GET";
            cur_data = NULL;
            cur_data_len = 0;
        }
        nt_http_response_free(&resp);
        snprintf(cur_url, sizeof(cur_url), "%s", next_url);
    }
    nt_net_cleanup();
    for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);

    if (rc != 0) {
        fprintf(stderr, "curl: %s\n", err[0] ? err : "request failed");
        return 1;
    }

    if (out_path) {
        if (nt_fs_write_raw(out_path, resp.body.data ? resp.body.data : "", resp.body.len) != 0) {
            fprintf(stderr, "curl: failed to write %s\n", out_path);
            nt_http_response_free(&resp);
            return 1;
        }
    } else {
        if (include_headers) {
            printf("HTTP/1.1 %d\n%s\n", resp.status_code, resp.headers.data ? resp.headers.data : "");
        }
        if (resp.body.data && resp.body.len > 0) {
#ifdef _WIN32
            if (!include_headers) {
                _setmode(_fileno(stdout), _O_BINARY);
            }
#endif
            fwrite(resp.body.data, 1, resp.body.len, stdout);
        }
    }

    int exit_ok = (resp.status_code >= 200 && resp.status_code < 400);
    nt_http_response_free(&resp);
    return exit_ok ? 0 : 22;
}

/* --- jq applet: pretty-print & dotted/indexed path extraction --- */

static yyjson_val *jq_select(yyjson_val *root, const char *expr) {
    if (!expr || !*expr || strcmp(expr, ".") == 0) return root;
    const char *p = expr;
    if (*p == '.') ++p;
    yyjson_val *cur = root;

    while (*p && cur) {
        if (*p == '[') {
            ++p;
            char *endp = NULL;
            unsigned long idx = strtoul(p, &endp, 10);
            if (endp == p || *endp != ']' || !yyjson_is_arr(cur)) return NULL;
            cur = yyjson_arr_get(cur, (size_t)idx);
            p = endp + 1;
            if (*p == '.') ++p;
        } else {
            const char *start = p;
            while (*p && *p != '.' && *p != '[') ++p;
            size_t klen = (size_t)(p - start);
            if (klen == 0 || !yyjson_is_obj(cur)) return NULL;
            cur = yyjson_obj_getn(cur, start, klen);
            if (*p == '.') ++p;
        }
    }
    return cur;
}

static int applet_jq(int argc, char **argv) {
    int raw_out = 0;
    int exit_status = 0;
    const char *expr = ".";
    const char *file_path = NULL;
    int got_expr = 0;

    for (int i = 0; i < argc; ++i) {
        if (strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--raw-output") == 0) {
            raw_out = 1;
        } else if (strcmp(argv[i], "-e") == 0 || strcmp(argv[i], "--exit-status") == 0) {
            exit_status = 1;
        } else if (strcmp(argv[i], "-er") == 0 || strcmp(argv[i], "-re") == 0) {
            raw_out = 1;
            exit_status = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: jq [-r] [-e] [query] [file]\n");
            return 0;
        } else if (!got_expr) {
            expr = argv[i];
            got_expr = 1;
        } else {
            file_path = argv[i];
        }
    }

    char *input = NULL;
    size_t input_len = 0;
    if (file_path) {
        unsigned char *raw = NULL;
        if (nt_fs_read_raw(file_path, &raw, &input_len) != 0) {
            fprintf(stderr, "jq: cannot read %s\n", file_path);
            return 2;
        }
        input = (char *)raw;
    } else {
        NtStrBuf sb;
        nt_sb_init(&sb);
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), stdin)) > 0) {
            nt_sb_append(&sb, buf, n);
        }
        input_len = sb.len;
        input = nt_sb_take(&sb);
    }

    yyjson_doc *doc = yyjson_read(input, input_len, 0);
    free(input);
    if (!doc) {
        fprintf(stderr, "jq: invalid JSON input\n");
        return 5;
    }

    yyjson_val *val = jq_select(yyjson_doc_get_root(doc), expr);
    if (!val) {
        printf("null\n");
        yyjson_doc_free(doc);
        return exit_status ? 1 : 0;
    }

    int rc = 0;
    if (exit_status && (yyjson_is_null(val) || (yyjson_is_bool(val) && !yyjson_get_bool(val)))) {
        rc = 1;
    }

    if (raw_out && yyjson_is_str(val)) {
        printf("%s\n", yyjson_get_str(val));
    } else {
        char *out = yyjson_val_write(val, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
        if (out) {
            puts(out);
            free(out);
        }
    }
    yyjson_doc_free(doc);
    return rc;
}

int nt_applet_main(const char *name, int argc, char **argv) {
    if (!name || !*name) {
        fprintf(stderr, "Usage: ntcode --applet <rg|curl|jq> [args...]\n");
        return 2;
    }
    if (strcmp(name, "rg") == 0)   return applet_rg(argc, argv);
    if (strcmp(name, "curl") == 0) return applet_curl(argc, argv);
    if (strcmp(name, "jq") == 0)   return applet_jq(argc, argv);

    fprintf(stderr, "Unknown applet: %s (available: rg, curl, jq)\n", name);
    return 2;
}
