#ifndef NTCODE_DIFF_H
#define NTCODE_DIFF_H

#include <stddef.h>

#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Generate a unified line diff between old_data (backup) and new_data (current disk file).
 * Handles binary detection (NUL bytes), new files, deleted files, CRLF-tolerant comparison,
 * and bounded LCS DP (falling back cleanly on huge rewrites).
 * Returns 0 on success, -1 on OOM.
 */
int nt_diff_unified(const char *label,
                    const char *old_data, size_t old_len, int old_existed,
                    const char *new_data, size_t new_len, int new_existed,
                    int context_lines,
                    NtStrBuf *out);

/*
 * Format a recorded Registry mutation's before-snapshot JSON for display in the
 * Undo / Mutations Inspector dialog.
 * Returns 0 on success, -1 on OOM.
 */
int nt_diff_format_reg_snapshot(const char *target_key,
                                int before_existed,
                                const char *before_json,
                                NtStrBuf *out);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_DIFF_H */
