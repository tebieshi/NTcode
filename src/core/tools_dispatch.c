#include "core/tools_dispatch.h"

#include <stdio.h>
#include <string.h>

#include "yyjson.h"

#include "tools/fs_tools.h"
#include "tools/os_tools.h"
#include "tools/proc_tools.h"

static const char *const TOOLS_SCHEMA_JSON =
"["
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"fs_read\","
"      \"description\": \"Read a text file with 1-based line numbers (UTF-8 safe, capped at 32 KB).\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"path\": {\"type\": \"string\", \"description\": \"File path to read.\"},"
"          \"start_line\": {\"type\": \"integer\", \"description\": \"Optional 1-based starting line.\"},"
"          \"end_line\": {\"type\": \"integer\", \"description\": \"Optional 1-based ending line (inclusive).\"}"
"        },"
"        \"required\": [\"path\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"fs_edit\","
"      \"description\": \"Replace exact text inside a file. Saves an automatic SHA-256 backup for /undo and handles CRLF/LF cleanly.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"path\": {\"type\": \"string\", \"description\": \"File path to edit.\"},"
"          \"old_text\": {\"type\": \"string\", \"description\": \"Exact existing text to replace.\"},"
"          \"new_text\": {\"type\": \"string\", \"description\": \"Replacement text.\"},"
"          \"replace_all\": {\"type\": \"boolean\", \"description\": \"Replace all occurrences instead of requiring a unique match.\"}"
"        },"
"        \"required\": [\"path\", \"old_text\", \"new_text\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"fs_write\","
"      \"description\": \"Create or overwrite a file (creates parent directories automatically). Saves an automatic SHA-256 backup for /undo. Defaults to CRLF line endings for new/CRLF files so Win2K Notepad and cmd.exe render cleanly.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"path\": {\"type\": \"string\", \"description\": \"File path to write.\"},"
"          \"content\": {\"type\": \"string\", \"description\": \"Full file content.\"},"
"          \"line_endings\": {\"type\": \"string\", \"enum\": [\"auto\", \"crlf\", \"lf\"], \"description\": \"Optional line ending mode (default: auto).\"}"
"        },"
"        \"required\": [\"path\", \"content\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"fs_glob\","
"      \"description\": \"Find files recursively matching a glob pattern (*, ?, **).\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"root\": {\"type\": \"string\", \"description\": \"Root directory (defaults to current directory).\"},"
"          \"pattern\": {\"type\": \"string\", \"description\": \"Glob pattern such as *.c, *.ini, or **/*.bat.\"},"
"          \"max_results\": {\"type\": \"integer\", \"description\": \"Maximum matches (default 200).\"}"
"        },"
"        \"required\": [\"pattern\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"fs_grep\","
"      \"description\": \"Search files using embedded PCRE2 regex (UTF-8 aware, skips binaries).\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"root\": {\"type\": \"string\", \"description\": \"File or directory root (defaults to current directory).\"},"
"          \"pattern\": {\"type\": \"string\", \"description\": \"PCRE2 regular expression pattern.\"},"
"          \"glob\": {\"type\": \"string\", \"description\": \"Optional filename glob filter (e.g. *.c).\"},"
"          \"case_insensitive\": {\"type\": \"boolean\", \"description\": \"Case-insensitive match.\"},"
"          \"max_results\": {\"type\": \"integer\", \"description\": \"Maximum matches (default 100).\"}"
"        },"
"        \"required\": [\"pattern\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"proc_exec\","
"      \"description\": \"Run a command through cmd.exe /C with timeout and Job Object cleanup. Built-in rg, curl (TLS 1.3), and jq shims are automatically on PATH.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"command\": {\"type\": \"string\", \"description\": \"Command line to execute via cmd.exe /C.\"},"
"          \"cwd\": {\"type\": \"string\", \"description\": \"Optional working directory.\"},"
"          \"timeout_ms\": {\"type\": \"integer\", \"description\": \"Optional timeout in milliseconds (default 30000).\"}"
"        },"
"        \"required\": [\"command\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"reg_query\","
"      \"description\": \"Query a Windows Registry key (lists subkeys and values) or a specific value. WoW64-safe on 64-bit OS.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"key\": {\"type\": \"string\", \"description\": \"Full key path, e.g. HKLM\\\\SYSTEM\\\\CurrentControlSet\\\\Control\\\\Lsa.\"},"
"          \"value\": {\"type\": \"string\", \"description\": \"Optional value name (empty string for Default).\"},"
"          \"view\": {\"type\": \"string\", \"enum\": [\"default\", \"64\", \"32\"], \"description\": \"Optional registry view on 64-bit Windows.\"}"
"        },"
"        \"required\": [\"key\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"reg_write\","
"      \"description\": \"Write or delete a Windows Registry value with automatic SQLite snapshot backup for /undo.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"key\": {\"type\": \"string\", \"description\": \"Full key path, e.g. HKLM\\\\SYSTEM\\\\CurrentControlSet\\\\Control\\\\Lsa.\"},"
"          \"value\": {\"type\": \"string\", \"description\": \"Value name (empty string for Default).\"},"
"          \"type\": {\"type\": \"string\", \"enum\": [\"REG_SZ\", \"REG_EXPAND_SZ\", \"REG_DWORD\", \"REG_QWORD\", \"REG_MULTI_SZ\", \"REG_BINARY\"], \"description\": \"Registry value type (required unless delete_value=true).\"},"
"          \"data\": {\"description\": \"Value data (string, integer, array for REG_MULTI_SZ, or hex string for REG_BINARY).\"},"
"          \"delete_value\": {\"type\": \"boolean\", \"description\": \"Set true to delete this value instead of writing it.\"},"
"          \"view\": {\"type\": \"string\", \"enum\": [\"default\", \"64\", \"32\"], \"description\": \"Optional registry view on 64-bit Windows.\"}"
"        },"
"        \"required\": [\"key\", \"value\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"svc_manage\","
"      \"description\": \"Start, stop, or change startup type (auto/demand/disabled) of a Windows service via SCM.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"name\": {\"type\": \"string\", \"description\": \"Service internal name (e.g. Messenger, RemoteRegistry, Spooler).\"},"
"          \"action\": {\"type\": \"string\", \"enum\": [\"start\", \"stop\", \"set_start_type\"]},"
"          \"start_type\": {\"type\": \"string\", \"enum\": [\"auto\", \"demand\", \"disabled\"], \"description\": \"Required when action=set_start_type.\"}"
"        },"
"        \"required\": [\"name\", \"action\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"sys_inspect\","
"      \"description\": \"Inspect live OS state: services (SCM), ports (TCP/UDP listening & active), processes (Toolhelp32), or wmi (WQL query).\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"kind\": {\"type\": \"string\", \"enum\": [\"services\", \"ports\", \"processes\", \"wmi\"]},"
"          \"filter\": {\"type\": \"string\", \"description\": \"Optional substring filter for services.\"},"
"          \"query\": {\"type\": \"string\", \"description\": \"WQL query string when kind=wmi (e.g. SELECT Caption,Version FROM Win32_OperatingSystem).\"},"
"          \"namespace\": {\"type\": \"string\", \"description\": \"Optional WMI namespace (default ROOT\\\\CIMV2).\"},"
"          \"max_results\": {\"type\": \"integer\", \"description\": \"Optional maximum rows/items returned.\"}"
"        },"
"        \"required\": [\"kind\"]"
"      }"
"    }"
"  }"
"]";

