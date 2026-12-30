#ifndef NTCODE_MD_LITE_H
#define NTCODE_MD_LITE_H

#include <stddef.h>
#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum NtMdSpanKind {
    NT_MD_TEXT = 0,
    NT_MD_BOLD,
    NT_MD_ITALIC,
    NT_MD_CODE_INLINE,
    NT_MD_CODE_BLOCK,
    NT_MD_HEADING,
    NT_MD_FENCE,
    NT_MD_LINK_TEXT,
    NT_MD_LINK_URL
} NtMdSpanKind;

#define NT_MD_FLAG_BOLD   1u
#define NT_MD_FLAG_ITALIC 2u
#define NT_MD_FLAG_CODE   4u
#define NT_MD_FLAG_IMAGE  8u

typedef struct NtMdSpan {
    NtMdSpanKind kind;
    size_t offset;
    size_t len;
    size_t url_offset;
    size_t url_len;
    unsigned flags;
} NtMdSpan;

typedef struct NtMdParsedLine {
    NtStrBuf arena;
    NtMdSpan *spans;
    size_t count;
    size_t cap;
    int heading_level;
    int is_code_block;
} NtMdParsedLine;

typedef struct NtMdState {
    int in_code_fence;
} NtMdState;

void   nt_md_state_init(NtMdState *st);
void   nt_md_line_init(NtMdParsedLine *pl);
void   nt_md_line_free(NtMdParsedLine *pl);
int    nt_md_parse_line(NtMdState *st, const char *line, size_t len, NtMdParsedLine *out);
int    nt_md_parse_inline(const char *line, size_t len, NtMdParsedLine *out);
size_t nt_md_inline_visible_len(const char *line, size_t len);

/* Markdown pipe-table helpers */
int  nt_md_is_table_row(const char *line, size_t len);
int  nt_md_is_table_sep(const char *line, size_t len);
int  nt_md_split_table_row(const char *line, size_t len, char ***cells_out, size_t *count_out);
void nt_md_free_cells(char **cells, size_t count);

/* Local image link detection (.png, .bmp, .jpg, .jpeg, .gif) with file:// and %XX handling. */
int  nt_md_is_local_image_target(const char *url, size_t url_len, char *path_out, size_t path_cap);

/* Normalize UTF-8 text for Win2K/XP RichEdit display without mutating stored history.
 * When has_sym_font != 0, preserves BMP symbol glyphs (arrows/math/dingbats/box drawing)
 * and upgrades common emoji equivalents (e.g. U+2705 -> U+2713); when 0, maps them to ASCII.
 * Always normalizes sneaky spaces/hyphens, strips VS16/ZWJ/ZWSP, and maps non-BMP emojis. */
int  nt_md_normalize_display_glyphs(const char *utf8, size_t len, int has_sym_font, NtStrBuf *out);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_MD_LITE_H */
