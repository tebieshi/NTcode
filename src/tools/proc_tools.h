#ifndef NTCODE_PROC_TOOLS_H
#define NTCODE_PROC_TOOLS_H

#include <stddef.h>

#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Ensure %TEMP%\ntcode-shims\ contains FAT32/NTFS-safe .cmd wrappers
 * for rg, curl, and jq pointing back to this executable's --applet mode.
 */
int nt_proc_ensure_shims(char *shim_dir_out, size_t shim_dir_len);

/* Build a Unicode environment block with shim_dir prepended to PATH and API keys stripped. */
#ifdef _WIN32
wchar_t *nt_proc_build_shim_env(const char *shim_dir);
int nt_proc_write_temp_cmd(const char *command, char *path_out, size_t path_cap);
#endif

/* Execute a shell command via cmd.exe /C with Job Object cleanup and shim PATH. */
char *nt_tool_proc_exec(const char *args_json, const NtOsCaps *caps);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_PROC_TOOLS_H */
