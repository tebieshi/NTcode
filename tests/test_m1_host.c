#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/config.h"
#include "core/policy.h"
#include "core/store.h"
#include "core/strbuf.h"
#include "net/http_sse.h"
#include "net/llm_client.h"
#include "yyjson.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
        return 1; \
    } \
} while (0)

static int test_sha256(void) {
    char hex[65];
    nt_sha256_hex("abc", 3, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
          "SHA-256('abc') mismatch");
    nt_sha256_hex("", 0, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
          "SHA-256('') mismatch");
    printf("[PASS] sha256\n");
    return 0;
}

static int test_request_json(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    strcpy(cfg.model, "deepseek/deepseek-chat-v3");
    strcpy(cfg.reasoning_effort, "high");
    strcpy(cfg.prompt_cache_key, "auto");
    cfg.reasoning_history = NT_REASON_INTERLEAVED;
    cfg.parallel_tool_calls = 1;
    cfg.include_usage = 1;
    cfg.extra_body_json = nt_strdup("{\"chat_template_kwargs\":{\"thinking\":true}}");

    NtChatHistory hist;
    nt_history_init(&hist);
    NtMessage *m1 = nt_history_push(&hist, "user", 1);
    nt_sb_append_str(&m1->content, "old turn");
    NtMessage *a1 = nt_history_push(&hist, "assistant", 1);
    nt_sb_append_str(&a1->reasoning_content, "old thinking should be dropped");
    nt_sb_append_str(&a1->content, "old answer");

    NtMessage *m2 = nt_history_push(&hist, "user", 2);
    nt_sb_append_str(&m2->content, "inspect files");
    NtMessage *a2 = nt_history_push(&hist, "assistant", 2);
    nt_sb_append_str(&a2->reasoning_content, "interleaved thought kept");
    nt_message_add_tool_call(a2, "call_1", "fs_read", "{\"path\":\"a.txt\"}");
    nt_message_add_tool_call(a2, "call_2", "fs_glob", "{\"pattern\":\"*.c\"}");

    NtMessage *t1 = nt_history_push(&hist, "tool", 2);
    strcpy(t1->tool_call_id, "call_1");
    nt_sb_append_str(&t1->content, "{\"ok\":true}");
    NtMessage *t2 = nt_history_push(&hist, "tool", 2);
    strcpy(t2->tool_call_id, "call_2");
    nt_sb_append_str(&t2->content, "{\"ok\":true}");

    const char *tools = "[{\"type\":\"function\",\"function\":{\"name\":\"fs_read\",\"parameters\":{\"type\":\"object\"}}}]";
    char *req = nt_llm_build_request_json(&cfg, "sess42", &hist, 2, tools);
    CHECK(req != NULL, "request json NULL");

    yyjson_doc *doc = yyjson_read(req, strlen(req), 0);
    CHECK(doc != NULL, "request json invalid");
    yyjson_val *root = yyjson_doc_get_root(doc);
    CHECK(yyjson_get_bool(yyjson_obj_get(root, "stream")) == true, "stream must be true");
    CHECK(yyjson_get_bool(yyjson_obj_get(root, "parallel_tool_calls")) == true, "parallel_tool_calls must be true");
    CHECK(strcmp(yyjson_get_str(yyjson_obj_get(root, "reasoning_effort")), "high") == 0, "reasoning_effort mismatch");
    CHECK(strcmp(yyjson_get_str(yyjson_obj_get(root, "prompt_cache_key")), "ntcode-sess42") == 0, "prompt_cache_key mismatch");
    CHECK(yyjson_get_bool(yyjson_obj_get(yyjson_obj_get(root, "stream_options"), "include_usage")) == true, "include_usage missing");
    CHECK(yyjson_obj_get(root, "chat_template_kwargs") != NULL, "extra_body merge missing");

    yyjson_val *msgs = yyjson_obj_get(root, "messages");
    yyjson_val *ja1 = yyjson_arr_get(msgs, 1);
    yyjson_val *ja2 = yyjson_arr_get(msgs, 3);
    CHECK(yyjson_obj_get(ja1, "reasoning_content") == NULL, "turn 1 reasoning_content should be trimmed in interleaved mode");
    CHECK(strcmp(yyjson_get_str(yyjson_obj_get(ja2, "reasoning_content")), "interleaved thought kept") == 0,
          "turn 2 reasoning_content should be preserved in interleaved mode");
    CHECK(yyjson_arr_size(yyjson_obj_get(ja2, "tool_calls")) == 2, "expected 2 tool_calls");

    yyjson_doc_free(doc);
    free(req);
    nt_history_free(&hist);
    nt_config_free(&cfg);

    /* Endpoint URL builder check */
    char url[128];
    nt_llm_build_endpoint_url("https://openrouter.ai/api/v1/", url, sizeof(url));
    CHECK(strcmp(url, "https://openrouter.ai/api/v1/chat/completions") == 0, "endpoint trailing slash");
    nt_llm_build_endpoint_url("http://192.168.64.1:11434/v1/chat/completions", url, sizeof(url));
    CHECK(strcmp(url, "http://192.168.64.1:11434/v1/chat/completions") == 0, "endpoint full path");

    printf("[PASS] llm_request_json\n");
    return 0;
}

