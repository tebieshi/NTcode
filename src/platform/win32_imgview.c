#include "platform/win32_imgview.h"
#include "core/sec.h"

#ifdef _WIN32

#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_FAILURE_USERMSG
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#endif
#include "stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "platform/utf.h"

#ifndef GET_WHEEL_DELTA_WPARAM
#define GET_WHEEL_DELTA_WPARAM(wParam) ((short)HIWORD(wParam))
#endif
#ifndef WM_MOUSEWHEEL
#define WM_MOUSEWHEEL 0x020A
#endif
#ifndef SPI_GETWORKAREA
#define SPI_GETWORKAREA 0x0030
#endif

#define NTCODE_IMGVIEW_CLASS   L"NTcodeImageViewerClass"
#define NTCODE_IMGCANVAS_CLASS L"NTcodeImageCanvasClass"

#define IMGVIEW_MAX_OPEN       8
#define IMGVIEW_MAX_FILE_BYTES (32u * 1024u * 1024u)
#define IMGVIEW_MAX_DIM        16384
#define IMGVIEW_TOOLBAR_H      32
#define IMGVIEW_STATUS_H       20

enum {
    ID_IV_BTN_FIT = 101,
    ID_IV_BTN_100,
    ID_IV_BTN_ZOUT,
    ID_IV_BTN_ZIN,
    ID_IV_BTN_COPY,
    ID_IV_BTN_SAVEBMP,
    ID_IV_BTN_REVEAL,
    ID_IV_BTN_RELOAD,
    ID_IV_CANVAS,
    ID_IV_STATUS
};

static const int k_zoom_steps[] = { 25, 50, 75, 100, 150, 200, 300, 400 };
#define NUM_ZOOM_STEPS (sizeof(k_zoom_steps) / sizeof(k_zoom_steps[0]))

typedef struct ImgViewer {
    HWND hwnd;
    HWND owner;
    HWND h_canvas;
    HWND h_status;
    HWND h_btn_fit;
    HWND h_btn_100;
    HWND h_btn_zout;
    HWND h_btn_zin;
    HWND h_btn_copy;
    HWND h_btn_save;
    HWND h_btn_reveal;
    HWND h_btn_reload;
    HINSTANCE hinst;
    HFONT font_ui;
    HFONT font_bold;

    HBITMAP h_dib;
    unsigned char *dib_bits; /* top-down 32-bit BGR0 */
    int img_w;
    int img_h;
    unsigned long file_bytes;
    char format[16];
    char path[MAX_PATH * 2];
    char note[128];

    int fit_mode;  /* 1 = Fit to window (capped at 100%), 0 = manual zoom_pct */
    int zoom_pct;
    int scroll_x;
    int scroll_y;
    int dragging;
    POINT drag_pt;
    int drag_sx;
    int drag_sy;
} ImgViewer;

/* Dynamic comdlg32!GetSaveFileNameW signature (keeps static PE imports strictly stock Win2K). */
typedef struct NtOpenFileNameW {
    DWORD        lStructSize;
    HWND         hwndOwner;
    HINSTANCE    hInstance;
    LPCWSTR      lpstrFilter;
    LPWSTR       lpstrCustomFilter;
    DWORD        nMaxCustFilter;
    DWORD        nFilterIndex;
    LPWSTR       lpstrFile;
    DWORD        nMaxFile;
    LPWSTR       lpstrFileTitle;
    DWORD        nMaxFileTitle;
    LPCWSTR      lpstrInitialDir;
    LPCWSTR      lpstrTitle;
    DWORD        Flags;
    WORD         nFileOffset;
    WORD         nFileExtension;
    LPCWSTR      lpstrDefExt;
    LPARAM       lCustData;
    void        *lpfnHook;
    LPCWSTR      lpTemplateName;
} NtOpenFileNameW;

typedef BOOL (WINAPI *PFN_GetSaveFileNameW)(NtOpenFileNameW *);

static ImgViewer *g_viewers[IMGVIEW_MAX_OPEN];
static int g_classes_registered = 0;

static const char *iv_basename(const char *path) {
    if (!path) return "";
    const char *last = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') last = p + 1;
    }
    return last;
}

static const char *detect_img_format(const unsigned char *buf, size_t len) {
    if (len >= 8 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') return "PNG";
    if (len >= 2 && buf[0] == 'B' && buf[1] == 'M') return "BMP";
    if (len >= 3 && buf[0] == 0xFF && buf[1] == 0xD8 && buf[2] == 0xFF) return "JPEG";
    if (len >= 6 && buf[0] == 'G' && buf[1] == 'I' && buf[2] == 'F' && buf[3] == '8' &&
        (buf[4] == '7' || buf[4] == '9') && buf[5] == 'a') return "GIF";
    return "Image";
}

static int iv_stricmp_ascii(const char *a, const char *b) {
    if (!a || !b) return -1;
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return (int)ca - (int)cb;
        ++a;
        ++b;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static void iv_free_dib(ImgViewer *v) {
    if (v->h_dib) {
        DeleteObject(v->h_dib);
        v->h_dib = NULL;
    }
    v->dib_bits = NULL;
    v->img_w = 0;
    v->img_h = 0;
}

unsigned char *nt_img_decode_rgba(const unsigned char *buf, size_t len,
                                  int *w_out, int *h_out,
                                  char *format_out, size_t format_cap,
                                  char *errbuf, size_t errlen) {
    if (!buf || len == 0 || !w_out || !h_out) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "empty image buffer");
        return NULL;
    }
    if (len > IMGVIEW_MAX_FILE_BYTES) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "image exceeds 32 MB limit");
        return NULL;
    }
    const char *fmt = detect_img_format(buf, len);
    int w = 0, h = 0, comp = 0;
    unsigned char *rgba = stbi_load_from_memory(buf, (int)len, &w, &h, &comp, 4);
    if (!rgba) {
        const char *reason = stbi_failure_reason();
        if (errbuf && errlen) snprintf(errbuf, errlen, "decode failed: %s", reason ? reason : "invalid image");
        return NULL;
    }
    if (w <= 0 || h <= 0 || w > IMGVIEW_MAX_DIM || h > IMGVIEW_MAX_DIM) {
        stbi_image_free(rgba);
        if (errbuf && errlen) snprintf(errbuf, errlen, "image dimensions out of range (%dx%d)", w, h);
        return NULL;
    }
    *w_out = w;
    *h_out = h;
    if (format_out && format_cap > 0) snprintf(format_out, format_cap, "%s", fmt);
    return rgba;
}

