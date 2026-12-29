#ifndef NTCODE_POLICY_H
#define NTCODE_POLICY_H

#include <stddef.h>

#include "core/config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum NtPolicyDecision {
    NT_DECISION_ALLOW = 0,
    NT_DECISION_ASK = 1,
    NT_DECISION_DENY = 2
} NtPolicyDecision;

/*
 * Stage-1 deterministic tool-call approval policy (0 ms, 0 tokens).
 * Pure C (host-testable).
 */
NtPolicyDecision nt_policy_check(const NtConfig *cfg,
                                 const char *cwd,
                                 const char *tool_name,
                                 const char *args_json,
                                 char *reason_out,
                                 size_t reason_len);

/* Returns 1 if the call crosses a hard danger boundary that Stage-2 LLM Judge must never auto-approve. */
int nt_policy_is_hard_danger(const char *cwd, const char *tool_name, const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_POLICY_H */
