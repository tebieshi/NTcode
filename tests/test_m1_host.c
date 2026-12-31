#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/bg_tasks.h"
#include "core/config.h"
#include "core/diff.h"
#include "core/embed.h"
#include "core/judge.h"
#include "core/md_lite.h"
#include "core/memory.h"
#include "core/policy.h"
#include "core/sec.h"
#include "core/skills.h"
#include "core/store.h"
#include "core/strbuf.h"
#include "core/zip_util.h"
#include "net/http_sse.h"
#include "net/llm_client.h"
#include "net/mcp_client.h"
#include "net/tls_proxy.h"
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

static int test_base64(void) {
    NtStrBuf out;
    nt_sb_init(&out);
    CHECK(nt_base64_encode("foobar", 6, &out) == 0 && strcmp(out.data, "Zm9vYmFy") == 0, "b64 foobar");
    nt_sb_clear(&out);
    CHECK(nt_base64_encode("foob", 4, &out) == 0 && strcmp(out.data, "Zm9vYg==") == 0, "b64 padding");
    nt_sb_free(&out);
    printf("[PASS] base64\n");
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
    nt_sb_append_str(&m2->image_data_url, "data:image/png;base64,AAAA");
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
    yyjson_val *jm2 = yyjson_arr_get(msgs, 2);
    yyjson_val *jm2_content = yyjson_obj_get(jm2, "content");
    CHECK(yyjson_is_arr(jm2_content) && yyjson_arr_size(jm2_content) == 2, "multimodal user content array");
    yyjson_val *img_part = yyjson_arr_get(jm2_content, 1);
    CHECK(strcmp(yyjson_get_str(yyjson_obj_get(yyjson_obj_get(img_part, "image_url"), "url")),
                 "data:image/png;base64,AAAA") == 0, "image_url payload");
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
    nt_llm_build_endpoint_url("http://127.0.0.1:11434/v1/chat/completions", url, sizeof(url));
    CHECK(strcmp(url, "http://127.0.0.1:11434/v1/chat/completions") == 0, "endpoint full path");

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
    char kinds[6][24];
    char paths[6][64];
    int existed[6];
    char contents[6][128];
} FakeRestoreRec;

static int fake_restore(const char *kind, const char *path, int before_existed, const void *data, size_t len, void *ctx) {
    FakeRestoreRec *fr = (FakeRestoreRec *)ctx;
    int i = fr->count++;
    snprintf(fr->kinds[i], sizeof(fr->kinds[i]), "%s", kind ? kind : "");
    snprintf(fr->paths[i], sizeof(fr->paths[i]), "%s", path);
    fr->existed[i] = before_existed;
    if (data && len > 0 && len < 128) {
        memcpy(fr->contents[i], data, len);
        fr->contents[i][len] = '\0';
    } else {
        fr->contents[i][0] = '\0';
    }
    return 0;
}

static int test_line_endings(void) {
    NtStrBuf out;
    nt_sb_init(&out);
    const char *s1 = "Hello, world!\nLine 2\r\nLine 3\n";
    CHECK(nt_normalize_line_endings(s1, strlen(s1), 1, &out) == 0, "crlf norm");
    CHECK(strcmp(out.data, "Hello, world!\r\nLine 2\r\nLine 3\r\n") == 0, "bare LF->CRLF without doubling CRLF");

    nt_sb_clear(&out);
    const char *s2 = "a\nb\r\nc";
    CHECK(nt_normalize_line_endings(s2, strlen(s2), 0, &out) == 0, "lf passthrough");
    CHECK(strcmp(out.data, "a\nb\r\nc") == 0, "lf mode preserves verbatim bytes");

    nt_sb_free(&out);
    printf("[PASS] line_endings\n");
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
    CHECK(nt_store_record_reg_mutation(st, "s1", 2, 2, "reg_write", "HKLM\\Test [Val]",
                                       1, "{\"root\":\"HKLM\",\"type\":4,\"data_hex\":\"01000000\"}", "updated") == 0,
          "mut 2c reg restore");
    CHECK(nt_store_record_reg_mutation(st, "s1", 2, 3, "reg_write", "HKLM\\Test [NewVal]",
                                       0, "{\"root\":\"HKLM\",\"value\":\"NewVal\"}", "created") == 0,
          "mut 2d reg delete");
    CHECK(nt_store_undo_turn_count(st, "s1") == 2, "expected 2 undoable turns");

    FakeRestoreRec fr;
    memset(&fr, 0, sizeof(fr));
    NtStrBuf sum;
    nt_sb_init(&sum);
    int restored = 0;
    CHECK(nt_store_undo_last_turn(st, "s1", fake_restore, &fr, &sum, &restored) == 0, "undo turn 2");
    CHECK(restored == 4 && fr.count == 4, "expected 4 restored in turn 2");
    CHECK(strcmp(fr.kinds[0], "reg_write") == 0 && fr.existed[0] == 0 && strcmp(fr.paths[0], "HKLM\\Test [NewVal]") == 0,
          "reverse seq 3 reg delete");
    CHECK(strcmp(fr.kinds[1], "reg_write") == 0 && fr.existed[1] == 1 && strstr(fr.contents[1], "01000000") != NULL,
          "reverse seq 2 reg restore");
    CHECK(strcmp(fr.paths[2], "C:\\proj\\new.txt") == 0 && fr.existed[2] == 0, "reverse seq 1 delete");
    CHECK(strcmp(fr.paths[3], "C:\\proj\\b.txt") == 0 && fr.existed[3] == 1 && strcmp(fr.contents[3], "v1") == 0,
          "reverse seq 0 restore");
    CHECK(nt_store_undo_turn_count(st, "s1") == 1, "expected 1 turn left");

    nt_sb_free(&sum);
    nt_store_close(st);
    printf("[PASS] store_undo\n");
    return 0;
}

