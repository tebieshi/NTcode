#ifndef NTCODE_VISION_TOOLS_H
#define NTCODE_VISION_TOOLS_H

#include "core/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Tier 4 screenshot capture via Win2K-native BitBlt + stb_image_write PNG.
 * If attach_image=true and PNG <= 1 MB, populates attached_image_url_out with
 * data:image/png;base64,... for the next multimodal LLM request.
 */
char *nt_tool_screen_capture(const char *args_json,
                             NtStrBuf *attached_image_url_out,
                             char *attached_label_out,
                             size_t attached_label_sz);

/*
 * Decode raw PNG/BMP/JPEG/GIF bytes from disk and attach as data:image/png;base64,...
 * (compositing alpha over white and downscaling if > 1024px or > 1 MB).
 */
char *nt_vision_attach_image_bytes(const char *path,
                                   const unsigned char *raw,
                                   size_t raw_len,
                                   NtStrBuf *attached_image_url_out,
                                   char *attached_label_out,
                                   size_t attached_label_sz);

/* Tier 4 mouse/keyboard input synthesis via Win2K-native SendInput. */
char *nt_tool_input_send(const char *args_json);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_VISION_TOOLS_H */
