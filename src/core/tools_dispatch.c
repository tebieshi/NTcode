#include "core/tools_dispatch.h"

#include <stdio.h>
#include <string.h>

#include "yyjson.h"

#include "tools/a11y_tools.h"
#include "tools/com_tools.h"
#include "tools/fs_tools.h"
#include "tools/os_tools.h"
#include "tools/proc_tools.h"
#include "tools/vision_tools.h"
#include "tools/win32_ui.h"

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
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"com_inspect\","
"      \"description\": \"Discover COM Automation schemas via ITypeInfo/TypeLib without launching heavy GUI apps, or pass target='ROT' to list running COM monikers.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"target\": {\"type\": \"string\", \"description\": \"ProgID (e.g. Shell.Application, WScript.Shell, Excel.Application) or 'ROT'.\"},"
"          \"member\": {\"type\": \"string\", \"description\": \"Optional substring filter for method/property names or ROT monikers.\"},"
"          \"max_members\": {\"type\": \"integer\", \"description\": \"Maximum members returned (default 80).\"}"
"        },"
"        \"required\": [\"target\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"com_eval\","
"      \"description\": \"Execute a short JScript or VBScript COM automation snippet via Windows ActiveScript on an STA worker thread with a Win32 modal-dialog watchdog. Use NT.print(msg) to emit output.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"script\": {\"type\": \"string\", \"description\": \"JScript or VBScript code to execute. Use NT.print(...) for output.\"},"
"          \"language\": {\"type\": \"string\", \"enum\": [\"jscript\", \"vbscript\"], \"description\": \"Scripting language (default: jscript).\"},"
"          \"timeout_ms\": {\"type\": \"integer\", \"description\": \"Timeout in ms (default 15000, max 60000).\"}"
"        },"
"        \"required\": [\"script\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"win32_ui\","
"      \"description\": \"Inspect and drive classic Win32 windows, controls, menus, and modal dialogs via HWND.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"action\": {\"type\": \"string\", \"enum\": [\"list_windows\", \"tree\", \"menus\", \"find_dialogs\", \"menu_cmd\", \"click\", \"set_text\", \"focus\", \"close\"]},"
"          \"hwnd\": {\"type\": \"string\", \"description\": \"Window/control handle (hex string such as 0x102a4).\"},"
"          \"cmd_id\": {\"type\": \"integer\", \"description\": \"Menu command ID for menu_cmd.\"},"
"          \"text\": {\"type\": \"string\", \"description\": \"Text to set for set_text.\"},"
"          \"filter\": {\"type\": \"string\", \"description\": \"Substring filter for list_windows.\"},"
"          \"only_visible\": {\"type\": \"boolean\", \"description\": \"Only visible windows (default true).\"},"
"          \"pid\": {\"type\": \"integer\", \"description\": \"Optional PID filter for find_dialogs.\"},"
"          \"max_results\": {\"type\": \"integer\"},"
"          \"max_nodes\": {\"type\": \"integer\"}"
"        },"
"        \"required\": [\"action\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"a11y_tree\","
"      \"description\": \"Tier 3 accessibility tree walk via MSAA (oleacc.dll, Win2K/XP) or UI Automation (Win7+). Useful for owner-drawn controls, toolbars, and IE DOM.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"hwnd\": {\"type\": \"string\", \"description\": \"Optional target window handle (defaults to foreground window).\"},"
"          \"backend\": {\"type\": \"string\", \"enum\": [\"auto\", \"msaa\", \"uia\"], \"description\": \"Backend (default: auto).\"},"
"          \"max_depth\": {\"type\": \"integer\", \"description\": \"Maximum tree depth (default 5).\"},"
"          \"max_nodes\": {\"type\": \"integer\", \"description\": \"Maximum nodes returned (default 120).\"},"
"          \"include_invisible\": {\"type\": \"boolean\"}"
"        }"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"screen_capture\","
"      \"description\": \"Tier 4 screenshot capture via Win2K-native BitBlt to PNG. Attaches the PNG as a multimodal image on the next turn when attach_image is true.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"hwnd\": {\"type\": \"string\", \"description\": \"Optional window handle to crop to (defaults to full screen).\"},"
"          \"save_path\": {\"type\": \"string\", \"description\": \"Optional PNG output path.\"},"
"          \"max_width\": {\"type\": \"integer\", \"description\": \"Downscale width cap (default 1024).\"},"
"          \"attach_image\": {\"type\": \"boolean\", \"description\": \"Attach PNG to next model turn as image_url (default true).\"}"
"        }"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"input_send\","
"      \"description\": \"Tier 4 synthetic mouse and keyboard input via Win32 SendInput (last resort after COM/Win32/MSAA).\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"action\": {\"type\": \"string\", \"enum\": [\"move\", \"click\", \"double_click\", \"right_click\", \"key\", \"type\"]},"
"          \"x\": {\"type\": \"integer\", \"description\": \"Screen X pixel coordinate for mouse actions.\"},"
"          \"y\": {\"type\": \"integer\", \"description\": \"Screen Y pixel coordinate for mouse actions.\"},"
"          \"keys\": {\"type\": \"string\", \"description\": \"Key chord for action='key', e.g. 'Enter', 'Alt+F4', 'Ctrl+S', 'Win+R'.\"},"
"          \"text\": {\"type\": \"string\", \"description\": \"Unicode text to type for action='type'.\"}"
"        },"
"        \"required\": [\"action\"]"
"      }"
"    }"
"  }"
"]";

static const char *const BUILTIN_TOOL_NAMES[] = {
    "fs_read", "fs_edit", "fs_write", "fs_glob", "fs_grep",
    "proc_exec",
    "reg_query", "reg_write", "svc_manage", "sys_inspect",
    "com_inspect", "com_eval",
    "win32_ui", "a11y_tree",
    "screen_capture", "input_send"
};

const char *nt_tools_schema_json(void) {
    return TOOLS_SCHEMA_JSON;
}

const char *const *nt_tools_builtin_names(size_t *count_out) {
    if (count_out) *count_out = sizeof(BUILTIN_TOOL_NAMES) / sizeof(BUILTIN_TOOL_NAMES[0]);
    return BUILTIN_TOOL_NAMES;
}

char *nt_tools_build_merged_schema_json(const NtConfig *cfg, const NtMcpRegistry *mcp) {
    return nt_mcp_merge_tools_schema_json(TOOLS_SCHEMA_JSON, cfg, mcp);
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
    if (strcmp(name, "com_inspect") == 0) return nt_tool_com_inspect(args_json);
    if (strcmp(name, "com_eval") == 0)    return nt_tool_com_eval(args_json);
    if (strcmp(name, "win32_ui") == 0)    return nt_tool_win32_ui(args_json);
    if (strcmp(name, "a11y_tree") == 0)   return nt_tool_a11y_tree(args_json, caps);
    if (strcmp(name, "screen_capture") == 0) {
        return nt_tool_screen_capture(args_json,
                                      ctx ? &ctx->attached_image_url : NULL,
                                      ctx ? ctx->attached_image_label : NULL,
                                      ctx ? sizeof(ctx->attached_image_label) : 0);
    }
    if (strcmp(name, "input_send") == 0)  return nt_tool_input_send(args_json);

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
