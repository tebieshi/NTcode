#ifndef NTCODE_ZIP_UTIL_H
#define NTCODE_ZIP_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- Pure-C RFC 1321 MD5 (portable, zero mbedTLS config changes) --- */
typedef struct NtMd5Ctx {
    uint32_t state[4];
    uint64_t count;
    uint8_t buf[64];
} NtMd5Ctx;

void nt_md5_init(NtMd5Ctx *ctx);
void nt_md5_update(NtMd5Ctx *ctx, const void *data, size_t len);
void nt_md5_finish(NtMd5Ctx *ctx, uint8_t digest[16]);
void nt_md5_compute(const void *data, size_t len, uint8_t digest[16]);

/* --- IEEE 802.3 CRC-32 --- */
uint32_t nt_crc32_update(uint32_t crc, const void *data, size_t len);
uint32_t nt_crc32(const void *data, size_t len);

/* --- Zip-Slip safe relative entry path validator/normalizer --- */
int nt_zip_safe_entry_path(const char *name, char *norm_out, size_t norm_cap);

/* --- Classic 32-bit ZIP reader/extractor (STORE + DEFLATE via stb_image) --- */
int nt_zip_list(const char *zip_path, FILE *out, char *errbuf, size_t errlen);
int nt_zip_test(const char *zip_path, FILE *out, int quiet, char *errbuf, size_t errlen);
int nt_zip_extract(const char *zip_path, const char *out_dir,
                   const char *const *filters, size_t filter_count,
                   int overwrite, int quiet, FILE *out,
                   char *errbuf, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_ZIP_UTIL_H */
