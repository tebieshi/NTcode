#include "core/md_lite.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void nt_md_state_init(NtMdState *st) {
    if (st) st->in_code_fence = 0;
}

void nt_md_line_init(NtMdParsedLine *pl) {
    if (!pl) return;
    memset(pl, 0, sizeof(*pl));
    nt_sb_init(&pl->arena);
}

void nt_md_line_free(NtMdParsedLine *pl) {
    if (!pl) return;
    nt_sb_free(&pl->arena);
    free(pl->spans);
    pl->spans = NULL;
    pl->count = 0;
    pl->cap = 0;
    pl->heading_level = 0;
    pl->is_code_block = 0;
}

static int push_span_url(NtMdParsedLine *pl, NtMdSpanKind kind,
                         const char *data, size_t len,
                         const char *url, size_t url_len,
                         unsigned flags) {
    if (len == 0) return 0;
    if (kind == NT_MD_TEXT && url_len == 0 &&
        pl->count > 0 && pl->spans[pl->count - 1].kind == NT_MD_TEXT &&
        pl->spans[pl->count - 1].url_len == 0 &&
        pl->spans[pl->count - 1].flags == flags) {
        if (nt_sb_append(&pl->arena, data, len) != 0) return -1;
        pl->spans[pl->count - 1].len += len;
        return 0;
    }
    if (kind == NT_MD_BOLD && url_len == 0 &&
        pl->count > 0 && pl->spans[pl->count - 1].kind == NT_MD_BOLD &&
        pl->spans[pl->count - 1].flags == flags) {
        if (nt_sb_append(&pl->arena, data, len) != 0) return -1;
        pl->spans[pl->count - 1].len += len;
        return 0;
    }
    if (kind == NT_MD_ITALIC && url_len == 0 &&
        pl->count > 0 && pl->spans[pl->count - 1].kind == NT_MD_ITALIC &&
        pl->spans[pl->count - 1].flags == flags) {
        if (nt_sb_append(&pl->arena, data, len) != 0) return -1;
        pl->spans[pl->count - 1].len += len;
        return 0;
    }
    if (pl->count >= pl->cap) {
        size_t nc = pl->cap ? pl->cap * 2 : 8;
        NtMdSpan *ns = (NtMdSpan *)realloc(pl->spans, nc * sizeof(NtMdSpan));
        if (!ns) return -1;
        pl->spans = ns;
        pl->cap = nc;
    }
    size_t off = pl->arena.len;
    if (nt_sb_append(&pl->arena, data, len) != 0) return -1;
    size_t uoff = 0;
    if (url && url_len > 0) {
        uoff = pl->arena.len;
        if (nt_sb_append(&pl->arena, url, url_len) != 0) return -1;
    }
    pl->spans[pl->count].kind = kind;
    pl->spans[pl->count].offset = off;
    pl->spans[pl->count].len = len;
    pl->spans[pl->count].url_offset = uoff;
    pl->spans[pl->count].url_len = (url && url_len > 0) ? url_len : 0;
    pl->spans[pl->count].flags = flags;
    pl->count++;
    return 0;
}

static int push_span(NtMdParsedLine *pl, NtMdSpanKind kind, const char *data, size_t len) {
    return push_span_url(pl, kind, data, len, NULL, 0, 0u);
}

static int is_hr_line(const char *s, size_t len) {
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (i >= len) return 0;
    char ch = s[i];
    if (ch != '-' && ch != '*' && ch != '_') return 0;
    size_t count = 0;
    for (; i < len; ++i) {
        if (s[i] == ch) ++count;
        else if (s[i] == ' ' || s[i] == '\t') continue;
        else return 0;
    }
    return (count >= 3) ? 1 : 0;
}

static int is_url_stop(char c) {
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            c == '<' || c == '>' || c == '"' || c == '\'' || c == '`');
}

static int is_url_trailing_punct(char c) {
    return (c == '.' || c == ',' || c == ';' || c == ':' ||
            c == '!' || c == '?' || c == ')' || c == ']');
}

