#include "core/zip_util.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#include "platform/utf.h"
#include "tools/fs_tools.h"
#else
#include <sys/stat.h>
#endif

/* Provided by stb_image.h (compiled in win32_imgview.c or host test stub with STBI_NO_SIMD). */
extern int stbi_zlib_decode_noheader_buffer(char *obuffer, int olen, const char *ibuffer, int ilen);

#define ZIP_MAX_ENTRY_UNCOMP  (256u * 1024u * 1024u)
#define ZIP_MAX_ENTRY_COMP    (256u * 1024u * 1024u)
#define ZIP_MAX_EOCD_SCAN     (65536u + 22u)

/* =========================================================================
 * RFC 1321 MD5
 * ========================================================================= */

static const uint32_t MD5_K[64] = {
    0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
    0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
    0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
    0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
    0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
    0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
    0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
    0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
};

static const uint8_t MD5_S[64] = {
    7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
    5, 9,14,20,5, 9,14,20,5, 9,14,20,5, 9,14,20,
    4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
    6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
};

static uint32_t rotl32(uint32_t x, uint32_t n) {
    return (x << n) | (x >> (32u - n));
}

static uint32_t rd_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0]) | ((uint16_t)p[1] << 8));
}

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void md5_block(uint32_t state[4], const uint8_t block[64]) {
    uint32_t m[16];
    for (int i = 0; i < 16; ++i) m[i] = rd_le32(block + i * 4);
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t f, g;
        if (i < 16) {
            f = (b & c) | ((~b) & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | ((~d) & c);
            g = (5u * i + 1u) & 15u;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3u * i + 5u) & 15u;
        } else {
            f = c ^ (b | (~d));
            g = (7u * i) & 15u;
        }
        uint32_t tmp = d;
        d = c;
        c = b;
        b = b + rotl32(a + f + MD5_K[i] + m[g], MD5_S[i]);
        a = tmp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

void nt_md5_init(NtMd5Ctx *ctx) {
    if (!ctx) return;
    ctx->state[0] = 0x67452301u;
    ctx->state[1] = 0xefcdab89u;
    ctx->state[2] = 0x98badcfeu;
    ctx->state[3] = 0x10325476u;
    ctx->count = 0;
    memset(ctx->buf, 0, sizeof(ctx->buf));
}

void nt_md5_update(NtMd5Ctx *ctx, const void *data, size_t len) {
    if (!ctx || !data || len == 0) return;
    const uint8_t *p = (const uint8_t *)data;
    size_t idx = (size_t)(ctx->count & 63u);
    ctx->count += (uint64_t)len;
    if (idx > 0) {
        size_t take = 64u - idx;
        if (take > len) take = len;
        memcpy(ctx->buf + idx, p, take);
        p += take;
        len -= take;
        idx += take;
        if (idx == 64u) {
            md5_block(ctx->state, ctx->buf);
        }
    }
    while (len >= 64u) {
        md5_block(ctx->state, p);
        p += 64u;
        len -= 64u;
    }
    if (len > 0) {
        memcpy(ctx->buf, p, len);
    }
}

void nt_md5_finish(NtMd5Ctx *ctx, uint8_t digest[16]) {
    if (!ctx || !digest) return;
    uint64_t bit_len = ctx->count * 8u;
    size_t idx = (size_t)(ctx->count & 63u);
    ctx->buf[idx++] = 0x80u;
    if (idx > 56u) {
        while (idx < 64u) ctx->buf[idx++] = 0;
        md5_block(ctx->state, ctx->buf);
        idx = 0;
    }
    while (idx < 56u) ctx->buf[idx++] = 0;
    wr_le32(ctx->buf + 56, (uint32_t)(bit_len & 0xFFFFFFFFu));
    wr_le32(ctx->buf + 60, (uint32_t)((bit_len >> 32) & 0xFFFFFFFFu));
    md5_block(ctx->state, ctx->buf);
    for (int i = 0; i < 4; ++i) wr_le32(digest + i * 4, ctx->state[i]);
    memset(ctx, 0, sizeof(*ctx));
}

void nt_md5_compute(const void *data, size_t len, uint8_t digest[16]) {
    NtMd5Ctx ctx;
    nt_md5_init(&ctx);
    nt_md5_update(&ctx, data, len);
    nt_md5_finish(&ctx, digest);
}

/* =========================================================================
 * IEEE 802.3 CRC-32
 * ========================================================================= */

static uint32_t g_crc_tbl[256];
static int g_crc_init = 0;

static void crc32_init_table(void) {
    if (g_crc_init) return;
    for (uint32_t i = 0; i < 256u; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc_tbl[i] = c;
    }
    g_crc_init = 1;
}

uint32_t nt_crc32_update(uint32_t crc, const void *data, size_t len) {
    crc32_init_table();
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = g_crc_tbl[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

uint32_t nt_crc32(const void *data, size_t len) {
    return nt_crc32_update(0u, data, len);
}

/* =========================================================================
 * Path helpers & Zip-Slip safety check
 * ========================================================================= */

int nt_zip_safe_entry_path(const char *name, char *norm_out, size_t norm_cap) {
    if (!name || !name[0]) return -1;
    if (name[0] == '/' || name[0] == '\\') return -1;

    size_t out_n = 0;
    size_t seg_start = 0;
    const char *p = name;
    for (;;) {
        unsigned char c = (unsigned char)*p;
        if (c == ':' || (c > 0 && c < 0x20)) return -1;

        if (c == '/' || c == '\\' || c == '\0') {
            size_t seg_len = out_n - seg_start;
            if (seg_len == 2 && norm_out &&
                norm_out[seg_start] == '.' && norm_out[seg_start + 1] == '.') {
                return -1;
            }
            if (c == '\0') break;
            if (norm_out && norm_cap > 0) {
                if (out_n + 1 >= norm_cap) return -1;
                norm_out[out_n] = '/';
            }
            out_n++;
            seg_start = out_n;
        } else {
            if (norm_out && norm_cap > 0) {
                if (out_n + 1 >= norm_cap) return -1;
                norm_out[out_n] = (char)c;
            }
            out_n++;
        }
        ++p;
    }

    if (out_n == 0) return -1;
    /* Extra check when norm_out is NULL. */
    if (!norm_out) {
        char tmp[1024];
        if (strlen(name) >= sizeof(tmp)) return -1;
        return nt_zip_safe_entry_path(name, tmp, sizeof(tmp));
    }
    norm_out[out_n] = '\0';
    return 0;
}

static FILE *zip_open_read(const char *path) {
#ifdef _WIN32
    wchar_t *w = nt_utf8_to_utf16(path);
    if (!w) return NULL;
    FILE *f = _wfopen(w, L"rb");
    free(w);
    return f;
#else
    return fopen(path, "rb");
#endif
}

static FILE *zip_open_write(const char *path) {
#ifdef _WIN32
    wchar_t *w = nt_utf8_to_utf16(path);
    if (!w) return NULL;
    FILE *f = _wfopen(w, L"wb");
    free(w);
    return f;
#else
    return fopen(path, "wb");
#endif
}

static int zip_file_exists(const char *path) {
#ifdef _WIN32
    wchar_t *w = nt_utf8_to_utf16(path);
    if (!w) return 0;
    DWORD attr = GetFileAttributesW(w);
    free(w);
    return (attr != INVALID_FILE_ATTRIBUTES) ? 1 : 0;
#else
    struct stat st;
    return (stat(path, &st) == 0) ? 1 : 0;
#endif
}

static int zip_file_size(FILE *f, uint64_t *size_out) {
    if (!f || !size_out) return -1;
#ifdef _WIN32
    HANDLE h = (HANDLE)_get_osfhandle(_fileno(f));
    if (h == INVALID_HANDLE_VALUE) return -1;
    DWORD hi = 0;
    DWORD lo = GetFileSize(h, &hi);
    if (lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) return -1;
    *size_out = (((uint64_t)hi) << 32) | (uint64_t)lo;
    return 0;
#else
    long cur = ftell(f);
    if (cur < 0) return -1;
    if (fseek(f, 0, SEEK_END) != 0) return -1;
    long end = ftell(f);
    if (end < 0) return -1;
    if (fseek(f, cur, SEEK_SET) != 0) return -1;
    *size_out = (uint64_t)end;
    return 0;
#endif
}

static int zip_seek_u32(FILE *f, uint32_t off) {
    if (off > 0x7FFFFFFFu) {
        if (fseek(f, 0, SEEK_SET) != 0) return -1;
        if (fseek(f, 0x7FFFFFFFL, SEEK_CUR) != 0) return -1;
        return fseek(f, (long)(off - 0x7FFFFFFFu), SEEK_CUR);
    }
    return fseek(f, (long)off, SEEK_SET);
}

static int zip_mkdirs(const char *dir) {
    if (!dir || !dir[0]) return 0;
#ifdef _WIN32
    return nt_fs_mkdirs(dir);
#else
    char tmp[1024];
    size_t n = strlen(dir);
    if (n >= sizeof(tmp)) return -1;
    memcpy(tmp, dir, n + 1);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = saved;
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
#endif
}

/* =========================================================================
 * EOCD & Central Directory parser
 * ========================================================================= */

typedef struct ZipCdHeader {
    uint16_t flags;
    uint16_t method;
    uint32_t crc32;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t local_off;
    char name[1024];
    int is_dir;
} ZipCdHeader;

typedef struct ZipArchiveInfo {
    uint16_t entry_count;
    uint32_t cd_size;
    uint32_t cd_offset;
    uint64_t file_size;
} ZipArchiveInfo;

static int zip_find_eocd(FILE *f, ZipArchiveInfo *info, char *errbuf, size_t errlen) {
    if (zip_file_size(f, &info->file_size) != 0 || info->file_size < 22u) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "not a valid zip file (too small)");
        return -1;
    }
    uint64_t scan = info->file_size < ZIP_MAX_EOCD_SCAN ? info->file_size : ZIP_MAX_EOCD_SCAN;
    uint64_t start = info->file_size - scan;
    if (start > 0xFFFFFFFFu) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "ZIP64 archives larger than 4 GiB are not supported");
        return -1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)scan);
    if (!buf) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
        return -1;
    }
    if (zip_seek_u32(f, (uint32_t)start) != 0 || fread(buf, 1, (size_t)scan, f) != (size_t)scan) {
        free(buf);
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to read zip footer");
        return -1;
    }
    int found = 0;
    for (size_t i = (size_t)scan - 22u; ; --i) {
        if (buf[i] == 0x50u && buf[i + 1] == 0x4bu && buf[i + 2] == 0x05u && buf[i + 3] == 0x06u) {
            uint16_t cmt_len = rd_le16(buf + i + 20);
            if (i + 22u + cmt_len <= (size_t)scan) {
                info->entry_count = rd_le16(buf + i + 10);
                info->cd_size = rd_le32(buf + i + 12);
                info->cd_offset = rd_le32(buf + i + 16);
                found = 1;
                break;
            }
        }
        if (i == 0) break;
    }
    free(buf);
    if (!found) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "end-of-central-directory signature not found");
        return -1;
    }
    if (info->cd_offset == 0xFFFFFFFFu || info->cd_size == 0xFFFFFFFFu) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "ZIP64 archives are not supported");
        return -1;
    }
    if ((uint64_t)info->cd_offset + (uint64_t)info->cd_size > info->file_size) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "corrupt zip central directory bounds");
        return -1;
    }
    return 0;
}