static int sse_to_llm(const char *data, size_t len, void *ctx) {
    return nt_llm_stream_feed_sse((NtLlmStreamAcc *)ctx, data, len);
}

static int test_chunked_sse_parallel_tools(void) {
    /* Chunked HTTP/1.1 SSE response with reasoning_content, reasoning fallback, content,
     * 2 interleaved parallel tool calls across fragmented chunks, and usage. */
    const char *e1 = "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"Plan: \"}}]}\n\n";
    const char *e2 = ": keep-alive\n\ndata: {\"choices\":[{\"delta\":{\"reasoning\":\"read both.\"}}]}\n\n";
    const char *e3 = "data: {\"choices\":[{\"delta\":{\"content\":\"Checking now.\"}}]}\n\n";
    const char *e4 = "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"c0\",\"function\":{\"name\":\"fs_read\",\"arguments\":\"{\\\"path\\\":\"}},{\"index\":1,\"id\":\"c1\",\"function\":{\"name\":\"fs_grep\",\"arguments\":\"{\\\"pattern\\\":\\\"NT\\\"\"}}]}}]}\n\n";
    const char *e5 = "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"\\\"a.c\\\"}\"}},{\"index\":1,\"function\":{\"arguments\":\"}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\n";
    const char *e6 = "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":100,\"completion_tokens\":25,\"total_tokens\":125,\"prompt_tokens_details\":{\"cached_tokens\":80},\"completion_tokens_details\":{\"reasoning_tokens\":10}}}\n\n";
    const char *e7 = "data: [DONE]\n\n";

    NtStrBuf wire;
    nt_sb_init(&wire);
    nt_sb_append_str(&wire, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
    const char *chunks[] = { e1, e2, e3, e4, e5, e6, e7 };
    for (size_t i = 0; i < 7; ++i) {
        size_t l = strlen(chunks[i]);
        nt_sb_appendf(&wire, "%lx\r\n", (unsigned long)l);
        nt_sb_append(&wire, chunks[i], l);
        nt_sb_append_str(&wire, "\r\n");
    }
    nt_sb_append_str(&wire, "0\r\n\r\n");

    NtLlmStreamAcc acc;
    nt_llm_stream_init(&acc, 3, NULL);
    NtHttpParser hp;
    nt_http_parser_init(&hp, 1, sse_to_llm, &acc);

    /* Feed in awkward 7-byte slices to stress chunk/SSE boundary handling. */
    size_t pos = 0;
    while (pos < wire.len) {
        size_t step = (wire.len - pos < 7) ? (wire.len - pos) : 7;
        int rc = nt_http_parser_feed(&hp, wire.data + pos, step);
        pos += step;
        CHECK(rc >= 0, "http parser returned error");
        if (rc == 1) break;
    }
    CHECK(nt_http_parser_finish(&hp) == 0, "http parser finish failed");
    CHECK(hp.status_code == 200, "expected HTTP 200");
    CHECK(hp.sse_done == 1, "expected sse_done");
    CHECK(strcmp(acc.assistant.reasoning_content.data, "Plan: read both.") == 0, "reasoning_content mismatch");
    CHECK(strcmp(acc.assistant.content.data, "Checking now.") == 0, "content mismatch");
    CHECK(acc.assistant.tool_call_count == 2, "expected 2 tool calls");
    CHECK(strcmp(acc.assistant.tool_calls[0].id, "c0") == 0, "tc0 id");
    CHECK(strcmp(acc.assistant.tool_calls[0].name, "fs_read") == 0, "tc0 name");
    CHECK(strcmp(acc.assistant.tool_calls[0].arguments.data, "{\"path\":\"a.c\"}") == 0, "tc0 args");
    CHECK(strcmp(acc.assistant.tool_calls[1].id, "c1") == 0, "tc1 id");
    CHECK(strcmp(acc.assistant.tool_calls[1].name, "fs_grep") == 0, "tc1 name");
    CHECK(strcmp(acc.assistant.tool_calls[1].arguments.data, "{\"pattern\":\"NT\"}") == 0, "tc1 args");
    CHECK(strcmp(acc.finish_reason, "tool_calls") == 0, "finish_reason");
    CHECK(acc.usage.has_usage && acc.usage.cached_tokens == 80 && acc.usage.reasoning_tokens == 10, "usage details");

    nt_http_parser_free(&hp);
    nt_llm_stream_free(&acc);
    nt_sb_free(&wire);
    printf("[PASS] chunked_sse_parallel_tools\n");
    return 0;
}

typedef struct FakeRestoreRec {
    int count;
    char paths[4][64];
    int existed[4];
    char contents[4][64];
} FakeRestoreRec;

static int fake_restore(const char *path, int before_existed, const void *data, size_t len, void *ctx) {
    FakeRestoreRec *fr = (FakeRestoreRec *)ctx;
    int i = fr->count++;
    snprintf(fr->paths[i], sizeof(fr->paths[i]), "%s", path);
    fr->existed[i] = before_existed;
    if (before_existed && data && len < 64) {
        memcpy(fr->contents[i], data, len);
        fr->contents[i][len] = '\0';
    } else {
        fr->contents[i][0] = '\0';
    }
    return 0;
}

static int test_store_undo(void) {
    char err[128] = {0};
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);
    CHECK(nt_store_create_session(st, "s1", "qwen", "C:\\proj", err, sizeof(err)) == 0, "create session");

    int backed = 0;
    CHECK(nt_store_record_file_mutation(st, "s1", 1, 0, "fs_edit", "C:\\proj\\a.txt",
                                        1, "hello", 5, "world", 5, &backed) == 0 && backed, "mut 1");
    CHECK(nt_store_record_file_mutation(st, "s1", 2, 0, "fs_edit", "C:\\proj\\b.txt",
                                        1, "v1", 2, "v2", 2, &backed) == 0 && backed, "mut 2a");
    CHECK(nt_store_record_file_mutation(st, "s1", 2, 1, "fs_write", "C:\\proj\\new.txt",
                                        0, NULL, 0, "created", 7, &backed) == 0 && backed, "mut 2b");
    CHECK(nt_store_undo_turn_count(st, "s1") == 2, "expected 2 undoable turns");

    FakeRestoreRec fr;
    memset(&fr, 0, sizeof(fr));
    NtStrBuf sum;
    nt_sb_init(&sum);
    int restored = 0;
    CHECK(nt_store_undo_last_turn(st, "s1", fake_restore, &fr, &sum, &restored) == 0, "undo turn 2");
    CHECK(restored == 2 && fr.count == 2, "expected 2 restored in turn 2");
    CHECK(strcmp(fr.paths[0], "C:\\proj\\new.txt") == 0 && fr.existed[0] == 0, "reverse seq 1 delete");
    CHECK(strcmp(fr.paths[1], "C:\\proj\\b.txt") == 0 && fr.existed[1] == 1 && strcmp(fr.contents[1], "v1") == 0,
          "reverse seq 0 restore");
    CHECK(nt_store_undo_turn_count(st, "s1") == 1, "expected 1 turn left");

    nt_sb_free(&sum);
    nt_store_close(st);
    printf("[PASS] store_undo\n");
    return 0;
}

