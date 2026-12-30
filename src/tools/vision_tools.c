#include "tools/vision_tools.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "platform/utf.h"
#include "platform/win32_imgview.h"
#include "tools/fs_tools.h"
#include "yyjson.h"

#ifndef KEYEVENTF_UNICODE
#define KEYEVENTF_UNICODE 0x0004
#endif
#ifndef CAPTUREBLT
#define CAPTUREBLT 0x40000000
#endif

#define MAX_ATTACH_PNG_BYTES (1024u * 1024u)

static char *make_vis_error(const char *msg) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    yyjson_mut_obj_add_str(doc, root, "error", msg ? msg : "vision_tools error");
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

static void png_write_cb(void *ctx, void *data, int size) {
    if (ctx && data && size > 0) {
        nt_sb_append((NtStrBuf *)ctx, (const char *)data, (size_t)size);
    }
}

static int parse_opt_hwnd(yyjson_val *v, HWND *out) {
    if (!v || !out) return 0;
    uintptr_t raw = 0;
    if (yyjson_is_uint(v)) {
        raw = (uintptr_t)yyjson_get_uint(v);
    } else if (yyjson_is_str(v)) {
        const char *s = yyjson_get_str(v);
        if (!s || !*s) return 0;
        char *endp = NULL;
        unsigned long long p = strtoull(s, &endp, 0);
        if (endp == s) return -1;
        raw = (uintptr_t)p;
    } else {
        return -1;
    }
    HWND h = (HWND)raw;
    if (!h || !IsWindow(h)) return -1;
    *out = h;
    return 1;
}

/* Simple area-average / nearest RGB downscaler for crisp compact screenshots. */
static unsigned char *downscale_rgb(const unsigned char *src, int sw, int sh,
                                    int dw, int dh) {
    unsigned char *dst = (unsigned char *)malloc((size_t)dw * (size_t)dh * 3u);
    if (!dst) return NULL;

    for (int y = 0; y < dh; ++y) {
        int y0 = (y * sh) / dh;
        int y1 = ((y + 1) * sh) / dh;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; ++x) {
            int x0 = (x * sw) / dw;
            int x1 = ((x + 1) * sw) / dw;
            if (x1 <= x0) x1 = x0 + 1;

            unsigned long r = 0, g = 0, b = 0, n = 0;
            for (int sy = y0; sy < y1; ++sy) {
                const unsigned char *row = src + ((size_t)sy * (size_t)sw * 3u);
                for (int sx = x0; sx < x1; ++sx) {
                    const unsigned char *px = row + ((size_t)sx * 3u);
                    r += px[0];
                    g += px[1];
                    b += px[2];
                    ++n;
                }
            }
            unsigned char *op = dst + (((size_t)y * (size_t)dw + (size_t)x) * 3u);
            op[0] = (unsigned char)(r / n);
            op[1] = (unsigned char)(g / n);
            op[2] = (unsigned char)(b / n);
        }
    }
    return dst;
}

typedef BOOL (WINAPI *PFN_PrintWindow)(HWND, HDC, UINT);

static void force_foreground_win(HWND target) {
    if (!target || !IsWindow(target)) return;
    if (IsIconic(target)) ShowWindow(target, SW_RESTORE);
    HWND fg = GetForegroundWindow();
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD cur_tid = GetCurrentThreadId();
    if (fg_tid && fg_tid != cur_tid) AttachThreadInput(cur_tid, fg_tid, TRUE);
    BringWindowToTop(target);
    SetForegroundWindow(target);
    if (fg_tid && fg_tid != cur_tid) AttachThreadInput(cur_tid, fg_tid, FALSE);
}

static int is_dib_all_black(const unsigned char *bgra, int w, int h) {
    if (!bgra || w <= 0 || h <= 0) return 1;
    size_t npix = (size_t)w * (size_t)h;
    size_t step = (npix > 4096u) ? (npix / 4096u) : 1u;
    for (size_t i = 0; i < npix; i += step) {
        if (bgra[i * 4 + 0] != 0 || bgra[i * 4 + 1] != 0 || bgra[i * 4 + 2] != 0) {
            return 0;
        }
    }
    return 1;
}