void nt_img_free_rgba(unsigned char *rgba) {
    if (rgba) stbi_image_free(rgba);
}

static int iv_load_image(ImgViewer *v, const char *utf8_path, char *errbuf, size_t errlen) {
    if (!v || !utf8_path || !utf8_path[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "empty image path");
        return -1;
    }
    wchar_t *wpath = nt_utf8_to_utf16(utf8_path);
    if (!wpath) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory converting path");
        return -1;
    }
    HANDLE hFile = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to open file (err %lu)", (unsigned long)GetLastError());
        return -1;
    }
    DWORD fsize_hi = 0;
    DWORD fsize = GetFileSize(hFile, &fsize_hi);
    if (fsize == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) {
        CloseHandle(hFile);
        if (errbuf && errlen) snprintf(errbuf, errlen, "GetFileSize failed");
        return -1;
    }
    if (fsize_hi != 0 || fsize == 0 || fsize > IMGVIEW_MAX_FILE_BYTES) {
        CloseHandle(hFile);
        if (errbuf && errlen) snprintf(errbuf, errlen, "unsupported file size (%lu bytes; max 32 MB)", (unsigned long)fsize);
        return -1;
    }

    unsigned char *raw = (unsigned char *)malloc(fsize);
    if (!raw) {
        CloseHandle(hFile);
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory reading image");
        return -1;
    }
    DWORD total = 0;
    while (total < fsize) {
        DWORD got = 0;
        if (!ReadFile(hFile, raw + total, fsize - total, &got, NULL) || got == 0) {
            free(raw);
            CloseHandle(hFile);
            if (errbuf && errlen) snprintf(errbuf, errlen, "ReadFile failed");
            return -1;
        }
        total += got;
    }
    CloseHandle(hFile);

    char fmt[16] = "Image";
    int w = 0, h = 0;
    unsigned char *rgba = nt_img_decode_rgba(raw, total, &w, &h, fmt, sizeof(fmt), errbuf, errlen);
    free(raw);
    if (!rgba) {
        return -1;
    }

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; /* top-down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HDC hdc = GetDC(NULL);
    HBITMAP h_dib = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!h_dib || !bits) {
        if (h_dib) DeleteObject(h_dib);
        stbi_image_free(rgba);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CreateDIBSection failed");
        return -1;
    }

    unsigned char *dst = (unsigned char *)bits;
    for (int y = 0; y < h; ++y) {
        const unsigned char *srow = rgba + (size_t)y * (size_t)w * 4u;
        unsigned char *drow = dst + (size_t)y * (size_t)w * 4u;
        int cy = (y >> 3) & 1;
        for (int x = 0; x < w; ++x) {
            unsigned r = srow[x * 4 + 0];
            unsigned g = srow[x * 4 + 1];
            unsigned b = srow[x * 4 + 2];
            unsigned a = srow[x * 4 + 3];
            if (a == 255u) {
                drow[x * 4 + 0] = (unsigned char)b;
                drow[x * 4 + 1] = (unsigned char)g;
                drow[x * 4 + 2] = (unsigned char)r;
                drow[x * 4 + 3] = 0;
            } else {
                int light = (((x >> 3) & 1) ^ cy) == 0;
                unsigned bg_r = light ? 236u : 216u;
                unsigned bg_g = light ? 236u : 216u;
                unsigned bg_b = light ? 232u : 212u;
                unsigned inv = 255u - a;
                drow[x * 4 + 0] = (unsigned char)((b * a + bg_b * inv + 127u) / 255u);
                drow[x * 4 + 1] = (unsigned char)((g * a + bg_g * inv + 127u) / 255u);
                drow[x * 4 + 2] = (unsigned char)((r * a + bg_r * inv + 127u) / 255u);
                drow[x * 4 + 3] = 0;
            }
        }
    }
    stbi_image_free(rgba);

    iv_free_dib(v);
    v->h_dib = h_dib;
    v->dib_bits = (unsigned char *)bits;
    v->img_w = w;
    v->img_h = h;
    v->file_bytes = (unsigned long)total;
    snprintf(v->format, sizeof(v->format), "%s", fmt);
    snprintf(v->path, sizeof(v->path), "%s", utf8_path);
    v->scroll_x = 0;
    v->scroll_y = 0;
    v->note[0] = '\0';
    return 0;
}

static void iv_compute_display_rect(const ImgViewer *v, int cw, int ch,
                                    int *disp_w_out, int *disp_h_out,
                                    int *eff_pct_out, int *dx_out, int *dy_out) {
    int dw = v->img_w;
    int dh = v->img_h;
    int pct = v->zoom_pct > 0 ? v->zoom_pct : 100;

    if (v->img_w <= 0 || v->img_h <= 0) {
        if (disp_w_out) *disp_w_out = 0;
        if (disp_h_out) *disp_h_out = 0;
        if (eff_pct_out) *eff_pct_out = 100;
        if (dx_out) *dx_out = 0;
        if (dy_out) *dy_out = 0;
        return;
    }

    if (v->fit_mode) {
        int aw = (cw > 12) ? (cw - 12) : cw;
        int ah = (ch > 12) ? (ch - 12) : ch;
        if (aw < 1) aw = 1;
        if (ah < 1) ah = 1;
        double sx = (double)aw / (double)v->img_w;
        double sy = (double)ah / (double)v->img_h;
        double s = (sx < sy) ? sx : sy;
        if (s > 1.0) s = 1.0; /* never upscale past 100% in Fit mode */
        dw = (int)((double)v->img_w * s + 0.5);
        dh = (int)((double)v->img_h * s + 0.5);
        pct = (int)(s * 100.0 + 0.5);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        if (pct < 1) pct = 1;
    } else {
        dw = (int)(((long long)v->img_w * (long long)pct + 50) / 100);
        dh = (int)(((long long)v->img_h * (long long)pct + 50) / 100);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
    }

    int dx = (dw < cw) ? ((cw - dw) / 2) : -v->scroll_x;
    int dy = (dh < ch) ? ((ch - dh) / 2) : -v->scroll_y;

    if (disp_w_out) *disp_w_out = dw;
    if (disp_h_out) *disp_h_out = dh;
    if (eff_pct_out) *eff_pct_out = pct;
    if (dx_out) *dx_out = dx;
    if (dy_out) *dy_out = dy;
}