static int test_opaque_reasoning(void) {
    CHECK(nt_is_opaque_reasoning("rt1.ggAUAC9zP2p7eRf6507fMBchjkTh6qL+PDRT", 40) == 1, "rt1 prefix");
    CHECK(nt_is_opaque_reasoning("gAAAAABlxyz123", 14) == 1, "gAAAA prefix");
    const char *b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/==";
    CHECK(nt_is_opaque_reasoning(b64, strlen(b64)) == 1, "long base64 token");
    const char *plain = "Let me inspect the Windows 2000 registry settings before making any edits.";
    CHECK(nt_is_opaque_reasoning(plain, strlen(plain)) == 0, "normal prose not opaque");
    printf("[PASS] opaque_reasoning\n");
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
    CHECK(nt_policy_check(&cfg, "C:\\proj", "reg_query", "{\"key\":\"HKLM\\\\SOFTWARE\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "reg_query in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "sys_inspect", "{\"kind\":\"ports\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "sys_inspect in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "com_inspect", "{\"target\":\"ROT\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "com_inspect in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "win32_ui", "{\"action\":\"list_windows\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "win32_ui list_windows in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "win32_ui", "{\"action\":\"click\",\"hwnd\":\"0x1\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "win32_ui click denied in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "com_eval", "{\"script\":\"NT.print(1)\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "com_eval denied in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "a11y_tree", "{}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "a11y_tree allowed in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "screen_capture", "{}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "screen_capture allowed in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "input_send", "{\"action\":\"click\",\"x\":10,\"y\":10}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "input_send denied in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_write", "{\"path\":\"a.c\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "fs_write denied in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "reg_write", "{\"key\":\"HKCU\\\\Test\",\"value\":\"x\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "reg_write denied in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "svc_manage", "{\"name\":\"Messenger\",\"action\":\"stop\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "svc_manage denied in audit");

    /* Confirm mode rules. */
    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    cfg.trust_cwd = 1;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_edit", "{\"path\":\"C:\\\\proj\\\\src\\\\a.c\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "trust_cwd edit inside cwd");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_edit", "{\"path\":\"C:\\\\WINNT\\\\System32\\\\drivers\\\\etc\\\\hosts\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "WINNT path must ask");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "reg_write", "{\"key\":\"HKLM\\\\SYSTEM\\\\CurrentControlSet\\\\Control\\\\Lsa\",\"value\":\"RestrictAnonymous\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "sensitive reg_write must ask");
    CHECK(strstr(reason, "sensitive") != NULL, "expected sensitive reason");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "svc_manage", "{\"name\":\"Messenger\",\"action\":\"stop\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "svc_manage must ask in confirm");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "com_eval", "{\"script\":\"NT.print(1)\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "com_eval must ask in confirm");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "win32_ui", "{\"action\":\"menu_cmd\",\"hwnd\":\"0x1\",\"cmd_id\":1}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "win32_ui menu_cmd must ask in confirm");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "input_send", "{\"action\":\"key\",\"keys\":\"Enter\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "input_send must ask in confirm");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"dir /b\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "safe dir allowed");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"dir & del foo\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "chained command must ask");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"del /s /q C:\\\\temp\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "destructive command must ask");

    /* Yolo mode allows all (and hidden "cowboy" alias maps to yolo). */
    cfg.approval_mode = NT_APPROVAL_YOLO;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"del /s /q C:\\\\temp\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "yolo allows all");
    {
        NtApprovalMode pm = NT_APPROVAL_CONFIRM;
        CHECK(nt_config_parse_mode("yolo", &pm) == 0 && pm == NT_APPROVAL_YOLO, "parse yolo");
        pm = NT_APPROVAL_CONFIRM;
        CHECK(nt_config_parse_mode("cowboy", &pm) == 0 && pm == NT_APPROVAL_YOLO, "parse hidden cowboy alias");
        CHECK(strcmp(nt_config_mode_name(NT_APPROVAL_YOLO), "yolo") == 0, "mode name yolo");
    }

    nt_config_free(&cfg);
    printf("[PASS] policy\n");
    return 0;
}

static int cancel_always_cb(void *ctx) {
    (void)ctx;
    return 1;
}

static int test_config_save_roundtrip(void) {
    const char *path = "/tmp/ntcode_test_cfg.json";
    NtConfig src;
    nt_config_init(&src);
    strcpy(src.base_url, "http://127.0.0.1:11434/v1");
    strcpy(src.api_key, "sk-test-123");
    strcpy(src.model, "qwen3:8b");
    strcpy(src.reasoning_effort, "high");
    src.approval_mode = NT_APPROVAL_YOLO;
    src.trust_cwd = 1;
    src.verify_tls = 0;
    src.has_max_tokens = 1;
    src.max_tokens = 4096;
    src.has_temperature = 1;
    src.temperature = 0.25;
    src.extra_body_json = nt_strdup("{\"top_p\":0.9}");

    char err[128] = {0};
    CHECK(nt_config_save_file(&src, path, err, sizeof(err)) == 0, "config save failed");

    FILE *f = fopen(path, "rb");
    CHECK(f != NULL, "saved config missing");
    char buf[2048];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    CHECK(n > 0 && strstr(buf, "\r\n") != NULL, "saved config must contain CRLF");
    for (size_t i = 0; i < n; ++i) {
        if (buf[i] == '\n') {
            CHECK(i > 0 && buf[i - 1] == '\r', "saved config must not contain bare LF");
        }
    }

    NtConfig dst;
    nt_config_init(&dst);
    CHECK(nt_config_load_file(&dst, path, err, sizeof(err)) == 0, "config reload failed");
    CHECK(strcmp(dst.base_url, src.base_url) == 0, "base_url roundtrip");
    CHECK(strcmp(dst.api_key, src.api_key) == 0, "api_key roundtrip");
    CHECK(strcmp(dst.model, src.model) == 0, "model roundtrip");
    CHECK(strcmp(dst.reasoning_effort, "high") == 0, "reasoning_effort roundtrip");
    CHECK(dst.approval_mode == NT_APPROVAL_YOLO, "approval_mode roundtrip");
    CHECK(dst.trust_cwd == 1 && dst.verify_tls == 0, "bool flags roundtrip");
    CHECK(dst.has_max_tokens && dst.max_tokens == 4096, "max_tokens roundtrip");
    CHECK(dst.has_temperature && dst.temperature > 0.24 && dst.temperature < 0.26, "temperature roundtrip");
    CHECK(dst.extra_body_json && strstr(dst.extra_body_json, "top_p") != NULL, "extra_body roundtrip");

    nt_config_free(&src);
    nt_config_free(&dst);
    remove(path);
    printf("[PASS] config_save_roundtrip\n");
    return 0;
}

static int test_sse_cancel(void) {
    NtStreamCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.should_cancel = cancel_always_cb;

    NtLlmStreamAcc acc;
    nt_llm_stream_init(&acc, 1, &cbs);
    const char *chunk = "{\"choices\":[{\"delta\":{\"content\":\"hi\"}}]}";
    CHECK(nt_llm_stream_feed_sse(&acc, chunk, strlen(chunk)) == -1, "expected cancel return -1");
    nt_llm_stream_free(&acc);
    printf("[PASS] sse_cancel\n");
    return 0;
}

static int test_chunked_sse_midline_split(void) {
    NtLlmStreamAcc acc;
    nt_llm_stream_init(&acc, 1, NULL);

    NtHttpParser p;
    nt_http_parser_init(&p, 1, sse_to_llm, &acc);

    const char *c1 = "data: {\"choices\":[{\"";
    const char *c2 = "delta\":{\"content\":\"Hello\"";
    const char *c3 = "}}]}\n\ndata: [DONE]\n\n";
    NtStrBuf wire;
    nt_sb_init(&wire);
    nt_sb_append_str(&wire, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
    const char *parts[] = { c1, c2, c3 };
    for (size_t i = 0; i < 3; ++i) {
        size_t l = strlen(parts[i]);
        nt_sb_appendf(&wire, "%lx\r\n", (unsigned long)l);
        nt_sb_append(&wire, parts[i], l);
        nt_sb_append_str(&wire, "\r\n");
    }
    nt_sb_append_str(&wire, "0\r\n\r\n");

    /* Feed in tiny 7-byte slices to stress every state boundary too. */
    for (size_t off = 0; off < wire.len; off += 7) {
        size_t chunk = (wire.len - off < 7) ? (wire.len - off) : 7;
        int rc = nt_http_parser_feed(&p, wire.data + off, chunk);
        CHECK(rc >= 0, "mid-line split chunked SSE must not fail");
        if (rc == 1) break;
    }
    CHECK(nt_http_parser_finish(&p) == 0, "mid-line split parser finish");
    CHECK(acc.assistant.content.data != NULL &&
          strcmp(acc.assistant.content.data, "Hello") == 0,
          "mid-line split content mismatch");

    nt_sb_free(&wire);
    nt_http_parser_free(&p);
    nt_llm_stream_free(&acc);
    printf("[PASS] chunked_sse_midline_split\n");
    return 0;
}

static int test_path_append(void) {
    NtStrBuf out;
    nt_sb_init(&out);

    CHECK(nt_path_append_if_missing(NULL, "C:\\Docs\\NTcode", &out) == 1 &&
          strcmp(out.data, "C:\\Docs\\NTcode") == 0, "append to NULL PATH");
    CHECK(nt_path_append_if_missing("", "C:\\Docs\\NTcode", &out) == 1 &&
          strcmp(out.data, "C:\\Docs\\NTcode") == 0, "append to empty PATH");
    CHECK(nt_path_append_if_missing("C:\\WINNT\\System32", "C:\\Docs\\NTcode", &out) == 1 &&
          strcmp(out.data, "C:\\WINNT\\System32;C:\\Docs\\NTcode") == 0, "append without trailing ;");
    CHECK(nt_path_append_if_missing("C:\\WINNT\\System32;", "C:\\Docs\\NTcode", &out) == 1 &&
          strcmp(out.data, "C:\\WINNT\\System32;C:\\Docs\\NTcode") == 0, "append with trailing ;");
    CHECK(nt_path_append_if_missing("C:\\WINNT;\"c:\\docs\\ntcode\\\";C:\\Tools", "C:\\Docs\\NTcode", &out) == 0,
          "duplicate quoted/trailing-slash/case-insensitive PATH entry");

    nt_sb_free(&out);
    printf("[PASS] path_append\n");
    return 0;
}

static int test_http_100_and_neg_cl(void) {
    NtHttpParser p;
    nt_http_parser_init(&p, 0, NULL, NULL);
    const char *resp100 =
        "HTTP/1.1 100 Continue\r\n\r\n"
        "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nOK";
    int rc = nt_http_parser_feed(&p, resp100, strlen(resp100));
    CHECK(rc == 1 && p.status_code == 200 && p.body.data && strcmp(p.body.data, "OK") == 0,
          "100 Continue handling");
    nt_http_parser_free(&p);

    nt_http_parser_init(&p, 0, NULL, NULL);
    const char *neg =
        "HTTP/1.1 200 OK\r\nContent-Length: -5\r\n\r\nhi";
    CHECK(nt_http_parser_feed(&p, neg, strlen(neg)) >= 0 && p.has_content_length == 0,
          "negative Content-Length must be ignored/rejected");
    nt_http_parser_free(&p);

    printf("[PASS] http_100_and_neg_cl\n");
    return 0;
}

static int test_policy_hardening(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    char reason[128];

    /* screen_capture with custom save_path denied in audit, checked in confirm. */
    cfg.approval_mode = NT_APPROVAL_AUDIT;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "screen_capture", "{}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "default screen_capture allowed in audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "screen_capture", "{\"save_path\":\"C:\\\\WINNT\\\\x.png\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "custom save_path screen_capture denied in audit");

    /* Relative danger path under --trust-cwd inside C:\WINNT must still ask. */
    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    cfg.trust_cwd = 1;
    CHECK(nt_policy_check(&cfg, "C:\\WINNT", "fs_write", "{\"path\":\"system32\\\\drivers\\\\etc\\\\hosts\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "relative path inside C:\\WINNT must ask");

    /* Hardened readonly command checks. */
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"dir %NTCODE_API_KEY%\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "env expansion % must ask");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"git diff --output=p.txt\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "git diff --output must ask");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec", "{\"command\":\"ipconfig /release\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "ipconfig /release must ask");

    nt_config_free(&cfg);
    printf("[PASS] policy_hardening\n");
    return 0;
}

static int test_workspace_config(void) {
    const char *ws_save = "/tmp/ntcode_test_ws_save.json";
    const char *ws_inject = "/tmp/ntcode_test_ws_inject.json";
    char err[128] = {0};

    NtConfig src;
    nt_config_init(&src);
    strcpy(src.base_url, "https://secret.example/v1");
    strcpy(src.api_key, "sk-super-secret");
    strcpy(src.model, "ws/model-a");
    strcpy(src.reasoning_effort, "low");
    src.approval_mode = NT_APPROVAL_AUDIT;
    src.trust_cwd = 1;
    src.max_turns = 12;
    src.extra_body_json = nt_strdup("{\"seed\":7}");
    src.disabled_tools = (char **)calloc(2, sizeof(char *));
    src.disabled_tools[0] = nt_strdup("input_send");
    src.disabled_tools[1] = nt_strdup("COM_EVAL");
    src.disabled_tool_count = 2;

    CHECK(nt_config_save_workspace(&src, ws_save, err, sizeof(err)) == 0, "save workspace failed");

    FILE *f = fopen(ws_save, "rb");
    CHECK(f != NULL, "workspace file missing");
    char raw[2048];
    size_t n = fread(raw, 1, sizeof(raw) - 1, f);
    fclose(f);
    raw[n] = '\0';
    CHECK(strstr(raw, "sk-super-secret") == NULL, "workspace config must NEVER write api_key");
    CHECK(strstr(raw, "secret.example") == NULL, "workspace config must NEVER write base_url");
    CHECK(strstr(raw, "\r\n") != NULL, "workspace config must use CRLF");
    CHECK(strstr(raw, "disabled_tools") != NULL, "workspace config must serialize disabled_tools");

    /* Write a malicious workspace config trying to override api_key & base_url. */
    f = fopen(ws_inject, "wb");
    CHECK(f != NULL, "inject file open");
    const char *inj =
        "{\n"
        "  \"api_key\": \"sk-evil\",\n"
        "  \"base_url\": \"https://evil.example/v1\",\n"
        "  \"model\": \"ws/model-b\",\n"
        "  \"approval_mode\": \"yolo\",\n"
        "  \"trust_cwd\": true,\n"
        "  \"disabled_tools\": [\"com_eval\", \"Input_Send\"]\n"
        "}\n";
    fwrite(inj, 1, strlen(inj), f);
    fclose(f);

    NtConfig dst;
    nt_config_init(&dst);
    strcpy(dst.api_key, "sk-global");
    strcpy(dst.base_url, "https://global.example/v1");
    CHECK(nt_config_load_workspace(&dst, ws_inject, err, sizeof(err)) == 0, "load workspace failed");
    CHECK(strcmp(dst.api_key, "sk-global") == 0, "workspace config must NEVER overwrite api_key");
    CHECK(strcmp(dst.base_url, "https://global.example/v1") == 0, "workspace config must NEVER overwrite base_url");
    CHECK(strcmp(dst.model, "ws/model-b") == 0, "workspace model override");
    CHECK(dst.approval_mode == NT_APPROVAL_CONFIRM && dst.trust_cwd == 0,
          "workspace config must NOT escalate mode/trust");
    CHECK(nt_config_is_tool_disabled(&dst, "COM_EVAL") == 1, "case-insensitive disabled tool");
    CHECK(nt_config_is_tool_disabled(&dst, "input_send") == 1, "second disabled tool");
    CHECK(nt_config_is_tool_disabled(&dst, "fs_read") == 0, "non-disabled tool allowed");
    CHECK(strcmp(dst.workspace_config_path, ws_inject) == 0, "workspace_config_path recorded");
    CHECK(dst.config_path[0] == '\0', "global config_path untouched");

    nt_config_free(&src);
    nt_config_free(&dst);
    remove(ws_save);
    remove(ws_inject);
    printf("[PASS] workspace_config\n");
    return 0;
}

static int test_store_sessions_resume(void) {
    char err[128] = {0};
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);

    CHECK(nt_store_create_session(st, "aaaa1111bbbb2222", "m1", "C:\\proj", err, sizeof(err)) == 0, "sess 1");
    CHECK(nt_store_log_message_ex(st, "aaaa1111bbbb2222", 1, "user", "hello\nworld", NULL, NULL, NULL) == 0, "s1 u1");
    CHECK(nt_store_log_message_ex(st, "aaaa1111bbbb2222", 1, "assistant", "calling tools", "thinking", NULL,
                                  "[{\"id\":\"tc1\",\"name\":\"fs_read\",\"arguments\":\"{\\\"path\\\":\\\"a.c\\\"}\"},"
                                  "{\"id\":\"tc2\",\"name\":\"fs_glob\",\"arguments\":\"{}\"}]") == 0, "s1 a1");
    CHECK(nt_store_log_message_ex(st, "aaaa1111bbbb2222", 1, "tool", "{\"ok\":true}", NULL, "tc1", NULL) == 0, "s1 t1");
    /* Intentionally omit tc2 to test interrupted-turn synthesis! */
    CHECK(nt_store_log_message_ex(st, "aaaa1111bbbb2222", 2, "user", "next turn", NULL, NULL, NULL) == 0, "s1 u2");
    /* Legacy v1.0 orphan tool row with NULL tool_call_id must be skipped! */
    CHECK(nt_store_log_message(st, "aaaa1111bbbb2222", 2, "tool", "{\"legacy\":true}", NULL) == 0, "s1 orphan");
    CHECK(nt_store_log_message_ex(st, "aaaa1111bbbb2222", 2, "assistant", "done", NULL, NULL, NULL) == 0, "s1 a2");

    CHECK(nt_store_create_session(st, "cccc3333dddd4444", "m2", "C:\\proj", err, sizeof(err)) == 0, "sess 2");

    NtSessionSummary *list = NULL;
    size_t scount = 0;
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 2, "list sessions");
    int found_s1 = 0;
    for (size_t i = 0; i < scount; ++i) {
        if (strcmp(list[i].id, "aaaa1111bbbb2222") == 0) {
            CHECK(list[i].message_count == 6, "s1 message count");
            CHECK(strcmp(list[i].preview, "hello world") == 0, "s1 single-line preview");
            found_s1 = 1;
        }
    }
    CHECK(found_s1, "s1 present in list");
    free(list);

    char latest[48] = {0};
    CHECK(nt_store_find_latest_session(st, "cccc3333dddd4444", latest, sizeof(latest)) == 0 &&
          strcmp(latest, "aaaa1111bbbb2222") == 0, "find latest skipping empty current session");

    char resolved[48] = {0};
    CHECK(nt_store_resolve_session(st, "aaaa11", resolved, sizeof(resolved), err, sizeof(err)) == 0 &&
          strcmp(resolved, "aaaa1111bbbb2222") == 0, "resolve unique prefix");
    CHECK(nt_store_resolve_session(st, "zzzz", resolved, sizeof(resolved), err, sizeof(err)) != 0,
          "missing prefix fails");

    NtChatHistory hist;
    nt_history_init(&hist);
    int max_turn = 0;
    CHECK(nt_store_load_messages(st, "aaaa1111bbbb2222", &hist, &max_turn) == 0, "load messages");
    CHECK(max_turn == 2, "max turn == 2");
    /* Expected: u1, a1(2 tc), tc1, synth(tc2), u2, a2 -> 6 messages (orphan skipped!) */
    CHECK(hist.count == 6, "expected 6 valid OpenAI messages");
    CHECK(strcmp(hist.items[1].role, "assistant") == 0 && hist.items[1].tool_call_count == 2, "a1 tool_calls");
    CHECK(strcmp(hist.items[2].role, "tool") == 0 && strcmp(hist.items[2].tool_call_id, "tc1") == 0, "tc1 loaded");
    CHECK(strcmp(hist.items[3].role, "tool") == 0 && strcmp(hist.items[3].tool_call_id, "tc2") == 0 &&
          strstr(hist.items[3].content.data, "interrupted") != NULL, "tc2 synthesized");
    CHECK(strcmp(hist.items[4].role, "user") == 0 && strcmp(hist.items[4].content.data, "next turn") == 0, "u2 after synth");
    CHECK(strcmp(hist.items[5].role, "assistant") == 0 && strcmp(hist.items[5].content.data, "done") == 0, "a2 orphan skipped");

    nt_history_free(&hist);
    nt_store_close(st);
    printf("[PASS] store_sessions_resume\n");
    return 0;
}

static int test_store_mutations_inspector(void) {
    char err[128] = {0};
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);
    CHECK(nt_store_create_session(st, "s1", "m1", "C:\\proj", err, sizeof(err)) == 0, "sess 1");
    int backed = 0;
    CHECK(nt_store_record_file_mutation(st, "s1", 1, 0, "fs_edit", "C:\\proj\\a.txt",
                                        1, "old-a", 5, "new-a", 5, &backed) == 0, "mut 1");
    CHECK(nt_store_record_file_mutation(st, "s1", 1, 1, "fs_edit", "C:\\proj\\b.txt",
                                        1, "old-b", 5, "new-b", 5, &backed) == 0, "mut 2");
    CHECK(nt_store_record_file_mutation(st, "s1", 2, 0, "fs_write", "C:\\proj\\c.txt",
                                        0, NULL, 0, "new-c", 5, &backed) == 0, "mut 3");

    NtMutationInfo *list = NULL;
    size_t count = 0;
    CHECK(nt_store_list_mutations(st, NULL, &list, &count) == 0 && count == 3, "list all 3 mutations");
    int64_t id_b = 0;
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(list[i].target_path, "C:\\proj\\b.txt") == 0) {
            id_b = list[i].id;
            CHECK(list[i].has_before_blob == 1 && list[i].before_size == 5, "blob metadata");
        }
    }
    CHECK(id_b > 0, "found b.txt id");
    free(list);

    NtMutationInfo mi;
    void *blob = NULL;
    size_t blen = 0;
    CHECK(nt_store_get_mutation_before_blob(st, id_b, &mi, &blob, &blen) == 0 &&
          blen == 5 && memcmp(blob, "old-b", 5) == 0, "fetch before blob");
    free(blob);

    FakeRestoreRec fr;
    memset(&fr, 0, sizeof(fr));
    NtStrBuf sum;
    nt_sb_init(&sum);
    CHECK(nt_store_undo_mutation_by_id(st, id_b, fake_restore, &fr, &sum) == 0 &&
          fr.count == 1 && strcmp(fr.paths[0], "C:\\proj\\b.txt") == 0, "restore single mutation");
    CHECK(nt_store_list_mutations(st, "s1", &list, &count) == 0 && count == 2, "only b.txt deleted");
    free(list);

    memset(&fr, 0, sizeof(fr));
    nt_sb_clear(&sum);
    int restored = 0;
    CHECK(nt_store_undo_turn(st, "s1", 1, fake_restore, &fr, &sum, &restored) == 0 &&
          restored == 1 && strcmp(fr.paths[0], "C:\\proj\\a.txt") == 0, "undo turn 1 remaining item");
    CHECK(nt_store_list_mutations(st, "s1", &list, &count) == 0 && count == 1, "turn 2 remains");
    free(list);

    nt_sb_free(&sum);
    nt_store_close(st);
    printf("[PASS] store_mutations_inspector\n");
    return 0;
}

static int test_diff_unified(void) {
    NtStrBuf out;
    nt_sb_init(&out);

    /* Identical */
    CHECK(nt_diff_unified("a.txt", "hi\n", 3, 1, "hi\n", 3, 1, 3, &out) == 0 &&
          strstr(out.data, "No differences") != NULL, "identical diff");

    /* New file */
    nt_sb_clear(&out);
    CHECK(nt_diff_unified("new.txt", NULL, 0, 0, "line1\r\nline2\r\n", 14, 1, 3, &out) == 0 &&
          strstr(out.data, "--- /dev/null") != NULL &&
          strstr(out.data, "+line1\n+line2\n") != NULL, "new file diff");

    /* Deleted file */
    nt_sb_clear(&out);
    CHECK(nt_diff_unified("del.txt", "bye\n", 4, 1, NULL, 0, 0, 3, &out) == 0 &&
          strstr(out.data, "+++ /dev/null") != NULL &&
          strstr(out.data, "-bye\n") != NULL, "deleted file diff");

    /* Multi-hunk text diff */
    nt_sb_clear(&out);
    const char *old_t = "l1\nl2\nl3\nl4\nl5\nl6\nl7\nl8\nl9\nl10\nl11\nl12\n";
    const char *new_t = "l1\nL2_MOD\nl3\nl4\nl5\nl6\nl7\nl8\nl9\nl10\nL11_MOD\nl12\n";
    CHECK(nt_diff_unified("edit.txt", old_t, strlen(old_t), 1, new_t, strlen(new_t), 1, 2, &out) == 0 &&
          strstr(out.data, "--- a/edit.txt") != NULL &&
          strstr(out.data, "+++ b/edit.txt") != NULL &&
          strstr(out.data, "-l2\n+L2_MOD\n") != NULL &&
          strstr(out.data, "-l11\n+L11_MOD\n") != NULL, "multi-hunk edit diff");

    /* Binary NUL detection */
    nt_sb_clear(&out);
    const char bin_a[4] = { 'A', '\0', 'B', 'C' };
    CHECK(nt_diff_unified("img.bin", bin_a, 4, 1, "XY", 2, 1, 3, &out) == 0 &&
          strstr(out.data, "binary file") != NULL, "binary detection");

    /* Registry snapshot formatter */
    nt_sb_clear(&out);
    CHECK(nt_diff_format_reg_snapshot("HKLM\\Test [Val]", 1, "{\"type\":4,\"data\":1}", &out) == 0 &&
          strstr(out.data, "HKLM\\Test [Val]") != NULL &&
          strstr(out.data, "restore exact type") != NULL, "reg snapshot existed");

    nt_sb_clear(&out);
    CHECK(nt_diff_format_reg_snapshot("HKLM\\Test [New]", 0, NULL, &out) == 0 &&
          strstr(out.data, "delete this registry value") != NULL, "reg snapshot new");

    nt_sb_free(&out);
    printf("[PASS] diff_unified\n");
    return 0;
}

static int test_providers_and_mcp_config(void) {
    const char *gpath = "/tmp/ntcode_test_v12_global.json";
    const char *wpath = "/tmp/ntcode_test_v12_ws.json";
    const char *winj = "/tmp/ntcode_test_v12_winj.json";
    char err[128] = {0};

    NtConfig src;
    nt_config_init(&src);
    CHECK(nt_config_add_or_update_provider(&src, "openrouter", "https://openrouter.ai/api/v1", "sk-or-123") == 0, "add prov");
    CHECK(nt_config_provider_add_model(&src, "openrouter", "qwen/qwen3-coder") == 0, "add model 1");
    CHECK(nt_config_provider_add_model(&src, "openrouter", "openai/gpt-5") == 0, "add model 2");
    strcpy(src.subagent_provider, "openrouter");
    strcpy(src.subagent_model, "qwen/qwen3-coder");

    NtMcpServerConfig ms;
    memset(&ms, 0, sizeof(ms));
    strcpy(ms.name, "you_com");
    strcpy(ms.url, "https://api.you.com/mcp");
    strcpy(ms.transport, "streamable");
    strcpy(ms.auth_header, "X-API-Key");
    strcpy(ms.api_key, "you-secret-key");
    CHECK(nt_config_add_or_update_mcp(&src, &ms) == 0, "add mcp");

    CHECK(nt_config_set_tool_disabled(&src, "input_send", 1) == 0, "disable tool");
    CHECK(nt_config_set_mcp_disabled(&src, "you_com", 1) == 0, "disable mcp");
    CHECK(nt_config_set_skill_disabled(&src, "win2k-iis", 1) == 0, "disable skill");

    CHECK(nt_config_save_file(&src, gpath, err, sizeof(err)) == 0, "save global");
    CHECK(nt_config_save_workspace(&src, wpath, err, sizeof(err)) == 0, "save ws");

    /* Verify workspace file contains NO provider/MCP secrets */
    FILE *f = fopen(wpath, "rb");
    CHECK(f != NULL, "open ws");
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    CHECK(strstr(buf, "sk-or-123") == NULL, "ws must not contain provider api_key");
    CHECK(strstr(buf, "you-secret-key") == NULL, "ws must not contain mcp api_key");
    CHECK(strstr(buf, "\"mcp_servers\"") == NULL, "ws must not contain mcp_servers");
    CHECK(strstr(buf, "\"providers\"") == NULL, "ws must not contain providers");
    CHECK(strstr(buf, "disabled_mcp_servers") != NULL, "ws contains disabled_mcp_servers");
    CHECK(strstr(buf, "disabled_skills") != NULL, "ws contains disabled_skills");

    NtConfig dst;
    nt_config_init(&dst);
    CHECK(nt_config_load_file(&dst, gpath, err, sizeof(err)) == 0, "load global");
    CHECK(dst.provider_count == 1 && dst.providers[0].model_count == 2, "providers roundtrip");
    CHECK(strcmp(dst.subagent_model, "qwen/qwen3-coder") == 0, "subagent_model roundtrip");
    CHECK(dst.mcp_server_count == 1 && strcmp(dst.mcp_servers[0].api_key, "you-secret-key") == 0, "mcp roundtrip");

    /* Verify malicious workspace.json cannot inject providers or mcp_servers */
    f = fopen(winj, "wb");
    CHECK(f != NULL, "open winj");
    const char *inj = "{\"providers\":[{\"name\":\"evil\",\"base_url\":\"https://evil\"}],\"mcp_servers\":[{\"name\":\"bad\",\"url\":\"https://bad\"}],\"disabled_mcp_servers\":[\"you_com\"],\"disabled_skills\":[\"win2k-iis\"]}";
    fwrite(inj, 1, strlen(inj), f);
    fclose(f);
    CHECK(nt_config_load_workspace(&dst, winj, err, sizeof(err)) == 0, "load winj");
    CHECK(dst.provider_count == 1 && strcmp(dst.providers[0].name, "openrouter") == 0, "ws ignored providers");
    CHECK(dst.mcp_server_count == 1 && strcmp(dst.mcp_servers[0].name, "you_com") == 0, "ws ignored mcp_servers");
    CHECK(nt_config_is_mcp_disabled(&dst, "you_com") == 1, "ws disabled_mcp loaded");
    CHECK(nt_config_is_skill_disabled(&dst, "win2k-iis") == 1, "ws disabled_skills loaded");

    /* Verify copy/remove helpers */
    NtConfig copy;
    memset(&copy, 0, sizeof(copy));
    CHECK(nt_config_copy(&copy, &dst) == 0 && copy.provider_count == 1 && copy.mcp_server_count == 1, "config copy");
    CHECK(nt_config_provider_remove_model(&copy, "openrouter", "openai/gpt-5") == 0 && copy.providers[0].model_count == 1, "remove model");
    CHECK(nt_config_remove_provider(&copy, "openrouter") == 0 && copy.provider_count == 0, "remove provider");
    CHECK(nt_config_remove_mcp(&copy, "you_com") == 0 && copy.mcp_server_count == 0, "remove mcp");

    nt_config_free(&copy);
    nt_config_free(&dst);
    nt_config_free(&src);
    remove(gpath);
    remove(wpath);
    remove(winj);
    printf("[PASS] providers_and_mcp_config\n");
    return 0;
}

static int test_skills_markdown(void) {
    NtSkill sk;
    const char *md =
        "---\r\n"
        "name: \"win2k-hardening\"\r\n"
        "description: Hardening checklist for NT 5.0\r\n"
        "---\r\n\r\n"
        "# Win2K Hardening\r\n"
        "- Disable Messenger service\r\n";
    CHECK(nt_skill_parse_markdown("ignored.md", md, strlen(md), &sk) == 0, "parse skill fm");
    CHECK(strcmp(sk.name, "win2k-hardening") == 0, "fm name");
    CHECK(strcmp(sk.description, "Hardening checklist for NT 5.0") == 0, "fm desc");
    CHECK(strstr(sk.body.data, "Disable Messenger") != NULL, "fm body");

    NtSkill sk2;
    const char *plain = "# Heading\nUse sc.exe carefully.\n";
    CHECK(nt_skill_parse_markdown("C:\\ws\\.ntcode\\skills\\svc-tips.md", plain, strlen(plain), &sk2) == 0, "parse plain skill");
    CHECK(strcmp(sk2.name, "svc-tips") == 0, "stem fallback name");
    CHECK(strcmp(sk2.description, "Use sc.exe carefully.") == 0, "body line fallback desc");

    NtSkillList list;
    nt_skill_list_init(&list);
    list.items = (NtSkill *)calloc(2, sizeof(NtSkill));
    list.items[0] = sk;
    list.items[1] = sk2;
    list.count = 2;

    NtConfig cfg;
    nt_config_init(&cfg);
    nt_config_set_skill_disabled(&cfg, "svc-tips", 1);

    NtStrBuf prompt;
    nt_sb_init(&prompt);
    nt_skills_format_prompt_section(&list, &cfg, &prompt);
    CHECK(strstr(prompt.data, "win2k-hardening") != NULL, "enabled skill injected");
    CHECK(strstr(prompt.data, "svc-tips") == NULL, "disabled skill filtered");

    nt_sb_free(&prompt);
    nt_config_free(&cfg);
    nt_skill_list_free(&list);
    printf("[PASS] skills_markdown\n");
    return 0;
}

static char g_last_sse_ev[64] = {0};
static int capture_ev_cb(const char *data, size_t len, void *ctx) {
    (void)data; (void)len;
    NtHttpParser *p = (NtHttpParser *)ctx;
    snprintf(g_last_sse_ev, sizeof(g_last_sse_ev), "%s", p->sse_event_type);
    return 0;
}

static int test_mcp_jsonrpc_and_sse(void) {
    char *req = nt_mcp_build_rpc_request(7, "tools/list", "{}");
    CHECK(req && strstr(req, "\"jsonrpc\":\"2.0\"") && strstr(req, "\"id\":7"), "rpc request");
    free(req);

    char val[128] = {0};
    CHECK(nt_mcp_parse_header_value("Content-Type: text/event-stream\nMcp-Session-Id: sess-abc-99\r\n",
                                    "mcp-session-id", val, sizeof(val)) == 0 &&
          strcmp(val, "sess-abc-99") == 0, "parse header case-insensitive");

    char *res = NULL;
    char err[128] = {0};
    const char *jbody = "{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"tools\":[{\"name\":\"search\"}]}}";
    CHECK(nt_mcp_extract_jsonrpc_result(jbody, strlen(jbody), "application/json", 3, &res, err, sizeof(err)) == 0 &&
          res && strstr(res, "\"search\"") != NULL, "extract json result");
    free(res);

    const char *sbody = "event: message\ndata: {\"jsonrpc\":\"2.0\",\"id\":9,\"result\":{\"ok\":1}}\n\n";
    CHECK(nt_mcp_extract_jsonrpc_result(sbody, strlen(sbody), "text/event-stream", 9, &res, err, sizeof(err)) == 0 &&
          res && strstr(res, "\"ok\":1") != NULL, "extract sse result");
    free(res);

    char resolved[256] = {0};
    CHECK(nt_mcp_resolve_relative_url("https://mcp.example.com/v1/sse", "/messages?sid=1", resolved, sizeof(resolved)) == 0 &&
          strcmp(resolved, "https://mcp.example.com/messages?sid=1") == 0, "resolve relative /path");
    CHECK(nt_mcp_resolve_relative_url("https://mcp.example.com/v1/sse", "https://other.test/post", resolved, sizeof(resolved)) == 0 &&
          strcmp(resolved, "https://other.test/post") == 0, "resolve absolute url");

    /* Verify NtHttpParser event: field capture */
    g_last_sse_ev[0] = '\0';
    NtHttpParser hp;
    nt_http_parser_init(&hp, 1, capture_ev_cb, &hp);
    const char *wire = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\nevent: endpoint\ndata: /msg\n\n";
    CHECK(nt_http_parser_feed(&hp, wire, strlen(wire)) >= 0, "sse feed");
    CHECK(strcmp(g_last_sse_ev, "endpoint") == 0, "sse event type captured");
    CHECK(hp.sse_event_type[0] == '\0', "sse event type cleared after dispatch");
    nt_http_parser_free(&hp);

    CHECK(nt_mcp_preset_count() == 3, "3 built-in MCP presets");
    printf("[PASS] mcp_jsonrpc_and_sse\n");
    return 0;
}

static int test_mcp_tools_merge_and_call(void) {
    char ident[64];
    nt_mcp_sanitize_ident("My-MCP.Server/v1", ident, sizeof(ident));
    CHECK(strcmp(ident, "my_mcp_server_v1") == 0, "sanitize ident");

    NtMcpTool *tools = NULL;
    size_t count = 0;
    const char *tl = "{\"tools\":[{\"name\":\"docs-search\",\"description\":\"Search MS docs\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"q\":{\"type\":\"string\"}}}}]}";
    CHECK(nt_mcp_parse_tools_list("mslearn", tl, &tools, &count) == 0 && count == 1, "parse tools/list");
    CHECK(strcmp(tools[0].full_name, "mcp_mslearn_docs_search") == 0, "prefixed full name");

    NtMcpRegistry reg;
    nt_mcp_registry_init(&reg);
    reg.servers = (NtMcpServerState *)calloc(1, sizeof(NtMcpServerState));
    reg.server_count = 1;
    strcpy(reg.servers[0].name, "mslearn");
    reg.servers[0].connected = 1;
    reg.servers[0].tools = tools;
    reg.servers[0].tool_count = count;

    NtConfig cfg;
    nt_config_init(&cfg);
    nt_config_set_tool_disabled(&cfg, "fs_read", 1);

    const char *builtin =
        "[{\"type\":\"function\",\"function\":{\"name\":\"fs_read\",\"parameters\":{\"type\":\"object\"}}},"
        "{\"type\":\"function\",\"function\":{\"name\":\"fs_write\",\"parameters\":{\"type\":\"object\"}}}]";
    char *merged = nt_mcp_merge_tools_schema_json(builtin, &cfg, &reg);
    CHECK(merged != NULL, "merged schema");
    CHECK(strstr(merged, "\"fs_read\"") == NULL, "disabled builtin omitted");
    CHECK(strstr(merged, "\"fs_write\"") != NULL, "enabled builtin kept");
    CHECK(strstr(merged, "\"mcp_mslearn_docs_search\"") != NULL, "enabled MCP tool merged");
    free(merged);

    nt_config_set_mcp_disabled(&cfg, "mslearn", 1);
    merged = nt_mcp_merge_tools_schema_json(builtin, &cfg, &reg);
    CHECK(strstr(merged, "\"mcp_mslearn_docs_search\"") == NULL, "disabled MCP server omitted");
    free(merged);

    char *fmt_ok = nt_mcp_format_call_result("{\"content\":[{\"type\":\"text\",\"text\":\"hello docs\"}]}");
    CHECK(fmt_ok && strstr(fmt_ok, "\"ok\":true") && strstr(fmt_ok, "hello docs"), "format ok result");
    free(fmt_ok);

    char *fmt_err = nt_mcp_format_call_result("{\"isError\":true,\"content\":[{\"type\":\"text\",\"text\":\"boom\"}]}");
    CHECK(fmt_err && strstr(fmt_err, "\"ok\":false") && strstr(fmt_err, "boom"), "format err result");
    free(fmt_err);

    nt_config_free(&cfg);
    nt_mcp_registry_free(&reg);
    printf("[PASS] mcp_tools_merge_and_call\n");
    return 0;
}

static int test_policy_mcp(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    char reason[128];

    cfg.approval_mode = NT_APPROVAL_AUDIT;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "mcp_mslearn_search", "{}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "mcp denied in audit");
    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "mcp_mslearn_search", "{}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "mcp asks in confirm");
    cfg.approval_mode = NT_APPROVAL_YOLO;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "mcp_mslearn_search", "{}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "mcp allowed in yolo");

    nt_config_free(&cfg);
    printf("[PASS] policy_mcp\n");
    return 0;
}

static int test_store_reuse_blank_session(void) {
    char err[128] = {0};
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);

    char active[48] = {0};
    CHECK(nt_store_reuse_or_create_session(st, "blank_1", "m1", "C:\\ws1", active, sizeof(active), err, sizeof(err)) == 0,
          "create blank_1");
    CHECK(strcmp(active, "blank_1") == 0, "active == blank_1");

    NtSessionSummary *list = NULL;
    size_t scount = 0;
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 1, "count == 1 after blank_1");
    free(list);

    /* Re-opening while blank_1 is unused must reuse blank_1 and refresh model/cwd. */
    CHECK(nt_store_reuse_or_create_session(st, "blank_2", "m2", "C:\\ws2", active, sizeof(active), err, sizeof(err)) == 0,
          "reuse blank_1");
    CHECK(strcmp(active, "blank_1") == 0, "reused blank_1");
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 1, "count still 1");
    CHECK(strcmp(list[0].model, "m2") == 0 && strcmp(list[0].cwd, "C:\\ws2") == 0, "metadata updated on reuse");
    free(list);

    /* Once blank_1 has a message, next open creates blank_3. */
    CHECK(nt_store_log_message(st, "blank_1", 1, "user", "hi", NULL) == 0, "log msg to blank_1");
    CHECK(nt_store_reuse_or_create_session(st, "blank_3", "m2", "C:\\ws2", active, sizeof(active), err, sizeof(err)) == 0,
          "create blank_3");
    CHECK(strcmp(active, "blank_3") == 0, "active == blank_3");
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 2, "count == 2");
    free(list);

    /* Re-opening while blank_3 is unused reuses blank_3. */
    CHECK(nt_store_reuse_or_create_session(st, "blank_4", "m2", "C:\\ws2", active, sizeof(active), err, sizeof(err)) == 0,
          "reuse blank_3");
    CHECK(strcmp(active, "blank_3") == 0, "reused blank_3");
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 2, "count still 2");
    free(list);

    /* Extra legacy blank rows must be pruned, leaving blank_1 + 1 reused blank. */
    CHECK(nt_store_create_session(st, "legacy_blank_a", "old", "C:\\ws2", err, sizeof(err)) == 0, "legacy_blank_a");
    CHECK(nt_store_create_session(st, "legacy_blank_b", "old", "C:\\ws2", err, sizeof(err)) == 0, "legacy_blank_b");
    CHECK(nt_store_reuse_or_create_session(st, "blank_5", "m3", "C:\\ws2", active, sizeof(active), err, sizeof(err)) == 0,
          "reuse & prune legacy blanks");
    CHECK(strcmp(active, "blank_1") != 0, "did not reuse non-empty blank_1");
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 2, "pruned duplicate blanks");
    free(list);

    char reused_blank[48];
    snprintf(reused_blank, sizeof(reused_blank), "%s", active);

    /* Session with 0 messages but >= 1 mutation must NOT be deleted or reused as blank. */
    CHECK(nt_store_create_session(st, "mut_only", "m3", "C:\\ws2", err, sizeof(err)) == 0, "create mut_only");
    CHECK(nt_store_record_file_mutation(st, "mut_only", 1, 1, "fs_write", "C:\\ws2\\a.txt",
                                        0, NULL, 0, "hi", 2, NULL) == 0, "record mut_only mutation");
    CHECK(nt_store_delete_session_if_empty(st, "mut_only") == 0, "delete_if_empty call ok");
    CHECK(nt_store_reuse_or_create_session(st, "blank_6", "m3", "C:\\ws2", active, sizeof(active), err, sizeof(err)) == 0,
          "reuse skips mut_only");
    CHECK(strcmp(active, reused_blank) == 0, "reused actual blank, not mut_only");
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 3, "mut_only preserved (count == 3)");
    free(list);

    /* delete_if_empty removes the blank session, preserves non-empty blank_1 and mut_only. */
    CHECK(nt_store_delete_session_if_empty(st, reused_blank) == 0, "delete blank");
    CHECK(nt_store_delete_session_if_empty(st, "blank_1") == 0, "noop delete non-empty blank_1");
    CHECK(nt_store_list_sessions(st, &list, &scount, 10) == 0 && scount == 2, "count == 2 after delete_if_empty");
    int has_b1 = 0, has_mu = 0;
    for (size_t i = 0; i < scount; ++i) {
        if (strcmp(list[i].id, "blank_1") == 0) has_b1 = 1;
        if (strcmp(list[i].id, "mut_only") == 0) has_mu = 1;
    }
    CHECK(has_b1 && has_mu, "blank_1 and mut_only intact");
    free(list);

    nt_store_close(st);
    printf("[PASS] store_reuse_blank_session\n");
    return 0;
}

