#ifndef NTCODE_WIN32_HELP_H
#define NTCODE_WIN32_HELP_H

#ifdef _WIN32

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Extract embedded ntcode.chm to Documents\NTcode\ntcode.chm (if missing or changed)
 * and open the specified topic (e.g. "index.htm", "safety.htm") via stock hhctrl.ocx. */
void nt_help_open_topic(HWND owner, HINSTANCE hinst, const char *topic_htm);

/* Close all HTML Help windows cleanly (call on application shutdown). */
void nt_help_close_all(void);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */

#endif /* NTCODE_WIN32_HELP_H */