static int zip_read_cd_entry(FILE *f, uint32_t *pos_io, uint32_t cd_end,
                             ZipCdHeader *ent, char *errbuf, size_t errlen) {
    if (*pos_io + 46u > cd_end) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "truncated central directory header");
        return -1;
    }
    uint8_t hdr[46];
    if (zip_seek_u32(f, *pos_io) != 0 || fread(hdr, 1, 46, f) != 46) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to read central directory header");
        return -1;
    }
    if (rd_le32(hdr) != 0x02014b50u) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid central directory signature");
        return -1;
    }
    memset(ent, 0, sizeof(*ent));
    ent->flags = rd_le16(hdr + 8);
    ent->method = rd_le16(hdr + 10);
    ent->crc32 = rd_le32(hdr + 16);
    ent->comp_size = rd_le32(hdr + 20);
    ent->uncomp_size = rd_le32(hdr + 24);
    uint16_t name_len = rd_le16(hdr + 28);
    uint16_t extra_len = rd_le16(hdr + 30);
    uint16_t cmt_len = rd_le16(hdr + 32);
    ent->local_off = rd_le32(hdr + 42);

    uint32_t next_pos = *pos_io + 46u + name_len + extra_len + cmt_len;
    if (next_pos > cd_end) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "truncated central directory entry metadata");
        return -1;
    }
    size_t copy_len = name_len < sizeof(ent->name) - 1 ? name_len : sizeof(ent->name) - 1;
    if (copy_len > 0 && fread(ent->name, 1, copy_len, f) != copy_len) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "failed to read entry filename");
        return -1;
    }
    ent->name[copy_len] = '\0';
    if (name_len >= sizeof(ent->name)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "zip entry filename too long");
        return -1;
    }
    if (copy_len > 0 && (ent->name[copy_len - 1] == '/' || ent->name[copy_len - 1] == '\\')) {
        ent->is_dir = 1;
    }
    *pos_io = next_pos;
    return 0;
}