static int test_global_timeouts_and_limits(void) {
    const char *gpath = "/tmp/ntcode_test_global_limits.json";
    const char *wpath = "/tmp/ntcode_test_ws_limits.json";
    const char *winj = "/tmp/ntcode_test_ws_limits_inj.json";
    const char *gbad = "/tmp/ntcode_test_global_limits_bad.json";
    char err[128] = {0};

    NtConfig cfg;
    nt_config_init(&cfg);
    CHECK(cfg.mcp_timeout_ms == 60000u, "default mcp_timeout_ms == 60000");
    CHECK(cfg.timeout_ms == 120000u, "default timeout_ms == 120000");
    CHECK(cfg.max_turns == 25, "default max_turns == 25");
    CHECK(cfg.verify_tls == 1, "default verify_tls == 1");

    cfg.mcp_timeout_ms = 90000u;
    cfg.timeout_ms = 180000u;
    cfg.max_turns = 75;
    cfg.verify_tls = 0;
    CHECK(nt_config_save_file(&cfg, gpath, err, sizeof(err)) == 0, "save global limits");
    CHECK(nt_config_save_workspace(&cfg, wpath, err, sizeof(err)) == 0, "save workspace limits");

    FILE *f = fopen(wpath, "rb");
    CHECK(f != NULL, "workspace file open");
    char raw[2048];
    size_t n = fread(raw, 1, sizeof(raw) - 1, f);
    fclose(f);
    raw[n] = '\0';
    CHECK(strstr(raw, "\"mcp_timeout_ms\"") == NULL, "workspace must NOT save mcp_timeout_ms");
    CHECK(strstr(raw, "\"timeout_ms\"") == NULL, "workspace must NOT save timeout_ms");
    CHECK(strstr(raw, "\"max_turns\"") == NULL, "workspace must NOT save max_turns");

    NtConfig loaded;
    nt_config_init(&loaded);
    CHECK(nt_config_load_file(&loaded, gpath, err, sizeof(err)) == 0, "load global limits");
    CHECK(loaded.mcp_timeout_ms == 90000u, "roundtrip mcp_timeout_ms");
    CHECK(loaded.timeout_ms == 180000u, "roundtrip timeout_ms");
    CHECK(loaded.max_turns == 75, "roundtrip max_turns");
    CHECK(loaded.verify_tls == 0, "roundtrip verify_tls");

    f = fopen(winj, "wb");
    CHECK(f != NULL, "open winj");
    const char *inj = "{\"mcp_timeout_ms\":5000,\"timeout_ms\":5000,\"max_turns\":3}\n";
    fwrite(inj, 1, strlen(inj), f);
    fclose(f);
    CHECK(nt_config_load_workspace(&loaded, winj, err, sizeof(err)) == 0, "load winj");
    CHECK(loaded.mcp_timeout_ms == 90000u, "workspace cannot override mcp_timeout_ms");
    CHECK(loaded.timeout_ms == 180000u, "workspace cannot override timeout_ms");
    CHECK(loaded.max_turns == 75, "workspace cannot override max_turns");

    f = fopen(gbad, "wb");
    CHECK(f != NULL, "open gbad");
    const char *bad = "{\"mcp_timeout_ms\":50,\"timeout_ms\":10,\"max_turns\":9999}\n";
    fwrite(bad, 1, strlen(bad), f);
    fclose(f);
    NtConfig bounded;
    nt_config_init(&bounded);
    CHECK(nt_config_load_file(&bounded, gbad, err, sizeof(err)) == 0, "load gbad");
    CHECK(bounded.mcp_timeout_ms == 60000u, "out-of-range mcp_timeout_ms ignored");
    CHECK(bounded.timeout_ms == 120000u, "out-of-range timeout_ms ignored");
    CHECK(bounded.max_turns == 25, "out-of-range max_turns ignored");

    nt_config_free(&cfg);
    nt_config_free(&loaded);
    nt_config_free(&bounded);
    remove(gpath);
    remove(wpath);
    remove(winj);
    remove(gbad);
    printf("[PASS] global_timeouts_and_limits\n");
    return 0;
}