static int parse_inline(const char *s, size_t len, unsigned flags, int depth, NtMdParsedLine *out) {
    size_t i = 0;
    while (i < len) {
        char c = s[i];

        /* Inline code: `...` */
        if (c == '`') {
            size_t j = i + 1;
            while (j < len && s[j] != '`') ++j;
            if (j < len && j > i + 1) {
                if (push_span_url(out, NT_MD_CODE_INLINE, s + i + 1, j - i - 1,
                                  NULL, 0, flags | NT_MD_FLAG_CODE) != 0) return -1;
                i = j + 1;
                continue;
            }
        }

        /* Bold: **...** (recursively parses nested code, links, italic, bare URLs) */
        if (c == '*' && i + 1 < len && s[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '*')) ++j;
            if (j + 1 < len && j > i + 2) {
                if (depth < 4) {
                    if (parse_inline(s + i + 2, j - (i + 2), flags | NT_MD_FLAG_BOLD, depth + 1, out) != 0)
                        return -1;
                } else {
                    if (push_span_url(out, NT_MD_BOLD, s + i + 2, j - (i + 2),
                                      NULL, 0, flags | NT_MD_FLAG_BOLD) != 0) return -1;
                }
                i = j + 2;
                continue;
            }
        }

        /* Italic: *...* (recursively parses nested code, links, bold, bare URLs) */
        if (c == '*' && i + 1 < len && s[i + 1] != '*' && s[i + 1] != ' ' && s[i + 1] != '\t') {
            size_t j = i + 1;
            while (j < len && s[j] != '*') ++j;
            if (j < len && j > i + 1 && s[j - 1] != ' ' && s[j - 1] != '\t') {
                if (depth < 4) {
                    if (parse_inline(s + i + 1, j - i - 1, flags | NT_MD_FLAG_ITALIC, depth + 1, out) != 0)
                        return -1;
                } else {
                    if (push_span_url(out, NT_MD_ITALIC, s + i + 1, j - i - 1,
                                      NULL, 0, flags | NT_MD_FLAG_ITALIC) != 0) return -1;
                }
                i = j + 1;
                continue;
            }
        }

        /* Markdown image link: ![alt](url) -> clickable image link with no stray '!' */
        if (c == '!' && i + 1 < len && s[i + 1] == '[') {
            size_t rb = i + 2;
            while (rb < len && s[rb] != ']' && s[rb] != '[') ++rb;
            if (rb < len && s[rb] == ']' && rb + 1 < len && s[rb + 1] == '(') {
                size_t rp = rb + 2;
                while (rp < len && s[rp] != ')') ++rp;
                if (rp < len && rp > rb + 2) {
                    const char *lbl = s + i + 2;
                    size_t llen = rb - (i + 2);
                    const char *url = s + rb + 2;
                    size_t ulen = rp - (rb + 2);
                    unsigned lflags = flags | NT_MD_FLAG_IMAGE;
                    if (llen == 0) {
                        const char *base = url;
                        for (size_t k = 0; k < ulen; ++k) {
                            if (url[k] == '/' || url[k] == '\\') base = url + k + 1;
                        }
                        if (base < url + ulen) {
                            lbl = base;
                            llen = (size_t)((url + ulen) - base);
                        } else {
                            lbl = "image";
                            llen = 5;
                        }
                    } else if (llen >= 3 && lbl[0] == '`' && lbl[llen - 1] == '`') {
                        lbl += 1;
                        llen -= 2;
                        lflags |= NT_MD_FLAG_CODE;
                    }
                    if (push_span_url(out, NT_MD_LINK_TEXT, lbl, llen, url, ulen, lflags) != 0) return -1;
                    i = rp + 1;
                    continue;
                }
            }
        }

        /* Titled link: [label](url) -> hide verbose URL visually, preserve in span metadata */
        if (c == '[') {
            size_t rb = i + 1;
            while (rb < len && s[rb] != ']' && s[rb] != '[') ++rb;
            if (rb < len && s[rb] == ']' && rb > i + 1 && rb + 1 < len && s[rb + 1] == '(') {
                size_t rp = rb + 2;
                while (rp < len && s[rp] != ')') ++rp;
                if (rp < len && rp > rb + 2) {
                    const char *lbl = s + i + 1;
                    size_t llen = rb - (i + 1);
                    const char *url = s + rb + 2;
                    size_t ulen = rp - (rb + 2);
                    unsigned lflags = flags;
                    if (llen >= 3 && lbl[0] == '`' && lbl[llen - 1] == '`') {
                        lbl += 1;
                        llen -= 2;
                        lflags |= NT_MD_FLAG_CODE;
                    }
                    if (push_span_url(out, NT_MD_LINK_TEXT, lbl, llen, url, ulen, lflags) != 0) return -1;
                    i = rp + 1;
                    continue;
                }
            }
        }

        /* Bare http:// or https:// URL */
        if (c == 'h' &&
            ((i + 8 < len && memcmp(s + i, "https://", 8) == 0) ||
             (i + 7 < len && memcmp(s + i, "http://", 7) == 0))) {
            size_t scheme_len = (s[i + 4] == 's') ? 8 : 7;
            size_t j = i + scheme_len;
            while (j < len && !is_url_stop(s[j])) ++j;
            while (j > i + scheme_len && is_url_trailing_punct(s[j - 1])) --j;
            if (j > i + scheme_len) {
                if (push_span_url(out, NT_MD_LINK_URL, s + i, j - i, s + i, j - i, flags) != 0) return -1;
                i = j;
                continue;
            }
        }

        NtMdSpanKind tk = NT_MD_TEXT;
        if ((flags & NT_MD_FLAG_BOLD) && !(flags & NT_MD_FLAG_ITALIC)) tk = NT_MD_BOLD;
        else if ((flags & NT_MD_FLAG_ITALIC) && !(flags & NT_MD_FLAG_BOLD)) tk = NT_MD_ITALIC;
        if (push_span_url(out, tk, &c, 1, NULL, 0, flags) != 0) return -1;
        ++i;
    }
    return 0;
}