static int read_hbitmap_bgra(HDC hMem, HBITMAP hBmp, int w, int h, unsigned char **out_bgra) {
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    unsigned char *bgra = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
    if (!bgra) return -1;
    int lines = GetDIBits(hMem, hBmp, 0, (UINT)h, bgra, &bi, DIB_RGB_COLORS);
    if (lines != h) {
        free(bgra);
        return -1;
    }
    *out_bgra = bgra;
    return 0;
}

char *nt_tool_screen_capture(const char *args_json,
                             NtStrBuf *attached_image_url_out,
                             char *attached_label_out,
                             size_t attached_label_sz) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "{}", args_json ? strlen(args_json) : 2, 0);
    if (!doc) return make_vis_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);

    HWND target = NULL;
    int hr = parse_opt_hwnd(yyjson_obj_get(root, "hwnd"), &target);
    if (hr < 0) {
        yyjson_doc_free(doc);
        return make_vis_error("invalid hwnd");
    }

    yyjson_val *spv = yyjson_obj_get(root, "save_path");
    char save_path[MAX_PATH * 2];
    if (yyjson_is_str(spv) && yyjson_get_len(spv) > 0) {
        snprintf(save_path, sizeof(save_path), "%s", yyjson_get_str(spv));
    } else {
        snprintf(save_path, sizeof(save_path), ".ntcode\\cap_%lu.png", (unsigned long)GetTickCount());
    }

    yyjson_val *mwv = yyjson_obj_get(root, "max_width");
    int max_width = (yyjson_is_int(mwv) && yyjson_get_int(mwv) >= 160) ? (int)yyjson_get_int(mwv) : 1024;
    if (max_width > 1920) max_width = 1920;

    yyjson_val *av = yyjson_obj_get(root, "attach_image");
    int attach = yyjson_is_bool(av) ? (yyjson_get_bool(av) ? 1 : 0) : 1;

    yyjson_val *bfv = yyjson_obj_get(root, "bring_to_front");
    int bring_to_front = yyjson_is_bool(bfv) ? (yyjson_get_bool(bfv) ? 1 : 0) : 1;

    int scr_w = GetSystemMetrics(SM_CXSCREEN);
    int scr_h = GetSystemMetrics(SM_CYSCREEN);
    if (scr_w <= 0 || scr_h <= 0) {
        yyjson_doc_free(doc);
        return make_vis_error("GetSystemMetrics failed");
    }

    HDC hScreen = GetDC(NULL);
    if (!hScreen) {
        yyjson_doc_free(doc);
        return make_vis_error("GetDC(NULL) failed");
    }
    HDC hMem = CreateCompatibleDC(hScreen);
    if (!hMem) {
        ReleaseDC(NULL, hScreen);
        yyjson_doc_free(doc);
        return make_vis_error("CreateCompatibleDC failed");
    }

    const char *method = "bitblt";
    int cap_x = 0, cap_y = 0, cap_w = scr_w, cap_h = scr_h;
    unsigned char *bgra = NULL;

    /* Path 1: On XP/Vista/Win7, try PrintWindow(hwnd) first so occluded windows capture cleanly
     * without stealing focus or flickering. */
    if (target && !IsIconic(target)) {
        RECT rc;
        if (GetWindowRect(target, &rc) && rc.right > rc.left && rc.bottom > rc.top) {
            int pw_w = rc.right - rc.left;
            int pw_h = rc.bottom - rc.top;
            HMODULE h_u32 = GetModuleHandleW(L"user32.dll");
            union { FARPROC fp; PFN_PrintWindow fn; } u;
            u.fp = h_u32 ? GetProcAddress(h_u32, "PrintWindow") : NULL;
            if (u.fn) {
                HBITMAP hBmp = CreateCompatibleBitmap(hScreen, pw_w, pw_h);
                if (hBmp) {
                    HGDIOBJ old = SelectObject(hMem, hBmp);
                    BOOL pw_ok = u.fn(target, hMem, 0);
                    SelectObject(hMem, old);
                    if (pw_ok) {
                        unsigned char *try_bgra = NULL;
                        if (read_hbitmap_bgra(hMem, hBmp, pw_w, pw_h, &try_bgra) == 0 &&
                            !is_dib_all_black(try_bgra, pw_w, pw_h)) {
                            bgra = try_bgra;
                            cap_w = pw_w;
                            cap_h = pw_h;
                            method = "print_window";
                        } else {
                            free(try_bgra);
                        }
                    }
                    DeleteObject(hBmp);
                }
            }
        }
    }

    /* Path 2: Win2K SP4 (no PrintWindow), iconic window, or fallback -> focus-capture-restore BitBlt. */
    if (!bgra) {
        HWND prev_fg = NULL;
        int did_focus = 0;
        if (target && bring_to_front) {
            prev_fg = GetForegroundWindow();
            if (prev_fg != target || IsIconic(target)) {
                force_foreground_win(target);
                RedrawWindow(target, NULL, NULL, RDW_UPDATENOW);
                Sleep(140);
                did_focus = 1;
            }
        }

        if (target) {
            RECT rc;
            if (GetWindowRect(target, &rc)) {
                if (rc.left < 0) rc.left = 0;
                if (rc.top < 0) rc.top = 0;
                if (rc.right > scr_w) rc.right = scr_w;
                if (rc.bottom > scr_h) rc.bottom = scr_h;
                if (rc.right > rc.left && rc.bottom > rc.top) {
                    cap_x = rc.left;
                    cap_y = rc.top;
                    cap_w = rc.right - rc.left;
                    cap_h = rc.bottom - rc.top;
                }
            }
        }

        HBITMAP hBmp = CreateCompatibleBitmap(hScreen, cap_w, cap_h);
        if (!hBmp) {
            if (did_focus && prev_fg && prev_fg != target && IsWindow(prev_fg)) {
                force_foreground_win(prev_fg);
            }
            DeleteDC(hMem);
            ReleaseDC(NULL, hScreen);
            yyjson_doc_free(doc);
            return make_vis_error("CreateCompatibleBitmap failed");
        }

        HGDIOBJ old = SelectObject(hMem, hBmp);
        BOOL blt_ok = BitBlt(hMem, 0, 0, cap_w, cap_h, hScreen, cap_x, cap_y, SRCCOPY | CAPTUREBLT);
        SelectObject(hMem, old);

        if (did_focus && prev_fg && prev_fg != target && IsWindow(prev_fg)) {
            force_foreground_win(prev_fg);
        }

        if (!blt_ok || read_hbitmap_bgra(hMem, hBmp, cap_w, cap_h, &bgra) != 0) {
            DeleteObject(hBmp);
            DeleteDC(hMem);
            ReleaseDC(NULL, hScreen);
            yyjson_doc_free(doc);
            return make_vis_error(blt_ok ? "GetDIBits failed" : "BitBlt failed");
        }
        DeleteObject(hBmp);
        method = did_focus ? "bitblt_focus" : "bitblt";
    }

    DeleteDC(hMem);
    ReleaseDC(NULL, hScreen);

    unsigned char *rgb = (unsigned char *)malloc((size_t)cap_w * (size_t)cap_h * 3u);
    if (!rgb) {
        free(bgra);
        yyjson_doc_free(doc);
        return make_vis_error("out of memory capturing screen");
    }

    size_t npix = (size_t)cap_w * (size_t)cap_h;
    for (size_t i = 0; i < npix; ++i) {
        rgb[i * 3 + 0] = bgra[i * 4 + 2]; /* R */
        rgb[i * 3 + 1] = bgra[i * 4 + 1]; /* G */
        rgb[i * 3 + 2] = bgra[i * 4 + 0]; /* B */
    }
    free(bgra);

    int out_w = cap_w, out_h = cap_h;
    unsigned char *out_rgb = rgb;
    if (cap_w > max_width) {
        out_w = max_width;
        out_h = (cap_h * max_width) / cap_w;
        if (out_h < 1) out_h = 1;
        unsigned char *scaled = downscale_rgb(rgb, cap_w, cap_h, out_w, out_h);
        if (scaled) {
            free(rgb);
            out_rgb = scaled;
        } else {
            out_w = cap_w;
            out_h = cap_h;
        }
    }

    NtStrBuf png;
    nt_sb_init(&png);
    int enc_ok = stbi_write_png_to_func(png_write_cb, &png, out_w, out_h, 3, out_rgb, out_w * 3);
    free(out_rgb);
    yyjson_doc_free(doc);

    if (!enc_ok || png.len == 0) {
        nt_sb_free(&png);
        return make_vis_error("PNG encoding failed");
    }

    int saved = (nt_fs_write_raw(save_path, png.data, png.len) == 0);
    int attached = 0;
    if (attach && attached_image_url_out && png.len <= MAX_ATTACH_PNG_BYTES) {
        nt_sb_clear(attached_image_url_out);
        nt_sb_append_str(attached_image_url_out, "data:image/png;base64,");
        if (nt_base64_encode(png.data, png.len, attached_image_url_out) == 0) {
            attached = 1;
            if (attached_label_out && attached_label_sz > 0) {
                snprintf(attached_label_out, attached_label_sz,
                         "Screenshot captured (%dx%d PNG, saved to %s).", out_w, out_h, save_path);
            }
        }
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "path", saved ? save_path : "");
    yyjson_mut_obj_add_int(mdoc, mroot, "width", out_w);
    yyjson_mut_obj_add_int(mdoc, mroot, "height", out_h);
    yyjson_mut_obj_add_int(mdoc, mroot, "src_width", cap_w);
    yyjson_mut_obj_add_int(mdoc, mroot, "src_height", cap_h);
    yyjson_mut_obj_add_uint(mdoc, mroot, "bytes", (uint64_t)png.len);
    yyjson_mut_obj_add_bool(mdoc, mroot, "attached", attached != 0);
    yyjson_mut_obj_add_str(mdoc, mroot, "capture_method", method);
    nt_sb_free(&png);

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