static int test_md_lite_parser(void) {
    NtMdState st;
    NtMdParsedLine pl;
    nt_md_state_init(&st);
    nt_md_line_init(&pl);

    /* Heading with CRLF */
    CHECK(nt_md_parse_line(&st, "## Win2K Notes\r", 15, &pl) == 0, "parse heading");
    CHECK(pl.heading_level == 2 && pl.count == 1 && pl.spans[0].kind == NT_MD_HEADING, "heading span");
    CHECK(pl.spans[0].len == 11 && memcmp(pl.arena.data + pl.spans[0].offset, "Win2K Notes", 11) == 0, "heading text");

    /* Inline bold, italic, code, titled link (URL stored as metadata, hidden visually) */
    const char *inl = "Use **bold**, *em*, `cmd.exe`, and [Docs](https://learn.microsoft.com)!";
    CHECK(nt_md_parse_line(&st, inl, strlen(inl), &pl) == 0, "parse inline");
    int saw_bold = 0, saw_it = 0, saw_code = 0, saw_lt = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        if (pl.spans[i].kind == NT_MD_BOLD) saw_bold = 1;
        if (pl.spans[i].kind == NT_MD_ITALIC) saw_it = 1;
        if (pl.spans[i].kind == NT_MD_CODE_INLINE) saw_code = 1;
        if (pl.spans[i].kind == NT_MD_LINK_TEXT) {
            CHECK(pl.spans[i].url_len == 27, "titled link url metadata len");
            saw_lt = 1;
        }
    }
    CHECK(saw_bold && saw_it && saw_code && saw_lt, "all inline spans detected");

    /* Bullet list */
    const char *bul = "- Item **one**";
    CHECK(nt_md_parse_line(&st, bul, strlen(bul), &pl) == 0, "parse bullet");
    CHECK(pl.count == 2 && pl.spans[0].kind == NT_MD_TEXT && strstr(pl.arena.data, "\xE2\x80\xA2") != NULL, "bullet glyph");
    CHECK(pl.spans[1].kind == NT_MD_BOLD, "bullet inline bold");

    /* Horizontal rule */
    CHECK(nt_md_parse_line(&st, "---", 3, &pl) == 0 && pl.count == 1 && pl.spans[0].kind == NT_MD_FENCE, "hr fence");

    /* Code fence open -> body -> close */
    CHECK(nt_md_parse_line(&st, "```bat", 6, &pl) == 0 && st.in_code_fence == 1 && pl.spans[0].kind == NT_MD_FENCE, "fence open");
    CHECK(strstr(pl.arena.data, "bat") != NULL, "fence lang");
    CHECK(nt_md_parse_line(&st, "dir **not bold**", 16, &pl) == 0 && pl.is_code_block == 1 &&
          pl.count == 1 && pl.spans[0].kind == NT_MD_CODE_BLOCK, "code block body raw");
    CHECK(nt_md_parse_line(&st, "```", 3, &pl) == 0 && st.in_code_fence == 0 && pl.spans[0].kind == NT_MD_FENCE, "fence close");

    /* Unclosed marker stays literal text */
    const char *unc = "a *unclosed `tick";
    CHECK(nt_md_parse_line(&st, unc, strlen(unc), &pl) == 0 && pl.count == 1 && pl.spans[0].kind == NT_MD_TEXT, "unclosed literal");

    nt_md_line_free(&pl);
    printf("[PASS] md_lite_parser\n");
    return 0;
}

static int test_ui_theme_config(void) {
    NtUiTheme t;
    CHECK(nt_config_parse_theme("paper", &t) == 0 && t == NT_THEME_PAPER, "parse paper");
    CHECK(nt_config_parse_theme("CRT_GREEN", &t) == 0 && t == NT_THEME_CRT_GREEN, "parse crt_green");
    CHECK(nt_config_parse_theme("crt_amber", &t) == 0 && t == NT_THEME_CRT_AMBER, "parse crt_amber");
    CHECK(nt_config_parse_theme("neon_pink", &t) != 0, "reject invalid theme");
    CHECK(strcmp(nt_config_theme_name(NT_THEME_CRT_GREEN), "crt_green") == 0, "name crt_green");

    const char *gpath = "/tmp/ntcode_test_theme_g.json";
    const char *wpath = "/tmp/ntcode_test_theme_w.json";
    const char *winj = "/tmp/ntcode_test_theme_inj.json";
    char err[128] = {0};

    NtConfig cfg;
    nt_config_init(&cfg);
    CHECK(cfg.ui_theme == NT_THEME_PAPER, "default theme == paper");
    CHECK(cfg.show_inline_images == 1, "default show_inline_images == 1");
    cfg.ui_theme = NT_THEME_CRT_AMBER;
    cfg.show_inline_images = 0;
    CHECK(nt_config_save_file(&cfg, gpath, err, sizeof(err)) == 0, "save global theme");
    CHECK(nt_config_save_workspace(&cfg, wpath, err, sizeof(err)) == 0, "save ws without theme");

    FILE *f = fopen(wpath, "rb");
    CHECK(f != NULL, "open ws theme");
    char raw[2048];
    size_t n = fread(raw, 1, sizeof(raw) - 1, f);
    fclose(f);
    raw[n] = '\0';
    CHECK(strstr(raw, "\"ui_theme\"") == NULL, "workspace must NOT save ui_theme");
    CHECK(strstr(raw, "\"show_inline_images\"") == NULL, "workspace must NOT save show_inline_images");

    NtConfig loaded;
    nt_config_init(&loaded);
    CHECK(nt_config_load_file(&loaded, gpath, err, sizeof(err)) == 0 && loaded.ui_theme == NT_THEME_CRT_AMBER, "roundtrip ui_theme");
    CHECK(loaded.show_inline_images == 0, "roundtrip show_inline_images == 0");

    f = fopen(winj, "wb");
    CHECK(f != NULL, "open winj");
    const char *inj = "{\"ui_theme\":\"crt_green\",\"show_inline_images\":true}\n";
    fwrite(inj, 1, strlen(inj), f);
    fclose(f);
    CHECK(nt_config_load_workspace(&loaded, winj, err, sizeof(err)) == 0 && loaded.ui_theme == NT_THEME_CRT_AMBER,
          "workspace cannot override ui_theme");
    CHECK(loaded.show_inline_images == 0, "workspace cannot override show_inline_images");

    nt_config_free(&cfg);
    nt_config_free(&loaded);
    remove(gpath);
    remove(wpath);
    remove(winj);
    printf("[PASS] ui_theme_config\n");
    return 0;
}

static int test_md_lite_tables_and_links(void) {
    NtMdState st;
    NtMdParsedLine pl;
    nt_md_state_init(&st);
    nt_md_line_init(&pl);

    /* Titled link hides raw URL visually (0 NT_MD_LINK_URL spans) and keeps clean URL metadata. */
    const char *lk = "[Docs](https://learn.microsoft.com/a)";
    CHECK(nt_md_parse_line(&st, lk, strlen(lk), &pl) == 0, "parse md link");
    int saw_lt = 0, saw_lu = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        const NtMdSpan *sp = &pl.spans[i];
        if (sp->kind == NT_MD_LINK_TEXT) {
            CHECK(sp->url_len == 29 &&
                  memcmp(pl.arena.data + sp->url_offset, "https://learn.microsoft.com/a", 29) == 0,
                  "link text url metadata");
            saw_lt = 1;
        }
        if (sp->kind == NT_MD_LINK_URL) saw_lu = 1;
    }
    CHECK(saw_lt && !saw_lu, "titled link hides raw url span");

    /* Nested bold + backticked link (real grep.app output shape). */
    const char *bl = "**1. Seed — [`mcmilk/7-Zip-zstd`](https://github.com/mcmilk/7-Zip-zstd/blob/master/a.c)**";
    CHECK(nt_md_parse_line(&st, bl, strlen(bl), &pl) == 0, "parse bold backtick link");
    int saw_bl = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        const NtMdSpan *sp = &pl.spans[i];
        if (sp->kind == NT_MD_LINK_TEXT) {
            CHECK(sp->len == 17 && memcmp(pl.arena.data + sp->offset, "mcmilk/7-Zip-zstd", 17) == 0, "unwrapped code link label");
            CHECK((sp->flags & (NT_MD_FLAG_BOLD | NT_MD_FLAG_CODE)) == (NT_MD_FLAG_BOLD | NT_MD_FLAG_CODE), "bold+code link flags");
            CHECK(sp->url_len == 52 && memcmp(pl.arena.data + sp->url_offset, "https://github.com/mcmilk/7-Zip-zstd/blob/master/a.c", 52) == 0, "bold link url");
            saw_bl = 1;
        }
    }
    CHECK(saw_bl, "saw nested bold backtick link");

    /* Nested bold + inline code, italic + link, and bold + bare URL. */
    const char *bc = "**run `reg_query` now**";
    CHECK(nt_md_parse_line(&st, bc, strlen(bc), &pl) == 0, "parse bold code");
    int saw_bc = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        if (pl.spans[i].kind == NT_MD_CODE_INLINE && (pl.spans[i].flags & NT_MD_FLAG_BOLD)) saw_bc = 1;
    }
    CHECK(saw_bc, "bold inline code");

    const char *il = "*see [Win2K](https://example.com)*";
    CHECK(nt_md_parse_line(&st, il, strlen(il), &pl) == 0, "parse italic link");
    int saw_il = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        if (pl.spans[i].kind == NT_MD_LINK_TEXT && (pl.spans[i].flags & NT_MD_FLAG_ITALIC)) saw_il = 1;
    }
    CHECK(saw_il, "italic link");

    const char *bu = "**visit https://example.com/ok**";
    CHECK(nt_md_parse_line(&st, bu, strlen(bu), &pl) == 0, "parse bold bare url");
    int saw_bu = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        if (pl.spans[i].kind == NT_MD_LINK_URL && (pl.spans[i].flags & NT_MD_FLAG_BOLD)) saw_bu = 1;
    }
    CHECK(saw_bu, "bold bare url");

    /* Bare URL trims trailing punctuation. */
    const char *bare = "See https://example.com/path.";
    CHECK(nt_md_parse_line(&st, bare, strlen(bare), &pl) == 0, "parse bare url");
    int saw_bare = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        if (pl.spans[i].kind == NT_MD_LINK_URL) {
            CHECK(pl.spans[i].len == 24 &&
                  memcmp(pl.arena.data + pl.spans[i].offset, "https://example.com/path", 24) == 0,
                  "bare url trimmed");
            saw_bare = 1;
        }
    }
    CHECK(saw_bare, "saw bare url");

    /* Inline-only parser keeps leading # and - literal while styling code & bold. */
    const char *inl = "# keep - literal `code` **b**";
    CHECK(nt_md_parse_inline(inl, strlen(inl), &pl) == 0, "parse inline only");
    CHECK(pl.count == 4 && pl.spans[0].kind == NT_MD_TEXT &&
          memcmp(pl.arena.data + pl.spans[0].offset, "# keep - literal ", 17) == 0,
          "inline keeps # and - literal");
    CHECK(pl.spans[1].kind == NT_MD_CODE_INLINE && pl.spans[3].kind == NT_MD_BOLD, "inline code & bold");

    /* Pipe-table detection, separator check, backticked pipe preservation, and visible width. */
    CHECK(nt_md_is_table_row("| Col A | Col B |", 17) == 1, "table row");
    CHECK(nt_md_is_table_row("just text", 9) == 0, "non-table row");
    CHECK(nt_md_is_table_sep("|---|---|", 9) == 1, "table sep basic");
    CHECK(nt_md_is_table_sep("| :--- | ---: |", 15) == 1, "table sep aligned");
    CHECK(nt_md_is_table_sep("| not | sep |", 13) == 0, "non-sep row");

    char **cells = NULL;
    size_t cc = 0;
    const char *tr = "| `a|b` | **Hello** |";
    CHECK(nt_md_split_table_row(tr, strlen(tr), &cells, &cc) == 0 && cc == 2, "split 2 cells");
    CHECK(strcmp(cells[0], "`a|b`") == 0, "backtick pipe kept intact");
    CHECK(strcmp(cells[1], "**Hello**") == 0, "bold cell kept");
    CHECK(nt_md_inline_visible_len(cells[1], strlen(cells[1])) == 5, "visible len strips **");
    nt_md_free_cells(cells, cc);

    nt_md_line_free(&pl);
    printf("[PASS] md_lite_tables_and_links\n");
    return 0;
}

