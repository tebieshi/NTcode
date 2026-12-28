#include "platform/utf.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>

/*
 * IMPORTANT: Never pass WC_ERR_INVALID_CHARS or MB_ERR_INVALID_CHARS with UTF-8
 * on Windows 2000/XP — WC_ERR_INVALID_CHARS is Vista+ only and fails with
 * ERROR_INVALID_FLAGS. Passing flags = 0 works cleanly on NT 5.0 through Win11.
 */

wchar_t *nt_utf8_to_utf16_n(const char *utf8, size_t len) {
    if (!utf8) return NULL;
    if (len == 0) {
        wchar_t *empty = (wchar_t *)calloc(1, sizeof(wchar_t));
        return empty;
    }

    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, NULL, 0);
    if (needed <= 0) return NULL;

    wchar_t *out = (wchar_t *)malloc((size_t)(needed + 1) * sizeof(wchar_t));
    if (!out) return NULL;

    int written = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, out, needed);
    if (written <= 0) {
        free(out);
        return NULL;
    }
    out[written] = L'\0';
    return out;
}

wchar_t *nt_utf8_to_utf16(const char *utf8) {
    if (!utf8) return NULL;
    return nt_utf8_to_utf16_n(utf8, strlen(utf8));
}

char *nt_utf16_to_utf8_n(const wchar_t *utf16, size_t len) {
    if (!utf16) return NULL;
    if (len == 0) {
        char *empty = (char *)calloc(1, 1);
        return empty;
    }

    int needed = WideCharToMultiByte(CP_UTF8, 0, utf16, (int)len, NULL, 0, NULL, NULL);
    if (needed <= 0) return NULL;

    char *out = (char *)malloc((size_t)(needed + 1));
    if (!out) return NULL;

    int written = WideCharToMultiByte(CP_UTF8, 0, utf16, (int)len, out, needed, NULL, NULL);
    if (written <= 0) {
        free(out);
        return NULL;
    }
    out[written] = '\0';
    return out;
}

char *nt_utf16_to_utf8(const wchar_t *utf16) {
    if (!utf16) return NULL;
    return nt_utf16_to_utf8_n(utf16, wcslen(utf16));
}