static int test_policy(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    char reason[128];

    /* Read-only always allowed even in audit mode. */
    cfg.approval_mode = NT_APPROVAL_AUDIT;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_read", "{\"path\":\"a.c\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "fs_read in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_write", "{\"path\":\"a.c\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "fs_write denied in audit");

    /* Confirm mode rules. */
    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    cfg.trust_cwd = 1;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_edit", "{\"path\":\"C:\\\\proj\\\\src\\\\a.c\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "trust_cwd edit inside cwd");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_edit", "{\"path\":\"C:\\\\WINNT\\\\System32\\\\drivers\\\\etc\\\\hosts\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "WINNT path must ask");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"dir /b\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "safe dir allowed");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"dir & del foo\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "chained command must ask");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"del /s /q C:\\\\temp\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "destructive command must ask");

    /* Cowboy mode allows all. */
    cfg.approval_mode = NT_APPROVAL_COWBOY;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"del /s /q C:\\\\temp\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "cowboy allows all");

    nt_config_free(&cfg);
    printf("[PASS] policy\n");
    return 0;
}

int main(void) {
    int fails = 0;
    fails += test_sha256();
    fails += test_request_json();
    fails += test_chunked_sse_parallel_tools();
    fails += test_store_undo();
    fails += test_policy();
    if (fails == 0) {
        printf("All 5 M1 host tests PASSED.\n");
        return 0;
    }
    fprintf(stderr, "%d test(s) FAILED.\n", fails);
    return 1;
}
