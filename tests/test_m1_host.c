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
    if (fails == 0) {
        printf("All 14 v1.0.3 host tests PASSED.\n");
        return 0;
    }
    fprintf(stderr, "%d test(s) FAILED.\n", fails);
    return 1;
}
