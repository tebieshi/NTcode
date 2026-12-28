#ifndef NTCODE_TOOLS_DISPATCH_H
#define NTCODE_TOOLS_DISPATCH_H

#include "core/store.h"
#include "core/strbuf.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtToolExecCtx {
    NtStore *store;
    const char *session_id;
    int turn_id;
    int mutation_seq;
    const NtOsCaps *caps;
    NtStrBuf attached_image_url;
    char attached_image_label[256];
} NtToolExecCtx;

/* OpenAI function-calling tools JSON array covering all 6 M1 built-in tools. */
const char *nt_tools_schema_json(void);

/* Execute a tool call by name and return heap-allocated JSON result string. */
char *nt_tools_execute(NtToolExecCtx *ctx, const char *name, const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_TOOLS_DISPATCH_H */
