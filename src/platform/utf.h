#ifndef NTCODE_UTF_H
#define NTCODE_UTF_H

#include <stddef.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Convert NUL-terminated UTF-8 string to heap-allocated UTF-16LE (free()able). */
wchar_t *nt_utf8_to_utf16(const char *utf8);

/* Convert NUL-terminated UTF-16LE string to heap-allocated UTF-8 (free()able). */
char *nt_utf16_to_utf8(const wchar_t *utf16);

/* Convert bounded UTF-8 buffer to heap-allocated UTF-16LE (free()able). */
wchar_t *nt_utf8_to_utf16_n(const char *utf8, size_t len);

/* Convert bounded UTF-16LE buffer to heap-allocated UTF-8 (free()able). */
char *nt_utf16_to_utf8_n(const wchar_t *utf16, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_UTF_H */
