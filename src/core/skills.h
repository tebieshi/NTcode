#ifndef NTCODE_SKILLS_H
#define NTCODE_SKILLS_H

#include <stddef.h>

#include "core/config.h"
#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtSkill {
    char name[64];
    char description[256];
    char path[780];
    int is_workspace; /* 1 = .ntcode\skills, 0 = Documents\NTcode\skills */
    NtStrBuf body;
} NtSkill;

typedef struct NtSkillList {
    NtSkill *items;
    size_t count;
    size_t cap;
} NtSkillList;

void nt_skill_list_init(NtSkillList *list);
void nt_skill_list_free(NtSkillList *list);

/* Pure-C parser (host-testable): parses optional leading YAML frontmatter. */
int nt_skill_parse_markdown(const char *filename, const char *raw, size_t len, NtSkill *out);

/* Append active enabled skills section to system prompt buffer (capped at 24 KB). */
void nt_skills_format_prompt_section(const NtSkillList *list, const NtConfig *cfg, NtStrBuf *out);

typedef struct NtBuiltinPlaybook {
    const char *name;
    const char *title;
    const char *description;
    const char *markdown;
} NtBuiltinPlaybook;

/* Built-in legacy Windows playbooks (host-testable). */
const NtBuiltinPlaybook *nt_skills_builtin_playbooks(size_t *count_out);

#ifdef _WIN32
/* Discover global (Documents\NTcode\skills\*.md) and workspace (<cwd>\.ntcode\skills\*.md) skills. */
int nt_skills_discover(const char *cwd, NtSkillList *out);

/* Create a CRLF starter markdown skill file in <cwd>\.ntcode\skills\. */
int nt_skills_create_workspace_starter(const char *cwd, const char *skill_name,
                                       char *path_out, size_t path_len,
                                       char *errbuf, size_t errlen);

/* Install one built-in playbook by name, or "all", into workspace (0) or global (1) skills folder. */
int nt_skills_install_playbook(const char *cwd, const char *name_or_all, int global_scope,
                               int *installed_count_out, char *errbuf, size_t errlen);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_SKILLS_H */