static int zip_read_entry_data(FILE *f, const ZipArchiveInfo *info, const ZipCdHeader *ent,
                               uint8_t **data_out, size_t *len_out,
                               char *errbuf, size_t errlen) {
    *data_out = NULL;
    *len_out = 0;

    if (ent->flags & 1u) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "encrypted zip entry not supported: %s", ent->name);
        return -1;
    }
    if (ent->method != 0 && ent->method != 8) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "unsupported compression method %u for %s",
                                       (unsigned)ent->method, ent->name);
        return -1;
    }
    if (ent->uncomp_size > ZIP_MAX_ENTRY_UNCOMP || ent->comp_size > ZIP_MAX_ENTRY_COMP) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "zip entry exceeds 256 MiB safety limit: %s", ent->name);
        return -1;
    }
    if ((uint64_t)ent->local_off + 30u > info->file_size) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid local header offset for %s", ent->name);
        return -1;
    }
    uint8_t lhdr[30];
    if (zip_seek_u32(f, ent->local_off) != 0 || fread(lhdr, 1, 30, f) != 30 ||
        rd_le32(lhdr) != 0x04034b50u) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid local file header for %s", ent->name);
        return -1;
    }
    uint16_t l_name = rd_le16(lhdr + 26);
    uint16_t l_extra = rd_le16(lhdr + 28);
    uint64_t data_off = (uint64_t)ent->local_off + 30u + l_name + l_extra;
    if (data_off + (uint64_t)ent->comp_size > info->file_size) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "truncated compressed data for %s", ent->name);
        return -1;
    }
    if (ent->uncomp_size == 0) {
        if (ent->crc32 != 0u) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "CRC-32 mismatch for %s", ent->name);
            return -1;
        }
        return 0;
    }
    if (zip_seek_u32(f, (uint32_t)data_off) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "seek failed for %s", ent->name);
        return -1;
    }
    if (ent->method == 0) {
        if (ent->comp_size != ent->uncomp_size) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "corrupt STORE entry sizes for %s", ent->name);
            return -1;
        }
        uint8_t *raw = (uint8_t *)malloc(ent->uncomp_size);
        if (!raw) {
            if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
            return -1;
        }
        if (fread(raw, 1, ent->uncomp_size, f) != ent->uncomp_size) {
            free(raw);
            if (errbuf && errlen) snprintf(errbuf, errlen, "read error for %s", ent->name);
            return -1;
        }
        if (nt_crc32(raw, ent->uncomp_size) != ent->crc32) {
            free(raw);
            if (errbuf && errlen) snprintf(errbuf, errlen, "CRC-32 mismatch for %s", ent->name);
            return -1;
        }
        *data_out = raw;
        *len_out = ent->uncomp_size;
        return 0;
    }

    uint8_t *comp = (uint8_t *)malloc(ent->comp_size ? ent->comp_size : 1u);
    uint8_t *uncomp = (uint8_t *)malloc(ent->uncomp_size);
    if (!comp || !uncomp) {
        free(comp);
        free(uncomp);
        if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
        return -1;
    }
    if (ent->comp_size > 0 && fread(comp, 1, ent->comp_size, f) != ent->comp_size) {
        free(comp);
        free(uncomp);
        if (errbuf && errlen) snprintf(errbuf, errlen, "read error for %s", ent->name);
        return -1;
    }
    int dec_n = stbi_zlib_decode_noheader_buffer((char *)uncomp, (int)ent->uncomp_size,
                                                 (const char *)comp, (int)ent->comp_size);
    free(comp);
    if (dec_n < 0 || (uint32_t)dec_n != ent->uncomp_size) {
        free(uncomp);
        if (errbuf && errlen) snprintf(errbuf, errlen, "DEFLATE decompression failed for %s", ent->name);
        return -1;
    }
    if (nt_crc32(uncomp, ent->uncomp_size) != ent->crc32) {
        free(uncomp);
        if (errbuf && errlen) snprintf(errbuf, errlen, "CRC-32 mismatch for %s", ent->name);
        return -1;
    }
    *data_out = uncomp;
    *len_out = ent->uncomp_size;
    return 0;
}

