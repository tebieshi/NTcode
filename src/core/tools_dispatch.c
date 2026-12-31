#include "core/tools_dispatch.h"
#include "core/embed.h"
#include "core/memory.h"

#include <stdio.h>
#include <stdlib.h>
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
"      \"description\": \"Read a text file with 1-based line numbers (UTF-8 safe, capped at 32 KB), or read a local image (.png, .bmp, .jpg, .jpeg, .gif) to attach it for visual inspection.\","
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
"      \"name\": \"proc_exec\",\n"
"      \"description\": \"Run a command through cmd.exe /C with timeout and Job Object cleanup. Built-in rg, curl (TLS 1.3), and jq shims are automatically on PATH. Set background=true for long jobs or is_daemon=true for servers.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"command\": {\"type\": \"string\", \"description\": \"Command line to execute via cmd.exe /C.\"},"
"          \"cwd\": {\"type\": \"string\", \"description\": \"Optional working directory.\"},"
"          \"timeout_ms\": {\"type\": \"integer\", \"description\": \"Optional timeout in milliseconds (default 30000 foreground, 300000 background; ignored for is_daemon=true).\"},"
"          \"background\": {\"type\": \"boolean\", \"description\": \"Run asynchronously in the background and return a task_id immediately.\"},"
"          \"label\": {\"type\": \"string\", \"description\": \"Optional short human-readable label for background tasks.\"},"
"          \"is_daemon\": {\"type\": \"boolean\", \"description\": \"Long-lived server/watcher (runs indefinitely with no timeout or completion wakeup; implies background=true).\"},"
"          \"notify_on_exit\": {\"type\": \"boolean\", \"description\": \"If true on a background non-daemon task, notify and wake the agent when it exits even if idle.\"}"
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
"      \"description\": \"Tier 4 screenshot capture to PNG. When hwnd is specified, automatically captures occluded windows (PrintWindow on XP+, focus-capture-restore on Win2K). Attaches the PNG as a multimodal image on the next turn when attach_image is true.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"hwnd\": {\"type\": \"string\", \"description\": \"Optional window handle to capture (defaults to full screen).\"},"
"          \"save_path\": {\"type\": \"string\", \"description\": \"Optional PNG output path.\"},"
"          \"max_width\": {\"type\": \"integer\", \"description\": \"Downscale width cap (default 1024).\"},"
"          \"attach_image\": {\"type\": \"boolean\", \"description\": \"Attach PNG to next model turn as image_url (default true).\"},"
"          \"bring_to_front\": {\"type\": \"boolean\", \"description\": \"Allow temporary focus-capture-restore fallback on Win2K or if PrintWindow fails (default true).\"}"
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
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"task_list\","
"      \"description\": \"List background tasks started via proc_exec(background=true) with state, PID, elapsed seconds, bytes, and log path.\","
"      \"parameters\": {\"type\": \"object\", \"properties\": {}}"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"task_output\","
"      \"description\": \"Read recent output tail from a background task's 64 KB ring buffer. Optionally block with wait_ms until the task exits instead of sleeping with ping.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"task_id\": {\"type\": \"integer\", \"description\": \"Background task ID returned by proc_exec.\"},"
"          \"tail_bytes\": {\"type\": \"integer\", \"description\": \"Optional max bytes from end of output (default 16384, max 65536).\"},"
"          \"wait_ms\": {\"type\": \"integer\", \"description\": \"Optional max milliseconds to wait for exit before returning (0..120000, default 0).\"}"
"        },"
"        \"required\": [\"task_id\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"task_stop\","
"      \"description\": \"Terminate a running background task and its child process tree.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"task_id\": {\"type\": \"integer\", \"description\": \"Background task ID to stop.\"}"
"        },"
"        \"required\": [\"task_id\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"subagent_spawn\","
"      \"description\": \"Spawn an autonomous subagent in its own isolated context. role='research' (default) is locked to read-only audit mode; role='worker' inherits approval policy and can edit files/run commands.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"prompt\": {\"type\": \"string\", \"description\": \"Clear, self-contained task description for the subagent.\"},"
"          \"label\": {\"type\": \"string\", \"description\": \"Optional short label shown in the Activity panel.\"},"
"          \"role\": {\"type\": \"string\", \"enum\": [\"research\", \"worker\"], \"description\": \"Subagent role (default: research).\"},"
"          \"notify_on_done\": {\"type\": \"boolean\", \"description\": \"If true, wake the parent agent with the result when finished even if idle.\"}"
"        },"
"        \"required\": [\"prompt\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"subagent_list\","
"      \"description\": \"List active and finished subagents with role, model, state, elapsed time, and token usage.\","
"      \"parameters\": {\"type\": \"object\", \"properties\": {}}"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"subagent_output\","
"      \"description\": \"Get a subagent's final reply (or full recent transcript when include_transcript=true).\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"subagent_id\": {\"type\": \"integer\", \"description\": \"Subagent ID returned by subagent_spawn.\"},"
"          \"include_transcript\": {\"type\": \"boolean\", \"description\": \"Return full transcript tail instead of only the final reply.\"}"
"        },"
"        \"required\": [\"subagent_id\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"subagent_wait\","
"      \"description\": \"Wait for a running subagent to finish (up to timeout_ms, default 120000) and return its final output once done.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"subagent_id\": {\"type\": \"integer\", \"description\": \"Subagent ID to wait for.\"},"
"          \"timeout_ms\": {\"type\": \"integer\", \"description\": \"Optional timeout in milliseconds (max 300000).\"}"
"        },"
"        \"required\": [\"subagent_id\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"subagent_stop\","
"      \"description\": \"Request graceful cancellation of a running subagent.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"subagent_id\": {\"type\": \"integer\", \"description\": \"Subagent ID to stop.\"}"
"        },"
"        \"required\": [\"subagent_id\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"tls_proxy\","
"      \"description\": \"Inspect, start, or stop NTcode's loopback-only HTTP->TLS 1.3 proxy bridge (127.0.0.1) for legacy Win2K/XP apps and browsers.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"action\": {\"type\": \"string\", \"enum\": [\"status\", \"start\", \"stop\"], \"description\": \"Action to perform.\"},"
"          \"port\": {\"type\": \"integer\", \"description\": \"Optional port for action='start' (1024..65535; default from config or 8088).\"}"
"        },"
"        \"required\": [\"action\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"memory_search\","
"      \"description\": \"Search persistent NTcode memory across past sessions, saved workspace/global notes, and indexed workspace files.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"query\": {\"type\": \"string\", \"description\": \"Search query text.\"},"
"          \"scope\": {\"type\": \"string\", \"enum\": [\"all\", \"session\", \"notes\", \"workspace\"], \"description\": \"Optional scope filter (default: all).\"},"
"          \"limit\": {\"type\": \"integer\", \"description\": \"Optional maximum hits to return (1..20, default: 8).\"}"
"        },"
"        \"required\": [\"query\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"memory_save\","
"      \"description\": \"Save or update a persistent Markdown memory note in workspace (.ntcode\\\\memory) or global memory storage.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"slug\": {\"type\": \"string\", \"description\": \"Short unique identifier/slug for the note.\"},"
"          \"title\": {\"type\": \"string\", \"description\": \"Optional human-readable title.\"},"
"          \"content\": {\"type\": \"string\", \"description\": \"Note content in Markdown or plain text.\"},"
"          \"scope\": {\"type\": \"string\", \"enum\": [\"workspace\", \"global\"], \"description\": \"Optional storage scope (default: workspace).\"},"
"          \"tags\": {\"type\": \"string\", \"description\": \"Optional comma-separated tags.\"}"
"        },"
"        \"required\": [\"slug\", \"content\"]"
"      }"
"    }"
"  },"
"  {"
"    \"type\": \"function\","
"    \"function\": {"
"      \"name\": \"memory_forget\","
"      \"description\": \"Delete a previously saved persistent memory note by slug from workspace or global storage.\","
"      \"parameters\": {"
"        \"type\": \"object\","
"        \"properties\": {"
"          \"slug\": {\"type\": \"string\", \"description\": \"Slug of the note to delete.\"},"
"          \"scope\": {\"type\": \"string\", \"enum\": [\"workspace\", \"global\"], \"description\": \"Optional storage scope (default: workspace).\"}"
"        },"
"        \"required\": [\"slug\"]"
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
    "screen_capture", "input_send",
    "task_list", "task_output", "task_stop",
    "subagent_spawn", "subagent_list", "subagent_output", "subagent_wait", "subagent_stop",
    "tls_proxy",
    "memory_search", "memory_save", "memory_forget"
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