static void iv_update_status(ImgViewer *v) {
    if (!v || !v->h_status) return;
    int cw = 0, ch = 0;
    if (v->h_canvas) {
        RECT cr;
        GetClientRect(v->h_canvas, &cr);
        cw = cr.right;
        ch = cr.bottom;
    }
    int pct = 100;
    iv_compute_display_rect(v, cw, ch, NULL, NULL, &pct, NULL, NULL);

    char sizebuf[32];
    if (v->file_bytes >= 1024u * 1024u) {
        snprintf(sizebuf, sizeof(sizebuf), "%.1f MB", (double)v->file_bytes / (1024.0 * 1024.0));
    } else if (v->file_bytes >= 1024u) {
        snprintf(sizebuf, sizeof(sizebuf), "%.1f KB", (double)v->file_bytes / 1024.0);
    } else {
        snprintf(sizebuf, sizeof(sizebuf), "%lu B", v->file_bytes);
    }

    char line[800];
    if (v->note[0]) {
        snprintf(line, sizeof(line), "%.260s  |  %d x %d %s  |  %s  |  %d%%%s  |  %s",
                 iv_basename(v->path), v->img_w, v->img_h, v->format,
                 sizebuf, pct, v->fit_mode ? " (Fit)" : "", v->note);
    } else {
        snprintf(line, sizeof(line), "%.260s  |  %d x %d %s  |  %s  |  %d%%%s",
                 iv_basename(v->path), v->img_w, v->img_h, v->format,
                 sizebuf, pct, v->fit_mode ? " (Fit)" : "");
    }
    wchar_t *wl = nt_utf8_to_utf16(line);
    if (wl) {
        SetWindowTextW(v->h_status, wl);
        free(wl);
    }
}

static void iv_update_title(ImgViewer *v) {
    if (!v || !v->hwnd) return;
    char title[MAX_PATH * 2 + 64];
    snprintf(title, sizeof(title), "%.260s (%dx%d) - NTcode Image Viewer",
             iv_basename(v->path), v->img_w, v->img_h);
    wchar_t *wt = nt_utf8_to_utf16(title);
    if (wt) {
        SetWindowTextW(v->hwnd, wt);
        free(wt);
    }
}

static void iv_update_scrollbars(ImgViewer *v) {
    if (!v || !v->h_canvas) return;
    RECT cr;
    GetClientRect(v->h_canvas, &cr);
    int cw = cr.right;
    int ch = cr.bottom;
    int dw = 0, dh = 0;
    iv_compute_display_rect(v, cw, ch, &dw, &dh, NULL, NULL, NULL);

    if (dw <= cw) {
        v->scroll_x = 0;
    } else if (v->scroll_x > dw - cw) {
        v->scroll_x = dw - cw;
    } else if (v->scroll_x < 0) {
        v->scroll_x = 0;
    }

    if (dh <= ch) {
        v->scroll_y = 0;
    } else if (v->scroll_y > dh - ch) {
        v->scroll_y = dh - ch;
    } else if (v->scroll_y < 0) {
        v->scroll_y = 0;
    }

    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = (dw > 0) ? (dw - 1) : 0;
    si.nPage = (UINT)(cw > 0 ? cw : 1);
    si.nPos = v->scroll_x;
    SetScrollInfo(v->h_canvas, SB_HORZ, &si, TRUE);

    si.nMax = (dh > 0) ? (dh - 1) : 0;
    si.nPage = (UINT)(ch > 0 ? ch : 1);
    si.nPos = v->scroll_y;
    SetScrollInfo(v->h_canvas, SB_VERT, &si, TRUE);
}