static int entry_matches_filters(const char *norm_name, const char *const *filters, size_t count) {
    if (!filters || count == 0) return 1;
    for (size_t i = 0; i < count; ++i) {
        if (!filters[i] || !filters[i][0]) continue;
        if (strcmp(norm_name, filters[i]) == 0) return 1;
        size_t fl = strlen(filters[i]);
        if (strncmp(norm_name, filters[i], fl) == 0 && norm_name[fl] == '/') return 1;
    }
    return 0;
}

int nt_zip_list(const char *zip_path, FILE *out, char *errbuf, size_t errlen) {
    if (!zip_path || !zip_path[0]) return -1;
    FILE *f = zip_open_read(zip_path);
    if (!f) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot open %s", zip_path);
        return -1;
    }
    ZipArchiveInfo info;
    if (zip_find_eocd(f, &info, errbuf, errlen) != 0) {
        fclose(f);
        return -1;
    }
    if (out) {
        fprintf(out, "Archive: %s\n", zip_path);
        fprintf(out, "   Length  Method    Size  Name\n");
        fprintf(out, "---------  ------  ------  ----\n");
    }
    uint32_t pos = info.cd_offset;
    uint32_t cd_end = info.cd_offset + info.cd_size;
    uint64_t total_len = 0, total_comp = 0;
    for (uint16_t i = 0; i < info.entry_count; ++i) {
        ZipCdHeader ent;
        if (zip_read_cd_entry(f, &pos, cd_end, &ent, errbuf, errlen) != 0) {
            fclose(f);
            return -1;
        }
        const char *mname = (ent.method == 0) ? "Stored" : (ent.method == 8) ? "Defl:N" : "Other";
        if (out) {
            fprintf(out, "%9lu  %-6s  %6lu  %s\n",
                    (unsigned long)ent.uncomp_size, mname, (unsigned long)ent.comp_size, ent.name);
        }
        total_len += ent.uncomp_size;
        total_comp += ent.comp_size;
    }
    if (out) {
        fprintf(out, "---------          ------  ----\n");
        fprintf(out, "%9llu          %6llu  %u files\n",
                (unsigned long long)total_len, (unsigned long long)total_comp, (unsigned)info.entry_count);
    }
    fclose(f);
    return 0;
}