char *nt_tools_build_merged_schema_json_ex(const NtConfig *cfg, const NtMcpRegistry *mcp, int is_subagent) {
    char *merged = nt_mcp_merge_tools_schema_json(TOOLS_SCHEMA_JSON, cfg, mcp);
    if (!merged || !is_subagent) return merged;

    yyjson_doc *doc = yyjson_read(merged, strlen(merged), 0);
    if (!doc || !yyjson_is_arr(yyjson_doc_get_root(doc))) {
        if (doc) yyjson_doc_free(doc);
        return merged;
    }

    yyjson_mut_doc *odoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *oarr = yyjson_mut_arr(odoc);
    yyjson_mut_doc_set_root(odoc, oarr);

    size_t idx, max;
    yyjson_val *item;
    yyjson_arr_foreach(yyjson_doc_get_root(doc), idx, max, item) {
        yyjson_val *fn = yyjson_obj_get(item, "function");
        yyjson_val *nv = fn ? yyjson_obj_get(fn, "name") : NULL;
        const char *nm = (nv && yyjson_is_str(nv)) ? yyjson_get_str(nv) : NULL;
        if (nm && strncmp(nm, "subagent_", 9) == 0) continue;
        yyjson_mut_val *cp = yyjson_val_mut_copy(odoc, item);
        if (cp) yyjson_mut_arr_add_val(oarr, cp);
    }

    char *out = yyjson_mut_write(odoc, 0, NULL);
    yyjson_mut_doc_free(odoc);
    yyjson_doc_free(doc);
    free(merged);
    return out;
}

