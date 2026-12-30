#ifndef NTCODE_SEC_H
#define NTCODE_SEC_H

#include <stddef.h>

#include "core/strbuf.h"

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

struct NtConfig;

/* Volatile byte-zeroing (not optimized away by compiler). */
void nt_sec_zero(void *ptr, size_t len);

/* HTTP / header CRLF and token validation. */
int nt_sec_has_ctl(const char *s, int allow_tab);
int nt_sec_valid_header_name(const char *s);
int nt_sec_valid_method(const char *s);

/* DPAPI secret wrapping ("dpapi:<base64>", dynamic crypt32.dll, zero static DLLs). */
int nt_sec_is_dpapi_wrapped(const char *s);
int nt_sec_protect_string(const char *plain, char **out_wrapped);
int nt_sec_unprotect_string(const char *stored, char **out_plain);

/* Active secret redaction before disk persistence. */
void nt_sec_redact_text(const char *const *secrets, size_t secret_count,
                        const char *input, NtStrBuf *out);
void nt_sec_redact_for_config(const struct NtConfig *cfg,
                              const char *input, NtStrBuf *out);

#ifdef _WIN32
/* Remove CWD from DLL search order (XP SP1+ SetDllDirectoryW via GetProcAddress). */
void nt_sec_harden_dll_search(void);

/* Load a system DLL strictly from GetSystemDirectoryW(). */
HMODULE nt_sec_load_system_dll(const wchar_t *dll_name);

/* Resolve an OS executable under Windows dir (in_windows_dir=1) or System32 (0). */
int nt_sec_resolve_system_exe(const wchar_t *exe_name, int in_windows_dir,
                              wchar_t *out, size_t out_cap);

/* Restrict file DACL on NTFS to current user + SYSTEM + Administrators (no-op on FAT32). */
int nt_sec_restrict_file_acl(const char *path);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_SEC_H */