int nt_zip_test(const char *zip_path, FILE *out, int quiet, char *errbuf, size_t errlen) {
    if (!zip_path || !zip_path[0]) return -1;
    FILE *f = zip_open_read(zip_path);
    if (!f) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot open %s", zip_path);
        return -1;
    }
    ZipArchiveInfo info;
    if (zip_find_eocd(f, &info, errbuf, errlen) != 0) {
        fclose(f);
        return -1;
    }
    uint32_t pos = info.cd_offset;
    uint32_t cd_end = info.cd_offset + info.cd_size;
    int fails = 0;
    for (uint16_t i = 0; i < info.entry_count; ++i) {
        ZipCdHeader ent;
        if (zip_read_cd_entry(f, &pos, cd_end, &ent, errbuf, errlen) != 0) {
            fclose(f);
            return -1;
        }
        if (ent.is_dir) continue;
        uint8_t *data = NULL;
        size_t len = 0;
        char ebuf[256] = {0};
        if (zip_read_entry_data(f, &info, &ent, &data, &len, ebuf, sizeof(ebuf)) != 0) {
            fails++;
            if (out) fprintf(out, "  error: %s (%s)\n", ent.name, ebuf[0] ? ebuf : "corrupt");
            if (errbuf && errlen && !errbuf[0]) snprintf(errbuf, errlen, "%s", ebuf[0] ? ebuf : "archive check failed");
        } else if (out && !quiet) {
            fprintf(out, "  testing: %-40s OK\n", ent.name);
        }
        free(data);
    }
    fclose(f);
    if (fails == 0 && out && !quiet) {
        fprintf(out, "No errors detected in compressed data of %s.\n", zip_path);
    }
    return fails ? -1 : 0;
}