static void iv_redraw(ImgViewer *v) {
    if (!v) return;
    iv_update_scrollbars(v);
    iv_update_status(v);
    if (v->h_canvas) InvalidateRect(v->h_canvas, NULL, FALSE);
}

static void iv_set_fit(ImgViewer *v) {
    v->fit_mode = 1;
    v->scroll_x = 0;
    v->scroll_y = 0;
    v->note[0] = '\0';
    iv_redraw(v);
}

static void iv_set_zoom(ImgViewer *v, int pct) {
    if (pct < 25) pct = 25;
    if (pct > 400) pct = 400;
    v->fit_mode = 0;
    v->zoom_pct = pct;
    v->note[0] = '\0';
    iv_redraw(v);
}

static void iv_step_zoom(ImgViewer *v, int dir) {
    int cur = v->zoom_pct;
    if (v->fit_mode && v->h_canvas) {
        RECT cr;
        GetClientRect(v->h_canvas, &cr);
        iv_compute_display_rect(v, cr.right, cr.bottom, NULL, NULL, &cur, NULL, NULL);
    }
    int target = cur;
    if (dir > 0) {
        target = k_zoom_steps[NUM_ZOOM_STEPS - 1];
        for (size_t i = 0; i < NUM_ZOOM_STEPS; ++i) {
            if (k_zoom_steps[i] > cur) {
                target = k_zoom_steps[i];
                break;
            }
        }
    } else {
        target = k_zoom_steps[0];
        for (size_t i = NUM_ZOOM_STEPS; i > 0; --i) {
            if (k_zoom_steps[i - 1] < cur) {
                target = k_zoom_steps[i - 1];
                break;
            }
        }
    }
    iv_set_zoom(v, target);
}

static size_t iv_build_bmp24_dib(const ImgViewer *v, unsigned char **out_buf, size_t *out_stride) {
    if (!v || !v->dib_bits || v->img_w <= 0 || v->img_h <= 0) return 0;
    size_t stride = (((size_t)v->img_w * 3u) + 3u) & ~3u;
    size_t img_bytes = stride * (size_t)v->img_h;
    size_t total = sizeof(BITMAPINFOHEADER) + img_bytes;
    unsigned char *buf = (unsigned char *)calloc(1, total);
    if (!buf) return 0;

    BITMAPINFOHEADER *bih = (BITMAPINFOHEADER *)buf;
    bih->biSize = sizeof(BITMAPINFOHEADER);
    bih->biWidth = v->img_w;
    bih->biHeight = v->img_h; /* bottom-up for maximum Win2K MS Paint / WordPad compatibility */
    bih->biPlanes = 1;
    bih->biBitCount = 24;
    bih->biCompression = BI_RGB;
    bih->biSizeImage = (DWORD)img_bytes;

    unsigned char *px = buf + sizeof(BITMAPINFOHEADER);
    for (int y = 0; y < v->img_h; ++y) {
        const unsigned char *srow = v->dib_bits + (size_t)(v->img_h - 1 - y) * (size_t)v->img_w * 4u;
        unsigned char *drow = px + (size_t)y * stride;
        for (int x = 0; x < v->img_w; ++x) {
            drow[x * 3 + 0] = srow[x * 4 + 0];
            drow[x * 3 + 1] = srow[x * 4 + 1];
            drow[x * 3 + 2] = srow[x * 4 + 2];
        }
    }
    if (out_stride) *out_stride = stride;
    *out_buf = buf;
    return total;
}

static void iv_copy_clipboard(ImgViewer *v) {
    if (!v || !v->dib_bits) return;
    unsigned char *dib = NULL;
    size_t sz = iv_build_bmp24_dib(v, &dib, NULL);
    if (!dib || sz == 0) {
        snprintf(v->note, sizeof(v->note), "Copy failed (OOM)");
        iv_update_status(v);
        return;
    }
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (!hmem) {
        free(dib);
        snprintf(v->note, sizeof(v->note), "Copy failed (GlobalAlloc)");
        iv_update_status(v);
        return;
    }
    void *ptr = GlobalLock(hmem);
    if (ptr) {
        memcpy(ptr, dib, sz);
        GlobalUnlock(hmem);
    }
    free(dib);

    if (OpenClipboard(v->hwnd)) {
        EmptyClipboard();
        if (SetClipboardData(CF_DIB, hmem)) {
            snprintf(v->note, sizeof(v->note), "Copied image to clipboard (CF_DIB)");
        } else {
            GlobalFree(hmem);
            snprintf(v->note, sizeof(v->note), "SetClipboardData failed");
        }
        CloseClipboard();
    } else {
        GlobalFree(hmem);
        snprintf(v->note, sizeof(v->note), "OpenClipboard failed");
    }
    iv_update_status(v);
}

