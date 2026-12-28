#ifndef NTCODE_INSTALL_HELPER_H
#define NTCODE_INSTALL_HELPER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve <Documents>\NTcode (My Documents\NTcode on Win2K/XP, Documents\NTcode on Vista/Win7). */
int nt_install_get_global_dir(char *out, size_t out_len);

/* Resolve <Documents>\NTcode\config.json. */
int nt_install_get_global_config_path(char *out, size_t out_len);

/* Copy running ntcode.exe into <Documents>\NTcode\ntcode.exe (no-op if already running from there). */
int nt_install_copy_exe_to_global(char *dest_exe_out, size_t dest_exe_len,
                                  char *errbuf, size_t errlen);

/* Create Desktop\NTcode.lnk pointing to exe_path --gui via IShellLinkW COM. */
int nt_install_create_desktop_shortcut(const char *exe_path, const char *work_dir,
                                       char *lnk_path_out, size_t lnk_path_len,
                                       char *errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_INSTALL_HELPER_H */
