#ifndef NTCODE_JUDGE_H
#define NTCODE_JUDGE_H

#include <stddef.h>

#include "core/config.h"
#include "core/policy.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Stage-2 LLM Approval Judge: evaluates gray-area confirm-mode tool calls
 * (after Stage-1 and nt_policy_is_hard_danger() have already passed).
 * Always fails safe to NT_DECISION_ASK on any error or malformed output.
 */

/* Pure-C helpers (host-testable): */
void nt_judge_resolve_model(const NtConfig *cfg,
                            char *provider_out, size_t plen,
                            char *model_out, size_t mlen);

int nt_judge_parse_response(const char *raw,
                            NtPolicyDecision *decision_out,
                            char *reason_out, size_t reason_len);

#ifdef _WIN32
int nt_judge_evaluate(const NtConfig *cfg,
                      const NtOsCaps *caps,
                      const char *cwd,
                      const char *user_prompt,
                      const char *tool_name,
                      const char *args_json,
                      const char *stage1_reason,
                      int (*should_cancel)(void *),
                      void *cancel_ctx,
                      NtPolicyDecision *decision_out,
                      char *reason_out,
                      size_t reason_len);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_JUDGE_H */
