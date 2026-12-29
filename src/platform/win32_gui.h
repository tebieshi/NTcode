#ifndef NTCODE_WIN32_GUI_H
#define NTCODE_WIN32_GUI_H

#include "core/config.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Launch the authentic Windows 2000 native Tahoma 8pt Win32 GUI. Returns exit code. */
int nt_gui_run(NtConfig *cfg, const NtOsCaps *caps, int keep_console, const char *resume_id);

/*
 * Classic Windows 2000 Wizard97-style Setup Wizard (no provider presets — manual entry).
 * Returns: 1 = completed and launch GUI now, 0 = completed (do not launch), -1 = canceled.
 */
int nt_gui_run_setup_wizard(NtConfig *cfg, const NtOsCaps *caps,
                            int is_first_run, int keep_console);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_WIN32_GUI_H */