int nt_md_parse_inline(const char *line, size_t len, NtMdParsedLine *out) {
    if (!out) return -1;
    nt_sb_clear(&out->arena);
    out->count = 0;
    out->heading_level = 0;
    out->is_code_block = 0;
    if (!line) return 0;
    while (len > 0 && line[len - 1] == '\r') --len;
    if (len == 0) return 0;
    return parse_inline(line, len, 0u, 0, out);
}

size_t nt_md_inline_visible_len(const char *line, size_t len) {
    if (!line || len == 0) return 0;
    NtMdParsedLine pl;
    nt_md_line_init(&pl);
    nt_md_parse_inline(line, len, &pl);
    size_t total = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        total += pl.spans[i].len;
    }
    nt_md_line_free(&pl);
    return total;
}

int nt_md_parse_line(NtMdState *st, const char *line, size_t len, NtMdParsedLine *out) {
    if (!st || !out) return -1;
    nt_sb_clear(&out->arena);
    out->count = 0;
    out->heading_level = 0;
    out->is_code_block = 0;

    if (!line) return 0;
    while (len > 0 && line[len - 1] == '\r') --len;

    size_t sp = 0;
    while (sp < len && sp < 3 && line[sp] == ' ') ++sp;
    if (sp + 3 <= len && line[sp] == '`' && line[sp + 1] == '`' && line[sp + 2] == '`') {
        size_t k = sp + 3;
        while (k < len && line[k] == '`') ++k;
        while (k < len && (line[k] == ' ' || line[k] == '\t')) ++k;
        if (!st->in_code_fence) {
            st->in_code_fence = 1;
            size_t e = len;
            while (e > k && (line[e - 1] == ' ' || line[e - 1] == '\t')) --e;
            char fbuf[96];
            if (e > k) {
                size_t llen = e - k;
                if (llen > 48) llen = 48;
                char lang[49];
                memcpy(lang, line + k, llen);
                lang[llen] = '\0';
                snprintf(fbuf, sizeof(fbuf), "--- %s ---", lang);
            } else {
                strcpy(fbuf, "--- code ---");
            }
            return push_span(out, NT_MD_FENCE, fbuf, strlen(fbuf));
        } else {
            st->in_code_fence = 0;
            return push_span(out, NT_MD_FENCE, "---", 3);
        }
    }

    if (st->in_code_fence) {
        out->is_code_block = 1;
        if (len == 0) return 0;
        return push_span(out, NT_MD_CODE_BLOCK, line, len);
    }

    if (len == 0) return 0;

    if (line[0] == '#') {
        size_t lvl = 0;
        while (lvl < len && lvl < 4 && line[lvl] == '#') ++lvl;
        if (lvl > 0 && lvl < len && (line[lvl] == ' ' || line[lvl] == '\t')) {
            size_t start = lvl + 1;
            while (start < len && (line[start] == ' ' || line[start] == '\t')) ++start;
            out->heading_level = (int)lvl;
            return push_span(out, NT_MD_HEADING, line + start, len - start);
        }
    }

    if (is_hr_line(line, len)) {
        const char *hr = "----------------------------------------";
        return push_span(out, NT_MD_FENCE, hr, strlen(hr));
    }

    size_t bi = 0;
    while (bi < len && (line[bi] == ' ' || line[bi] == '\t')) ++bi;
    if (bi + 2 <= len && (line[bi] == '-' || line[bi] == '*') && line[bi + 1] == ' ') {
        if (bi > 0 && push_span(out, NT_MD_TEXT, line, bi) != 0) return -1;
        if (push_span(out, NT_MD_TEXT, "  \xE2\x80\xA2 ", 6) != 0) return -1;
        return parse_inline(line + bi + 2, len - (bi + 2), 0u, 0, out);
    }

    return parse_inline(line, len, 0u, 0, out);
}