static char *make_simple_error(const char *msg) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    yyjson_mut_obj_add_str(doc, root, "error", msg ? msg : "error");
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

static char *handle_proc_exec_or_bg(NtToolExecCtx *ctx, const char *args_json, const NtOsCaps *caps) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return nt_tool_proc_exec(args_json, caps);
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *bv = yyjson_is_obj(root) ? yyjson_obj_get(root, "background") : NULL;
    yyjson_val *dv = yyjson_is_obj(root) ? yyjson_obj_get(root, "is_daemon") : NULL;
    int is_daemon = (dv && yyjson_is_bool(dv) && yyjson_get_bool(dv)) ? 1 : 0;
    int is_bg = is_daemon || (bv && yyjson_is_bool(bv) && yyjson_get_bool(bv));
    if (!is_bg) {
        yyjson_doc_free(doc);
        return nt_tool_proc_exec(args_json, caps);
    }

    if (!ctx || !ctx->bg_mgr) {
        yyjson_doc_free(doc);
        return make_simple_error("background task manager unavailable");
    }

    yyjson_val *cv = yyjson_obj_get(root, "command");
    if (!cv || !yyjson_is_str(cv)) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required string parameter: command");
    }
    yyjson_val *lv = yyjson_obj_get(root, "label");
    yyjson_val *cwdv = yyjson_obj_get(root, "cwd");
    yyjson_val *tv = yyjson_obj_get(root, "timeout_ms");
    yyjson_val *nv = yyjson_obj_get(root, "notify_on_exit");

    NtBgTaskStartOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.command = yyjson_get_str(cv);
    opts.label = (lv && yyjson_is_str(lv)) ? yyjson_get_str(lv) : NULL;
    opts.cwd = (cwdv && yyjson_is_str(cwdv)) ? yyjson_get_str(cwdv) : ctx->workspace_cwd;
    opts.timeout_ms = (tv && yyjson_is_uint(tv)) ? (uint32_t)yyjson_get_uint(tv) : 0;
    opts.is_daemon = is_daemon;
    opts.notify_on_exit = (nv && yyjson_is_bool(nv) && yyjson_get_bool(nv) && !is_daemon) ? 1 : 0;

    NtBgTaskInfo info;
    char err[256] = {0};
    int tid = nt_bg_task_start(ctx->bg_mgr, &opts, &info, err, sizeof(err));
    yyjson_doc_free(doc);
    if (tid <= 0) return make_simple_error(err[0] ? err : "failed to start background task");

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_bool(od, r, "background", true);
    yyjson_mut_obj_add_int(od, r, "task_id", info.id);
    yyjson_mut_obj_add_str(od, r, "label", info.label);
    yyjson_mut_obj_add_str(od, r, "state", nt_bg_state_name(info.state));
    yyjson_mut_obj_add_uint(od, r, "pid", info.pid);
    yyjson_mut_obj_add_bool(od, r, "is_daemon", info.is_daemon != 0);
    yyjson_mut_obj_add_bool(od, r, "notify_on_exit", info.notify_on_exit != 0);
    yyjson_mut_obj_add_str(od, r, "log_path", info.log_path);
    char *s = yyjson_mut_write(od, 0, NULL);
    yyjson_mut_doc_free(od);
    return s;
}

static char *handle_task_list(NtToolExecCtx *ctx) {
    NtBgTaskInfo *items = NULL;
    size_t count = 0;
    if (ctx && ctx->bg_mgr) {
        nt_bg_task_list(ctx->bg_mgr, &items, &count);
    }
    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_uint(od, r, "count", (uint64_t)count);
    yyjson_mut_val *arr = yyjson_mut_arr(od);
    for (size_t i = 0; i < count; ++i) {
        yyjson_mut_val *o = yyjson_mut_obj(od);
        yyjson_mut_obj_add_int(od, o, "task_id", items[i].id);
        yyjson_mut_obj_add_str(od, o, "label", items[i].label);
        yyjson_mut_obj_add_str(od, o, "command", items[i].command);
        yyjson_mut_obj_add_str(od, o, "state", nt_bg_state_name(items[i].state));
        yyjson_mut_obj_add_uint(od, o, "exit_code", items[i].exit_code);
        yyjson_mut_obj_add_uint(od, o, "pid", items[i].pid);
        yyjson_mut_obj_add_uint(od, o, "elapsed_sec", items[i].elapsed_sec);
        yyjson_mut_obj_add_uint(od, o, "total_bytes", items[i].total_bytes);
        yyjson_mut_obj_add_bool(od, o, "is_daemon", items[i].is_daemon != 0);
        yyjson_mut_obj_add_bool(od, o, "notify_on_exit", items[i].notify_on_exit != 0);
        yyjson_mut_obj_add_str(od, o, "log_path", items[i].log_path);
        yyjson_mut_arr_add_val(arr, o);
    }
    yyjson_mut_obj_add_val(od, r, "tasks", arr);
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    free(items);
    return s;
}

