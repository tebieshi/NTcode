#include "core/skills.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include "platform/install_helper.h"
#include "platform/utf.h"
#include "tools/fs_tools.h"
#endif

#define MAX_SKILL_BODY_BYTES   8192u
#define MAX_SKILLS_PROMPT_BYTES (24u * 1024u)

static void copy_trim_str(char *dst, size_t dst_sz, const char *src, size_t len) {
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src || len == 0) return;
    while (len > 0 && (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n')) {
        ++src;
        --len;
    }
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' || src[len - 1] == '\r' || src[len - 1] == '\n')) {
        --len;
    }
    if (len >= 2 && ((src[0] == '"' && src[len - 1] == '"') || (src[0] == '\'' && src[len - 1] == '\''))) {
        ++src;
        len -= 2;
    }
    if (len >= dst_sz) len = dst_sz - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void nt_skill_list_init(NtSkillList *list) {
    if (!list) return;
    memset(list, 0, sizeof(*list));
}

void nt_skill_list_free(NtSkillList *list) {
    if (!list) return;
    if (list->items) {
        for (size_t i = 0; i < list->count; ++i) {
            nt_sb_free(&list->items[i].body);
        }
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

static void filename_stem(const char *filename, char *out, size_t out_len) {
    if (!out || out_len == 0) return;
    out[0] = '\0';
    if (!filename || !filename[0]) return;
    const char *s1 = strrchr(filename, '\\');
    const char *s2 = strrchr(filename, '/');
    const char *base = (s1 > s2) ? (s1 + 1) : (s2 ? s2 + 1 : filename);
    size_t len = strlen(base);
    if (len > 3 && nt_stricmp(base + len - 3, ".md") == 0) {
        len -= 3;
    }
    if (len >= out_len) len = out_len - 1;
    memcpy(out, base, len);
    out[len] = '\0';
}

int nt_skill_parse_markdown(const char *filename, const char *raw, size_t len, NtSkill *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    nt_sb_init(&out->body);
    filename_stem(filename, out->name, sizeof(out->name));

    const char *body_ptr = raw ? raw : "";
    size_t body_len = raw ? len : 0;

    /* Skip UTF-8 BOM if present. */
    if (body_len >= 3 &&
        (unsigned char)body_ptr[0] == 0xEF &&
        (unsigned char)body_ptr[1] == 0xBB &&
        (unsigned char)body_ptr[2] == 0xBF) {
        body_ptr += 3;
        body_len -= 3;
    }

    /* Optional leading YAML frontmatter delimited by --- lines. */
    if (body_len >= 4 && memcmp(body_ptr, "---", 3) == 0 &&
        (body_ptr[3] == '\n' || (body_ptr[3] == '\r' && body_len >= 5 && body_ptr[4] == '\n'))) {
        size_t pos = (body_ptr[3] == '\r') ? 5 : 4;
        size_t fm_end = 0;
        int found_end = 0;
        while (pos < body_len) {
            const char *nl = (const char *)memchr(body_ptr + pos, '\n', body_len - pos);
            size_t line_end = nl ? (size_t)(nl - body_ptr) : body_len;
            size_t line_len = line_end - pos;
            if (line_len > 0 && body_ptr[pos + line_len - 1] == '\r') --line_len;

            if (line_len == 3 && memcmp(body_ptr + pos, "---", 3) == 0) {
                fm_end = nl ? (line_end + 1) : body_len;
                found_end = 1;
                break;
            }

            if (line_len > 5 && nt_strnicmp(body_ptr + pos, "name:", 5) == 0) {
                char tmp[64];
                copy_trim_str(tmp, sizeof(tmp), body_ptr + pos + 5, line_len - 5);
                if (tmp[0]) snprintf(out->name, sizeof(out->name), "%s", tmp);
            } else if (line_len > 12 && nt_strnicmp(body_ptr + pos, "description:", 12) == 0) {
                char tmp[256];
                copy_trim_str(tmp, sizeof(tmp), body_ptr + pos + 12, line_len - 12);
                if (tmp[0]) snprintf(out->description, sizeof(out->description), "%s", tmp);
            }

            pos = nl ? (line_end + 1) : body_len;
        }
        if (found_end) {
            body_ptr += fm_end;
            body_len -= fm_end;
        }
    }

    /* Trim leading blank lines from body. */
    while (body_len > 0 && (*body_ptr == ' ' || *body_ptr == '\t' || *body_ptr == '\r' || *body_ptr == '\n')) {
        ++body_ptr;
        --body_len;
    }

    if (body_len > MAX_SKILL_BODY_BYTES) {
        body_len = MAX_SKILL_BODY_BYTES;
    }
    if (body_len > 0) {
        nt_sb_append(&out->body, body_ptr, body_len);
    }

    /* Fallback description: first non-empty non-heading line of body. */
    if (!out->description[0] && out->body.data && out->body.len > 0) {
        size_t pos = 0;
        while (pos < out->body.len) {
            const char *nl = (const char *)memchr(out->body.data + pos, '\n', out->body.len - pos);
            size_t end = nl ? (size_t)(nl - out->body.data) : out->body.len;
            size_t ll = end - pos;
            if (ll > 0 && out->body.data[pos + ll - 1] == '\r') --ll;
            const char *lp = out->body.data + pos;
            while (ll > 0 && (*lp == ' ' || *lp == '\t')) { ++lp; --ll; }
            if (ll > 0 && lp[0] != '#') {
                copy_trim_str(out->description, sizeof(out->description), lp, ll);
                break;
            }
            pos = nl ? (end + 1) : out->body.len;
        }
    }

    if (!out->name[0]) {
        snprintf(out->name, sizeof(out->name), "skill");
    }
    return 0;
}

void nt_skills_format_prompt_section(const NtSkillList *list, const NtConfig *cfg, NtStrBuf *out) {
    if (!list || !out || list->count == 0) return;

    NtStrBuf sec;
    nt_sb_init(&sec);
    int added = 0;
    for (size_t i = 0; i < list->count; ++i) {
        const NtSkill *sk = &list->items[i];
        if (cfg && nt_config_is_skill_disabled(cfg, sk->name)) continue;
        if (sec.len >= MAX_SKILLS_PROMPT_BYTES) break;
        if (added == 0) {
            nt_sb_append_str(&sec, "\nActive Agent Skills:\n");
        }
        nt_sb_appendf(&sec, "\n### Skill: %s", sk->name);
        if (sk->description[0]) {
            nt_sb_appendf(&sec, " — %s", sk->description);
        }
        nt_sb_append_char(&sec, '\n');
        if (sk->body.data && sk->body.len > 0) {
            size_t avail = (sec.len < MAX_SKILLS_PROMPT_BYTES) ? (MAX_SKILLS_PROMPT_BYTES - sec.len) : 0;
            size_t take = (sk->body.len < avail) ? sk->body.len : avail;
            nt_sb_append(&sec, sk->body.data, take);
            if (sk->body.len > take) {
                nt_sb_append_str(&sec, "\n[skill truncated]");
            }
            nt_sb_append_char(&sec, '\n');
        }
        ++added;
    }

    if (added > 0 && sec.data) {
        nt_sb_append(out, sec.data, sec.len);
    }
    nt_sb_free(&sec);
}

#ifdef _WIN32

static void skill_list_upsert(NtSkillList *list, NtSkill *sk) {
    for (size_t i = 0; i < list->count; ++i) {
        if (nt_stricmp(list->items[i].name, sk->name) == 0) {
            nt_sb_free(&list->items[i].body);
            list->items[i] = *sk;
            return;
        }
    }
    if (list->count >= list->cap) {
        size_t nc = list->cap ? list->cap * 2 : 8;
        NtSkill *tmp = (NtSkill *)realloc(list->items, nc * sizeof(NtSkill));
        if (!tmp) {
            nt_sb_free(&sk->body);
            return;
        }
        list->items = tmp;
        list->cap = nc;
    }
    list->items[list->count++] = *sk;
}

static void scan_skills_dir(const char *dir_path, int is_workspace, NtSkillList *out) {
    if (!dir_path || !dir_path[0]) return;
    char pat[820];
    snprintf(pat, sizeof(pat), "%s\\*.md", dir_path);
    wchar_t *wpat = nt_utf8_to_utf16(pat);
    if (!wpat) return;

    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(wpat, &fd);
    free(wpat);
    if (hf == INVALID_HANDLE_VALUE) return;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char *fname = nt_utf16_to_utf8(fd.cFileName);
        if (!fname) continue;
        char full[780];
        snprintf(full, sizeof(full), "%s\\%s", dir_path, fname);

        unsigned char *data = NULL;
        size_t len = 0;
        if (nt_fs_read_raw(full, &data, &len) == 0) {
            NtSkill sk;
            if (nt_skill_parse_markdown(fname, (const char *)data, len, &sk) == 0) {
                snprintf(sk.path, sizeof(sk.path), "%s", full);
                sk.is_workspace = is_workspace;
                skill_list_upsert(out, &sk);
            }
            free(data);
        }
        free(fname);
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

int nt_skills_discover(const char *cwd, NtSkillList *out) {
    if (!out) return -1;
    nt_skill_list_free(out);
    nt_skill_list_init(out);

    char gdir[512] = {0};
    if (nt_install_get_global_dir(gdir, sizeof(gdir)) == 0 && gdir[0]) {
        char gs[560];
        snprintf(gs, sizeof(gs), "%s\\skills", gdir);
        scan_skills_dir(gs, 0, out);
    }

    if (cwd && cwd[0]) {
        char ws[780];
        snprintf(ws, sizeof(ws), "%s\\.ntcode\\skills", cwd);
        scan_skills_dir(ws, 1, out);
    }
    return 0;
}

int nt_skills_create_workspace_starter(const char *cwd, const char *skill_name,
                                       char *path_out, size_t path_len,
                                       char *errbuf, size_t errlen) {
    if (!cwd || !cwd[0] || !skill_name || !skill_name[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing skill name or workspace directory");
        return -1;
    }

    char safe[64];
    size_t j = 0;
    for (size_t i = 0; skill_name[i] && j + 1 < sizeof(safe); ++i) {
        unsigned char c = (unsigned char)skill_name[i];
        if (isalnum(c) || c == '-' || c == '_') {
            safe[j++] = (char)tolower(c);
        } else if (c == ' ' && j > 0 && safe[j - 1] != '-') {
            safe[j++] = '-';
        }
    }
    while (j > 0 && safe[j - 1] == '-') --j;
    safe[j] = '\0';
    if (safe[0] == '\0') {
        if (errbuf && errlen) snprintf(errbuf, errlen, "skill name must contain letters or digits");
        return -1;
    }

    char dir[700];
    snprintf(dir, sizeof(dir), "%s\\.ntcode\\skills", cwd);
    nt_fs_mkdirs(dir);

    char full[780];
    snprintf(full, sizeof(full), "%s\\%s.md", dir, safe);

    char tpl[512];
    int tlen = snprintf(tpl, sizeof(tpl),
        "---\r\n"
        "name: %s\r\n"
        "description: Describe when NTcode should apply this skill\r\n"
        "---\r\n\r\n"
        "# %s\r\n\r\n"
        "- Add concise project-specific instructions, commands, or conventions here.\r\n",
        safe, skill_name);
    if (tlen < 0) tlen = 0;

    if (nt_fs_write_raw(full, tpl, (size_t)tlen) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to create %s", full);
        return -1;
    }
    if (path_out && path_len) snprintf(path_out, path_len, "%s", full);
    return 0;
}

#endif /* _WIN32 */