/* --- Markdown pipe-table helpers --- */

static void trim_bounds(const char *line, size_t len, size_t *s_out, size_t *e_out) {
    size_t s = 0, e = len;
    while (e > s && (line[e - 1] == '\r' || line[e - 1] == '\n' || line[e - 1] == ' ' || line[e - 1] == '\t')) --e;
    while (s < e && (line[s] == ' ' || line[s] == '\t')) ++s;
    *s_out = s;
    *e_out = e;
}

void nt_md_free_cells(char **cells, size_t count) {
    if (!cells) return;
    for (size_t i = 0; i < count; ++i) free(cells[i]);
    free(cells);
}

int nt_md_split_table_row(const char *line, size_t len, char ***cells_out, size_t *count_out) {
    if (cells_out) *cells_out = NULL;
    if (count_out) *count_out = 0;
    if (!line || !cells_out || !count_out) return -1;

    size_t s = 0, e = 0;
    trim_bounds(line, len, &s, &e);
    if (s >= e) return -1;

    if (line[s] == '|') ++s;
    if (e > s && line[e - 1] == '|' && (e - s == 1 || line[e - 2] != '\\')) --e;

    char **cells = NULL;
    size_t count = 0;
    size_t seg_start = s;
    int in_tick = 0;

    for (size_t i = s; i <= e; ++i) {
        int at_end = (i == e);
        int is_sep = (!at_end && !in_tick && line[i] == '|' && (i == s || line[i - 1] != '\\'));
        if (!at_end && line[i] == '`') in_tick = !in_tick;
        if (at_end || is_sep) {
            size_t cs = seg_start, ce = i;
            while (ce > cs && (line[ce - 1] == ' ' || line[ce - 1] == '\t')) --ce;
            while (cs < ce && (line[cs] == ' ' || line[cs] == '\t')) ++cs;
            char *cell = (char *)malloc((ce - cs) + 1);
            if (!cell) { nt_md_free_cells(cells, count); return -1; }
            size_t w = 0;
            for (size_t k = cs; k < ce; ++k) {
                if (line[k] == '\\' && k + 1 < ce && line[k + 1] == '|') {
                    cell[w++] = '|';
                    ++k;
                } else {
                    cell[w++] = line[k];
                }
            }
            cell[w] = '\0';
            char **nc = (char **)realloc(cells, (count + 1) * sizeof(char *));
            if (!nc) { free(cell); nt_md_free_cells(cells, count); return -1; }
            cells = nc;
            cells[count++] = cell;
            seg_start = i + 1;
        }
    }

    *cells_out = cells;
    *count_out = count;
    return 0;
}

int nt_md_is_table_row(const char *line, size_t len) {
    if (!line || len == 0) return 0;
    size_t s = 0, e = 0;
    trim_bounds(line, len, &s, &e);
    if (s >= e) return 0;
    int pipes = 0, in_tick = 0;
    for (size_t i = s; i < e; ++i) {
        if (line[i] == '`') in_tick = !in_tick;
        else if (!in_tick && line[i] == '|' && (i == s || line[i - 1] != '\\')) ++pipes;
    }
    if (line[s] == '|') {
        if (pipes < 2) return 0;
    } else {
        if (pipes < 1) return 0;
    }
    char **cells = NULL;
    size_t count = 0;
    if (nt_md_split_table_row(line, len, &cells, &count) != 0) return 0;
    int ok = (count >= 2);
    nt_md_free_cells(cells, count);
    return ok;
}