static char *handle_task_output(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->bg_mgr) return make_simple_error("background task manager unavailable");
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *idv = yyjson_obj_get(root, "task_id");
    if (!idv || !yyjson_is_int(idv)) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required integer parameter: task_id");
    }
    int tid = (int)yyjson_get_int(idv);
    yyjson_val *tv = yyjson_obj_get(root, "tail_bytes");
    size_t tail = (tv && yyjson_is_uint(tv)) ? (size_t)yyjson_get_uint(tv) : 16384u;
    yyjson_val *wv = yyjson_obj_get(root, "wait_ms");
    uint32_t wait_ms = 0;
    if (wv && yyjson_is_uint(wv)) {
        uint64_t raw_w = yyjson_get_uint(wv);
        if (raw_w > 120000u) raw_w = 120000u;
        wait_ms = (uint32_t)raw_w;
    }
    yyjson_doc_free(doc);

    uint32_t waited_ms = 0;
    if (wait_ms > 0) {
        if (nt_bg_task_wait(ctx->bg_mgr, tid, wait_ms, ctx->should_cancel, ctx->cancel_ctx, &waited_ms) != 0) {
            return make_simple_error("task not found");
        }
    }

    NtStrBuf out;
    nt_sb_init(&out);
    uint64_t total = 0;
    int trunc = 0;
    NtBgTaskState st = NT_BG_FAILED;
    unsigned long ec = 0;
    if (nt_bg_task_read_output(ctx->bg_mgr, tid, tail, &out, &total, &trunc, &st, &ec) != 0) {
        nt_sb_free(&out);
        return make_simple_error("task not found");
    }

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_int(od, r, "task_id", tid);
    yyjson_mut_obj_add_str(od, r, "state", nt_bg_state_name(st));
    yyjson_mut_obj_add_uint(od, r, "exit_code", ec);
    yyjson_mut_obj_add_uint(od, r, "total_bytes", total);
    yyjson_mut_obj_add_bool(od, r, "truncated", trunc != 0);
    if (wait_ms > 0) {
        yyjson_mut_obj_add_uint(od, r, "waited_ms", waited_ms);
    }
    yyjson_mut_obj_add_str(od, r, "output", out.data ? out.data : "");
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    nt_sb_free(&out);
    return s;
}

static char *handle_task_stop(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->bg_mgr) return make_simple_error("background task manager unavailable");
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *idv = yyjson_obj_get(yyjson_doc_get_root(doc), "task_id");
    if (!idv || !yyjson_is_int(idv)) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required integer parameter: task_id");
    }
    int tid = (int)yyjson_get_int(idv);
    yyjson_doc_free(doc);
    if (nt_bg_task_stop(ctx->bg_mgr, tid) != 0) return make_simple_error("task not found");

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_int(od, r, "task_id", tid);
    yyjson_mut_obj_add_str(od, r, "state", "stopping");
    char *s = yyjson_mut_write(od, 0, NULL);
    yyjson_mut_doc_free(od);
    return s;
}