static void iv_save_bmp(ImgViewer *v) {
    if (!v || !v->dib_bits) return;

    wchar_t wout[MAX_PATH * 2];
    memset(wout, 0, sizeof(wout));
    char def_name[MAX_PATH * 2];
    snprintf(def_name, sizeof(def_name), "%s", v->path);
    char *dot = strrchr(def_name, '.');
    char *sep1 = strrchr(def_name, '\\');
    char *sep2 = strrchr(def_name, '/');
    char *sep = (sep1 > sep2) ? sep1 : sep2;
    if (dot && (!sep || dot > sep)) {
        snprintf(dot, sizeof(def_name) - (size_t)(dot - def_name), ".bmp");
    } else {
        size_t l = strlen(def_name);
        if (l + 5 < sizeof(def_name)) memcpy(def_name + l, ".bmp", 5);
    }
    wchar_t *wdef = nt_utf8_to_utf16(def_name);
    if (wdef) {
        wcsncpy(wout, wdef, (MAX_PATH * 2) - 1);
        free(wdef);
    }

    HMODULE h_comdlg = nt_sec_load_system_dll(L"comdlg32.dll");
    if (h_comdlg) {
        union {
            FARPROC fp;
            PFN_GetSaveFileNameW fn;
        } u;
        u.fp = GetProcAddress(h_comdlg, "GetSaveFileNameW");
        if (u.fn) {
            NtOpenFileNameW ofn;
            memset(&ofn, 0, sizeof(ofn));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = v->hwnd;
            ofn.lpstrFilter = L"Bitmap Images (*.bmp)\0*.bmp\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = wout;
            ofn.nMaxFile = MAX_PATH * 2;
            ofn.lpstrTitle = L"Save Image as BMP";
            ofn.Flags = 0x00000002u | 0x00000800u | 0x00000004u; /* OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY */
            ofn.lpstrDefExt = L"bmp";
            if (!u.fn(&ofn)) {
                FreeLibrary(h_comdlg);
                return;
            }
        }
        FreeLibrary(h_comdlg);
    }

    unsigned char *dib = NULL;
    size_t dib_sz = iv_build_bmp24_dib(v, &dib, NULL);
    if (!dib || dib_sz == 0) {
        snprintf(v->note, sizeof(v->note), "Save BMP failed (OOM)");
        iv_update_status(v);
        return;
    }

    BITMAPFILEHEADER bfh;
    memset(&bfh, 0, sizeof(bfh));
    bfh.bfType = 0x4D42; /* "BM" */
    bfh.bfOffBits = (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER));
    bfh.bfSize = (DWORD)(sizeof(BITMAPFILEHEADER) + dib_sz);

    HANDLE hFile = CreateFileW(wout, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        free(dib);
        snprintf(v->note, sizeof(v->note), "Failed to create BMP (err %lu)", (unsigned long)GetLastError());
        iv_update_status(v);
        return;
    }
    DWORD wr1 = 0, wr2 = 0;
    BOOL ok1 = WriteFile(hFile, &bfh, sizeof(bfh), &wr1, NULL) && wr1 == sizeof(bfh);
    BOOL ok2 = ok1 && WriteFile(hFile, dib, (DWORD)dib_sz, &wr2, NULL) && wr2 == (DWORD)dib_sz;
    CloseHandle(hFile);
    free(dib);

    if (ok1 && ok2) {
        char *saved_u = nt_utf16_to_utf8(wout);
        snprintf(v->note, sizeof(v->note), "Saved %s", saved_u ? iv_basename(saved_u) : "BMP");
        free(saved_u);
    } else {
        snprintf(v->note, sizeof(v->note), "Failed writing BMP");
    }
    iv_update_status(v);
}

static void iv_reveal(ImgViewer *v) {
    if (!v || !v->path[0]) return;
    char arg_u[MAX_PATH * 2 + 16];
    snprintf(arg_u, sizeof(arg_u), "/select,\"%s\"", v->path);
    wchar_t *warg = nt_utf8_to_utf16(arg_u);
    if (warg) {
        wchar_t exp_exe[MAX_PATH];
        const wchar_t *exe = (nt_sec_resolve_system_exe(L"explorer.exe", 1, exp_exe, MAX_PATH) == 0)
                                 ? exp_exe : L"explorer.exe";
        ShellExecuteW(v->hwnd, L"open", exe, warg, NULL, SW_SHOWNORMAL);
        free(warg);
    }
}

static void iv_reload(ImgViewer *v) {
    if (!v || !v->path[0]) return;
    char err[256] = {0};
    if (iv_load_image(v, v->path, err, sizeof(err)) == 0) {
        snprintf(v->note, sizeof(v->note), "Reloaded");
        iv_update_title(v);
        iv_redraw(v);
    } else {
        snprintf(v->note, sizeof(v->note), "%s", err[0] ? err : "Reload failed");
        iv_update_status(v);
    }
}

static int iv_handle_keydown(ImgViewer *v, WPARAM wp) {
    if (wp == VK_ESCAPE) {
        DestroyWindow(v->hwnd);
        return 1;
    }
    if (wp == VK_F5) {
        iv_reload(v);
        return 1;
    }
    if (wp == 'C' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        iv_copy_clipboard(v);
        return 1;
    }
    if (wp == VK_ADD) {
        iv_step_zoom(v, +1);
        return 1;
    }
    if (wp == VK_SUBTRACT) {
        iv_step_zoom(v, -1);
        return 1;
    }
    return 0;
}

static int iv_handle_char(ImgViewer *v, WPARAM wp) {
    if (wp == '+' || wp == '=') {
        iv_step_zoom(v, +1);
        return 1;
    }
    if (wp == '-' || wp == '_') {
        iv_step_zoom(v, -1);
        return 1;
    }
    if (wp == '0') {
        iv_set_fit(v);
        return 1;
    }
    if (wp == '1') {
        iv_set_zoom(v, 100);
        return 1;
    }
    return 0;
}