static void rgba_to_rgb_white(const unsigned char *rgba, int w, int h, unsigned char *rgb) {
    size_t npix = (size_t)w * (size_t)h;
    for (size_t i = 0; i < npix; ++i) {
        unsigned r = rgba[i * 4 + 0];
        unsigned g = rgba[i * 4 + 1];
        unsigned b = rgba[i * 4 + 2];
        unsigned a = rgba[i * 4 + 3];
        if (a == 255u) {
            rgb[i * 3 + 0] = (unsigned char)r;
            rgb[i * 3 + 1] = (unsigned char)g;
            rgb[i * 3 + 2] = (unsigned char)b;
        } else {
            unsigned inv = 255u - a;
            rgb[i * 3 + 0] = (unsigned char)((r * a + 255u * inv + 127u) / 255u);
            rgb[i * 3 + 1] = (unsigned char)((g * a + 255u * inv + 127u) / 255u);
            rgb[i * 3 + 2] = (unsigned char)((b * a + 255u * inv + 127u) / 255u);
        }
    }
}

static void fit_within_max(int sw, int sh, int max_side, int *dw_out, int *dh_out) {
    int dw = sw, dh = sh;
    if (dw > max_side || dh > max_side) {
        if (dw >= dh) {
            dw = max_side;
            dh = (sh * max_side) / sw;
        } else {
            dh = max_side;
            dw = (sw * max_side) / sh;
        }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
    }
    *dw_out = dw;
    *dh_out = dh;
}