static char *handle_tls_proxy(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->proxy_status) return make_simple_error("TLS proxy control unavailable");
    yyjson_doc *doc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *av = yyjson_obj_get(root, "action");
    if (!av || !yyjson_is_str(av) || !yyjson_get_str(av)[0]) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required string parameter: action");
    }
    char action[16];
    snprintf(action, sizeof(action), "%s", yyjson_get_str(av));
    uint16_t port = (ctx->cfg && ctx->cfg->tls_proxy_port >= 1024u)
        ? ctx->cfg->tls_proxy_port : 8088u;
    yyjson_val *pv = yyjson_obj_get(root, "port");
    if (pv && yyjson_is_uint(pv)) {
        uint64_t rp = yyjson_get_uint(pv);
        if (rp >= 1024u && rp <= 65535u) port = (uint16_t)rp;
    }
    yyjson_doc_free(doc);

    if (strcmp(action, "status") == 0) {
        int running = 0;
        uint16_t rport = 0;
        unsigned long reqs = 0, errs = 0;
        ctx->proxy_status(ctx->proxy_ctx, &running, &rport, &reqs, &errs);
        yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *r = yyjson_mut_obj(od);
        yyjson_mut_doc_set_root(od, r);
        yyjson_mut_obj_add_bool(od, r, "ok", true);
        yyjson_mut_obj_add_str(od, r, "action", "status");
        yyjson_mut_obj_add_bool(od, r, "running", running != 0);
        yyjson_mut_obj_add_uint(od, r, "port", running ? rport : 0u);
        yyjson_mut_obj_add_uint(od, r, "requests", reqs);
        yyjson_mut_obj_add_uint(od, r, "errors", errs);
        yyjson_mut_obj_add_bool(od, r, "verify_tls", (ctx->cfg && !ctx->cfg->verify_tls) ? false : true);
        if (running && rport > 0) {
            char burl[64];
            snprintf(burl, sizeof(burl), "http://127.0.0.1:%u/", (unsigned)rport);
            yyjson_mut_obj_add_strcpy(od, r, "base_url", burl);
        }
        char *s = yyjson_mut_write(od, 0, NULL);
        yyjson_mut_doc_free(od);
        return s;
    }

    if (strcmp(action, "start") == 0) {
        if (ctx->is_subagent || !ctx->proxy_start) {
            return make_simple_error("subagents cannot start or stop the TLS proxy");
        }
        char perr[256] = {0};
        if (ctx->proxy_start(ctx->proxy_ctx, port, perr, sizeof(perr)) != 0) {
            return make_simple_error(perr[0] ? perr : "failed to start TLS 1.3 proxy");
        }
        int running = 0;
        uint16_t rport = port;
        unsigned long reqs = 0, errs = 0;
        ctx->proxy_status(ctx->proxy_ctx, &running, &rport, &reqs, &errs);
        yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *r = yyjson_mut_obj(od);
        yyjson_mut_doc_set_root(od, r);
        yyjson_mut_obj_add_bool(od, r, "ok", true);
        yyjson_mut_obj_add_str(od, r, "action", "start");
        yyjson_mut_obj_add_bool(od, r, "running", running != 0);
        yyjson_mut_obj_add_uint(od, r, "port", rport);
        yyjson_mut_obj_add_bool(od, r, "verify_tls", (ctx->cfg && !ctx->cfg->verify_tls) ? false : true);
        char burl[64];
        snprintf(burl, sizeof(burl), "http://127.0.0.1:%u/", (unsigned)rport);
        yyjson_mut_obj_add_strcpy(od, r, "base_url", burl);
        char *s = yyjson_mut_write(od, 0, NULL);
        yyjson_mut_doc_free(od);
        return s;
    }

    if (strcmp(action, "stop") == 0) {
        if (ctx->is_subagent || !ctx->proxy_stop) {
            return make_simple_error("subagents cannot start or stop the TLS proxy");
        }
        ctx->proxy_stop(ctx->proxy_ctx);
        yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *r = yyjson_mut_obj(od);
        yyjson_mut_doc_set_root(od, r);
        yyjson_mut_obj_add_bool(od, r, "ok", true);
        yyjson_mut_obj_add_str(od, r, "action", "stop");
        yyjson_mut_obj_add_bool(od, r, "running", false);
        char *s = yyjson_mut_write(od, 0, NULL);
        yyjson_mut_doc_free(od);
        return s;
    }

    return make_simple_error("invalid action (expected status, start, or stop)");
}

static char *handle_subagent_spawn(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || ctx->is_subagent) return make_simple_error("nested subagents are disabled");
    if (!ctx->sub_mgr || !ctx->cfg) return make_simple_error("subagent manager unavailable");
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *pv = yyjson_obj_get(root, "prompt");
    if (!pv || !yyjson_is_str(pv) || !yyjson_get_str(pv)[0]) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required string parameter: prompt");
    }
    yyjson_val *lv = yyjson_obj_get(root, "label");
    yyjson_val *rv = yyjson_obj_get(root, "role");
    yyjson_val *nv = yyjson_obj_get(root, "notify_on_done");

    NtSubagentSpawnOpts opts;
    memset(&opts, 0, sizeof(opts));
    opts.prompt = yyjson_get_str(pv);
    opts.label = (lv && yyjson_is_str(lv)) ? yyjson_get_str(lv) : NULL;
    opts.role = (rv && yyjson_is_str(rv)) ? yyjson_get_str(rv) : "research";
    opts.notify_on_done = (nv && yyjson_is_bool(nv) && yyjson_get_bool(nv)) ? 1 : 0;

    NtSubagentInfo info;
    char err[256] = {0};
    int sid = nt_sub_spawn(ctx->sub_mgr, &opts, ctx->cfg, &info, err, sizeof(err));
    yyjson_doc_free(doc);
    if (sid <= 0) return make_simple_error(err[0] ? err : "failed to spawn subagent");

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_int(od, r, "subagent_id", info.id);
    yyjson_mut_obj_add_str(od, r, "label", info.label);
    yyjson_mut_obj_add_str(od, r, "role", info.role);
    yyjson_mut_obj_add_str(od, r, "model", info.model);
    yyjson_mut_obj_add_str(od, r, "state", nt_sub_state_name(info.state));
    yyjson_mut_obj_add_bool(od, r, "notify_on_done", info.notify_on_done != 0);
    char *s = yyjson_mut_write(od, 0, NULL);
    yyjson_mut_doc_free(od);
    return s;
}

