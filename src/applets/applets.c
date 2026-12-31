#include "applets/applets.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

#include "mbedtls/sha1.h"
#include "mbedtls/sha256.h"
#define PCRE2_CODE_UNIT_WIDTH 8
#include "pcre2.h"
#include "yyjson.h"

#include "core/sec.h"
#include "core/strbuf.h"
#include "core/zip_util.h"
#include "net/http_sse.h"
#include "net/tls_sock.h"
#include "platform/utf.h"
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
    if (ms > 3600000.0) ms = 3600000.0;
    *out_ms = (int)ms;
    return 0;
}

static FILE *applet_fopen(const char *path, const char *mode) {
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    wchar_t wm[8] = {0};
    if (!wp) return NULL;
    for (size_t i = 0; mode[i] && i + 1 < 8; ++i) wm[i] = (wchar_t)(unsigned char)mode[i];
    FILE *f = _wfopen(wp, wm);
    free(wp);
    return f;
#else
    return fopen(path, mode);
#endif
}

static int applet_file_size_u64(const char *path, uint64_t *size_out) {
    if (!path || !size_out) return -1;
#ifdef _WIN32
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return -1;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    BOOL ok = GetFileAttributesExW(wp, GetFileExInfoStandard, &fad);
    free(wp);
    if (!ok || (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return -1;
    *size_out = (((uint64_t)fad.nFileSizeHigh) << 32) | (uint64_t)fad.nFileSizeLow;
    return 0;
#else
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long sz = ftell(f);
    fclose(f);
    if (sz < 0) return -1;
    *size_out = (uint64_t)sz;
    return 0;
#endif
}

typedef struct CurlStreamCtx {
    const char *out_path;
    const char *dump_hdr_path;
    int include_headers;
    int fail_on_err;
    int follow_redirects;
    int is_head;
    int is_resume;
    uint64_t resume_offset;
    int status_code;
    int is_redirect;
    int suppress_body;
    int write_err;
    int stdout_binary_set;
    int silent;
    uint64_t bytes_written;
    uint64_t expected_len;
    uint64_t base_offset;
#ifdef _WIN32
    DWORD start_tick;
    DWORD last_prog_tick;
#endif
    FILE *out_fp;
    char location[2048];
} CurlStreamCtx;

static void curl_print_write_out(const char *fmt, int status_code, uint64_t size_dl, const char *eff_url) {
    if (!fmt || !fmt[0]) return;
    for (const char *p = fmt; *p; ++p) {
        if (*p == '\\' && p[1]) {
            ++p;
            if (*p == 'n') putchar('\n');
            else if (*p == 't') putchar('\t');
            else if (*p == 'r') putchar('\r');
            else putchar(*p);
        } else if (strncmp(p, "%{http_code}", 12) == 0) {
            printf("%d", status_code);
            p += 11;
        } else if (strncmp(p, "%{size_download}", 16) == 0) {
            printf("%llu", (unsigned long long)size_dl);
            p += 15;
        } else if (strncmp(p, "%{url_effective}", 16) == 0) {
            printf("%s", eff_url ? eff_url : "");
            p += 15;
        } else {
            putchar(*p);
        }
    }
    fflush(stdout);
}

static int curl_on_headers(int status_code, const char *headers_raw,
                           const char *content_type,
                           int has_content_length, uint64_t content_length,
                           void *ctx) {
    (void)content_type;
    CurlStreamCtx *sc = (CurlStreamCtx *)ctx;
    if (!sc) return -1;
    sc->status_code = status_code;
    sc->is_redirect = 0;
    sc->suppress_body = 0;
    sc->location[0] = '\0';
    sc->base_offset = (sc->is_resume && status_code == 206) ? sc->resume_offset : 0u;
    sc->expected_len = has_content_length ? (content_length + sc->base_offset) : 0u;
#ifdef _WIN32
    sc->start_tick = GetTickCount();
    sc->last_prog_tick = sc->start_tick;
#endif

    if (sc->follow_redirects &&
        (status_code == 301 || status_code == 302 || status_code == 303 ||
         status_code == 307 || status_code == 308)) {
        if (nt_http_extract_header(headers_raw, "Location", sc->location, sizeof(sc->location)) == 0) {
            sc->is_redirect = 1;
            sc->suppress_body = 1;
            return 0;
        }
    }

    if (sc->dump_hdr_path && sc->dump_hdr_path[0]) {
        FILE *df = applet_fopen(sc->dump_hdr_path, "wb");
        if (df) {
            fprintf(df, "HTTP/1.1 %d\r\n%s\r\n", status_code, headers_raw ? headers_raw : "");
            fclose(df);
        }
    }

    if (sc->fail_on_err && status_code >= 400) {
        sc->suppress_body = 1;
        return 0;
    }
    if (sc->is_resume && status_code == 416) {
        sc->suppress_body = 1;
        return 0;
    }
    if (sc->is_head) {
        sc->suppress_body = 1;
    }

    if (sc->out_path) {
        const char *mode = (sc->is_resume && sc->resume_offset > 0 && status_code == 206) ? "ab" : "wb";
        sc->out_fp = applet_fopen(sc->out_path, mode);
        if (!sc->out_fp) {
            sc->write_err = 1;
            return -1;
        }
    } else if (sc->include_headers) {
        printf("HTTP/1.1 %d\n%s\n", status_code, headers_raw ? headers_raw : "");
        fflush(stdout);
    }
    return 0;
}

static int curl_on_body(const char *data, size_t len, void *ctx) {
    CurlStreamCtx *sc = (CurlStreamCtx *)ctx;
    if (!sc) return -1;
    if (sc->suppress_body || len == 0) return 0;

    if (sc->out_path) {
        if (!sc->out_fp) return -1;
        if (fwrite(data, 1, len, sc->out_fp) != len) {
            sc->write_err = 1;
            return -1;
        }
    } else {
#ifdef _WIN32
        if (!sc->include_headers && !sc->stdout_binary_set) {
            _setmode(_fileno(stdout), _O_BINARY);
            sc->stdout_binary_set = 1;
        }
#endif
        if (fwrite(data, 1, len, stdout) != len) {
            sc->write_err = 1;
            return -1;
        }
    }
    sc->bytes_written += (uint64_t)len;
#ifdef _WIN32
    if (sc->out_path && !sc->silent) {
        DWORD now = GetTickCount();
        if ((DWORD)(now - sc->last_prog_tick) >= 2000u) {
            sc->last_prog_tick = now;
            double elapsed = (double)(now - sc->start_tick) / 1000.0;
            if (elapsed < 0.001) elapsed = 0.001;
            double rate_mib = ((double)sc->bytes_written / (1024.0 * 1024.0)) / elapsed;
            uint64_t total_now = sc->base_offset + sc->bytes_written;
            double cur_mib = (double)total_now / (1024.0 * 1024.0);
            if (sc->expected_len > 0) {
                unsigned pct = (unsigned)((total_now * 100u) / sc->expected_len);
                if (pct > 100u) pct = 100u;
                fprintf(stderr, "[curl] %.1f / %.1f MiB (%u%%) - %.2f MiB/s\n",
                        cur_mib, (double)sc->expected_len / (1024.0 * 1024.0), pct, rate_mib);
            } else {
                fprintf(stderr, "[curl] %.1f MiB - %.2f MiB/s\n", cur_mib, rate_mib);
            }
            fflush(stderr);
        }
    }
#endif
    return 0;
}

static int applet_curl(int argc, char **argv) {
    const char *method = "GET";
    const char *url = NULL;
    const char *data = NULL;
    const char *out_path = NULL;
    const char *dump_hdr_path = NULL;
    const char *user_agent = NULL;
    const char *write_out = NULL;
    const char *continue_at = NULL;
    int include_headers = 0;
    int fail_on_err = 0;
    int verify_tls = 1;
    int follow_redirects = 0;
    int silent = 0;
    int timeout_ms = 30000;
    int has_max_time = 0;
    int retries = 0;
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
        } else if (strcmp(argv[i], "--retry") == 0 && i + 1 < argc) {
            retries = atoi(argv[++i]);
            if (retries < 0) retries = 0;
            if (retries > 5) retries = 5;
        } else if (strncmp(argv[i], "--retry=", 8) == 0) {
            retries = atoi(argv[i] + 8);
            if (retries < 0) retries = 0;
            if (retries > 5) retries = 5;
        } else if ((strcmp(argv[i], "-C") == 0 || strcmp(argv[i], "--continue-at") == 0) && i + 1 < argc) {
            continue_at = argv[++i];
        } else if ((strcmp(argv[i], "-D") == 0 || strcmp(argv[i], "--dump-header") == 0) && i + 1 < argc) {
            dump_hdr_path = argv[++i];
        } else if ((strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--write-out") == 0) && i + 1 < argc) {
            write_out = argv[++i];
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
        } else if (strcmp(argv[i], "-I") == 0 || strcmp(argv[i], "--head") == 0) {
            method = "HEAD";
            include_headers = 1;
        } else if (strcmp(argv[i], "-i") == 0) {
            include_headers = 1;
        } else if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--fail") == 0) {
            fail_on_err = 1;
        } else if (strcmp(argv[i], "-k") == 0 || strcmp(argv[i], "--insecure") == 0) {
            verify_tls = 0;
        } else if (strcmp(argv[i], "-L") == 0 || strcmp(argv[i], "--location") == 0) {
            follow_redirects = 1;
        } else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--silent") == 0) {
            silent = 1;
        } else if (strcmp(argv[i], "-S") == 0 || strcmp(argv[i], "--show-error") == 0) {
            /* Show errors is default. */
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: curl [-X METHOD] [-A UA] [-H \"K: V\"] [-d DATA] [-o FILE] [-D FILE] [-C -|OFF]\n"
                   "            [-m SEC] [--retry N] [-w FMT] [-I] [-f] [-s] [-S] [-L] [-i] [-k] <url>\n"
                   "  -I, --head            Send HEAD request and show response headers.\n"
                   "  -D, --dump-header F   Write final response headers to file F.\n"
                   "  -C, --continue-at -   Resume partial download to -o file via HTTP Range.\n"
                   "  -o, --output FILE     Stream response directly to FILE (progress on stderr unless -s).\n"
                   "  -m, --max-time SEC    Per-read idle timeout in seconds (1..3600; default 30, 120 w/ -o).\n"
                   "  --retry N             Retry network errors or HTTP 5xx up to N times (0..5).\n"
                   "  -w, --write-out FMT   Print format string (%%{http_code}, %%{size_download}, %%{url_effective}).\n"
                   "  -s, --silent          Suppress periodic progress lines with -o.\n"
                   "  -L, --location        Follow HTTP 3xx redirects (up to 10 hops).\n");
            for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);
            return 0;
        } else if (argv[i][0] == '-' && argv[i][1] != '-' && argv[i][1] != '\0') {
            /* Handle combined short-flag clusters such as -fsS, -fsSL, -sSLI, -ik. */
            const char *fp = argv[i] + 1;
            int all_known = 1;
            for (const char *c = fp; *c; ++c) {
                if (*c != 'f' && *c != 's' && *c != 'S' && *c != 'L' && *c != 'i' && *c != 'I' && *c != 'k') {
                    all_known = 0;
                    break;
                }
            }
            if (all_known) {
                for (const char *c = fp; *c; ++c) {
                    if (*c == 'i') include_headers = 1;
                    else if (*c == 'I') { method = "HEAD"; include_headers = 1; }
                    else if (*c == 'f') fail_on_err = 1;
                    else if (*c == 's') silent = 1;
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

    if (out_path && !has_max_time) {
        timeout_ms = 120000;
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

    uint64_t resume_offset = 0;
    int is_resume = 0;
    char range_hdr[64] = {0};
    if (continue_at && continue_at[0]) {
        if (strcmp(continue_at, "-") == 0) {
            if (out_path && applet_file_size_u64(out_path, &resume_offset) == 0 && resume_offset > 0) {
                is_resume = 1;
            }
        } else {
            char *ep = NULL;
            unsigned long val = strtoul(continue_at, &ep, 10);
            if (ep != continue_at && *ep == '\0') {
                resume_offset = (uint64_t)val;
                if (resume_offset > 0) is_resume = 1;
            }
        }
        if (is_resume && hcount < 16) {
            snprintf(range_hdr, sizeof(range_hdr), "bytes=%llu-", (unsigned long long)resume_offset);
            headers[hcount].name = "Range";
            headers[hcount].value = range_hdr;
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

    int final_status = 0;
    uint64_t total_dl = 0;
    int rc = 0;
    char err[256] = {0};

    for (int attempt = 0; attempt <= retries; ++attempt) {
        if (attempt > 0) {
#ifdef _WIN32
            Sleep((DWORD)(1000 * attempt));
#endif
        }
        snprintf(cur_url, sizeof(cur_url), "%s", url);
        cur_method = method;
        cur_data = data;
        cur_data_len = data ? strlen(data) : 0;
        active_hcount = hcount;
        for (size_t k = 0; k < hcount; ++k) active_headers[k] = headers[k];

        for (int hops = 0; ; ++hops) {
            CurlStreamCtx sctx;
            memset(&sctx, 0, sizeof(sctx));
            sctx.out_path = out_path;
            sctx.dump_hdr_path = dump_hdr_path;
            sctx.include_headers = include_headers;
            sctx.fail_on_err = fail_on_err;
            sctx.follow_redirects = follow_redirects;
            sctx.is_head = ascii_eq_ci(cur_method, "HEAD");
            sctx.is_resume = is_resume;
            sctx.resume_offset = resume_offset;
            sctx.silent = silent;

            err[0] = '\0';
            rc = nt_http_request_stream(cur_method, cur_url, active_headers, active_hcount,
                                        cur_data, cur_data_len,
                                        (uint32_t)timeout_ms, verify_tls,
                                        curl_on_headers, &sctx,
                                        curl_on_body, &sctx,
                                        NULL, err, sizeof(err));
            if (sctx.out_fp) {
                fclose(sctx.out_fp);
                sctx.out_fp = NULL;
            }
            final_status = sctx.status_code;
            total_dl = sctx.bytes_written;
            if (sctx.write_err && !err[0]) {
                snprintf(err, sizeof(err), "failed writing output %s", out_path ? out_path : "stdout");
            }
#ifdef _WIN32
            if (rc == 0 && !sctx.is_redirect && out_path && !silent && sctx.bytes_written > 0) {
                double elapsed = (double)(GetTickCount() - sctx.start_tick) / 1000.0;
                if (elapsed < 0.001) elapsed = 0.001;
                double mib = (double)sctx.bytes_written / (1024.0 * 1024.0);
                fprintf(stderr, "[curl] Done: %.1f MiB in %.1fs (%.2f MiB/s)\n",
                        mib, elapsed, mib / elapsed);
                fflush(stderr);
            }
#endif
            if (rc != 0 || !sctx.is_redirect) break;
            if (hops >= 10) {
                snprintf(err, sizeof(err), "too many redirects (max 10)");
                rc = -1;
                break;
            }
            char next_url[2048];
            if (nt_http_resolve_redirect_url(cur_url, sctx.location, next_url, sizeof(next_url)) != 0) {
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
            if ((sctx.status_code == 303 && !ascii_eq_ci(cur_method, "HEAD")) ||
                ((sctx.status_code == 301 || sctx.status_code == 302) && ascii_eq_ci(cur_method, "POST"))) {
                cur_method = "GET";
                cur_data = NULL;
                cur_data_len = 0;
            }
            snprintf(cur_url, sizeof(cur_url), "%s", next_url);
        }

        if (rc == 0 && (final_status < 500 || attempt == retries)) break;
        if (attempt == retries) break;
    }

    nt_net_cleanup();
    for (size_t k = 0; k < dcount; ++k) free(hdr_dups[k]);

    if (write_out) {
        curl_print_write_out(write_out, final_status, total_dl, cur_url);
    }

    if (rc != 0) {
        fprintf(stderr, "curl: %s\n", err[0] ? err : "request failed");
        return 1;
    }

    if (is_resume && final_status == 416) {
        return 0;
    }
    int exit_ok = (final_status >= 200 && final_status < 400);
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

/* --- hash applets: sha256sum, sha1sum, md5sum --- */

static int hash_stream_fp(const char *algo, FILE *f, char *hex_out, size_t hex_cap) {
    unsigned char buf[16384];
    unsigned char digest[32];
    size_t dlen = 0;
    if (strcmp(algo, "sha256") == 0) {
        mbedtls_sha256_context ctx;
        mbedtls_sha256_init(&ctx);
        if (mbedtls_sha256_starts(&ctx, 0) != 0) { mbedtls_sha256_free(&ctx); return -1; }
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
            if (mbedtls_sha256_update(&ctx, buf, n) != 0) { mbedtls_sha256_free(&ctx); return -1; }
        }
        if (ferror(f) || mbedtls_sha256_finish(&ctx, digest) != 0) { mbedtls_sha256_free(&ctx); return -1; }
        mbedtls_sha256_free(&ctx);
        dlen = 32;
    } else if (strcmp(algo, "sha1") == 0) {
        mbedtls_sha1_context ctx;
        mbedtls_sha1_init(&ctx);
        if (mbedtls_sha1_starts(&ctx) != 0) { mbedtls_sha1_free(&ctx); return -1; }
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
            if (mbedtls_sha1_update(&ctx, buf, n) != 0) { mbedtls_sha1_free(&ctx); return -1; }
        }
        if (ferror(f) || mbedtls_sha1_finish(&ctx, digest) != 0) { mbedtls_sha1_free(&ctx); return -1; }
        mbedtls_sha1_free(&ctx);
        dlen = 20;
    } else {
        NtMd5Ctx ctx;
        nt_md5_init(&ctx);
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
            nt_md5_update(&ctx, buf, n);
        }
        if (ferror(f)) return -1;
        nt_md5_finish(&ctx, digest);
        dlen = 16;
    }
    if (hex_cap < dlen * 2u + 1u) return -1;
    static const char HEX[] = "0123456789abcdef";
    for (size_t i = 0; i < dlen; ++i) {
        hex_out[i * 2] = HEX[(digest[i] >> 4) & 0xFu];
        hex_out[i * 2 + 1] = HEX[digest[i] & 0xFu];
    }
    hex_out[dlen * 2] = '\0';
    return 0;
}

static int applet_hashsum(const char *applet_name, const char *algo, int argc, char **argv) {
    const char *check_path = NULL;
    const char *files[128];
    int nfiles = 0;
    int end_opts = 0;

    for (int i = 0; i < argc; ++i) {
        if (!end_opts && strcmp(argv[i], "--") == 0) {
            end_opts = 1;
        } else if (!end_opts && (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0)) {
            printf("Usage: %s [-c CHECKSUM_FILE] [FILE ...]\n"
                   "  With no FILE, or when FILE is -, read standard input.\n", applet_name);
            return 0;
        } else if (!end_opts && (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--check") == 0) && i + 1 < argc) {
            check_path = argv[++i];
        } else if (!end_opts && (strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--binary") == 0 ||
                                 strcmp(argv[i], "-t") == 0 || strcmp(argv[i], "--text") == 0)) {
            /* Always binary mode on Windows. */
        } else if (nfiles < 128) {
            files[nfiles++] = argv[i];
        }
    }

    if (check_path) {
        FILE *cf = (strcmp(check_path, "-") == 0) ? stdin : applet_fopen(check_path, "rb");
        if (!cf) {
            fprintf(stderr, "%s: %s: cannot open\n", applet_name, check_path);
            return 1;
        }
        char line[2048];
        int failed = 0, checked = 0;
        while (fgets(line, sizeof(line), cf)) {
            size_t ll = strlen(line);
            while (ll > 0 && (line[ll - 1] == '\r' || line[ll - 1] == '\n')) line[--ll] = '\0';
            if (ll == 0 || line[0] == '#') continue;
            char *sp = strpbrk(line, " \t");
            if (!sp) continue;
            *sp++ = '\0';
            while (*sp == ' ' || *sp == '\t') ++sp;
            if (*sp == '*') ++sp;
            if (!*sp) continue;
            FILE *tf = applet_fopen(sp, "rb");
            if (!tf) {
                printf("%s: FAILED open or read\n", sp);
                failed++;
                checked++;
                continue;
            }
            char got[80];
            int hrc = hash_stream_fp(algo, tf, got, sizeof(got));
            fclose(tf);
            if (hrc == 0 && ascii_eq_ci(got, line)) {
                printf("%s: OK\n", sp);
            } else {
                printf("%s: FAILED\n", sp);
                failed++;
            }
            checked++;
        }
        if (cf != stdin) fclose(cf);
        if (checked == 0) {
            fprintf(stderr, "%s: %s: no properly formatted checksum lines found\n", applet_name, check_path);
            return 1;
        }
        if (failed > 0) {
            fprintf(stderr, "%s: WARNING: %d computed checksum(s) did NOT match\n", applet_name, failed);
            return 1;
        }
        return 0;
    }

    if (nfiles == 0) {
        files[nfiles++] = "-";
    }
    int rc = 0;
    for (int i = 0; i < nfiles; ++i) {
        const char *path = files[i];
        int is_stdin = (strcmp(path, "-") == 0);
        FILE *f = is_stdin ? stdin : applet_fopen(path, "rb");
#ifdef _WIN32
        if (is_stdin) _setmode(_fileno(stdin), _O_BINARY);
#endif
        if (!f) {
            fprintf(stderr, "%s: %s: cannot open\n", applet_name, path);
            rc = 1;
            continue;
        }
        char hex[80];
        if (hash_stream_fp(algo, f, hex, sizeof(hex)) != 0) {
            fprintf(stderr, "%s: %s: read/hash failed\n", applet_name, path);
            rc = 1;
        } else {
            printf("%s  %s\n", hex, path);
        }
        if (!is_stdin) fclose(f);
    }
    return rc;
}

/* --- unzip applet: pure-C STORE/DEFLATE ZIP reader/extractor --- */

static int applet_unzip(int argc, char **argv) {
    int mode_list = 0;
    int mode_test = 0;
    int overwrite = 0;
    int quiet = 0;
    const char *out_dir = ".";
    const char *archive = NULL;
    const char *filters[64];
    size_t filter_count = 0;

    for (int i = 0; i < argc; ++i) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: unzip [-l | -t] [-o] [-q] [-d DIR] <archive.zip> [entry ...]\n"
                   "  -l       List archive contents.\n"
                   "  -t       Test archive integrity (CRC-32).\n"
                   "  -d DIR   Extract files into DIR (default: current directory).\n"
                   "  -o       Overwrite existing files without error.\n"
                   "  -q       Quiet mode.\n");
            return 0;
        } else if (strcmp(argv[i], "-l") == 0) {
            mode_list = 1;
        } else if (strcmp(argv[i], "-t") == 0) {
            mode_test = 1;
        } else if (strcmp(argv[i], "-o") == 0) {
            overwrite = 1;
        } else if (strcmp(argv[i], "-q") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            fprintf(stderr, "unzip: unsupported flag: %s\n", argv[i]);
            return 2;
        } else if (!archive) {
            archive = argv[i];
        } else if (filter_count < 64) {
            filters[filter_count++] = argv[i];
        }
    }

    if (!archive) {
        fprintf(stderr, "unzip: missing archive path (use -h for help)\n");
        return 2;
    }

    char err[256] = {0};
    int rc;
    if (mode_list) {
        rc = nt_zip_list(archive, stdout, err, sizeof(err));
    } else if (mode_test) {
        rc = nt_zip_test(archive, stdout, quiet, err, sizeof(err));
    } else {
        rc = nt_zip_extract(archive, out_dir, filters, filter_count,
                            overwrite, quiet, stdout, err, sizeof(err));
    }
    if (rc != 0) {
        fprintf(stderr, "unzip: %s\n", err[0] ? err : "failed");
        return 1;
    }
    return 0;
}

int nt_applet_main(const char *name, int argc, char **argv) {
    if (!name || !*name) {
        fprintf(stderr, "Usage: ntcode --applet <rg|curl|jq|sha256sum|sha1sum|md5sum|unzip> [args...]\n");
        return 2;
    }
    if (strcmp(name, "rg") == 0)        return applet_rg(argc, argv);
    if (strcmp(name, "curl") == 0)      return applet_curl(argc, argv);
    if (strcmp(name, "jq") == 0)        return applet_jq(argc, argv);
    if (strcmp(name, "sha256sum") == 0) return applet_hashsum("sha256sum", "sha256", argc, argv);
    if (strcmp(name, "sha1sum") == 0)   return applet_hashsum("sha1sum", "sha1", argc, argv);
    if (strcmp(name, "md5sum") == 0)    return applet_hashsum("md5sum", "md5", argc, argv);
    if (strcmp(name, "unzip") == 0)     return applet_unzip(argc, argv);

    fprintf(stderr, "Unknown applet: %s (available: rg, curl, jq, sha256sum, sha1sum, md5sum, unzip)\n", name);
    return 2;
}