static void iv_layout(ImgViewer *v, int cw, int ch) {
    if (!v) return;
    int x = 6;
    int y = 4;
    int bh = 23;
    MoveWindow(v->h_btn_fit,    x, y, 42, bh, TRUE); x += 46;
    MoveWindow(v->h_btn_100,    x, y, 42, bh, TRUE); x += 46;
    MoveWindow(v->h_btn_zout,   x, y, 28, bh, TRUE); x += 31;
    MoveWindow(v->h_btn_zin,    x, y, 28, bh, TRUE); x += 36;
    MoveWindow(v->h_btn_copy,   x, y, 52, bh, TRUE); x += 56;
    MoveWindow(v->h_btn_save,   x, y, 86, bh, TRUE); x += 90;
    MoveWindow(v->h_btn_reveal, x, y, 60, bh, TRUE); x += 64;
    MoveWindow(v->h_btn_reload, x, y, 58, bh, TRUE);

    int canvas_y = IMGVIEW_TOOLBAR_H;
    int canvas_h = ch - IMGVIEW_TOOLBAR_H - IMGVIEW_STATUS_H;
    if (canvas_h < 20) canvas_h = 20;
    MoveWindow(v->h_canvas, 0, canvas_y, cw, canvas_h, TRUE);
    MoveWindow(v->h_status, 0, ch - IMGVIEW_STATUS_H, cw, IMGVIEW_STATUS_H, TRUE);
    iv_redraw(v);
}

static void iv_scroll_bar(ImgViewer *v, int bar, WPARAM wp) {
    SCROLLINFO si;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    GetScrollInfo(v->h_canvas, bar, &si);
    int pos = si.nPos;
    switch (LOWORD(wp)) {
        case SB_LINELEFT:      pos -= 24; break;
        case SB_LINERIGHT:     pos += 24; break;
        case SB_PAGELEFT:      pos -= (int)si.nPage; break;
        case SB_PAGERIGHT:     pos += (int)si.nPage; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: pos = si.nTrackPos; break;
        case SB_TOP:           pos = si.nMin; break;
        case SB_BOTTOM:        pos = si.nMax; break;
        default: return;
    }
    if (bar == SB_HORZ) v->scroll_x = pos;
    else v->scroll_y = pos;
    iv_redraw(v);
}