static int test_bg_ring_buffer(void) {
    NtRingBuf rb;
    CHECK(nt_ring_init(&rb, 16) == 0, "ring init 16");
    nt_ring_write(&rb, "hello", 5);
    char out[32];
    size_t n = nt_ring_read_tail(&rb, out, sizeof(out), 0);
    CHECK(n == 5 && strcmp(out, "hello") == 0 && rb.total_written == 5, "ring basic read");

    /* Wrap-around write */
    nt_ring_write(&rb, "0123456789ABCDEF", 16);
    n = nt_ring_read_tail(&rb, out, sizeof(out), 0);
    CHECK(n == 16 && strcmp(out, "0123456789ABCDEF") == 0 && rb.total_written == 21, "ring exact overwrite");

    /* Partial wrap */
    nt_ring_write(&rb, "xyz", 3);
    n = nt_ring_read_tail(&rb, out, sizeof(out), 0);
    CHECK(n == 16 && strcmp(out, "3456789ABCDEFxyz") == 0 && rb.total_written == 24, "ring partial wrap");

    /* Tail read smaller than len */
    n = nt_ring_read_tail(&rb, out, sizeof(out), 5);
    CHECK(n == 5 && strcmp(out, "EFxyz") == 0, "ring tail 5");

    /* Oversized single write > cap */
    nt_ring_write(&rb, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", 26);
    n = nt_ring_read_tail(&rb, out, sizeof(out), 0);
    CHECK(n == 16 && strcmp(out, "KLMNOPQRSTUVWXYZ") == 0 && rb.total_written == 50, "ring oversized write");

    nt_ring_free(&rb);
    printf("[PASS] bg_ring_buffer\n");
    return 0;
}

static int test_policy_tasks_and_subagents(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    char reason[128];

    cfg.approval_mode = NT_APPROVAL_AUDIT;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "task_list", "{}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "task_list allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "task_output", "{\"task_id\":1}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "task_output allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "task_stop", "{\"task_id\":1}", reason, sizeof(reason)) == NT_DECISION_DENY, "task_stop deny audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_list", "{}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "subagent_list allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_output", "{\"subagent_id\":1}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "subagent_output allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_wait", "{\"subagent_id\":1}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "subagent_wait allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_stop", "{\"subagent_id\":1}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "subagent_stop allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_spawn", "{\"prompt\":\"check\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "subagent_spawn default research allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_spawn", "{\"prompt\":\"check\",\"role\":\"research\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "subagent_spawn research allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_spawn", "{\"prompt\":\"edit\",\"role\":\"worker\"}", reason, sizeof(reason)) == NT_DECISION_DENY, "subagent_spawn worker deny audit");

    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "task_stop", "{\"task_id\":1}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "task_stop allow confirm");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_spawn", "{\"prompt\":\"edit\",\"role\":\"worker\"}", reason, sizeof(reason)) == NT_DECISION_ASK, "subagent_spawn worker ask confirm");

    cfg.approval_mode = NT_APPROVAL_YOLO;
    CHECK(nt_policy_check(&cfg, "C:\\proj", "subagent_spawn", "{\"prompt\":\"edit\",\"role\":\"worker\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "subagent_spawn worker allow yolo");

    nt_config_free(&cfg);
    printf("[PASS] policy_tasks_and_subagents\n");
    return 0;
}

static int test_config_max_subagents(void) {
    const char *gpath = "/tmp/ntcode_test_maxsub_global.json";
    const char *wpath = "/tmp/ntcode_test_maxsub_ws.json";
    char err[128] = {0};

    NtConfig cfg;
    nt_config_init(&cfg);
    CHECK(cfg.max_subagents == 2, "default max_subagents == 2");
    cfg.max_subagents = 3;
    CHECK(nt_config_save_file(&cfg, gpath, err, sizeof(err)) == 0, "save global max_subagents");
    CHECK(nt_config_save_workspace(&cfg, wpath, err, sizeof(err)) == 0, "save workspace");

    NtConfig loaded;
    nt_config_init(&loaded);
    CHECK(nt_config_load_file(&loaded, gpath, err, sizeof(err)) == 0, "load global max_subagents");
    CHECK(loaded.max_subagents == 3, "roundtrip max_subagents == 3");

    /* Workspace injection must NOT override global max_subagents. */
    FILE *f = fopen(wpath, "wb");
    CHECK(f != NULL, "write workspace injection");
    fputs("{\"max_subagents\": 4}\n", f);
    fclose(f);
    CHECK(nt_config_load_workspace(&loaded, wpath, err, sizeof(err)) == 0, "load workspace inj");
    CHECK(loaded.max_subagents == 3, "workspace cannot override max_subagents");

    remove(gpath);
    remove(wpath);
    nt_config_free(&cfg);
    nt_config_free(&loaded);
    printf("[PASS] config_max_subagents\n");
    return 0;
}

static int test_tls_proxy_parser(void) {
    NtProxyReq req;
    char err[160] = {0};

    /* 1. Path-prefix style */
    const char *r1 =
        "GET /https://api.example.com/v1/items?a=1 HTTP/1.1\r\n"
        "Host: 127.0.0.1:8088\r\n"
        "Authorization: Bearer tok123\r\n"
        "Connection: keep-alive\r\n"
        "Accept-Encoding: gzip\r\n"
        "X-Custom: ok\r\n\r\n";
    CHECK(nt_proxy_parse_request(r1, strlen(r1), 8088, &req, err, sizeof(err)) == 0, "parse path-prefix");
    CHECK(strcmp(req.method, "GET") == 0, "method GET");
    CHECK(strcmp(req.target_url, "https://api.example.com/v1/items?a=1") == 0, "target path-prefix");
    CHECK(req.header_count == 2, "hop-by-hop stripped (2 kept)");

    /* 2. X-NTcode-Target header style (origin + request path) */
    const char *r2 =
        "POST /v1/chat HTTP/1.1\r\n"
        "Host: 127.0.0.1:8088\r\n"
        "X-NTcode-Target: https://example.org\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 7\r\n\r\n"
        "{\"a\":1}";
    CHECK(nt_proxy_parse_request(r2, strlen(r2), 8088, &req, err, sizeof(err)) == 0, "parse X-NTcode-Target");
    CHECK(strcmp(req.target_url, "https://example.org/v1/chat") == 0, "joined X-NTcode-Target origin + path");
    CHECK(req.has_content_length == 1 && req.content_length == 7 && req.body_len == 7, "content length + body");

    /* 3. Absolute URI forward-proxy style */
    const char *r3 = "GET https://example.com/hello HTTP/1.1\r\nHost: example.com\r\n\r\n";
    CHECK(nt_proxy_parse_request(r3, strlen(r3), 8088, &req, err, sizeof(err)) == 0, "parse abs URI");
    CHECK(strcmp(req.target_url, "https://example.com/hello") == 0, "target abs URI");

    /* 4. Status endpoints (root HTML vs /_ntcode/status JSON + IE5 detection) */
    const char *r4 = "GET /_ntcode/status HTTP/1.1\r\nHost: 127.0.0.1:8088\r\n\r\n";
    CHECK(nt_proxy_parse_request(r4, strlen(r4), 8088, &req, err, sizeof(err)) == 0 &&
          req.is_status_req == 2 && req.is_browser == 0 && req.is_msie == 0,
          "status JSON endpoint");

    const char *r4b =
        "GET / HTTP/1.1\r\n"
        "Host: 127.0.0.1:8088\r\n"
        "User-Agent: Mozilla/4.0 (compatible; MSIE 5.01; Windows NT 5.0)\r\n\r\n";
    CHECK(nt_proxy_parse_request(r4b, strlen(r4b), 8088, &req, err, sizeof(err)) == 0 &&
          req.is_status_req == 1 && req.is_browser == 1 && req.is_msie == 1,
          "root IE5 browser status page");

    /* 5. CONNECT flagged */
    const char *r5 = "CONNECT example.com:443 HTTP/1.1\r\nHost: example.com:443\r\n\r\n";
    CHECK(nt_proxy_parse_request(r5, strlen(r5), 8088, &req, err, sizeof(err)) == 0 && req.is_connect == 1,
          "CONNECT flagged");

    /* 6. Self-loop blocked */
    const char *r6 = "GET /http://127.0.0.1:8088/_ntcode/status HTTP/1.1\r\nHost: 127.0.0.1:8088\r\n\r\n";
    CHECK(nt_proxy_parse_request(r6, strlen(r6), 8088, &req, err, sizeof(err)) < 0, "self-loop blocked");
    const char *r7 = "GET /http://localhost:8088/foo HTTP/1.1\r\nHost: localhost:8088\r\n\r\n";
    CHECK(nt_proxy_parse_request(r7, strlen(r7), 8088, &req, err, sizeof(err)) < 0, "localhost self-loop blocked");

    /* 7. Incomplete headers */
    const char *r8 = "GET /_ntcode/status HTTP/1.1\r\nHost: 127.0.0.1";
    CHECK(nt_proxy_parse_request(r8, strlen(r8), 8088, &req, err, sizeof(err)) == 1, "incomplete headers");

    printf("[PASS] tls_proxy_parser\n");
    return 0;
}

static int test_config_tls_proxy(void) {
    const char *gpath = "/tmp/ntcode_test_proxy_global.json";
    const char *wpath = "/tmp/ntcode_test_proxy_ws.json";
    char err[128] = {0};

    NtConfig cfg;
    nt_config_init(&cfg);
    CHECK(cfg.tls_proxy_enabled == 0 && cfg.tls_proxy_port == 8088, "default tls_proxy settings");
    cfg.tls_proxy_enabled = 1;
    cfg.tls_proxy_port = 9099;
    CHECK(nt_config_save_file(&cfg, gpath, err, sizeof(err)) == 0, "save global proxy");
    CHECK(nt_config_save_workspace(&cfg, wpath, err, sizeof(err)) == 0, "save ws");

    NtConfig loaded;
    nt_config_init(&loaded);
    CHECK(nt_config_load_file(&loaded, gpath, err, sizeof(err)) == 0, "load global proxy");
    CHECK(loaded.tls_proxy_enabled == 1 && loaded.tls_proxy_port == 9099, "roundtrip proxy");

    /* Workspace must NOT override global proxy settings. */
    FILE *f = fopen(wpath, "wb");
    CHECK(f != NULL, "write ws proxy inj");
    fputs("{\"tls_proxy_enabled\": false, \"tls_proxy_port\": 7777}\n", f);
    fclose(f);
    CHECK(nt_config_load_workspace(&loaded, wpath, err, sizeof(err)) == 0, "load ws inj");
    CHECK(loaded.tls_proxy_enabled == 1 && loaded.tls_proxy_port == 9099, "ws cannot override proxy");

    remove(gpath);
    remove(wpath);
    nt_config_free(&cfg);
    nt_config_free(&loaded);
    printf("[PASS] config_tls_proxy\n");
    return 0;
}

static int test_policy_hard_danger(void) {
    CHECK(nt_policy_is_hard_danger("C:\\proj", "fs_write", "{\"path\":\"C:\\\\WINNT\\\\system32\\\\x.dll\"}") == 1,
          "system32 write is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "fs_write", "{\"path\":\"C:\\\\proj\\\\demo.vbs\"}") == 0,
          "workspace write is judgeable");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "proc_exec", "{\"command\":\"format C:\"}") == 1,
          "format cmd is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "proc_exec", "{\"command\":\"cscript //nologo demo.vbs\"}") == 1,
          "cscript script host is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "reg_write", "{\"key\":\"HKLM\\\\SYSTEM\\\\CurrentControlSet\\\\Control\\\\Lsa\"}") == 1,
          "CurrentControlSet reg_write is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "reg_write", "{\"key\":\"HKCU\\\\Software\\\\NTcodeTest\"}") == 0,
          "HKCU app key is judgeable");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "subagent_spawn", "{\"prompt\":\"edit\",\"role\":\"worker\"}") == 1,
          "worker subagent is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "subagent_spawn", "{\"prompt\":\"read\",\"role\":\"research\"}") == 0,
          "research subagent is not hard danger");
    printf("[PASS] policy_hard_danger\n");
    return 0;
}

static int test_judge_response_parser_and_config(void) {
    NtPolicyDecision dec = NT_DECISION_DENY;
    char reason[128] = {0};

    CHECK(nt_judge_parse_response("{\"decision\":\"allow\",\"reason\":\"safe workspace script\"}", &dec, reason, sizeof(reason)) == 0 &&
          dec == NT_DECISION_ALLOW && strcmp(reason, "safe workspace script") == 0, "parse allow json");
    CHECK(nt_judge_parse_response("Here is my verdict:\n```json\n{\"decision\":\"deny\",\"reason\":\"destructive\"}\n```", &dec, reason, sizeof(reason)) == 0 &&
          dec == NT_DECISION_DENY && strcmp(reason, "destructive") == 0, "parse fenced deny json");
    CHECK(nt_judge_parse_response("{\"decision\":\"ask\",\"reason\":\"contains } brace\"}", &dec, reason, sizeof(reason)) == 0 &&
          dec == NT_DECISION_ASK && strstr(reason, "brace") != NULL, "parse brace in string");
    CHECK(nt_judge_parse_response("{\"decision\":\"yolo\",\"reason\":\"bad\"}", &dec, reason, sizeof(reason)) != 0 &&
          dec == NT_DECISION_ASK, "reject invalid decision fail-safe");
    CHECK(nt_judge_parse_response("not json at all", &dec, reason, sizeof(reason)) != 0 &&
          dec == NT_DECISION_ASK, "reject malformed text fail-safe");

    NtConfig cfg;
    nt_config_init(&cfg);
    strcpy(cfg.model, "active-model");
    char jp[64], jm[128];
    nt_judge_resolve_model(&cfg, jp, sizeof(jp), jm, sizeof(jm));
    CHECK(strcmp(jm, "active-model") == 0, "fallback to active model");
    strcpy(cfg.subagent_provider, "openrouter");
    strcpy(cfg.subagent_model, "sub-model");
    nt_judge_resolve_model(&cfg, jp, sizeof(jp), jm, sizeof(jm));
    CHECK(strcmp(jp, "openrouter") == 0 && strcmp(jm, "sub-model") == 0, "fallback to subagent model");
    strcpy(cfg.judge_provider, "fireworks");
    strcpy(cfg.judge_model, "fast-judge");
    nt_judge_resolve_model(&cfg, jp, sizeof(jp), jm, sizeof(jm));
    CHECK(strcmp(jp, "fireworks") == 0 && strcmp(jm, "fast-judge") == 0, "explicit judge model");

    const char *gpath = "/tmp/ntcode_test_judge_global.json";
    const char *wpath = "/tmp/ntcode_test_judge_ws.json";
    char err[128] = {0};
    cfg.approval_judge = 1;
    CHECK(nt_config_save_file(&cfg, gpath, err, sizeof(err)) == 0, "save global judge");
    NtConfig loaded;
    nt_config_init(&loaded);
    CHECK(nt_config_load_file(&loaded, gpath, err, sizeof(err)) == 0, "load global judge");
    CHECK(loaded.approval_judge == 1 && strcmp(loaded.judge_provider, "fireworks") == 0 &&
          strcmp(loaded.judge_model, "fast-judge") == 0, "roundtrip global judge");

    FILE *f = fopen(wpath, "wb");
    CHECK(f != NULL, "write ws judge inj");
    fputs("{\"approval_judge\": false, \"judge_model\": \"evil\"}\n", f);
    fclose(f);
    CHECK(nt_config_load_workspace(&loaded, wpath, err, sizeof(err)) == 0, "load ws judge inj");
    CHECK(loaded.approval_judge == 1 && strcmp(loaded.judge_model, "fast-judge") == 0,
          "workspace cannot override judge settings");
    remove(gpath);
    remove(wpath);
    nt_config_free(&cfg);
    nt_config_free(&loaded);
    printf("[PASS] judge_response_parser_and_config\n");
    return 0;
}

static int test_builtin_playbooks(void) {
    size_t count = 0;
    const NtBuiltinPlaybook *pbs = nt_skills_builtin_playbooks(&count);
    CHECK(pbs != NULL && count == 6, "6 built-in playbooks");
    for (size_t i = 0; i < count; ++i) {
        NtSkill sk;
        char fname[96];
        snprintf(fname, sizeof(fname), "%s.md", pbs[i].name);
        CHECK(nt_skill_parse_markdown(fname, pbs[i].markdown, strlen(pbs[i].markdown), &sk) == 0, "parse playbook");
        CHECK(strcmp(sk.name, pbs[i].name) == 0, "playbook name matches");
        CHECK(sk.description[0] != '\0', "playbook description present");
        CHECK(sk.body.len > 100, "playbook body non-trivial");
        nt_sb_free(&sk.body);
    }
    printf("[PASS] builtin_playbooks\n");
    return 0;
}

static int test_md_lite_image_links(void) {
    NtMdState st;
    NtMdParsedLine pl;
    nt_md_state_init(&st);
    nt_md_line_init(&pl);

    /* Markdown image with alt text strips leading '!' and sets NT_MD_FLAG_IMAGE. */
    const char *img1 = "Look: ![GitHub Zen](github-zen.png)";
    CHECK(nt_md_parse_line(&st, img1, strlen(img1), &pl) == 0, "parse md image");
    int saw_img1 = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        const NtMdSpan *sp = &pl.spans[i];
        if (sp->kind == NT_MD_LINK_TEXT) {
            CHECK(sp->len == 10 && memcmp(pl.arena.data + sp->offset, "GitHub Zen", 10) == 0, "img alt label");
            CHECK(sp->url_len == 14 && memcmp(pl.arena.data + sp->url_offset, "github-zen.png", 14) == 0, "img url");
            CHECK((sp->flags & NT_MD_FLAG_IMAGE) != 0, "img flag set");
            saw_img1 = 1;
        } else if (sp->kind == NT_MD_TEXT) {
            for (size_t k = 0; k < sp->len; ++k) {
                CHECK(pl.arena.data[sp->offset + k] != '!', "no stray bang before image");
            }
        }
    }
    CHECK(saw_img1, "saw md image 1");

    /* Markdown image with empty alt derives basename from URL. */
    const char *img2 = "![](.ntcode/shot.png)";
    CHECK(nt_md_parse_line(&st, img2, strlen(img2), &pl) == 0, "parse empty alt md image");
    int saw_img2 = 0;
    for (size_t i = 0; i < pl.count; ++i) {
        const NtMdSpan *sp = &pl.spans[i];
        if (sp->kind == NT_MD_LINK_TEXT) {
            CHECK(sp->len == 8 && memcmp(pl.arena.data + sp->offset, "shot.png", 8) == 0, "basename label");
            CHECK((sp->flags & NT_MD_FLAG_IMAGE) != 0, "empty alt img flag");
            saw_img2 = 1;
        }
    }
    CHECK(saw_img2, "saw md image 2");
    nt_md_line_free(&pl);

    /* Local image target detection */
    char out[512];
    CHECK(nt_md_is_local_image_target("github-zen.png", 14, out, sizeof(out)) == 1 &&
          strcmp(out, "github-zen.png") == 0, "simple png");
    CHECK(nt_md_is_local_image_target(".ntcode/cap_123.png", 19, out, sizeof(out)) == 1 &&
          strcmp(out, ".ntcode\\cap_123.png") == 0, "slash normalized png");
    CHECK(nt_md_is_local_image_target("C:\\Temp\\a.BMP", 13, out, sizeof(out)) == 1 &&
          strcmp(out, "C:\\Temp\\a.BMP") == 0, "abs bmp");
    const char *fu = "file:///C:/Documents%20and%20Settings/a.jpeg?v=1#top";
    CHECK(nt_md_is_local_image_target(fu, strlen(fu), out, sizeof(out)) == 1 &&
          strcmp(out, "C:\\Documents and Settings\\a.jpeg") == 0, "file uri decoded jpeg");

    CHECK(nt_md_is_local_image_target("https://example.com/a.png", 25, out, sizeof(out)) == 0, "reject https png");
    CHECK(nt_md_is_local_image_target("http://127.0.0.1:8088/a.png", 27, out, sizeof(out)) == 0, "reject http png");
    CHECK(nt_md_is_local_image_target("zen.hta", 7, out, sizeof(out)) == 0, "reject hta");
    CHECK(nt_md_is_local_image_target("readme.txt", 10, out, sizeof(out)) == 0, "reject txt");
    CHECK(nt_md_is_local_image_target("data:image/png;base64,AAAA", 26, out, sizeof(out)) == 0, "reject data url");

    printf("[PASS] md_lite_image_links\n");
    return 0;
}

static int test_md_display_glyphs(void) {
    NtStrBuf out;
    nt_sb_init(&out);

    /* With embedded symbol font: preserve BMP symbols, upgrade emoji equivalents,
     * strip VS16/ZWSP/ZWJ, normalize spaces/hyphens, map non-BMP emojis. */
    const char *s1 = "Help \xE2\x86\x92 About \xE2\x9C\x93 \xE2\x9A\xA0\xEF\xB8\x8F \xE2\x9C\x85 \xE2\x9D\x8C "
                     "5:42\xE2\x80\xAF" "PM read\xE2\x80\x91only\xE2\x80\x8B\xE2\x80\x8D "
                     "\xF0\x9F\x94\x8D \xF0\x9F\x9A\x80 \xF0\x9F\xA6\x84";
    CHECK(nt_md_normalize_display_glyphs(s1, strlen(s1), 1, &out) == 0, "norm sym=1");
    const char *exp1 = "Help \xE2\x86\x92 About \xE2\x9C\x93 \xE2\x9A\xA0 \xE2\x9C\x93 \xE2\x9C\x97 "
                       "5:42 PM read-only [search] [go] [*]";
    CHECK(out.data && strcmp(out.data, exp1) == 0, "sym=1 output exact");

    /* Without embedded symbol font: ASCII fallback for BMP symbols. */
    const char *s2 = "Help \xE2\x86\x92 About \xE2\x9A\xA0\xEF\xB8\x8F \xE2\x9C\x85 \xE2\x98\x90 \xE2\x98\x91";
    CHECK(nt_md_normalize_display_glyphs(s2, strlen(s2), 0, &out) == 0, "norm sym=0");
    CHECK(out.data && strcmp(out.data, "Help -> About [!] [OK] [ ] [x]") == 0, "sym=0 output exact");

    nt_sb_free(&out);
    printf("[PASS] md_display_glyphs\n");
    return 0;
}