int nt_md_is_table_sep(const char *line, size_t len) {
    if (!line || len == 0) return 0;
    size_t s = 0, e = 0;
    trim_bounds(line, len, &s, &e);
    if (s >= e) return 0;
    int has_pipe = 0, has_dash = 0;
    for (size_t i = s; i < e; ++i) {
        char c = line[i];
        if (c == '|') has_pipe = 1;
        else if (c == '-') has_dash = 1;
        else if (c != ':' && c != ' ' && c != '\t') return 0;
    }
    if (!has_pipe || !has_dash) return 0;
    char **cells = NULL;
    size_t count = 0;
    if (nt_md_split_table_row(line, len, &cells, &count) != 0) return 0;
    int ok = (count >= 2);
    for (size_t i = 0; i < count && ok; ++i) {
        const char *c = cells[i];
        size_t cl = strlen(c);
        if (cl == 0) { ok = 0; break; }
        size_t ds = 0, de = cl;
        if (c[ds] == ':') ++ds;
        if (de > ds && c[de - 1] == ':') --de;
        if (ds >= de) { ok = 0; break; }
        for (size_t k = ds; k < de; ++k) {
            if (c[k] != '-') { ok = 0; break; }
        }
    }
    nt_md_free_cells(cells, count);
    return ok;
}

static int md_starts_with_ci(const char *s, size_t len, const char *prefix) {
    size_t plen = strlen(prefix);
    if (len < plen) return 0;
    for (size_t i = 0; i < plen; ++i) {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i])) return 0;
    }
    return 1;
}

static int md_hex_val(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int md_has_image_ext(const char *p, size_t len) {
    static const char *const exts[] = { ".png", ".bmp", ".jpg", ".jpeg", ".gif" };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
        size_t el = strlen(exts[i]);
        if (len > el && md_starts_with_ci(p + (len - el), el, exts[i])) return 1;
    }
    return 0;
}

int nt_md_is_local_image_target(const char *url, size_t url_len, char *path_out, size_t path_cap) {
    if (!url || url_len == 0) return 0;
    size_t s = 0, e = url_len;
    while (s < e && (unsigned char)url[s] <= ' ') ++s;
    while (e > s && (unsigned char)url[e - 1] <= ' ') --e;
    if (s >= e) return 0;

    if (e - s >= 2) {
        char f = url[s], b = url[e - 1];
        if ((f == '"' && b == '"') || (f == '\'' && b == '\'') || (f == '<' && b == '>')) {
            ++s;
            --e;
        }
    }
    while (s < e && (unsigned char)url[s] <= ' ') ++s;
    while (e > s && (unsigned char)url[e - 1] <= ' ') --e;
    if (s >= e) return 0;

    const char *p = url + s;
    size_t len = e - s;
    for (size_t i = 0; i < len; ++i) {
        if ((unsigned char)p[i] < 0x20) return 0;
    }

    if (md_starts_with_ci(p, len, "http://") ||
        md_starts_with_ci(p, len, "https://") ||
        md_starts_with_ci(p, len, "ftp://") ||
        md_starts_with_ci(p, len, "mailto:") ||
        md_starts_with_ci(p, len, "data:") ||
        md_starts_with_ci(p, len, "javascript:")) {
        return 0;
    }

    int is_file_uri = 0;
    if (md_starts_with_ci(p, len, "file://")) {
        is_file_uri = 1;
        p += 7;
        len -= 7;
        if (len >= 3 && p[0] == '/' && isalpha((unsigned char)p[1]) && p[2] == ':') {
            p += 1;
            len -= 1;
        }
    }

    size_t cut = len;
    for (size_t i = 0; i < len; ++i) {
        if (p[i] == '?' || p[i] == '#') {
            cut = i;
            break;
        }
    }
    len = cut;
    if (len == 0) return 0;

    char decoded[1024];
    size_t out_len = 0;
    for (size_t i = 0; i < len; ++i) {
        if (out_len + 1 >= sizeof(decoded)) return 0;
        if (is_file_uri && p[i] == '%' && i + 2 < len) {
            int hi = md_hex_val(p[i + 1]);
            int lo = md_hex_val(p[i + 2]);
            if (hi >= 0 && lo >= 0) {
                char ch = (char)((hi << 4) | lo);
                if ((unsigned char)ch < 0x20) return 0;
                decoded[out_len++] = (ch == '/') ? '\\' : ch;
                i += 2;
                continue;
            }
        }
        decoded[out_len++] = (p[i] == '/') ? '\\' : p[i];
    }
    decoded[out_len] = '\0';

    if (!md_has_image_ext(decoded, out_len)) return 0;
    if (path_out && path_cap > 0) {
        if (out_len + 1 > path_cap) return 0;
        memcpy(path_out, decoded, out_len + 1);
    }
    return 1;
}