static LRESULT CALLBACK imgcanvas_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ImgViewer *v = (ImgViewer *)(intptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(intptr_t)(cs ? cs->lpCreateParams : NULL));
            return 0;
        }
        case WM_ERASEBKGND:
            return 1; /* painted directly in WM_PAINT to avoid flicker */
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT cr;
            GetClientRect(hwnd, &cr);
            int cw = cr.right;
            int ch = cr.bottom;
            HBRUSH bg_br = CreateSolidBrush(RGB(128, 128, 128));

            if (!v || !v->dib_bits || v->img_w <= 0 || v->img_h <= 0) {
                FillRect(hdc, &cr, bg_br);
                DeleteObject(bg_br);
                EndPaint(hwnd, &ps);
                return 0;
            }

            int dw = 0, dh = 0, dx = 0, dy = 0;
            iv_compute_display_rect(v, cw, ch, &dw, &dh, NULL, &dx, &dy);

            RECT r_img = { dx, dy, dx + dw, dy + dh };
            /* Paint the 4 margin strips around the image without overdrawing the image itself. */
            if (r_img.top > 0) {
                RECT rt = { 0, 0, cw, r_img.top };
                FillRect(hdc, &rt, bg_br);
            }
            if (r_img.bottom < ch) {
                RECT rb = { 0, r_img.bottom, cw, ch };
                FillRect(hdc, &rb, bg_br);
            }
            if (r_img.left > 0) {
                RECT rl = { 0, (r_img.top > 0 ? r_img.top : 0), r_img.left, (r_img.bottom < ch ? r_img.bottom : ch) };
                FillRect(hdc, &rl, bg_br);
            }
            if (r_img.right < cw) {
                RECT rr = { r_img.right, (r_img.top > 0 ? r_img.top : 0), cw, (r_img.bottom < ch ? r_img.bottom : ch) };
                FillRect(hdc, &rr, bg_br);
            }
            DeleteObject(bg_br);

            /* 1px dark border just outside the image when visible */
            if (dx > 0 || dy > 0 || dx + dw < cw || dy + dh < ch) {
                HBRUSH bd = CreateSolidBrush(RGB(64, 64, 64));
                RECT r_frame = { r_img.left - 1, r_img.top - 1, r_img.right + 1, r_img.bottom + 1 };
                FrameRect(hdc, &r_frame, bd);
                DeleteObject(bd);
            }

            BITMAPINFO bi;
            memset(&bi, 0, sizeof(bi));
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = v->img_w;
            bi.bmiHeader.biHeight = -v->img_h; /* top-down */
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;

            SetStretchBltMode(hdc, (dw == v->img_w && dh == v->img_h) ? COLORONCOLOR : HALFTONE);
            if (dw != v->img_w || dh != v->img_h) {
                SetBrushOrgEx(hdc, 0, 0, NULL);
            }
            StretchDIBits(hdc, dx, dy, dw, dh,
                          0, 0, v->img_w, v->img_h,
                          v->dib_bits, &bi, DIB_RGB_COLORS, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_HSCROLL:
            if (v) iv_scroll_bar(v, SB_HORZ, wp);
            return 0;
        case WM_VSCROLL:
            if (v) iv_scroll_bar(v, SB_VERT, wp);
            return 0;
        case WM_MOUSEWHEEL:
            if (v) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                if (delta > 0) iv_step_zoom(v, +1);
                else if (delta < 0) iv_step_zoom(v, -1);
            }
            return 0;
        case WM_LBUTTONDBLCLK:
            if (v) {
                if (v->fit_mode) iv_set_zoom(v, 100);
                else iv_set_fit(v);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (v) {
                SetFocus(hwnd);
                v->dragging = 1;
                v->drag_pt.x = (int)(short)LOWORD(lp);
                v->drag_pt.y = (int)(short)HIWORD(lp);
                v->drag_sx = v->scroll_x;
                v->drag_sy = v->scroll_y;
                SetCapture(hwnd);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (v && v->dragging) {
                int mx = (int)(short)LOWORD(lp);
                int my = (int)(short)HIWORD(lp);
                v->scroll_x = v->drag_sx - (mx - v->drag_pt.x);
                v->scroll_y = v->drag_sy - (my - v->drag_pt.y);
                iv_redraw(v);
            }
            return 0;
        case WM_LBUTTONUP:
            if (v && v->dragging) {
                v->dragging = 0;
                ReleaseCapture();
            }
            return 0;
        case WM_KEYDOWN:
            if (v && iv_handle_keydown(v, wp)) return 0;
            break;
        case WM_CHAR:
            if (v && iv_handle_char(v, wp)) return 0;
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK imgview_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ImgViewer *v = (ImgViewer *)(intptr_t)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)(intptr_t)(cs ? cs->lpCreateParams : NULL));
            return 0;
        }
        case WM_SIZE:
            if (v) iv_layout(v, (int)LOWORD(lp), (int)HIWORD(lp));
            return 0;
        case WM_COMMAND:
            if (v) {
                switch (LOWORD(wp)) {
                    case ID_IV_BTN_FIT:     iv_set_fit(v); break;
                    case ID_IV_BTN_100:     iv_set_zoom(v, 100); break;
                    case ID_IV_BTN_ZOUT:    iv_step_zoom(v, -1); break;
                    case ID_IV_BTN_ZIN:     iv_step_zoom(v, +1); break;
                    case ID_IV_BTN_COPY:    iv_copy_clipboard(v); break;
                    case ID_IV_BTN_SAVEBMP: iv_save_bmp(v); break;
                    case ID_IV_BTN_REVEAL:  iv_reveal(v); break;
                    case ID_IV_BTN_RELOAD:  iv_reload(v); break;
                    default: break;
                }
                if (v->h_canvas) SetFocus(v->h_canvas);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (v) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                if (delta > 0) iv_step_zoom(v, +1);
                else if (delta < 0) iv_step_zoom(v, -1);
            }
            return 0;
        case WM_KEYDOWN:
            if (v && iv_handle_keydown(v, wp)) return 0;
            break;
        case WM_CHAR:
            if (v && iv_handle_char(v, wp)) return 0;
            break;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_NCDESTROY:
            if (v) {
                for (int i = 0; i < IMGVIEW_MAX_OPEN; ++i) {
                    if (g_viewers[i] == v) g_viewers[i] = NULL;
                }
                iv_free_dib(v);
                free(v);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void register_imgview_classes(HINSTANCE hinst) {
    if (g_classes_registered) return;
    HICON ico = LoadIconW(hinst, MAKEINTRESOURCEW(101));
    if (!ico) ico = LoadIconW(NULL, MAKEINTRESOURCEW(32512)); /* IDI_APPLICATION */

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = imgview_wndproc;
    wc.hInstance = hinst;
    wc.hIcon = ico;
    wc.hIconSm = ico;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); /* IDC_ARROW */
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = NTCODE_IMGVIEW_CLASS;
    RegisterClassExW(&wc);

    WNDCLASSEXW cc;
    memset(&cc, 0, sizeof(cc));
    cc.cbSize = sizeof(cc);
    cc.style = CS_DBLCLKS;
    cc.lpfnWndProc = imgcanvas_wndproc;
    cc.hInstance = hinst;
    cc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    cc.hbrBackground = NULL;
    cc.lpszClassName = NTCODE_IMGCANVAS_CLASS;
    RegisterClassExW(&cc);

    g_classes_registered = 1;
}