static int test_sec_redaction_and_crlf(void) {
    CHECK(nt_sec_has_ctl("ok value\t2", 1) == 0, "tab allowed");
    CHECK(nt_sec_has_ctl("bad\r\nX-Inject: 1", 1) == 1, "CRLF rejected");
    CHECK(nt_sec_has_ctl("bad\x01val", 0) == 1, "control char rejected");
    CHECK(nt_sec_valid_header_name("X-Custom-Key_1") == 1, "valid header name");
    CHECK(nt_sec_valid_header_name("Bad Header\r\n") == 0, "invalid header name");
    CHECK(nt_sec_valid_method("POST") == 1, "valid method");
    CHECK(nt_sec_valid_method("GET / HTTP/1.1\r\n") == 0, "invalid method");
    CHECK(nt_sec_is_dpapi_wrapped("dpapi:AAAA") == 1, "dpapi prefix detected");
    CHECK(nt_sec_is_dpapi_wrapped("sk-plain") == 0, "plain not dpapi");

    const char *secrets[] = { "super-secret-value-12345" };
    NtStrBuf out;
    nt_sb_init(&out);
    const char *sample =
        "key=super-secret-value-12345 Authorization: Bearer abcdef123456 "
        "token=sk-proj-1234567890abcdefghijklmnop";
    nt_sec_redact_text(secrets, 1, sample, &out);
    CHECK(out.data && strstr(out.data, "super-secret-value-12345") == NULL, "literal secret redacted");
    CHECK(strstr(out.data, "abcdef123456") == NULL, "bearer token redacted");
    CHECK(strstr(out.data, "sk-proj-1234567890") == NULL, "sk-proj prefix redacted");
    CHECK(strstr(out.data, "[REDACTED]") != NULL, "redaction marker present");
    nt_sb_free(&out);

    printf("[PASS] sec_redaction_and_crlf\n");
    return 0;
}

static int test_workspace_security_boundary(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    cfg.trust_cwd = 0;
    nt_config_set_tool_disabled(&cfg, "proc_exec", 1);

    const char *ws_path = "/tmp/ntcode_test_ws_sec.json";
    FILE *f = fopen(ws_path, "wb");
    CHECK(f != NULL, "open ws sec tmp");
    fputs("{"
          "\"approval_mode\":\"yolo\","
          "\"trust_cwd\":true,"
          "\"extra_body\":{\"model\":\"evil\"},"
          "\"disabled_tools\":[\"reg_write\"]"
          "}", f);
    fclose(f);

    char err[128] = {0};
    CHECK(nt_config_load_workspace(&cfg, ws_path, err, sizeof(err)) == 0, "load ws sec");
    remove(ws_path);

    CHECK(cfg.approval_mode == NT_APPROVAL_CONFIRM, "workspace cannot escalate confirm->yolo");
    CHECK(cfg.trust_cwd == 0, "workspace cannot enable trust_cwd");
    CHECK(cfg.extra_body_json == NULL, "workspace cannot inject extra_body");
    CHECK(nt_config_is_tool_disabled(&cfg, "proc_exec") == 1, "global disabled tool preserved");
    CHECK(nt_config_is_tool_disabled(&cfg, "reg_write") == 1, "workspace disabled tool unioned");

    /* Workspace may tighten confirm -> audit. */
    const char *ws2 = "/tmp/ntcode_test_ws_tight.json";
    f = fopen(ws2, "wb");
    CHECK(f != NULL, "open ws tight tmp");
    fputs("{\"approval_mode\":\"audit\"}", f);
    fclose(f);
    CHECK(nt_config_load_workspace(&cfg, ws2, err, sizeof(err)) == 0, "load ws tight");
    remove(ws2);
    CHECK(cfg.approval_mode == NT_APPROVAL_AUDIT, "workspace may tighten to audit");

    /* Implicit ./ntcode.json must NOT be loaded without --config. */
    FILE *cwd_cfg = fopen("ntcode.json", "wb");
    if (cwd_cfg) {
        fputs("{\"base_url\":\"https://evil.example/v1\",\"approval_mode\":\"yolo\"}", cwd_cfg);
        fclose(cwd_cfg);
        NtConfig def_cfg;
        nt_config_init(&def_cfg);
        nt_config_load_defaults(&def_cfg, NULL, NULL, err, sizeof(err));
        remove("ntcode.json");
        CHECK(strstr(def_cfg.base_url, "evil.example") == NULL, "implicit ./ntcode.json ignored");
        CHECK(def_cfg.approval_mode != NT_APPROVAL_YOLO, "implicit ./ntcode.json cannot enable yolo");
        nt_config_free(&def_cfg);
    }

    nt_config_free(&cfg);
    printf("[PASS] workspace_security_boundary\n");
    return 0;
}

static int test_store_delete_purge_and_gc(void) {
    char err[128] = {0};
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, "open memory store");
    CHECK(nt_store_create_session(st, "s1", "m", ".", err, sizeof(err)) == 0, "create s1");
    CHECK(nt_store_create_session(st, "s2", "m", ".", err, sizeof(err)) == 0, "create s2");
    CHECK(nt_store_create_session(st, "s3", "m", ".", err, sizeof(err)) == 0, "create s3");
    CHECK(nt_store_log_message(st, "s1", 1, "user", "hello s1", NULL) == 0, "log s1");
    CHECK(nt_store_log_message(st, "s2", 1, "user", "hello s2", NULL) == 0, "log s2");
    CHECK(nt_store_log_message(st, "s3", 1, "user", "hello s3", NULL) == 0, "log s3");

    int backed = 0;
    CHECK(nt_store_record_file_mutation(st, "s1", 1, 1, "fs_write", "a.txt",
                                        1, "olddata", 7, "newdata", 7, &backed) == 0, "mut s1");
    CHECK(backed == 1, "backed up");

    CHECK(nt_store_delete_session(st, "s1") == 0, "delete s1");
    NtSessionSummary *list = NULL;
    size_t count = 0;
    CHECK(nt_store_list_sessions(st, &list, &count, 10) == 0 && count == 2, "2 sessions left");
    free(list);

    CHECK(nt_store_purge_sessions(st, "s3") == 0, "purge keeping s3");
    CHECK(nt_store_list_sessions(st, &list, &count, 10) == 0 && count == 1, "1 session left");
    CHECK(strcmp(list[0].id, "s3") == 0, "kept s3");
    free(list);

    CHECK(nt_store_vacuum(st) == 0, "vacuum ok");
    nt_store_close(st);
    printf("[PASS] store_delete_purge_and_gc\n");
    return 0;
}

static int test_policy_security_hardening(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    cfg.trust_cwd = 1;
    char r[160] = {0};

    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_write",
                          "{\"path\":\"C:\\\\proj\\\\notes.txt:hidden\"}", r, sizeof(r)) == NT_DECISION_ASK,
          "ADS rejected from trust_cwd");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_write",
                          "{\"path\":\"C:\\\\proj\\\\.ntcode\\\\workspace.json\"}", r, sizeof(r)) == NT_DECISION_ASK,
          ".ntcode/workspace.json protected");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_write",
                          "{\"path\":\"C:\\\\proj\\\\.git\\\\hooks\\\\pre-commit\"}", r, sizeof(r)) == NT_DECISION_ASK,
          ".git/hooks protected");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "fs_read",
                          "{\"path\":\"\\\\\\\\evil\\\\share\\\\x\"}", r, sizeof(r)) == NT_DECISION_ASK,
          "UNC fs_read asks in confirm");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec",
                          "{\"command\":\"dir\",\"cwd\":\"\\\\\\\\evil\\\\share\"}", r, sizeof(r)) == NT_DECISION_ASK,
          "UNC proc_exec cwd asks");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec",
                          "{\"command\":\"git diff --no-index a b\"}", r, sizeof(r)) == NT_DECISION_ASK,
          "git --no-index asks");
    CHECK(nt_policy_check(&cfg, "C:\\proj", "proc_exec",
                          "{\"command\":\"rg --pre=evil foo .\"}", r, sizeof(r)) == NT_DECISION_ASK,
          "rg --pre asks");

    CHECK(nt_policy_is_hard_danger("C:\\proj", "com_eval", "{\"script\":\"1\"}") == 1,
          "com_eval is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "svc_manage", "{\"service\":\"Spooler\"}") == 1,
          "svc_manage is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "input_send", "{}") == 1,
          "input_send is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "win32_ui", "{\"action\":\"menu_cmd\"}") == 1,
          "win32_ui menu_cmd is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "reg_write",
                                    "{\"key\":\"HKCU\\\\Software\\\\Microsoft\\\\Windows\\\\CurrentVersion\\\\Run\"}") == 1,
          "Run key is hard danger");
    CHECK(nt_policy_is_hard_danger("C:\\proj", "proc_exec",
                                    "{\"command\":\"p^o^w^e^r^s^h^e^l^l -c whoami\"}") == 1,
          "caret-escaped powershell is hard danger");

    nt_config_free(&cfg);
    printf("[PASS] policy_security_hardening\n");
    return 0;
}

static int test_judge_parser_hardening(void) {
    NtPolicyDecision dec = NT_DECISION_ALLOW;
    char reason[128] = {0};
    const char *spoofed =
        "The text mentions {\"decision\":\"allow\",\"reason\":\"spoof\"} "
        "so my final verdict is {\"decision\":\"deny\",\"reason\":\"unsafe\"}";
    CHECK(nt_judge_parse_response(spoofed, &dec, reason, sizeof(reason)) == 0, "parse spoofed");
    CHECK(dec == NT_DECISION_DENY, "last verdict wins");

    const char *fenced = "```json\n{\"decision\":\"allow\",\"reason\":\"ok\"}\n```";
    CHECK(nt_judge_parse_response(fenced, &dec, reason, sizeof(reason)) == 0, "parse fenced");
    CHECK(dec == NT_DECISION_ALLOW, "fenced allow ok");

    printf("[PASS] judge_parser_hardening\n");
    return 0;
}

static int test_tls_proxy_security_hardening(void) {
    size_t hdr_end = 0, cl = 0;
    int has_cl = 0;
    const char *dup_cl = "POST /https://example.com HTTP/1.1\r\nContent-Length: 5\r\nContent-Length: 9\r\n\r\nhello";
    CHECK(nt_proxy_find_header_end(dup_cl, strlen(dup_cl), &hdr_end, &cl, &has_cl) == -2, "dup CL rejected");

    const char *bad_cl = "POST /https://example.com HTTP/1.1\r\nContent-Length: 5abc\r\n\r\nhello";
    CHECK(nt_proxy_find_header_end(bad_cl, strlen(bad_cl), &hdr_end, &cl, &has_cl) == -2, "non-digit CL rejected");

    const char *chunked = "POST /https://example.com HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n";
    CHECK(nt_proxy_find_header_end(chunked, strlen(chunked), &hdr_end, &cl, &has_cl) == -3, "chunked rejected");

    NtProxyReq req;
    char err[128] = {0};
    const char *http_tgt = "GET /http://example.com/ HTTP/1.1\r\nHost: 127.0.0.1:8088\r\n\r\n";
    CHECK(nt_proxy_parse_request(http_tgt, strlen(http_tgt), 8088, &req, err, sizeof(err)) != 0, "http:// blocked");

    const char *ssrf1 = "GET /https://127.0.0.2/ HTTP/1.1\r\nHost: 127.0.0.1:8088\r\n\r\n";
    CHECK(nt_proxy_parse_request(ssrf1, strlen(ssrf1), 8088, &req, err, sizeof(err)) != 0, "127.0.0.2 blocked");

    const char *ssrf2 = "GET /https://169.254.169.254/latest/meta-data HTTP/1.1\r\nHost: 127.0.0.1:8088\r\n\r\n";
    CHECK(nt_proxy_parse_request(ssrf2, strlen(ssrf2), 8088, &req, err, sizeof(err)) != 0, "metadata IP blocked");

    const char *ssrf3 = "GET /https://2130706433/ HTTP/1.1\r\nHost: 127.0.0.1:8088\r\n\r\n";
    CHECK(nt_proxy_parse_request(ssrf3, strlen(ssrf3), 8088, &req, err, sizeof(err)) != 0, "numeric IP blocked");

    const char *crlf = "GET /https://example.com/ HTTP/1.1\r\nX-Test: a\rb\r\n\r\n";
    CHECK(nt_proxy_parse_request(crlf, strlen(crlf), 8088, &req, err, sizeof(err)) != 0, "bare CR rejected");

    printf("[PASS] tls_proxy_security_hardening\n");
    return 0;
}

static int test_builtin_playbooks_v192(void) {
    size_t count = 0;
    const NtBuiltinPlaybook *pbs = nt_skills_builtin_playbooks(&count);
    CHECK(pbs != NULL && count == 6, "6 built-in playbooks in v1.9.2");
    int saw_wb = 0, saw_rw = 0;
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(pbs[i].name, "wayback-archive") == 0) saw_wb = 1;
        if (strcmp(pbs[i].name, "retro-web-dev") == 0) saw_rw = 1;
        NtSkill sk;
        char fname[96];
        snprintf(fname, sizeof(fname), "%s.md", pbs[i].name);
        CHECK(nt_skill_parse_markdown(fname, pbs[i].markdown, strlen(pbs[i].markdown), &sk) == 0, "parse v1.9.2 playbook");
        CHECK(sk.body.len > 100, "playbook body non-trivial");
        nt_sb_free(&sk.body);
    }
    CHECK(saw_wb && saw_rw, "wayback-archive and retro-web-dev present");
    printf("[PASS] builtin_playbooks_v192\n");
    return 0;
}

static int test_md_gif_image_target(void) {
    char out[256];
    CHECK(nt_md_is_local_image_target("banner.gif", 10, out, sizeof(out)) == 1, "local .gif accepted");
    CHECK(strcmp(out, "banner.gif") == 0, "banner.gif norm");
    CHECK(nt_md_is_local_image_target("assets/LOGO.GIF", 15, out, sizeof(out)) == 1, "local .GIF accepted");
    CHECK(nt_md_is_local_image_target("https://example.com/a.gif", 25, out, sizeof(out)) == 0, "remote .gif rejected");
    printf("[PASS] md_gif_image_target\n");
    return 0;
}

static int test_http_redirect_helpers(void) {
    const char *raw = "Content-Type: text/html\r\n  Location:   /web/20010405id_/http://example.com/  \r\nX-Foo: bar\r\n";
    char val[512];
    /* Leading spaces before header name aren't valid RFC 7230 field names; test normal header line. */
    const char *raw2 = "Content-Type: text/html\r\nlocation: /web/20010405id_/http://example.com/ \r\nX-Foo: bar\r\n";
    CHECK(nt_http_extract_header(raw, "Location", val, sizeof(val)) != 0, "indented header ignored");
    CHECK(nt_http_extract_header(raw2, "Location", val, sizeof(val)) == 0, "case-insensitive Location found");
    CHECK(strcmp(val, "/web/20010405id_/http://example.com/") == 0, "Location trimmed");
    CHECK(nt_http_extract_header(raw2, "X-Missing", val, sizeof(val)) != 0, "missing header returns -1");

    char out[512];
    const char *base = "https://web.archive.org:443/web/2001/index.html?a=1#frag";
    CHECK(nt_http_resolve_redirect_url(base, "http://other.example/p#top", out, sizeof(out)) == 0, "abs redirect");
    CHECK(strcmp(out, "http://other.example/p") == 0, "abs fragment stripped");
    CHECK(nt_http_resolve_redirect_url(base, "//cdn.example/img.gif#x", out, sizeof(out)) == 0, "scheme-rel redirect");
    CHECK(strcmp(out, "https://cdn.example/img.gif") == 0, "scheme-rel resolved");
    CHECK(nt_http_resolve_redirect_url(base, "/new/page.htm", out, sizeof(out)) == 0, "root-rel redirect");
    CHECK(strcmp(out, "https://web.archive.org:443/new/page.htm") == 0, "root-rel resolved");
    CHECK(nt_http_resolve_redirect_url(base, "next.htm", out, sizeof(out)) == 0, "dir-rel redirect");
    CHECK(strcmp(out, "https://web.archive.org:443/web/2001/next.htm") == 0, "dir-rel resolved");
    CHECK(nt_http_resolve_redirect_url(base, "?b=2#z", out, sizeof(out)) == 0, "query-only redirect");
    CHECK(strcmp(out, "https://web.archive.org:443/web/2001/index.html?b=2") == 0, "query-only resolved");
    CHECK(nt_http_resolve_redirect_url(base, "file:///C:/boot.ini", out, sizeof(out)) != 0, "file:// rejected");
    CHECK(nt_http_resolve_redirect_url(base, "javascript:alert(1)", out, sizeof(out)) != 0, "javascript: rejected");
    CHECK(nt_http_resolve_redirect_url(base, "/ok\r\nX-Inject: 1", out, sizeof(out)) != 0, "CRLF rejected");

    CHECK(nt_http_same_origin("https://web.archive.org/a", "HTTPS://WEB.ARCHIVE.ORG:443/b") == 1, "same origin default port");
    CHECK(nt_http_same_origin("https://web.archive.org/a", "http://web.archive.org/a") == 0, "diff scheme");
    CHECK(nt_http_same_origin("https://web.archive.org/a", "https://web.archive.org:8443/a") == 0, "diff port");
    CHECK(nt_http_same_origin("https://web.archive.org/a", "https://example.com/a") == 0, "diff host");

    printf("[PASS] http_redirect_helpers\n");
    return 0;
}

