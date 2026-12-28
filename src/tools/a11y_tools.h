#ifndef NTCODE_A11Y_TOOLS_H
#define NTCODE_A11Y_TOOLS_H

#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* JSON tool handler for Tier 3 accessibility tree (MSAA on Win2K/XP, UIA on Win7+). */
char *nt_tool_a11y_tree(const char *args_json, const NtOsCaps *caps);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_A11Y_TOOLS_H */