static void iv_center_window(HWND hwnd, HWND owner, int w, int h) {
    RECT wa = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = wa.left + ((wa.right - wa.left) - w) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - h) / 2;
    if (owner && IsWindow(owner)) {
        RECT orc;
        if (GetWindowRect(owner, &orc)) {
            x = orc.left + ((orc.right - orc.left) - w) / 2;
            y = orc.top + ((orc.bottom - orc.top) - h) / 2;
        }
    }
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    if (x + w > wa.right) x = wa.right - w;
    if (y + h > wa.bottom) y = wa.bottom - h;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void nt_imgview_open(HWND owner, HINSTANCE hinst, HFONT font_ui, HFONT font_bold, const char *utf8_path) {
    if (!utf8_path || !utf8_path[0]) return;
    register_imgview_classes(hinst);

    /* If already open for this exact path, reload & bring to foreground. */
    for (int i = 0; i < IMGVIEW_MAX_OPEN; ++i) {
        if (g_viewers[i] && g_viewers[i]->hwnd && IsWindow(g_viewers[i]->hwnd) &&
            iv_stricmp_ascii(g_viewers[i]->path, utf8_path) == 0) {
            iv_reload(g_viewers[i]);
            ShowWindow(g_viewers[i]->hwnd, SW_RESTORE);
            SetForegroundWindow(g_viewers[i]->hwnd);
            return;
        }
    }

    int slot = -1;
    for (int i = 0; i < IMGVIEW_MAX_OPEN; ++i) {
        if (!g_viewers[i]) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        /* Recycle oldest slot cleanly. */
        if (g_viewers[0] && g_viewers[0]->hwnd) {
            DestroyWindow(g_viewers[0]->hwnd);
        }
        slot = 0;
    }

    ImgViewer *v = (ImgViewer *)calloc(1, sizeof(ImgViewer));
    if (!v) return;
    v->owner = owner;
    v->hinst = hinst;
    v->font_ui = font_ui;
    v->font_bold = font_bold;
    v->fit_mode = 1;
    v->zoom_pct = 100;

    char err[256] = {0};
    if (iv_load_image(v, utf8_path, err, sizeof(err)) != 0) {
        free(v);
        char msg[MAX_PATH + 300];
        snprintf(msg, sizeof(msg), "Unable to open image:\n%s\n\n%s", utf8_path, err[0] ? err : "Unknown error");
        wchar_t *wmsg = nt_utf8_to_utf16(msg);
        MessageBoxW(owner, wmsg ? wmsg : L"Unable to open image.", L"NTcode Image Viewer", MB_OK | MB_ICONWARNING);
        free(wmsg);
        return;
    }

    RECT wa = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int max_w = (wa.right - wa.left) - 40;
    int max_h = (wa.bottom - wa.top) - 40;
    if (max_w > 820) max_w = 820;
    if (max_h > 620) max_h = 620;

    int win_w = v->img_w + 48;
    int win_h = v->img_h + 96;
    if (win_w < 480) win_w = 480;
    if (win_h < 320) win_h = 320;
    if (win_w > max_w) win_w = max_w;
    if (win_h > max_h) win_h = max_h;

    HWND dlg = CreateWindowExW(
        0, NTCODE_IMGVIEW_CLASS, L"NTcode Image Viewer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, win_w, win_h,
        owner, NULL, hinst, v);
    if (!dlg) {
        iv_free_dib(v);
        free(v);
        return;
    }
    v->hwnd = dlg;
    g_viewers[slot] = v;

    DWORD bs = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON;
    v->h_btn_fit    = CreateWindowExW(0, L"BUTTON", L"&Fit", bs, 0, 0, 42, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_FIT, hinst, NULL);
    v->h_btn_100    = CreateWindowExW(0, L"BUTTON", L"&1:1", bs, 0, 0, 42, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_100, hinst, NULL);
    v->h_btn_zout   = CreateWindowExW(0, L"BUTTON", L"-", bs, 0, 0, 28, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_ZOUT, hinst, NULL);
    v->h_btn_zin    = CreateWindowExW(0, L"BUTTON", L"+", bs, 0, 0, 28, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_ZIN, hinst, NULL);
    v->h_btn_copy   = CreateWindowExW(0, L"BUTTON", L"&Copy", bs, 0, 0, 52, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_COPY, hinst, NULL);
    v->h_btn_save   = CreateWindowExW(0, L"BUTTON", L"&Save BMP...", bs, 0, 0, 86, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_SAVEBMP, hinst, NULL);
    v->h_btn_reveal = CreateWindowExW(0, L"BUTTON", L"Re&veal", bs, 0, 0, 60, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_REVEAL, hinst, NULL);
    v->h_btn_reload = CreateWindowExW(0, L"BUTTON", L"&Reload", bs, 0, 0, 58, 23, dlg, (HMENU)(intptr_t)ID_IV_BTN_RELOAD, hinst, NULL);

    HWND btns[] = { v->h_btn_fit, v->h_btn_100, v->h_btn_zout, v->h_btn_zin,
                    v->h_btn_copy, v->h_btn_save, v->h_btn_reveal, v->h_btn_reload };
    for (size_t i = 0; i < sizeof(btns) / sizeof(btns[0]); ++i) {
        if (btns[i] && font_ui) SendMessageW(btns[i], WM_SETFONT, (WPARAM)font_ui, TRUE);
    }

    v->h_canvas = CreateWindowExW(WS_EX_CLIENTEDGE, NTCODE_IMGCANVAS_CLASS, L"",
                                  WS_CHILD | WS_VISIBLE | WS_HSCROLL | WS_VSCROLL | WS_TABSTOP,
                                  0, 0, 100, 100, dlg, (HMENU)(intptr_t)ID_IV_CANVAS, hinst, v);
    v->h_status = CreateWindowExW(WS_EX_STATICEDGE, L"STATIC", L"",
                                  WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP,
                                  0, 0, 100, 20, dlg, (HMENU)(intptr_t)ID_IV_STATUS, hinst, NULL);
    if (v->h_status && font_ui) {
        SendMessageW(v->h_status, WM_SETFONT, (WPARAM)font_ui, TRUE);
    }

    iv_update_title(v);
    RECT cr;
    GetClientRect(dlg, &cr);
    iv_layout(v, cr.right, cr.bottom);
    iv_center_window(dlg, owner, win_w, win_h);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    if (v->h_canvas) SetFocus(v->h_canvas);
}

void nt_imgview_close_all(void) {
    for (int i = 0; i < IMGVIEW_MAX_OPEN; ++i) {
        if (g_viewers[i] && g_viewers[i]->hwnd && IsWindow(g_viewers[i]->hwnd)) {
            DestroyWindow(g_viewers[i]->hwnd);
        }
        g_viewers[i] = NULL;
    }
}

#endif /* _WIN32 */