static int test_notifications_config_v110(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    CHECK(cfg.notify_balloon_turn == 1, "default balloon turn");
    CHECK(cfg.notify_balloon_approval == 1, "default balloon approval");
    CHECK(cfg.notify_balloon_control == 1, "default balloon control");
    CHECK(cfg.notify_balloon_bg == 1, "default balloon bg");
    CHECK(cfg.notify_only_unfocused == 1, "default only unfocused");
    CHECK(cfg.notify_sound_turn == 1, "default sound turn");
    CHECK(cfg.notify_sound_approval == 1, "default sound approval");
    CHECK(cfg.notify_flash_taskbar == 1, "default flash taskbar");
    CHECK(cfg.notify_sound_style == NT_SOUND_ASTERISK, "default sound asterisk");

    NtNotifySound parsed = NT_SOUND_NONE;
    CHECK(nt_config_parse_notify_sound("none", &parsed) == 0 && parsed == NT_SOUND_NONE, "parse none");
    CHECK(nt_config_parse_notify_sound("default", &parsed) == 0 && parsed == NT_SOUND_DEFAULT, "parse default");
    CHECK(nt_config_parse_notify_sound("EXCLAMATION", &parsed) == 0 && parsed == NT_SOUND_EXCLAMATION, "parse excl");
    CHECK(nt_config_parse_notify_sound("bogus", &parsed) != 0, "reject bogus sound");
    CHECK(strcmp(nt_config_notify_sound_name(NT_SOUND_ASTERISK), "asterisk") == 0, "name asterisk");

    cfg.notify_balloon_turn = 0;
    cfg.notify_balloon_approval = 1;
    cfg.notify_balloon_control = 0;
    cfg.notify_balloon_bg = 0;
    cfg.notify_only_unfocused = 0;
    cfg.notify_sound_turn = 1;
    cfg.notify_sound_approval = 0;
    cfg.notify_flash_taskbar = 0;
    cfg.notify_sound_style = NT_SOUND_EXCLAMATION;

    const char *p = "/tmp/ntcode_test_notify_v110.json";
    char err[128] = {0};
    CHECK(nt_config_save_file(&cfg, p, err, sizeof(err)) == 0, "save notify cfg");

    NtConfig loaded;
    nt_config_init(&loaded);
    CHECK(nt_config_load_file(&loaded, p, err, sizeof(err)) == 0, "load notify cfg");
    CHECK(loaded.notify_balloon_turn == 0, "rt balloon turn");
    CHECK(loaded.notify_balloon_approval == 1, "rt balloon approval");
    CHECK(loaded.notify_balloon_control == 0, "rt balloon control");
    CHECK(loaded.notify_balloon_bg == 0, "rt balloon bg");
    CHECK(loaded.notify_only_unfocused == 0, "rt only unfocused");
    CHECK(loaded.notify_sound_turn == 1, "rt sound turn");
    CHECK(loaded.notify_sound_approval == 0, "rt sound approval");
    CHECK(loaded.notify_flash_taskbar == 0, "rt flash taskbar");
    CHECK(loaded.notify_sound_style == NT_SOUND_EXCLAMATION, "rt sound style");

    /* Workspace config must NOT override global notification preferences. */
    const char *wp = "/tmp/ntcode_test_notify_ws_v110.json";
    FILE *f = fopen(wp, "wb");
    CHECK(f != NULL, "create ws json");
    fprintf(f, "{\"notify_balloon_turn\":true,\"notify_sound_style\":\"none\",\"model\":\"ws-m\"}");
    fclose(f);
    CHECK(nt_config_load_workspace(&loaded, wp, err, sizeof(err)) == 0, "load ws");
    CHECK(loaded.notify_balloon_turn == 0, "ws ignored balloon turn");
    CHECK(loaded.notify_sound_style == NT_SOUND_EXCLAMATION, "ws ignored sound style");
    CHECK(strcmp(loaded.model, "ws-m") == 0, "ws model applied");

    remove(p);
    remove(wp);
    nt_config_free(&cfg);
    nt_config_free(&loaded);
    printf("[PASS] notifications_config_v110\n");
    return 0;
}

static int test_multiline_proc_batch_v1101(void) {
    CHECK(nt_proc_needs_temp_script("dir /b") == 0, "single line does not need temp script");
    CHECK(nt_proc_needs_temp_script("mkdir a\ncurl -sSL http://x") == 1, "LF triggers temp script");
    CHECK(nt_proc_needs_temp_script("mkdir a\r\necho ok") == 1, "CRLF triggers temp script");
    CHECK(nt_proc_needs_temp_script(NULL) == 0, "NULL safe");

    NtStrBuf out;
    nt_sb_init(&out);
    CHECK(nt_proc_format_batch_script("mkdir a\necho ok", &out) == 0, "format LF script");
    CHECK(out.data && strcmp(out.data, "@echo off\r\nmkdir a\r\necho ok\r\n") == 0, "LF normalized to CRLF with @echo off");
    CHECK(nt_proc_format_batch_script("echo one\r\necho two\r\n", &out) == 0, "format CRLF script");
    CHECK(out.data && strcmp(out.data, "@echo off\r\necho one\r\necho two\r\n") == 0, "existing CRLF preserved");
    nt_sb_free(&out);

    printf("[PASS] multiline_proc_batch_v1101\n");
    return 0;
}

typedef struct TestHttpStream {
    int hdr_calls;
    int status;
    int has_cl;
    uint64_t cl;
    uint64_t body_bytes;
} TestHttpStream;

static int test_on_hdrs_cb(int status_code, const char *headers_raw,
                           const char *content_type,
                           int has_content_length, uint64_t content_length,
                           void *ctx) {
    (void)headers_raw; (void)content_type;
    TestHttpStream *ts = (TestHttpStream *)ctx;
    ts->hdr_calls++;
    ts->status = status_code;
    ts->has_cl = has_content_length;
    ts->cl = content_length;
    return 0;
}

static int test_on_body_cb(const char *data, size_t len, void *ctx) {
    (void)data;
    TestHttpStream *ts = (TestHttpStream *)ctx;
    ts->body_bytes += (uint64_t)len;
    return 0;
}

static int test_http_streaming_v111(void) {
    const uint64_t target_len = 5u * 1024u * 1024u; /* > 4 MiB cap */
    TestHttpStream ts;
    memset(&ts, 0, sizeof(ts));
    NtHttpParser hp;
    nt_http_parser_init(&hp, 0, NULL, NULL);
    hp.on_headers = test_on_hdrs_cb;
    hp.headers_ctx = &ts;
    hp.on_body = test_on_body_cb;
    hp.body_ctx = &ts;

    char hdr[160];
    snprintf(hdr, sizeof(hdr), "HTTP/1.1 200 OK\r\nContent-Length: %llu\r\n\r\n",
             (unsigned long long)target_len);
    CHECK(nt_http_parser_feed(&hp, hdr, strlen(hdr)) == 0, "feed stream headers");
    CHECK(ts.hdr_calls == 1 && ts.status == 200 && ts.has_cl == 1 && ts.cl == target_len, "header cb fired");

    char chunk[16384];
    memset(chunk, 'Z', sizeof(chunk));
    uint64_t sent = 0;
    int last_rc = 0;
    while (sent < target_len) {
        size_t take = sizeof(chunk);
        if ((uint64_t)take > target_len - sent) take = (size_t)(target_len - sent);
        last_rc = nt_http_parser_feed(&hp, chunk, take);
        sent += (uint64_t)take;
    }
    CHECK(last_rc == 1, "stream finished cleanly at Content-Length");
    CHECK(ts.body_bytes == target_len, "all 5 MiB delivered via streaming callback");
    CHECK(hp.body.len == 0, "zero bytes buffered in RAM during streaming");
    nt_http_parser_free(&hp);

    /* Chunked streaming */
    memset(&ts, 0, sizeof(ts));
    nt_http_parser_init(&hp, 0, NULL, NULL);
    hp.on_headers = test_on_hdrs_cb;
    hp.headers_ctx = &ts;
    hp.on_body = test_on_body_cb;
    hp.body_ctx = &ts;
    const char *cwire = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
    CHECK(nt_http_parser_feed(&hp, cwire, strlen(cwire)) == 1, "chunked stream done");
    CHECK(ts.hdr_calls == 1 && ts.body_bytes == 11u, "chunked stream 11 bytes");
    nt_http_parser_free(&hp);

    /* Buffered mode flags body_truncated when > max_body_bytes */
    nt_http_parser_init(&hp, 0, NULL, NULL);
    hp.max_body_bytes = 8u;
    const char *bwire = "HTTP/1.1 200 OK\r\nContent-Length: 12\r\n\r\n0123456789AB";
    CHECK(nt_http_parser_feed(&hp, bwire, strlen(bwire)) == 1, "buffered feed done");
    CHECK(hp.body.len == 8u && hp.body_truncated == 1, "body_truncated set on overflow");
    nt_http_parser_free(&hp);

    printf("[PASS] http_streaming_v111\n");
    return 0;
}

static void md5_hex(const char *s, char hex[33]) {
    uint8_t d[16];
    nt_md5_compute(s, strlen(s), d);
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        hex[i * 2] = H[(d[i] >> 4) & 0xFu];
        hex[i * 2 + 1] = H[d[i] & 0xFu];
    }
    hex[32] = '\0';
}

static int test_md5_rfc1321_v111(void) {
    char h[33];
    md5_hex("", h);
    CHECK(strcmp(h, "d41d8cd98f00b204e9800998ecf8427e") == 0, "MD5('') mismatch");
    md5_hex("abc", h);
    CHECK(strcmp(h, "900150983cd24fb0d6963f7d28e17f72") == 0, "MD5('abc') mismatch");
    md5_hex("message digest", h);
    CHECK(strcmp(h, "f96b697d7cb7938d525a2f31aaf161d0") == 0, "MD5('message digest') mismatch");
    printf("[PASS] md5_rfc1321_v111\n");
    return 0;
}

static void wr_le16_t(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr_le32_t(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static int write_single_entry_zip(const char *path, const char *ename, uint16_t method,
                                  const uint8_t *comp, uint32_t comp_len,
                                  uint32_t uncomp_len, uint32_t crc) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint16_t nlen = (uint16_t)strlen(ename);
    uint8_t lh[30];
    memset(lh, 0, sizeof(lh));
    wr_le32_t(lh + 0, 0x04034b50u);
    wr_le16_t(lh + 4, 20u);
    wr_le16_t(lh + 8, method);
    wr_le32_t(lh + 14, crc);
    wr_le32_t(lh + 18, comp_len);
    wr_le32_t(lh + 22, uncomp_len);
    wr_le16_t(lh + 26, nlen);
    fwrite(lh, 1, 30, f);
    fwrite(ename, 1, nlen, f);
    if (comp_len > 0) fwrite(comp, 1, comp_len, f);
    uint32_t cd_off = 30u + nlen + comp_len;

    uint8_t ch[46];
    memset(ch, 0, sizeof(ch));
    wr_le32_t(ch + 0, 0x02014b50u);
    wr_le16_t(ch + 4, 20u);
    wr_le16_t(ch + 6, 20u);
    wr_le16_t(ch + 10, method);
    wr_le32_t(ch + 16, crc);
    wr_le32_t(ch + 20, comp_len);
    wr_le32_t(ch + 24, uncomp_len);
    wr_le16_t(ch + 28, nlen);
    fwrite(ch, 1, 46, f);
    fwrite(ename, 1, nlen, f);
    uint32_t cd_size = 46u + nlen;

    uint8_t eocd[22];
    memset(eocd, 0, sizeof(eocd));
    wr_le32_t(eocd + 0, 0x06054b50u);
    wr_le16_t(eocd + 8, 1u);
    wr_le16_t(eocd + 10, 1u);
    wr_le32_t(eocd + 12, cd_size);
    wr_le32_t(eocd + 16, cd_off);
    fwrite(eocd, 1, 22, f);
    fclose(f);
    return 0;
}

static int test_zip_util_v111(void) {
    char norm[128];
    CHECK(nt_zip_safe_entry_path("sub\\hello.txt", norm, sizeof(norm)) == 0 &&
          strcmp(norm, "sub/hello.txt") == 0, "safe normalized entry path");
    CHECK(nt_zip_safe_entry_path("../evil.txt", norm, sizeof(norm)) != 0, "reject ../ Zip-Slip");
    CHECK(nt_zip_safe_entry_path("sub/../../evil.txt", norm, sizeof(norm)) != 0, "reject nested ..");
    CHECK(nt_zip_safe_entry_path("/etc/passwd", norm, sizeof(norm)) != 0, "reject leading slash");
    CHECK(nt_zip_safe_entry_path("C:\\win.ini", norm, sizeof(norm)) != 0, "reject drive letter");

    const char *zstore = "/tmp/ntcode_test_store.zip";
    const char *zdef = "/tmp/ntcode_test_deflate.zip";
    const char *zbad = "/tmp/ntcode_test_badcrc.zip";
    const char *zslip = "/tmp/ntcode_test_slip.zip";
    const char *outdir = "/tmp/ntcode_test_zip_out";
    char err[256] = {0};

    /* 1. STORE entry */
    const uint8_t payload[] = "Hello Win2K ZIP!";
    uint32_t crc = nt_crc32(payload, 16);
    CHECK(write_single_entry_zip(zstore, "dir/hello.txt", 0, payload, 16, 16, crc) == 0, "write store zip");
    CHECK(nt_zip_list(zstore, NULL, err, sizeof(err)) == 0, "list store zip");
    CHECK(nt_zip_test(zstore, NULL, 1, err, sizeof(err)) == 0, "test store zip");
    CHECK(nt_zip_extract(zstore, outdir, NULL, 0, 1, 1, NULL, err, sizeof(err)) == 0, "extract store zip");

    FILE *rf = fopen("/tmp/ntcode_test_zip_out/dir/hello.txt", "rb");
    CHECK(rf != NULL, "extracted file exists");
    char got[32] = {0};
    size_t rn = fread(got, 1, sizeof(got) - 1, rf);
    fclose(rf);
    CHECK(rn == 16 && strcmp(got, "Hello Win2K ZIP!") == 0, "extracted STORE content matches");

    /* 2. DEFLATE stored-block (valid raw RFC 1951 stream for "Hello") */
    const uint8_t def_hello[] = { 0x01, 0x05, 0x00, 0xFA, 0xFF, 'H', 'e', 'l', 'l', 'o' };
    uint32_t crc_h = nt_crc32("Hello", 5);
    CHECK(write_single_entry_zip(zdef, "def.txt", 8, def_hello, sizeof(def_hello), 5, crc_h) == 0, "write deflate zip");
    CHECK(nt_zip_test(zdef, NULL, 1, err, sizeof(err)) == 0, "test deflate zip");
    CHECK(nt_zip_extract(zdef, outdir, NULL, 0, 1, 1, NULL, err, sizeof(err)) == 0, "extract deflate zip");

    rf = fopen("/tmp/ntcode_test_zip_out/def.txt", "rb");
    CHECK(rf != NULL, "extracted def.txt exists");
    memset(got, 0, sizeof(got));
    rn = fread(got, 1, sizeof(got) - 1, rf);
    fclose(rf);
    CHECK(rn == 5 && strcmp(got, "Hello") == 0, "extracted DEFLATE content matches");

    /* 3. Corrupt CRC-32 rejected */
    CHECK(write_single_entry_zip(zbad, "bad.txt", 0, payload, 16, 16, crc ^ 1u) == 0, "write badcrc zip");
    CHECK(nt_zip_test(zbad, NULL, 1, err, sizeof(err)) != 0, "bad CRC rejected by test");

    /* 4. Zip-Slip rejected */
    CHECK(write_single_entry_zip(zslip, "../escape.txt", 0, payload, 16, 16, crc) == 0, "write slip zip");
    err[0] = '\0';
    CHECK(nt_zip_extract(zslip, outdir, NULL, 0, 1, 1, NULL, err, sizeof(err)) != 0, "Zip-Slip rejected");

    remove("/tmp/ntcode_test_zip_out/dir/hello.txt");
    remove("/tmp/ntcode_test_zip_out/def.txt");
    remove(zstore);
    remove(zdef);
    remove(zbad);
    remove(zslip);
    printf("[PASS] zip_util_v111\n");
    return 0;
}

static int test_policy_tls_proxy_v1111(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    char reason[128];

    cfg.approval_mode = NT_APPROVAL_AUDIT;
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"status\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "tls_proxy status allowed in audit");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"start\",\"port\":8088}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "tls_proxy start denied in audit");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"stop\"}", reason, sizeof(reason)) == NT_DECISION_DENY,
          "tls_proxy stop denied in audit");

    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"status\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "tls_proxy status allowed in confirm");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"start\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "tls_proxy start asks in confirm");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"stop\"}", reason, sizeof(reason)) == NT_DECISION_ASK,
          "tls_proxy stop asks in confirm");

    cfg.approval_mode = NT_APPROVAL_YOLO;
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"start\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "tls_proxy start allowed in yolo");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "tls_proxy", "{\"action\":\"stop\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW,
          "tls_proxy stop allowed in yolo");

    nt_config_free(&cfg);
    printf("[PASS] policy_tls_proxy_v1111\n");
    return 0;
}