int nt_zip_extract(const char *zip_path, const char *out_dir,
                   const char *const *filters, size_t filter_count,
                   int overwrite, int quiet, FILE *out,
                   char *errbuf, size_t errlen) {
    if (!zip_path || !zip_path[0]) return -1;
    const char *base_dir = (out_dir && out_dir[0]) ? out_dir : ".";
    if (zip_mkdirs(base_dir) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot create output directory: %s", base_dir);
        return -1;
    }
    FILE *f = zip_open_read(zip_path);
    if (!f) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot open %s", zip_path);
        return -1;
    }
    ZipArchiveInfo info;
    if (zip_find_eocd(f, &info, errbuf, errlen) != 0) {
        fclose(f);
        return -1;
    }

    uint32_t pos = info.cd_offset;
    uint32_t cd_end = info.cd_offset + info.cd_size;
    for (uint16_t i = 0; i < info.entry_count; ++i) {
        ZipCdHeader ent;
        if (zip_read_cd_entry(f, &pos, cd_end, &ent, errbuf, errlen) != 0) {
            fclose(f);
            return -1;
        }
        char norm[1024];
        if (nt_zip_safe_entry_path(ent.name, norm, sizeof(norm)) != 0) {
            fclose(f);
            if (errbuf && errlen) snprintf(errbuf, errlen, "unsafe zip entry path rejected: %s", ent.name);
            return -1;
        }
        if (!entry_matches_filters(norm, filters, filter_count)) continue;

        char dest[2048];
        size_t bl = strlen(base_dir);
        int has_sep = (bl > 0 && (base_dir[bl - 1] == '/' || base_dir[bl - 1] == '\\'));
        int dn = snprintf(dest, sizeof(dest), "%s%s%s", base_dir, has_sep ? "" : "/", norm);
        if (dn <= 0 || (size_t)dn >= sizeof(dest)) {
            fclose(f);
            if (errbuf && errlen) snprintf(errbuf, errlen, "destination path too long: %s", norm);
            return -1;
        }
#ifdef _WIN32
        for (char *dp = dest; *dp; ++dp) {
            if (*dp == '/') *dp = '\\';
        }
#endif
        if (ent.is_dir) {
            if (zip_mkdirs(dest) != 0) {
                fclose(f);
                if (errbuf && errlen) snprintf(errbuf, errlen, "failed to create directory: %s", dest);
                return -1;
            }
            continue;
        }
        /* Ensure parent directory exists. */
        char parent[2048];
        snprintf(parent, sizeof(parent), "%s", dest);
        char *slash = NULL;
        for (char *sp = parent; *sp; ++sp) {
            if (*sp == '/' || *sp == '\\') slash = sp;
        }
        if (slash) {
            *slash = '\0';
            if (zip_mkdirs(parent) != 0) {
                fclose(f);
                if (errbuf && errlen) snprintf(errbuf, errlen, "failed to create directory: %s", parent);
                return -1;
            }
        }
        if (!overwrite && zip_file_exists(dest)) {
            fclose(f);
            if (errbuf && errlen) snprintf(errbuf, errlen, "file already exists (use -o to overwrite): %s", dest);
            return -1;
        }
        uint8_t *data = NULL;
        size_t len = 0;
        if (zip_read_entry_data(f, &info, &ent, &data, &len, errbuf, errlen) != 0) {
            fclose(f);
            return -1;
        }
        FILE *of = zip_open_write(dest);
        if (!of) {
            free(data);
            fclose(f);
            if (errbuf && errlen) snprintf(errbuf, errlen, "failed to create output file: %s", dest);
            return -1;
        }
        if (len > 0 && fwrite(data, 1, len, of) != len) {
            fclose(of);
            free(data);
            fclose(f);
            if (errbuf && errlen) snprintf(errbuf, errlen, "failed to write output file: %s", dest);
            return -1;
        }
        fclose(of);
        free(data);
        if (out && !quiet) {
            fprintf(out, "  inflating: %s\n", dest);
        }
    }
    fclose(f);
    return 0;
}
