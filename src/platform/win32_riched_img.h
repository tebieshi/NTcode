#ifndef NTCODE_WIN32_RICHED_IMG_H
#define NTCODE_WIN32_RICHED_IMG_H

#ifdef _WIN32

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Decode PNG/BMP/JPEG at utf8_path, downscale to fit max_w x max_h (never upscaling),
 * and embed as a static OLE bitmap object at the current selection/caret of h_riched.
 *
 * Caller should temporarily clear ES_READONLY (EM_SETREADONLY FALSE -> insert -> TRUE)
 * when inserting into a read-only RichEdit20W transcript.
 *
 * Returns 0 on success (writing displayed pixel dimensions to out_w/out_h), -1 on failure.
 */
int nt_riched_insert_image_thumb(HWND h_riched, const char *utf8_path,
                                 int max_w, int max_h,
                                 int *out_w, int *out_h);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */

#endif /* NTCODE_WIN32_RICHED_IMG_H */