char *nt_vision_attach_image_bytes(const char *path,
                                   const unsigned char *raw,
                                   size_t raw_len,
                                   NtStrBuf *attached_image_url_out,
                                   char *attached_label_out,
                                   size_t attached_label_sz) {
    if (!path || !raw || raw_len == 0) {
        return make_vis_error("empty image input");
    }
    char fmt[16] = "Image";
    char err[256] = {0};
    int src_w = 0, src_h = 0;
    unsigned char *rgba = nt_img_decode_rgba(raw, raw_len, &src_w, &src_h, fmt, sizeof(fmt), err, sizeof(err));
    if (!rgba) {
        return make_vis_error(err[0] ? err : "failed to decode image");
    }

    int out_w = src_w, out_h = src_h;
    int attached = 0;
    size_t out_bytes = raw_len;

    if (strcmp(fmt, "PNG") == 0 && src_w <= 1024 && src_h <= 1024 && raw_len <= MAX_ATTACH_PNG_BYTES) {
        nt_img_free_rgba(rgba);
        if (attached_image_url_out) {
            nt_sb_clear(attached_image_url_out);
            nt_sb_append_str(attached_image_url_out, "data:image/png;base64,");
            if (nt_base64_encode(raw, raw_len, attached_image_url_out) == 0) {
                attached = 1;
            }
        }
    } else {
        unsigned char *rgb = (unsigned char *)malloc((size_t)src_w * (size_t)src_h * 3u);
        if (!rgb) {
            nt_img_free_rgba(rgba);
            return make_vis_error("out of memory converting image");
        }
        rgba_to_rgb_white(rgba, src_w, src_h, rgb);
        nt_img_free_rgba(rgba);

        fit_within_max(src_w, src_h, 1024, &out_w, &out_h);
        unsigned char *work = rgb;
        if (out_w != src_w || out_h != src_h) {
            unsigned char *scaled = downscale_rgb(rgb, src_w, src_h, out_w, out_h);
            if (scaled) {
                free(rgb);
                work = scaled;
            } else {
                out_w = src_w;
                out_h = src_h;
            }
        }

        NtStrBuf png;
        nt_sb_init(&png);
        int ok = stbi_write_png_to_func(png_write_cb, &png, out_w, out_h, 3, work, out_w * 3);

        if (ok && png.len > MAX_ATTACH_PNG_BYTES && (out_w > 640 || out_h > 640)) {
            int w2 = out_w, h2 = out_h;
            fit_within_max(out_w, out_h, 640, &w2, &h2);
            unsigned char *s2 = downscale_rgb(work, out_w, out_h, w2, h2);
            if (s2) {
                nt_sb_clear(&png);
                ok = stbi_write_png_to_func(png_write_cb, &png, w2, h2, 3, s2, w2 * 3);
                free(s2);
                if (ok) {
                    out_w = w2;
                    out_h = h2;
                }
            }
        }
        free(work);

        if (!ok || png.len == 0) {
            nt_sb_free(&png);
            return make_vis_error("failed to encode image as PNG");
        }
        out_bytes = png.len;
        if (attached_image_url_out && png.len <= MAX_ATTACH_PNG_BYTES) {
            nt_sb_clear(attached_image_url_out);
            nt_sb_append_str(attached_image_url_out, "data:image/png;base64,");
            if (nt_base64_encode(png.data, png.len, attached_image_url_out) == 0) {
                attached = 1;
            }
        }
        nt_sb_free(&png);
    }

    if (attached && attached_label_out && attached_label_sz > 0) {
        snprintf(attached_label_out, attached_label_sz,
                 "Image file read (%dx%d %s, path: %s).", out_w, out_h, fmt, path);
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "kind", "image");
    yyjson_mut_obj_add_str(mdoc, mroot, "path", path);
    yyjson_mut_obj_add_str(mdoc, mroot, "format", fmt);
    yyjson_mut_obj_add_int(mdoc, mroot, "width", out_w);
    yyjson_mut_obj_add_int(mdoc, mroot, "height", out_h);
    yyjson_mut_obj_add_int(mdoc, mroot, "src_width", src_w);
    yyjson_mut_obj_add_int(mdoc, mroot, "src_height", src_h);
    yyjson_mut_obj_add_uint(mdoc, mroot, "bytes", (uint64_t)out_bytes);
    yyjson_mut_obj_add_bool(mdoc, mroot, "attached", attached != 0);

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

/* --- Tier 4: SendInput mouse & keyboard synthesis --- */

static UINT send_mouse_abs(int x, int y, DWORD extra_flags) {
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    if (sw <= 1) sw = 2;
    if (sh <= 1) sh = 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= sw) x = sw - 1;
    if (y >= sh) y = sh - 1;

    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)(((long long)x * 65535LL) / (long long)(sw - 1));
    in.mi.dy = (LONG)(((long long)y * 65535LL) / (long long)(sh - 1));
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | extra_flags;
    return SendInput(1, &in, sizeof(in));
}