static char *handle_subagent_list(NtToolExecCtx *ctx) {
    NtSubagentInfo *items = NULL;
    size_t count = 0;
    if (ctx && ctx->sub_mgr) {
        nt_sub_list(ctx->sub_mgr, &items, &count);
    }
    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_uint(od, r, "count", (uint64_t)count);
    yyjson_mut_val *arr = yyjson_mut_arr(od);
    for (size_t i = 0; i < count; ++i) {
        yyjson_mut_val *o = yyjson_mut_obj(od);
        yyjson_mut_obj_add_int(od, o, "subagent_id", items[i].id);
        yyjson_mut_obj_add_str(od, o, "label", items[i].label);
        yyjson_mut_obj_add_str(od, o, "role", items[i].role);
        yyjson_mut_obj_add_str(od, o, "model", items[i].model);
        yyjson_mut_obj_add_str(od, o, "state", nt_sub_state_name(items[i].state));
        yyjson_mut_obj_add_uint(od, o, "elapsed_sec", items[i].elapsed_sec);
        yyjson_mut_obj_add_uint(od, o, "total_tokens", items[i].total_tokens);
        yyjson_mut_obj_add_bool(od, o, "notify_on_done", items[i].notify_on_done != 0);
        if (items[i].error[0]) yyjson_mut_obj_add_str(od, o, "error", items[i].error);
        yyjson_mut_arr_add_val(arr, o);
    }
    yyjson_mut_obj_add_val(od, r, "subagents", arr);
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    free(items);
    return s;
}

static char *handle_subagent_output(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->sub_mgr) return make_simple_error("subagent manager unavailable");
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *idv = yyjson_obj_get(root, "subagent_id");
    if (!idv || !yyjson_is_int(idv)) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required integer parameter: subagent_id");
    }
    int sid = (int)yyjson_get_int(idv);
    yyjson_val *tv = yyjson_obj_get(root, "include_transcript");
    int inc_tr = (tv && yyjson_is_bool(tv) && yyjson_get_bool(tv)) ? 1 : 0;
    yyjson_doc_free(doc);

    NtStrBuf out;
    nt_sb_init(&out);
    NtSubagentState st = NT_SUB_FAILED;
    char err[256] = {0};
    if (nt_sub_get_output(ctx->sub_mgr, sid, inc_tr, &out, &st, err, sizeof(err)) != 0) {
        nt_sb_free(&out);
        return make_simple_error("subagent not found");
    }

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_int(od, r, "subagent_id", sid);
    yyjson_mut_obj_add_str(od, r, "state", nt_sub_state_name(st));
    if (err[0]) yyjson_mut_obj_add_str(od, r, "error", err);
    yyjson_mut_obj_add_str(od, r, "output", out.data ? out.data : "");
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    nt_sb_free(&out);
    return s;
}

static char *handle_subagent_wait(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->sub_mgr) return make_simple_error("subagent manager unavailable");
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *idv = yyjson_obj_get(root, "subagent_id");
    if (!idv || !yyjson_is_int(idv)) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required integer parameter: subagent_id");
    }
    int sid = (int)yyjson_get_int(idv);
    yyjson_val *tv = yyjson_obj_get(root, "timeout_ms");
    uint32_t tmo = (tv && yyjson_is_uint(tv)) ? (uint32_t)yyjson_get_uint(tv) : 120000u;
    yyjson_doc_free(doc);

    NtSubagentInfo info;
    int timed_out = 0;
    if (nt_sub_wait(ctx->sub_mgr, sid, tmo, &info, &timed_out) != 0) {
        return make_simple_error("subagent not found");
    }

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_int(od, r, "subagent_id", info.id);
    yyjson_mut_obj_add_str(od, r, "state", nt_sub_state_name(info.state));
    yyjson_mut_obj_add_bool(od, r, "timed_out", timed_out != 0);
    yyjson_mut_obj_add_uint(od, r, "elapsed_sec", info.elapsed_sec);
    yyjson_mut_obj_add_uint(od, r, "total_tokens", info.total_tokens);
    if (info.error[0]) yyjson_mut_obj_add_str(od, r, "error", info.error);
    NtStrBuf out;
    nt_sb_init(&out);
    if (!timed_out && info.state != NT_SUB_RUNNING) {
        NtSubagentState st_dummy = info.state;
        nt_sub_get_output(ctx->sub_mgr, sid, 0, &out, &st_dummy, NULL, 0);
        yyjson_mut_obj_add_str(od, r, "output", out.data ? out.data : "");
    }
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    nt_sb_free(&out);
    return s;
}

static char *handle_subagent_stop(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->sub_mgr) return make_simple_error("subagent manager unavailable");
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *idv = yyjson_obj_get(yyjson_doc_get_root(doc), "subagent_id");
    if (!idv || !yyjson_is_int(idv)) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required integer parameter: subagent_id");
    }
    int sid = (int)yyjson_get_int(idv);
    yyjson_doc_free(doc);
    if (nt_sub_stop(ctx->sub_mgr, sid) != 0) return make_simple_error("subagent not found");

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_int(od, r, "subagent_id", sid);
    yyjson_mut_obj_add_str(od, r, "state", "stopping");
    char *s = yyjson_mut_write(od, 0, NULL);
    yyjson_mut_doc_free(od);
    return s;
}

