#ifndef NTCODE_WIN32_IMGVIEW_H
#define NTCODE_WIN32_IMGVIEW_H

#ifdef _WIN32

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Open (or focus & reload if already open) a modeless native Win2K Image Viewer window. */
void nt_imgview_open(HWND owner, HINSTANCE hinst, HFONT font_ui, HFONT font_bold, const char *utf8_path);

/* Close all currently open Image Viewer windows cleanly. */
void nt_imgview_close_all(void);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */

#endif /* NTCODE_WIN32_IMGVIEW_H */