const char *nt_tools_schema_json(void) {
    return TOOLS_SCHEMA_JSON;
}

char *nt_tools_execute(NtToolExecCtx *ctx, const char *name, const char *args_json) {
    if (!name) return NULL;
    NtStore *store = ctx ? ctx->store : NULL;
    const char *sid = ctx ? ctx->session_id : NULL;
    int tid = ctx ? ctx->turn_id : 0;
    int *seq = ctx ? &ctx->mutation_seq : NULL;
    const NtOsCaps *caps = ctx ? ctx->caps : NULL;

    if (strcmp(name, "fs_read") == 0)     return nt_tool_fs_read(args_json);
    if (strcmp(name, "fs_edit") == 0)     return nt_tool_fs_edit(args_json, store, sid, tid, seq);
    if (strcmp(name, "fs_write") == 0)    return nt_tool_fs_write(args_json, store, sid, tid, seq);
    if (strcmp(name, "fs_glob") == 0)     return nt_tool_fs_glob(args_json);
    if (strcmp(name, "fs_grep") == 0)     return nt_tool_fs_grep(args_json);
    if (strcmp(name, "proc_exec") == 0)   return nt_tool_proc_exec(args_json, caps);
    if (strcmp(name, "reg_query") == 0)   return nt_tool_reg_query(args_json, caps);
    if (strcmp(name, "reg_write") == 0)   return nt_tool_reg_write(args_json, caps, store, sid, tid, seq);
    if (strcmp(name, "svc_manage") == 0)  return nt_tool_svc_manage(args_json);
    if (strcmp(name, "sys_inspect") == 0) return nt_tool_sys_inspect(args_json);

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    char msg[192];
    snprintf(msg, sizeof(msg), "unknown tool: %s", name);
    yyjson_mut_obj_add_str(doc, root, "error", msg);
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}