static char *handle_memory_search(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->store) return make_simple_error("memory store unavailable");
    yyjson_doc *doc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return make_simple_error("arguments must be a JSON object");
    }
    yyjson_val *qv = yyjson_obj_get(root, "query");
    if (!qv || !yyjson_is_str(qv) || !yyjson_get_str(qv)[0]) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required string parameter: query");
    }
    const char *query = yyjson_get_str(qv);
    yyjson_val *sv = yyjson_obj_get(root, "scope");
    const char *scope = (sv && yyjson_is_str(sv) && yyjson_get_str(sv)[0]) ? yyjson_get_str(sv) : "all";
    size_t limit = 8;
    yyjson_val *lv = yyjson_obj_get(root, "limit");
    if (lv && yyjson_is_int(lv)) {
        int64_t rl = yyjson_get_int(lv);
        if (rl < 1) rl = 1;
        if (rl > 20) rl = 20;
        limit = (size_t)rl;
    }

    if (ctx->cfg && ctx->cfg->memory_enabled) {
        nt_memory_sync_notes(ctx->store, ctx->cfg, ctx->embed_cache, ctx->workspace_cwd, ctx->global_dir, NULL);
    }

    NtMemoryHit *hits = NULL;
    size_t count = 0;
    const char *mode = "fts5";
    char err[256] = {0};
    int rc = nt_memory_search(ctx->store, ctx->cfg, ctx->embed_cache,
                              query, scope, limit,
                              &hits, &count,
                              &mode,
                              err, sizeof(err));
    yyjson_doc_free(doc);
    if (rc != 0) {
        free(hits);
        return make_simple_error(err[0] ? err : "memory search failed");
    }

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_str(od, r, "mode", mode);
    yyjson_mut_obj_add_uint(od, r, "count", (uint64_t)count);
    yyjson_mut_val *arr = yyjson_mut_arr(od);
    for (size_t i = 0; i < count; ++i) {
        yyjson_mut_val *o = yyjson_mut_obj(od);
        yyjson_mut_obj_add_str(od, o, "source", hits[i].source);
        yyjson_mut_obj_add_str(od, o, "doc_key", hits[i].doc_key);
        yyjson_mut_obj_add_str(od, o, "title", hits[i].title);
        yyjson_mut_obj_add_str(od, o, "session_id", hits[i].session_id);
        yyjson_mut_obj_add_str(od, o, "file_path", hits[i].file_path);
        yyjson_mut_obj_add_real(od, o, "score", hits[i].score);
        yyjson_mut_obj_add_str(od, o, "snippet", hits[i].snippet);
        yyjson_mut_arr_add_val(arr, o);
    }
    yyjson_mut_obj_add_val(od, r, "hits", arr);
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    free(hits);
    return s;
}

static char *handle_memory_save(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->store) return make_simple_error("memory store unavailable");
    yyjson_doc *doc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return make_simple_error("arguments must be a JSON object");
    }
    yyjson_val *slugv = yyjson_obj_get(root, "slug");
    if (!slugv || !yyjson_is_str(slugv) || !yyjson_get_str(slugv)[0]) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required string parameter: slug");
    }
    yyjson_val *cv = yyjson_obj_get(root, "content");
    if (!cv || !yyjson_is_str(cv) || !yyjson_get_str(cv)[0]) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required string parameter: content");
    }
    const char *slug = yyjson_get_str(slugv);
    const char *content = yyjson_get_str(cv);
    yyjson_val *tv = yyjson_obj_get(root, "title");
    const char *title = (tv && yyjson_is_str(tv)) ? yyjson_get_str(tv) : NULL;
    yyjson_val *tgv = yyjson_obj_get(root, "tags");
    const char *tags = (tgv && yyjson_is_str(tgv)) ? yyjson_get_str(tgv) : NULL;
    yyjson_val *sv = yyjson_obj_get(root, "scope");
    const char *scope = (sv && yyjson_is_str(sv) && yyjson_get_str(sv)[0]) ? yyjson_get_str(sv) : "workspace";
    int is_global = 0;
    if (strcmp(scope, "global") == 0) {
        is_global = 1;
    } else if (strcmp(scope, "workspace") != 0) {
        yyjson_doc_free(doc);
        return make_simple_error("invalid scope (expected workspace or global)");
    }

    char saved_path[520] = {0};
    char err[256] = {0};
    int rc = nt_memory_save_note(ctx->store, ctx->cfg, ctx->embed_cache,
                                 ctx->workspace_cwd, ctx->global_dir,
                                 is_global, slug, title, tags, content,
                                 saved_path, sizeof(saved_path),
                                 err, sizeof(err));
    if (rc != 0) {
        yyjson_doc_free(doc);
        return make_simple_error(err[0] ? err : "failed to save memory note");
    }

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_str(od, r, "scope", scope);
    yyjson_mut_obj_add_str(od, r, "path", saved_path);
    yyjson_mut_obj_add_str(od, r, "slug", slug);
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    yyjson_doc_free(doc);
    return s;
}