static UINT send_mouse_flag(DWORD flags) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    return SendInput(1, &in, sizeof(in));
}

static WORD name_to_vk(const char *s) {
    if (!s || !*s) return 0;
    if (strlen(s) == 1) {
        char c = (char)toupper((unsigned char)s[0]);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return (WORD)c;
    }
    if (nt_stricmp(s, "enter") == 0 || nt_stricmp(s, "return") == 0) return VK_RETURN;
    if (nt_stricmp(s, "tab") == 0) return VK_TAB;
    if (nt_stricmp(s, "esc") == 0 || nt_stricmp(s, "escape") == 0) return VK_ESCAPE;
    if (nt_stricmp(s, "space") == 0) return VK_SPACE;
    if (nt_stricmp(s, "backspace") == 0 || nt_stricmp(s, "bs") == 0) return VK_BACK;
    if (nt_stricmp(s, "delete") == 0 || nt_stricmp(s, "del") == 0) return VK_DELETE;
    if (nt_stricmp(s, "insert") == 0 || nt_stricmp(s, "ins") == 0) return VK_INSERT;
    if (nt_stricmp(s, "home") == 0) return VK_HOME;
    if (nt_stricmp(s, "end") == 0) return VK_END;
    if (nt_stricmp(s, "pageup") == 0 || nt_stricmp(s, "pgup") == 0) return VK_PRIOR;
    if (nt_stricmp(s, "pagedown") == 0 || nt_stricmp(s, "pgdn") == 0) return VK_NEXT;
    if (nt_stricmp(s, "up") == 0) return VK_UP;
    if (nt_stricmp(s, "down") == 0) return VK_DOWN;
    if (nt_stricmp(s, "left") == 0) return VK_LEFT;
    if (nt_stricmp(s, "right") == 0) return VK_RIGHT;
    if (nt_stricmp(s, "ctrl") == 0 || nt_stricmp(s, "control") == 0) return VK_CONTROL;
    if (nt_stricmp(s, "alt") == 0) return VK_MENU;
    if (nt_stricmp(s, "shift") == 0) return VK_SHIFT;
    if (nt_stricmp(s, "win") == 0 || nt_stricmp(s, "lwin") == 0) return VK_LWIN;
    if (s[0] == 'F' || s[0] == 'f') {
        int fn = atoi(s + 1);
        if (fn >= 1 && fn <= 12) return (WORD)(VK_F1 + fn - 1);
    }
    return 0;
}

