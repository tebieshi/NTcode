#ifndef NTCODE_WIN32_GUI_H
#define NTCODE_WIN32_GUI_H

#include "core/config.h"
#include "platform/os_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Launch the authentic Windows 2000 native Tahoma 8pt Win32 GUI. Returns exit code. */
int nt_gui_run(NtConfig *cfg, const NtOsCaps *caps, int keep_console);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_WIN32_GUI_H */
