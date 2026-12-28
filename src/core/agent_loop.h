#ifndef NTCODE_AGENT_LOOP_H
#define NTCODE_AGENT_LOOP_H

#include "core/config.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Run interactive REPL or one-shot prompt (-p). Returns process exit code. */
int nt_agent_run(NtConfig *cfg, const NtOsCaps *caps, const char *one_shot_prompt);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_AGENT_LOOP_H */