static size_t md_decode_utf8_cp(const char *s, size_t len, unsigned *cp_out) {
    unsigned char c0 = (unsigned char)s[0];
    if (c0 < 0x80u) {
        *cp_out = c0;
        return 1;
    }
    if ((c0 & 0xE0u) == 0xC0u && len >= 2) {
        unsigned char c1 = (unsigned char)s[1];
        if ((c1 & 0xC0u) == 0x80u) {
            unsigned cp = ((unsigned)(c0 & 0x1Fu) << 6) | (unsigned)(c1 & 0x3Fu);
            if (cp >= 0x80u) { *cp_out = cp; return 2; }
        }
    } else if ((c0 & 0xF0u) == 0xE0u && len >= 3) {
        unsigned char c1 = (unsigned char)s[1];
        unsigned char c2 = (unsigned char)s[2];
        if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
            unsigned cp = ((unsigned)(c0 & 0x0Fu) << 12) |
                          ((unsigned)(c1 & 0x3Fu) << 6) |
                          (unsigned)(c2 & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                *cp_out = cp;
                return 3;
            }
        }
    } else if ((c0 & 0xF8u) == 0xF0u && len >= 4) {
        unsigned char c1 = (unsigned char)s[1];
        unsigned char c2 = (unsigned char)s[2];
        unsigned char c3 = (unsigned char)s[3];
        if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
            unsigned cp = ((unsigned)(c0 & 0x07u) << 18) |
                          ((unsigned)(c1 & 0x3Fu) << 12) |
                          ((unsigned)(c2 & 0x3Fu) << 6) |
                          (unsigned)(c3 & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                *cp_out = cp;
                return 4;
            }
        }
    }
    return 0;
}