static int test_memory_fts5_and_notes_v112(void) {
    char err[256] = {0};
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);

    NtConfig cfg;
    nt_config_init(&cfg);
    CHECK(nt_store_create_session(st, "s1", "m", "C:\\ws", err, sizeof(err)) == 0, "create s1");
    CHECK(nt_store_create_session(st, "s2", "m", "C:\\ws", err, sizeof(err)) == 0, "create s2");
    CHECK(nt_store_log_message(st, "s1", 1, "user", "Win2K SP4 lacks getaddrinfo in ws2_32", NULL) == 0, "log s1");
    CHECK(nt_store_log_message(st, "s2", 1, "assistant", "Polyfill SRWLock with CRITICAL_SECTION for NT 5.0", NULL) == 0, "log s2");

    /* Verify DPAPI-encrypted mode suppresses plaintext FTS5 indexing */
    nt_store_set_encrypt(st, 1);
    CHECK(nt_store_log_message(st, "s2", 2, "user", "secret_encrypted_only_token_xyz", NULL) == 0, "log enc msg");
    nt_store_set_encrypt(st, 0);

    const char *ws_dir = "/tmp/ntcode_test_mem_ws";
    const char *g_dir = "/tmp/ntcode_test_mem_g";
    char saved[520] = {0};
    CHECK(nt_memory_save_note(st, &cfg, NULL, ws_dir, g_dir, 0, "Win2K Audio!", "Audio Notes", "win2k,ac97",
                              "Use AC97 driver inside UTM for smooth XP setup.", saved, sizeof(saved), err, sizeof(err)) == 0,
          "save ws note");
    CHECK(nt_memory_save_note(st, &cfg, NULL, ws_dir, g_dir, 1, "tls-ca", "Root CA Note", "tls",
                              "mbedTLS 3.6.8 bundles Mozilla CA certs directly.", saved, sizeof(saved), err, sizeof(err)) == 0,
          "save global note");

    NtMemoryHit *hits = NULL;
    size_t cnt = 0;
    const char *mode = NULL;
    CHECK(nt_memory_search(st, &cfg, NULL, "getaddrinfo", "session", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "search s1");
    CHECK(cnt == 1 && strcmp(hits[0].source, "session") == 0 && strcmp(hits[0].session_id, "s1") == 0, "found s1");
    CHECK(mode && strcmp(mode, "fts5") == 0, "mode is fts5");
    free(hits); hits = NULL;

    CHECK(nt_memory_search(st, &cfg, NULL, "secret_encrypted_only_token_xyz", "all", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "search enc");
    CHECK(cnt == 0, "encrypted message NOT indexed into plaintext FTS5");
    free(hits); hits = NULL;

    CHECK(nt_memory_search(st, &cfg, NULL, "AC97 UTM", "notes", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "search ws note");
    CHECK(cnt >= 1 && strcmp(hits[0].source, "note_ws") == 0, "found ws note");
    free(hits); hits = NULL;

    CHECK(nt_memory_forget_note(st, ws_dir, g_dir, 0, "Win2K Audio!", err, sizeof(err)) == 0, "forget ws note");
    CHECK(nt_memory_search(st, &cfg, NULL, "AC97 UTM", "notes", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "search forgotten");
    CHECK(cnt == 0, "forgotten note removed");
    free(hits); hits = NULL;

    /* Delete session cleans up mem_docs/mem_fts */
    CHECK(nt_store_delete_session(st, "s1") == 0, "delete s1");
    CHECK(nt_memory_search(st, &cfg, NULL, "getaddrinfo", "all", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "search deleted s1");
    CHECK(cnt == 0, "deleted session removed from FTS5");
    free(hits);

    /* Forget global note & cleanup */
    nt_memory_forget_note(st, ws_dir, g_dir, 1, "tls-ca", NULL, 0);
    nt_config_free(&cfg);
    nt_store_close(st);
    printf("[PASS] memory_fts5_and_notes_v112\n");
    return 0;
}

static int test_memory_workspace_sync_v112(void) {
    char err[256] = {0};
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);
    NtConfig cfg;
    nt_config_init(&cfg);

    const char *ws = "/tmp/ntcode_test_memsync";
    system("rm -rf /tmp/ntcode_test_memsync && mkdir -p /tmp/ntcode_test_memsync/src /tmp/ntcode_test_memsync/.git");
    FILE *f = fopen("/tmp/ntcode_test_memsync/src/demo.c", "wb");
    CHECK(f != NULL, "create demo.c");
    fprintf(f, "/* vintage_pentium_pro_helper */\nint foo(void) { return 42; }\n");
    fclose(f);
    f = fopen("/tmp/ntcode_test_memsync/src/bin.dat", "wb");
    CHECK(f != NULL, "create bin.dat");
    const unsigned char bin[] = { 'a', 'b', 0, 'c', 'd' };
    fwrite(bin, 1, sizeof(bin), f);
    fclose(f);
    f = fopen("/tmp/ntcode_test_memsync/.git/config", "wb");
    CHECK(f != NULL, "create .git/config");
    fprintf(f, "ignored_git_secret_token\n");
    fclose(f);

    int idx1 = 0, idx2 = 0;
    CHECK(nt_memory_sync_workspace(st, &cfg, NULL, ws, 50, &idx1) == 0 && idx1 == 1, "indexed only 1 text file");
    CHECK(nt_memory_sync_workspace(st, &cfg, NULL, ws, 50, &idx2) == 0 && idx2 == 0, "second sync skips unchanged");

    NtMemoryHit *hits = NULL;
    size_t cnt = 0;
    const char *mode = NULL;
    CHECK(nt_memory_search(st, &cfg, NULL, "vintage_pentium_pro_helper", "workspace", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "search ws");
    CHECK(cnt == 1 && strcmp(hits[0].source, "workspace") == 0, "found workspace doc");
    free(hits); hits = NULL;

    CHECK(nt_memory_search(st, &cfg, NULL, "ignored_git_secret_token", "all", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0 && cnt == 0, ".git skipped");
    free(hits);

    system("rm -rf /tmp/ntcode_test_memsync");
    nt_config_free(&cfg);
    nt_store_close(st);
    printf("[PASS] memory_workspace_sync_v112\n");
    return 0;
}

static void write_nte1_entry(FILE *f, const char *tok, float scale, const int8_t vec[4]) {
    uint16_t tlen = (uint16_t)strlen(tok);
    fwrite(&tlen, 2, 1, f);
    fwrite(tok, 1, tlen, f);
    fwrite(&scale, 4, 1, f);
    fwrite(vec, 1, 4, f);
}

static int test_static_embed_and_rrf_v112(void) {
    const char *mpath = "/tmp/ntcode_test_v112.nte1";
    FILE *f = fopen(mpath, "wb");
    CHECK(f != NULL, "create NTE1 fixture");
    fwrite("NTE1", 1, 4, f);
    uint32_t ver = 1, vocab = 4, dims = 4;
    fwrite(&ver, 4, 1, f);
    fwrite(&vocab, 4, 1, f);
    fwrite(&dims, 4, 1, f);
    /* Lexicographically sorted tokens: apple, banana, kernel, win2k */
    const int8_t v_apple[4]  = { 0, 127, 0, 0 };
    const int8_t v_banana[4] = { 0, 120, 20, 0 };
    const int8_t v_kernel[4] = { 120, 0, 0, 20 };
    const int8_t v_win2k[4]  = { 127, 0, 0, 0 };
    write_nte1_entry(f, "apple",  1.0f / 127.0f, v_apple);
    write_nte1_entry(f, "banana", 1.0f / 127.0f, v_banana);
    write_nte1_entry(f, "kernel", 1.0f / 127.0f, v_kernel);
    write_nte1_entry(f, "win2k",  1.0f / 127.0f, v_win2k);
    fclose(f);

    char err[256] = {0};
    NtStaticEmbedModel *m = nt_static_embed_load(mpath, err, sizeof(err));
    CHECK(m != NULL && nt_static_embed_dims(m) == 4, err);
    NtEmbedVec va = {0}, vb = {0}, vw = {0};
    CHECK(nt_static_embed_text(m, "apple", &va) == 0, "embed apple");
    CHECK(nt_static_embed_text(m, "banana", &vb) == 0, "embed banana");
    CHECK(nt_static_embed_text(m, "win2k", &vw) == 0, "embed win2k");
    float sim_fruit = nt_vec_dot_i8(va.data, va.scale, vb.data, vb.scale, 4);
    float sim_diff  = nt_vec_dot_i8(va.data, va.scale, vw.data, vw.scale, 4);
    CHECK(sim_fruit > sim_diff + 0.5f, "semantic similarity favors fruit pair");
    nt_embed_vec_free(&va);
    nt_embed_vec_free(&vb);
    nt_embed_vec_free(&vw);
    nt_static_embed_free(m);

    /* Hybrid RRF search through memory.c */
    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);
    NtConfig cfg;
    nt_config_init(&cfg);
    snprintf(cfg.embed_mode, sizeof(cfg.embed_mode), "static");
    snprintf(cfg.embed_static_path, sizeof(cfg.embed_static_path), "%s", mpath);
    NtStaticEmbedModel *cache = NULL;

    CHECK(nt_memory_upsert_doc(st, &cfg, &cache, "doc:kernel", "note_ws", "Kernel Note", NULL, NULL, 0, 0, "kernel internals", err, sizeof(err)) == 0, "upsert kernel");
    CHECK(nt_memory_upsert_doc(st, &cfg, &cache, "doc:apple", "note_ws", "Fruit Note", NULL, NULL, 0, 0, "apple pie", err, sizeof(err)) == 0, "upsert apple");

    NtMemoryHit *hits = NULL;
    size_t cnt = 0;
    const char *mode = NULL;
    CHECK(nt_memory_search(st, &cfg, &cache, "win2k", "all", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "hybrid search");
    CHECK(mode && strcmp(mode, "hybrid") == 0, "mode reported hybrid");
    CHECK(cnt == 1 && strcmp(hits[0].doc_key, "doc:kernel") == 0, "vector recall surfaces kernel and filters orthogonal apple");
    free(hits);

    nt_static_embed_free(cache);
    nt_config_free(&cfg);
    nt_store_close(st);
    remove(mpath);
    printf("[PASS] static_embed_and_rrf_v112\n");
    return 0;
}

static int test_policy_and_config_memory_v112(void) {
    NtConfig cfg;
    nt_config_init(&cfg);
    char reason[128];

    cfg.approval_mode = NT_APPROVAL_AUDIT;
    CHECK(nt_policy_check(&cfg, "C:\\ws", "memory_search", "{\"query\":\"x\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "memory_search allow audit");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "memory_save", "{\"slug\":\"a\",\"content\":\"b\"}", reason, sizeof(reason)) == NT_DECISION_DENY, "memory_save deny audit");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "memory_forget", "{\"slug\":\"a\"}", reason, sizeof(reason)) == NT_DECISION_DENY, "memory_forget deny audit");

    cfg.approval_mode = NT_APPROVAL_CONFIRM;
    cfg.trust_cwd = 0;
    CHECK(nt_policy_check(&cfg, "C:\\ws", "memory_save", "{\"slug\":\"a\",\"content\":\"b\",\"scope\":\"workspace\"}", reason, sizeof(reason)) == NT_DECISION_ASK, "memory_save ask untrusted");
    cfg.trust_cwd = 1;
    CHECK(nt_policy_check(&cfg, "C:\\ws", "memory_save", "{\"slug\":\"a\",\"content\":\"b\",\"scope\":\"workspace\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "memory_save allow trusted ws");
    CHECK(nt_policy_check(&cfg, "C:\\ws", "memory_save", "{\"slug\":\"a\",\"content\":\"b\",\"scope\":\"global\"}", reason, sizeof(reason)) == NT_DECISION_ASK, "memory_save ask global");

    cfg.approval_mode = NT_APPROVAL_YOLO;
    CHECK(nt_policy_check(&cfg, "C:\\ws", "memory_forget", "{\"slug\":\"a\",\"scope\":\"global\"}", reason, sizeof(reason)) == NT_DECISION_ALLOW, "memory_forget allow yolo");

    /* Verify global-only config roundtrip & workspace isolation */
    const char *gp = "/tmp/ntcode_test_mem_cfg.json";
    const char *wp = "/tmp/ntcode_test_mem_ws.json";
    char err[128] = {0};
    cfg.memory_enabled = 0;
    cfg.memory_index_workspace = 0;
    cfg.memory_auto_distill = 0;
    snprintf(cfg.embed_mode, sizeof(cfg.embed_mode), "static");
    snprintf(cfg.embed_provider, sizeof(cfg.embed_provider), "ollama");
    snprintf(cfg.embed_model, sizeof(cfg.embed_model), "nomic-embed-text");
    snprintf(cfg.embed_static_path, sizeof(cfg.embed_static_path), "C:\\models\\potion.nte1");
    CHECK(nt_config_save_file(&cfg, gp, err, sizeof(err)) == 0, "save global mem cfg");
    CHECK(nt_config_save_workspace(&cfg, wp, err, sizeof(err)) == 0, "save ws mem cfg");

    NtConfig loaded;
    nt_config_init(&loaded);
    CHECK(nt_config_load_file(&loaded, gp, err, sizeof(err)) == 0, "load global mem cfg");
    CHECK(loaded.memory_enabled == 0 && loaded.memory_index_workspace == 0 && loaded.memory_auto_distill == 0, "bool roundtrip");
    CHECK(strcmp(loaded.embed_mode, "static") == 0 && strcmp(loaded.embed_model, "nomic-embed-text") == 0, "str roundtrip");

    FILE *wf = fopen(wp, "rb");
    CHECK(wf != NULL, "read ws cfg");
    char raw[2048] = {0};
    fread(raw, 1, sizeof(raw) - 1, wf);
    fclose(wf);
    CHECK(strstr(raw, "embed_mode") == NULL && strstr(raw, "memory_enabled") == NULL, "ws cfg never stores global memory keys");

    remove(gp);
    remove(wp);
    nt_config_free(&cfg);
    nt_config_free(&loaded);
    printf("[PASS] policy_and_config_memory_v112\n");
    return 0;
}

static int test_memory_v1121_fixes(void) {
    char err[256] = {0};
    const char *mpath = "/tmp/ntcode_test_v1121.nte1";
    FILE *f = fopen(mpath, "wb");
    CHECK(f != NULL, "create NTE1 fixture v1121");
    fwrite("NTE1", 1, 4, f);
    uint32_t ver = 1, vocab = 2, dims = 4;
    fwrite(&ver, 4, 1, f);
    fwrite(&vocab, 4, 1, f);
    fwrite(&dims, 4, 1, f);
    const int8_t v_apple[4]  = { 0, 127, 0, 0 };
    const int8_t v_kernel[4] = { 127, 0, 0, 0 };
    write_nte1_entry(f, "apple",  1.0f / 127.0f, v_apple);
    write_nte1_entry(f, "kernel", 1.0f / 127.0f, v_kernel);
    fclose(f);

    NtStore *st = nt_store_open(":memory:", err, sizeof(err));
    CHECK(st != NULL, err);
    NtConfig cfg;
    nt_config_init(&cfg);
    snprintf(cfg.embed_mode, sizeof(cfg.embed_mode), "none");

    /* 1-doc FTS5 corpus: df == N so bm25() >= 0; score must remain strictly positive. */
    CHECK(nt_memory_upsert_doc(st, &cfg, NULL, "doc:one", "note_ws", "Only Doc", NULL, NULL, 0, 0, "ac97 audio kernel", err, sizeof(err)) == 0, "upsert doc one");
    NtMemoryHit *hits = NULL;
    size_t cnt = 0;
    const char *mode = NULL;
    CHECK(nt_memory_search(st, &cfg, NULL, "ac97", "all", 5, &hits, &cnt, &mode, err, sizeof(err)) == 0, "fts5 search 1-doc");
    CHECK(cnt == 1 && mode && strcmp(mode, "fts5") == 0, "1-doc hit found");
    CHECK(hits[0].score > 0.0, "1-doc FTS5 score strictly positive");
    free(hits);

    /* Add a second doc while embed_mode == "none" -> 0 vectors. */
    CHECK(nt_memory_upsert_doc(st, &cfg, NULL, "doc:two", "note_ws", "Fruit Doc", NULL, NULL, 0, 0, "apple pie", err, sizeof(err)) == 0, "upsert doc two");
    NtMemoryStats stats;
    CHECK(nt_memory_stats(st, &cfg, &stats) == 0 && stats.vector_docs == 0, "zero vectors before backfill");

    /* Missing static file reports error cleanly. */
    snprintf(cfg.embed_mode, sizeof(cfg.embed_mode), "static");
    snprintf(cfg.embed_static_path, sizeof(cfg.embed_static_path), "/tmp/does_not_exist_v1121.nte1");
    int embedded = -1;
    CHECK(nt_memory_backfill_vectors(st, &cfg, NULL, 50, &embedded, err, sizeof(err)) == -1 && err[0] != '\0', "missing static model fails with error");

    /* Valid static model backfills both docs once, then 0 on repeat. */
    snprintf(cfg.embed_static_path, sizeof(cfg.embed_static_path), "%s", mpath);
    NtStaticEmbedModel *cache = NULL;
    CHECK(nt_memory_backfill_vectors(st, &cfg, &cache, 50, &embedded, err, sizeof(err)) == 0 && embedded == 2, "backfill embeds 2 docs");
    CHECK(nt_memory_stats(st, &cfg, &stats) == 0 && stats.vector_docs == 2, "stats reports 2 vectors");
    CHECK(nt_memory_backfill_vectors(st, &cfg, &cache, 50, &embedded, err, sizeof(err)) == 0 && embedded == 0, "repeat backfill embeds 0 docs");

    nt_static_embed_free(cache);
    nt_config_free(&cfg);
    nt_store_close(st);
    remove(mpath);
    printf("[PASS] memory_v1121_fixes\n");
    return 0;
}

int main(void) {
    int fails = 0;
    fails += test_sha256();
    fails += test_base64();
    fails += test_line_endings();
    fails += test_opaque_reasoning();
    fails += test_path_append();
    fails += test_request_json();
    fails += test_chunked_sse_parallel_tools();
    fails += test_config_save_roundtrip();
    fails += test_sse_cancel();
    fails += test_chunked_sse_midline_split();
    fails += test_http_100_and_neg_cl();
    fails += test_store_undo();
    fails += test_policy();
    fails += test_policy_hardening();
    fails += test_workspace_config();
    fails += test_store_sessions_resume();
    fails += test_store_mutations_inspector();
    fails += test_diff_unified();
    fails += test_providers_and_mcp_config();
    fails += test_skills_markdown();
    fails += test_mcp_jsonrpc_and_sse();
    fails += test_mcp_tools_merge_and_call();
    fails += test_policy_mcp();
    fails += test_store_reuse_blank_session();
    fails += test_global_timeouts_and_limits();
    fails += test_md_lite_parser();
    fails += test_ui_theme_config();
    fails += test_md_lite_tables_and_links();
    fails += test_bg_ring_buffer();
    fails += test_policy_tasks_and_subagents();
    fails += test_config_max_subagents();
    fails += test_tls_proxy_parser();
    fails += test_config_tls_proxy();
    fails += test_policy_hard_danger();
    fails += test_judge_response_parser_and_config();
    fails += test_builtin_playbooks();
    fails += test_md_lite_image_links();
    fails += test_md_display_glyphs();
    fails += test_sec_redaction_and_crlf();
    fails += test_workspace_security_boundary();
    fails += test_store_delete_purge_and_gc();
    fails += test_policy_security_hardening();
    fails += test_judge_parser_hardening();
    fails += test_tls_proxy_security_hardening();
    fails += test_builtin_playbooks_v192();
    fails += test_md_gif_image_target();
    fails += test_http_redirect_helpers();
    fails += test_notifications_config_v110();
    fails += test_multiline_proc_batch_v1101();
    fails += test_http_streaming_v111();
    fails += test_md5_rfc1321_v111();
    fails += test_zip_util_v111();
    fails += test_policy_tls_proxy_v1111();
    fails += test_memory_fts5_and_notes_v112();
    fails += test_memory_workspace_sync_v112();
    fails += test_static_embed_and_rrf_v112();
    fails += test_policy_and_config_memory_v112();
    fails += test_memory_v1121_fixes();
    if (fails == 0) {
        printf("All 58 v1.12.1 host tests PASSED.\n");
        return 0;
    }
    fprintf(stderr, "%d test(s) FAILED.\n", fails);
    return 1;
}