static UINT send_vk(WORD vk, int up) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    return SendInput(1, &in, sizeof(in));
}

static int send_key_chord(const char *combo) {
    if (!combo || !*combo) return -1;
    WORD vks[8];
    int count = 0;

    char buf[128];
    snprintf(buf, sizeof(buf), "%s", combo);
    char *tok = strtok(buf, "+");
    while (tok && count < 8) {
        while (*tok && isspace((unsigned char)*tok)) ++tok;
        size_t tlen = strlen(tok);
        while (tlen > 0 && isspace((unsigned char)tok[tlen - 1])) tok[--tlen] = '\0';
        WORD vk = name_to_vk(tok);
        if (vk == 0) return -1;
        vks[count++] = vk;
        tok = strtok(NULL, "+");
    }
    if (count == 0) return -1;

    UINT sent = 0;
    for (int i = 0; i < count; ++i) sent += send_vk(vks[i], 0);
    Sleep(20);
    for (int i = count - 1; i >= 0; --i) sent += send_vk(vks[i], 1);
    return (sent == 0) ? -2 : 0;
}

static int send_unicode_text(const char *utf8) {
    wchar_t *ws = nt_utf8_to_utf16(utf8);
    if (!ws) return -1;
    UINT sent = 0;
    int attempted = 0;
    for (const wchar_t *p = ws; *p; ++p) {
        if (*p == L'\r') continue;
        attempted = 1;
        if (*p == L'\n') {
            sent += send_vk(VK_RETURN, 0);
            sent += send_vk(VK_RETURN, 1);
        } else if (*p == L'\t') {
            sent += send_vk(VK_TAB, 0);
            sent += send_vk(VK_TAB, 1);
        } else {
            INPUT in[2];
            memset(in, 0, sizeof(in));
            in[0].type = INPUT_KEYBOARD;
            in[0].ki.wScan = *p;
            in[0].ki.dwFlags = KEYEVENTF_UNICODE;
            in[1].type = INPUT_KEYBOARD;
            in[1].ki.wScan = *p;
            in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            sent += SendInput(2, in, sizeof(INPUT));
        }
    }
    free(ws);
    return (attempted && sent == 0) ? -2 : 0;
}

