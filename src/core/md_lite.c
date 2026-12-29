#include "core/md_lite.h"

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

static int push_span(NtMdParsedLine *pl, NtMdSpanKind kind, const char *data, size_t len) {
    if (len == 0) return 0;
    /* Coalesce adjacent plain text spans. */
    if (kind == NT_MD_TEXT && pl->count > 0 && pl->spans[pl->count - 1].kind == NT_MD_TEXT) {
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
    pl->spans[pl->count].kind = kind;
    pl->spans[pl->count].offset = off;
    pl->spans[pl->count].len = len;
    pl->count++;
    return 0;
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

static int parse_inline(const char *s, size_t len, NtMdParsedLine *out) {
    size_t i = 0;
    while (i < len) {
        char c = s[i];

        /* Inline code: `...` */
        if (c == '`') {
            size_t j = i + 1;
            while (j < len && s[j] != '`') ++j;
            if (j < len && j > i + 1) {
                if (push_span(out, NT_MD_CODE_INLINE, s + i + 1, j - i - 1) != 0) return -1;
                i = j + 1;
                continue;
            }
        }

        /* Bold: **...** */
        if (c == '*' && i + 1 < len && s[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(s[j] == '*' && s[j + 1] == '*')) ++j;
            if (j + 1 < len && j > i + 2) {
                if (push_span(out, NT_MD_BOLD, s + i + 2, j - (i + 2)) != 0) return -1;
                i = j + 2;
                continue;
            }
        }

        /* Italic: *...* (not **, no space immediately after open or before close) */
        if (c == '*' && i + 1 < len && s[i + 1] != '*' && s[i + 1] != ' ' && s[i + 1] != '\t') {
            size_t j = i + 1;
            while (j < len && s[j] != '*') ++j;
            if (j < len && j > i + 1 && s[j - 1] != ' ' && s[j - 1] != '\t') {
                if (push_span(out, NT_MD_ITALIC, s + i + 1, j - i - 1) != 0) return -1;
                i = j + 1;
                continue;
            }
        }

        /* Link: [label](url) */
        if (c == '[') {
            size_t rb = i + 1;
            while (rb < len && s[rb] != ']' && s[rb] != '[') ++rb;
            if (rb < len && s[rb] == ']' && rb > i + 1 && rb + 1 < len && s[rb + 1] == '(') {
                size_t rp = rb + 2;
                while (rp < len && s[rp] != ')') ++rp;
                if (rp < len && rp > rb + 2) {
                    if (push_span(out, NT_MD_LINK_TEXT, s + i + 1, rb - (i + 1)) != 0) return -1;
                    if (push_span(out, NT_MD_LINK_URL, " (", 2) != 0) return -1;
                    if (push_span(out, NT_MD_LINK_URL, s + rb + 2, rp - (rb + 2)) != 0) return -1;
                    if (push_span(out, NT_MD_LINK_URL, ")", 1) != 0) return -1;
                    i = rp + 1;
                    continue;
                }
            }
        }

        if (push_span(out, NT_MD_TEXT, &c, 1) != 0) return -1;
        ++i;
    }
    return 0;
}

int nt_md_parse_line(NtMdState *st, const char *line, size_t len, NtMdParsedLine *out) {
    if (!st || !out) return -1;
    nt_sb_clear(&out->arena);
    out->count = 0;
    out->heading_level = 0;
    out->is_code_block = 0;

    if (!line) return 0;
    while (len > 0 && line[len - 1] == '\r') --len;

    /* Code fence check: up to 3 leading spaces followed by 3+ backticks */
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

    /* ATX headings (# .. ####) */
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

    /* Horizontal rule */
    if (is_hr_line(line, len)) {
        const char *hr = "----------------------------------------";
        return push_span(out, NT_MD_FENCE, hr, strlen(hr));
    }

    /* Unordered bullet: <indent>-  or <indent>*  */
    size_t bi = 0;
    while (bi < len && (line[bi] == ' ' || line[bi] == '\t')) ++bi;
    if (bi + 2 <= len && (line[bi] == '-' || line[bi] == '*') && line[bi + 1] == ' ') {
        if (bi > 0 && push_span(out, NT_MD_TEXT, line, bi) != 0) return -1;
        if (push_span(out, NT_MD_TEXT, "  \xE2\x80\xA2 ", 6) != 0) return -1;
        return parse_inline(line + bi + 2, len - (bi + 2), out);
    }

    return parse_inline(line, len, out);
}