int nt_md_normalize_display_glyphs(const char *utf8, size_t len, int has_sym_font, NtStrBuf *out) {
    if (!out) return -1;
    nt_sb_clear(out);
    if (!utf8 || len == 0) return 0;

    size_t i = 0;
    while (i < len) {
        unsigned char c0 = (unsigned char)utf8[i];
        if (c0 < 0x80u) {
            nt_sb_append_char(out, (char)c0);
            ++i;
            continue;
        }
        unsigned cp = 0;
        size_t adv = md_decode_utf8_cp(utf8 + i, len - i, &cp);
        if (adv == 0) {
            nt_sb_append_char(out, utf8[i]);
            ++i;
            continue;
        }

        /* Always strip invisible tofu-makers & skin-tone modifiers. */
        if ((cp >= 0x200Bu && cp <= 0x200Fu) ||
            cp == 0x2060u || cp == 0xFE0Eu || cp == 0xFE0Fu || cp == 0xFEFFu ||
            (cp >= 0x1F3FBu && cp <= 0x1F3FFu)) {
            i += adv;
            continue;
        }

        /* Always normalize sneaky hyphens and narrow/hair spaces. */
        if (cp == 0x2010u || cp == 0x2011u || cp == 0x2012u) {
            nt_sb_append_char(out, '-');
            i += adv;
            continue;
        }
        if ((cp >= 0x2000u && cp <= 0x200Au) || cp == 0x202Fu || cp == 0x205Fu) {
            nt_sb_append_char(out, ' ');
            i += adv;
            continue;
        }

        /* Color-emoji BMP/SMP equivalents -> real BMP symbol (or ASCII fallback). */
        switch (cp) {
            case 0x2705u: /* white heavy check mark */
                nt_sb_append_str(out, has_sym_font ? "\xE2\x9C\x93" : "[OK]");
                i += adv; continue;
            case 0x274Cu: /* cross mark */
            case 0x274Eu:
                nt_sb_append_str(out, has_sym_font ? "\xE2\x9C\x97" : "[X]");
                i += adv; continue;
            case 0x2B50u: /* star */
                nt_sb_append_str(out, has_sym_font ? "\xE2\x98\x85" : "*");
                i += adv; continue;
            case 0x2757u:
            case 0x2755u:
                nt_sb_append_char(out, '!');
                i += adv; continue;
            case 0x2753u:
            case 0x2754u:
                nt_sb_append_char(out, '?');
                i += adv; continue;
            case 0x26AAu:
            case 0x26ABu:
            case 0x1F534u:
            case 0x1F535u:
            case 0x1F7E0u:
            case 0x1F7E1u:
            case 0x1F7E2u:
            case 0x1F7E3u:
            case 0x1F7E4u:
                nt_sb_append_str(out, "\xE2\x80\xA2"); /* Tahoma-native bullet */
                i += adv; continue;
            default:
                break;
        }

        /* When no embedded symbol font is loaded, degrade common BMP symbols to ASCII. */
        if (!has_sym_font) {
            const char *asc = NULL;
            switch (cp) {
                case 0x2192u: asc = "->"; break;
                case 0x2190u: asc = "<-"; break;
                case 0x2194u: asc = "<->"; break;
                case 0x2191u: asc = "^"; break;
                case 0x2193u: asc = "v"; break;
                case 0x21D2u: asc = "=>"; break;
                case 0x21D0u: asc = "<="; break;
                case 0x21D4u: asc = "<=>"; break;
                case 0x2212u: asc = "-"; break;
                case 0x2260u: asc = "!="; break;
                case 0x2264u: asc = "<="; break;
                case 0x2265u: asc = ">="; break;
                case 0x2248u: asc = "~="; break;
                case 0x221Eu: asc = "inf"; break;
                case 0x2713u:
                case 0x2714u: asc = "[OK]"; break;
                case 0x2717u:
                case 0x2718u: asc = "[X]"; break;
                case 0x26A0u: asc = "[!]"; break;
                case 0x2139u: asc = "[i]"; break;
                case 0x2610u: asc = "[ ]"; break;
                case 0x2611u: asc = "[x]"; break;
                case 0x2612u: asc = "[X]"; break;
                case 0x2605u:
                case 0x2606u: asc = "*"; break;
                case 0x23F1u:
                case 0x23F3u:
                case 0x231Bu: asc = "[wait]"; break;
                default: break;
            }
            if (asc) {
                nt_sb_append_str(out, asc);
                i += adv;
                continue;
            }
        }

        /* Non-BMP emojis (U+1F000..U+1FAFF): Win2K cmap format 4 cannot render these. */
        if (cp >= 0x1F000u && cp <= 0x1FAFFu) {
            const char *tag = NULL;
            switch (cp) {
                case 0x1F50Du: case 0x1F50Eu: tag = "[search]"; break;
                case 0x1F4C1u: case 0x1F4C2u: tag = "[dir]"; break;
                case 0x1F4C4u: case 0x1F4DDu: case 0x1F4CBu: tag = "[file]"; break;
                case 0x1F527u: case 0x1F528u: case 0x1F6E0u: tag = "[tool]"; break;
                case 0x1F4A1u: tag = "[tip]"; break;
                case 0x1F512u: tag = "[lock]"; break;
                case 0x1F513u: tag = "[unlock]"; break;
                case 0x1F4E6u: tag = "[pkg]"; break;
                case 0x1F4F7u: case 0x1F4F8u: case 0x1F5BCu: tag = "[img]"; break;
                case 0x1F41Bu: tag = "[bug]"; break;
                case 0x1F4CCu: case 0x1F4CDu: tag = "[pin]"; break;
                case 0x1F517u: tag = "[link]"; break;
                case 0x1F680u: tag = "[go]"; break;
                case 0x1F389u: case 0x1F38Au: tag = "[!]"; break;
                case 0x1F5A5u: case 0x1F4BBu: tag = "[pc]"; break;
                case 0x1F310u: tag = "[web]"; break;
                case 0x1F525u: tag = "[hot]"; break;
                default:
                    if (cp >= 0x1F550u && cp <= 0x1F567u) tag = "[wait]";
                    else tag = "[*]";
                    break;
            }
            nt_sb_append_str(out, tag);
            i += adv;
            continue;
        }

        /* Preserve all other BMP characters (including symbols for DejaVu Sans). */
        nt_sb_append(out, utf8 + i, adv);
        i += adv;
    }
    return 0;
}