static char *handle_memory_forget(NtToolExecCtx *ctx, const char *args_json) {
    if (!ctx || !ctx->store) return make_simple_error("memory store unavailable");
    yyjson_doc *doc = (args_json && *args_json) ? yyjson_read(args_json, strlen(args_json), 0) : NULL;
    if (!doc) return make_simple_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        return make_simple_error("arguments must be a JSON object");
    }
    yyjson_val *slugv = yyjson_obj_get(root, "slug");
    if (!slugv || !yyjson_is_str(slugv) || !yyjson_get_str(slugv)[0]) {
        yyjson_doc_free(doc);
        return make_simple_error("missing required string parameter: slug");
    }
    const char *slug = yyjson_get_str(slugv);
    yyjson_val *sv = yyjson_obj_get(root, "scope");
    const char *scope = (sv && yyjson_is_str(sv) && yyjson_get_str(sv)[0]) ? yyjson_get_str(sv) : "workspace";
    int is_global = 0;
    if (strcmp(scope, "global") == 0) {
        is_global = 1;
    } else if (strcmp(scope, "workspace") != 0) {
        yyjson_doc_free(doc);
        return make_simple_error("invalid scope (expected workspace or global)");
    }

    char err[256] = {0};
    int rc = nt_memory_forget_note(ctx->store, ctx->workspace_cwd, ctx->global_dir,
                                   is_global, slug, err, sizeof(err));
    if (rc != 0) {
        yyjson_doc_free(doc);
        return make_simple_error(err[0] ? err : "failed to forget memory note");
    }

    yyjson_mut_doc *od = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *r = yyjson_mut_obj(od);
    yyjson_mut_doc_set_root(od, r);
    yyjson_mut_obj_add_bool(od, r, "ok", true);
    yyjson_mut_obj_add_str(od, r, "scope", scope);
    yyjson_mut_obj_add_str(od, r, "slug", slug);
    char *s = yyjson_mut_write(od, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(od);
    yyjson_doc_free(doc);
    return s;
}

char *nt_tools_execute(NtToolExecCtx *ctx, const char *name, const char *args_json) {
    if (!name) return NULL;
    NtStore *store = ctx ? ctx->store : NULL;
    const char *sid = ctx ? ctx->session_id : NULL;
    int tid = ctx ? ctx->turn_id : 0;
    int *seq = ctx ? &ctx->mutation_seq : NULL;
    const NtOsCaps *caps = ctx ? ctx->caps : NULL;

    if (strcmp(name, "fs_read") == 0) {
        return nt_tool_fs_read(args_json,
                               ctx ? &ctx->attached_image_url : NULL,
                               ctx ? ctx->attached_image_label : NULL,
                               ctx ? sizeof(ctx->attached_image_label) : 0);
    }
    if (strcmp(name, "fs_edit") == 0)     return nt_tool_fs_edit(args_json, store, sid, tid, seq);
    if (strcmp(name, "fs_write") == 0)    return nt_tool_fs_write(args_json, store, sid, tid, seq);
    if (strcmp(name, "fs_glob") == 0)     return nt_tool_fs_glob(args_json);
    if (strcmp(name, "fs_grep") == 0)     return nt_tool_fs_grep(args_json);
    if (strcmp(name, "proc_exec") == 0)   return handle_proc_exec_or_bg(ctx, args_json, caps);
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
    if (strcmp(name, "input_send") == 0)      return nt_tool_input_send(args_json);
    if (strcmp(name, "task_list") == 0)       return handle_task_list(ctx);
    if (strcmp(name, "task_output") == 0)     return handle_task_output(ctx, args_json);
    if (strcmp(name, "task_stop") == 0)       return handle_task_stop(ctx, args_json);
    if (strcmp(name, "subagent_spawn") == 0)  return handle_subagent_spawn(ctx, args_json);
    if (strcmp(name, "subagent_list") == 0)   return handle_subagent_list(ctx);
    if (strcmp(name, "subagent_output") == 0) return handle_subagent_output(ctx, args_json);
    if (strcmp(name, "subagent_wait") == 0)   return handle_subagent_wait(ctx, args_json);
    if (strcmp(name, "subagent_stop") == 0)   return handle_subagent_stop(ctx, args_json);
    if (strcmp(name, "tls_proxy") == 0)       return handle_tls_proxy(ctx, args_json);
    if (strcmp(name, "memory_search") == 0)   return handle_memory_search(ctx, args_json);
    if (strcmp(name, "memory_save") == 0)     return handle_memory_save(ctx, args_json);
    if (strcmp(name, "memory_forget") == 0)   return handle_memory_forget(ctx, args_json);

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
