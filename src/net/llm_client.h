#ifndef NTCODE_LLM_CLIENT_H
#define NTCODE_LLM_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#include "core/config.h"
#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NtToolCall {
    char id[128];
    char name[128];
    NtStrBuf arguments;
} NtToolCall;

typedef struct NtMessage {
    char role[16]; /* "system", "user", "assistant", "tool" */
    NtStrBuf content;
    NtStrBuf reasoning_content;
    NtStrBuf image_data_url; /* Optional data:image/png;base64,... for user messages */
    char tool_call_id[128];
    NtToolCall *tool_calls;
    size_t tool_call_count;
    size_t tool_call_cap;
    int user_turn_idx;
} NtMessage;

typedef struct NtChatHistory {
    NtMessage *items;
    size_t count;
    size_t cap;
} NtChatHistory;

typedef struct NtUsage {
    int has_usage;
    uint32_t prompt_tokens;
    uint32_t completion_tokens;
    uint32_t total_tokens;
    uint32_t cached_tokens;
    uint32_t reasoning_tokens;
} NtUsage;

void nt_history_init(NtChatHistory *h);
void nt_history_free(NtChatHistory *h);
void nt_history_clear(NtChatHistory *h);
NtMessage *nt_history_push(NtChatHistory *h, const char *role, int user_turn_idx);
NtToolCall *nt_message_add_tool_call(NtMessage *m, const char *id, const char *name, const char *args);
void nt_message_init(NtMessage *m, const char *role, int user_turn_idx);
void nt_message_free(NtMessage *m);

/*
 * Build OpenAI-compatible /v1/chat/completions JSON request body.
 * Pure C (host-testable). Caller must free() returned string.
 */
char *nt_llm_build_request_json(const NtConfig *cfg,
                                const char *session_id,
                                const NtChatHistory *hist,
                                int current_user_turn,
                                const char *tools_json);

typedef void (*NtStreamTextCb)(const char *delta, size_t len, void *ctx);
typedef void (*NtStreamToolStartCb)(size_t index, const char *id, const char *name, void *ctx);

typedef struct NtStreamCallbacks {
    NtStreamTextCb on_reasoning;
    NtStreamTextCb on_content;
    NtStreamToolStartCb on_tool_start;
    int (*should_cancel)(void *ctx);
    void *ctx;
} NtStreamCallbacks;

typedef struct NtLlmStreamAcc {
    NtMessage assistant;
    NtUsage usage;
    char finish_reason[32];
    char error_msg[256];
    int has_error;
    int *tool_started;
    size_t tool_started_cap;
    NtStreamCallbacks cbs;
} NtLlmStreamAcc;

void nt_llm_stream_init(NtLlmStreamAcc *acc, int user_turn_idx, const NtStreamCallbacks *cbs);
void nt_llm_stream_free(NtLlmStreamAcc *acc);

/* Feed one SSE JSON event payload into accumulator. Returns 0=ok, -1=fatal error. */
int nt_llm_stream_feed_sse(NtLlmStreamAcc *acc, const char *data, size_t len);

/* Build chat completions URL from base_url (handles trailing slash or full path). */
int nt_llm_build_endpoint_url(const char *base_url, char *out, size_t out_len);

#ifdef _WIN32
/* Execute streaming OpenAI-compatible chat completion over HTTP/HTTPS. */
int nt_llm_chat_stream(const NtConfig *cfg,
                       const char *session_id,
                       const NtChatHistory *hist,
                       int current_user_turn,
                       const char *tools_json,
                       const NtStreamCallbacks *cbs,
                       NtMessage *assistant_out,
                       NtUsage *usage_out,
                       char *finish_reason_out, size_t finish_reason_len,
                       char *errbuf, size_t errlen);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_LLM_CLIENT_H */