char *nt_tool_input_send(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_vis_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *av = yyjson_obj_get(root, "action");
    if (!yyjson_is_str(av)) {
        yyjson_doc_free(doc);
        return make_vis_error("missing required string parameter: action");
    }
    const char *action = yyjson_get_str(av);
    yyjson_val *xv = yyjson_obj_get(root, "x");
    yyjson_val *yv = yyjson_obj_get(root, "y");
    int has_xy = (yyjson_is_num(xv) && yyjson_is_num(yv));
    int x = has_xy ? (int)yyjson_get_num(xv) : 0;
    int y = has_xy ? (int)yyjson_get_num(yv) : 0;

    int ok = 0;
    const char *err = NULL;

    if (strcmp(action, "move") == 0) {
        if (!has_xy) {
            err = "move requires numeric x and y";
        } else if (send_mouse_abs(x, y, 0) == 0) {
            err = "SendInput sent 0 events (blocked by UIPI or desktop)";
        } else {
            ok = 1;
        }
    } else if (strcmp(action, "click") == 0) {
        UINT sent = 0;
        if (has_xy) sent += send_mouse_abs(x, y, 0);
        sent += send_mouse_flag(MOUSEEVENTF_LEFTDOWN);
        sent += send_mouse_flag(MOUSEEVENTF_LEFTUP);
        if (sent == 0) err = "SendInput sent 0 events (blocked by UIPI or desktop)";
        else ok = 1;
    } else if (strcmp(action, "double_click") == 0) {
        UINT sent = 0;
        if (has_xy) sent += send_mouse_abs(x, y, 0);
        sent += send_mouse_flag(MOUSEEVENTF_LEFTDOWN);
        sent += send_mouse_flag(MOUSEEVENTF_LEFTUP);
        Sleep(40);
        sent += send_mouse_flag(MOUSEEVENTF_LEFTDOWN);
        sent += send_mouse_flag(MOUSEEVENTF_LEFTUP);
        if (sent == 0) err = "SendInput sent 0 events (blocked by UIPI or desktop)";
        else ok = 1;
    } else if (strcmp(action, "right_click") == 0) {
        UINT sent = 0;
        if (has_xy) sent += send_mouse_abs(x, y, 0);
        sent += send_mouse_flag(MOUSEEVENTF_RIGHTDOWN);
        sent += send_mouse_flag(MOUSEEVENTF_RIGHTUP);
        if (sent == 0) err = "SendInput sent 0 events (blocked by UIPI or desktop)";
        else ok = 1;
    } else if (strcmp(action, "key") == 0) {
        yyjson_val *kv = yyjson_obj_get(root, "keys");
        int rc = yyjson_is_str(kv) ? send_key_chord(yyjson_get_str(kv)) : -1;
        if (rc == -2) {
            err = "SendInput sent 0 events (blocked by UIPI or desktop)";
        } else if (rc != 0) {
            err = "key requires valid keys chord (e.g. Enter, Alt+F4, Ctrl+S)";
        } else {
            ok = 1;
        }
    } else if (strcmp(action, "type") == 0) {
        yyjson_val *tv = yyjson_obj_get(root, "text");
        int rc = yyjson_is_str(tv) ? send_unicode_text(yyjson_get_str(tv)) : -1;
        if (rc == -2) {
            err = "SendInput sent 0 events (blocked by UIPI or desktop)";
        } else if (rc != 0) {
            err = "type requires string text";
        } else {
            ok = 1;
        }
    } else {
        err = "unknown action (use move, click, double_click, right_click, key, type)";
    }

    if (!ok) {
        yyjson_doc_free(doc);
        return make_vis_error(err ? err : "input_send failed");
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "action", action);
    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    yyjson_doc_free(doc);
    return res;
}
