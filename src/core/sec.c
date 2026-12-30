#include "core/sec.h"
#include "core/config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include "platform/utf.h"
#endif

#define DPAPI_PREFIX     "dpapi:"
#define DPAPI_PREFIX_LEN 6u
#define DPAPI_ENTROPY    "NTcode-v1-DPAPI"

void nt_sec_zero(void *ptr, size_t len) {
    if (!ptr || len == 0) return;
    volatile unsigned char *p = (volatile unsigned char *)ptr;
    while (len-- > 0) {
        *p++ = 0;
    }
}

int nt_sec_has_ctl(const char *s, int allow_tab) {
    if (!s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p == '\r' || *p == '\n' || *p == 0x7Fu) return 1;
        if (*p < 0x20u && !(allow_tab && *p == '\t')) return 1;
    }
    return 0;
}

static int is_tchar(unsigned char c) {
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return 1;
    switch (c) {
        case '!': case '#': case '$': case '%': case '&': case '\'':
        case '*': case '+': case '-': case '.': case '^': case '_':
        case '`': case '|': case '~':
            return 1;
        default:
            return 0;
    }
}

int nt_sec_valid_header_name(const char *s) {
    if (!s || !s[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (!is_tchar(*p)) return 0;
    }
    return 1;
}

int nt_sec_valid_method(const char *s) {
    if (!s || !s[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) {
            return 0;
        }
    }
    return 1;
}

int nt_sec_is_dpapi_wrapped(const char *s) {
    return (s && strncmp(s, DPAPI_PREFIX, DPAPI_PREFIX_LEN) == 0) ? 1 : 0;
}

#ifdef _WIN32

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
    if (c >= 'a' && c <= 'z') return (int)(c - 'a' + 26);
    if (c >= '0' && c <= '9') return (int)(c - '0' + 52);
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int b64_decode(const char *src, unsigned char **out_buf, size_t *out_len) {
    if (!src || !out_buf || !out_len) return -1;
    *out_buf = NULL;
    *out_len = 0;
    size_t slen = strlen(src);
    if (slen == 0 || (slen % 4) != 0) return -1;
    size_t cap = (slen / 4) * 3;
    unsigned char *buf = (unsigned char *)malloc(cap ? cap : 1);
    if (!buf) return -1;

    size_t o = 0;
    for (size_t i = 0; i < slen; i += 4) {
        int a = b64_val((unsigned char)src[i]);
        int b = b64_val((unsigned char)src[i + 1]);
        int c = (src[i + 2] == '=') ? -2 : b64_val((unsigned char)src[i + 2]);
        int d = (src[i + 3] == '=') ? -2 : b64_val((unsigned char)src[i + 3]);
        if (a < 0 || b < 0 || c == -1 || d == -1) {
            nt_sec_zero(buf, cap);
            free(buf);
            return -1;
        }
        buf[o++] = (unsigned char)((a << 2) | (b >> 4));
        if (c >= 0) {
            buf[o++] = (unsigned char)(((b & 0x0F) << 4) | (c >> 2));
            if (d >= 0) {
                buf[o++] = (unsigned char)(((c & 0x03) << 6) | d);
            }
        } else if (d >= 0) {
            nt_sec_zero(buf, cap);
            free(buf);
            return -1;
        }
    }
    *out_buf = buf;
    *out_len = o;
    return 0;
}

typedef struct NtDataBlob {
    DWORD cbData;
    BYTE *pbData;
} NtDataBlob;

typedef BOOL (WINAPI *PFN_CryptProtectData)(
    NtDataBlob *pDataIn,
    LPCWSTR szDataDescr,
    NtDataBlob *pOptionalEntropy,
    PVOID pvReserved,
    PVOID pPromptStruct,
    DWORD dwFlags,
    NtDataBlob *pDataOut);

typedef BOOL (WINAPI *PFN_CryptUnprotectData)(
    NtDataBlob *pDataIn,
    LPWSTR *ppszDataDescr,
    NtDataBlob *pOptionalEntropy,
    PVOID pvReserved,
    PVOID pPromptStruct,
    DWORD dwFlags,
    NtDataBlob *pDataOut);

#define NT_CRYPTPROTECT_UI_FORBIDDEN 0x00000001u

static HMODULE g_crypt32 = NULL;
static PFN_CryptProtectData g_pfn_protect = NULL;
static PFN_CryptUnprotectData g_pfn_unprotect = NULL;
static int g_dpapi_tried = 0;

static int load_dpapi(void) {
    if (g_pfn_protect && g_pfn_unprotect) return 0;
    if (g_dpapi_tried) return -1;
    g_dpapi_tried = 1;
    g_crypt32 = nt_sec_load_system_dll(L"crypt32.dll");
    if (!g_crypt32) return -1;
    union { FARPROC fp; PFN_CryptProtectData fn; } up;
    union { FARPROC fp; PFN_CryptUnprotectData fn; } uu;
    up.fp = GetProcAddress(g_crypt32, "CryptProtectData");
    uu.fp = GetProcAddress(g_crypt32, "CryptUnprotectData");
    if (!up.fn || !uu.fn) return -1;
    g_pfn_protect = up.fn;
    g_pfn_unprotect = uu.fn;
    return 0;
}

void nt_sec_harden_dll_search(void) {
    typedef BOOL (WINAPI *PFN_SetDllDirectoryW)(LPCWSTR lpPathName);
    HMODULE hk = GetModuleHandleW(L"kernel32.dll");
    if (!hk) return;
    union { FARPROC fp; PFN_SetDllDirectoryW fn; } u;
    u.fp = GetProcAddress(hk, "SetDllDirectoryW");
    if (u.fn) {
        u.fn(L"");
    }
}

HMODULE nt_sec_load_system_dll(const wchar_t *dll_name) {
    if (!dll_name || !dll_name[0]) return NULL;
    wchar_t sysdir[MAX_PATH];
    UINT n = GetSystemDirectoryW(sysdir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return NULL;
    wchar_t full[MAX_PATH * 2];
    int w = _snwprintf(full, sizeof(full) / sizeof(full[0]) - 1, L"%s\\%s", sysdir, dll_name);
    if (w <= 0) return NULL;
    full[sizeof(full) / sizeof(full[0]) - 1] = L'\0';
    return LoadLibraryW(full);
}

int nt_sec_resolve_system_exe(const wchar_t *exe_name, int in_windows_dir,
                              wchar_t *out, size_t out_cap) {
    if (!exe_name || !exe_name[0] || !out || out_cap < 4) return -1;
    out[0] = L'\0';
    wchar_t base[MAX_PATH];
    UINT n = in_windows_dir
                 ? GetWindowsDirectoryW(base, MAX_PATH)
                 : GetSystemDirectoryW(base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return -1;
    while (n > 0 && (base[n - 1] == L'\\' || base[n - 1] == L'/')) {
        base[--n] = L'\0';
    }
    int w = _snwprintf(out, out_cap - 1, L"%s\\%s", base, exe_name);
    if (w <= 0 || (size_t)w >= out_cap - 1) {
        out[0] = L'\0';
        return -1;
    }
    out[out_cap - 1] = L'\0';
    return 0;
}

int nt_sec_restrict_file_acl(const char *path) {
    if (!path || !path[0]) return -1;
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return -1;

    HANDLE htok = NULL;
    TOKEN_USER *tu = NULL;
    PSID sid_sys = NULL;
    PSID sid_adm = NULL;
    PACL dacl = NULL;
    int rc = -1;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &htok)) goto done;

    DWORD need = 0;
    GetTokenInformation(htok, TokenUser, NULL, 0, &need);
    if (need == 0) goto done;
    tu = (TOKEN_USER *)malloc(need);
    if (!tu) goto done;
    if (!GetTokenInformation(htok, TokenUser, tu, need, &need)) goto done;

    SID_IDENTIFIER_AUTHORITY nt_auth = { SECURITY_NT_AUTHORITY };
    if (!AllocateAndInitializeSid(&nt_auth, 1, SECURITY_LOCAL_SYSTEM_RID,
                                  0, 0, 0, 0, 0, 0, 0, &sid_sys)) {
        goto done;
    }
    if (!AllocateAndInitializeSid(&nt_auth, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                  DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &sid_adm)) {
        goto done;
    }

    DWORD acl_sz = (DWORD)sizeof(ACL)
                 + (DWORD)(3 * (sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD)))
                 + GetLengthSid(tu->User.Sid)
                 + GetLengthSid(sid_sys)
                 + GetLengthSid(sid_adm)
                 + 16u;
    dacl = (PACL)malloc(acl_sz);
    if (!dacl) goto done;
    if (!InitializeAcl(dacl, acl_sz, ACL_REVISION)) goto done;
    if (!AddAccessAllowedAce(dacl, ACL_REVISION, FILE_ALL_ACCESS, tu->User.Sid)) goto done;
    if (!AddAccessAllowedAce(dacl, ACL_REVISION, FILE_ALL_ACCESS, sid_sys)) goto done;
    if (!AddAccessAllowedAce(dacl, ACL_REVISION, FILE_ALL_ACCESS, sid_adm)) goto done;

    SECURITY_DESCRIPTOR sd;
    if (!InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)) goto done;
    if (!SetSecurityDescriptorDacl(&sd, TRUE, dacl, FALSE)) goto done;
    /* Stock Win2K API: protect DACL from parent inheritance when supported by volume. */
    SetSecurityDescriptorControl(&sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED);

    /* Ignore errors on FAT32/unsupported filesystems so saves never break. */
    if (SetFileSecurityW(wp, DACL_SECURITY_INFORMATION, &sd)) {
        rc = 0;
    }

done:
    free(dacl);
    if (sid_adm) FreeSid(sid_adm);
    if (sid_sys) FreeSid(sid_sys);
    free(tu);
    if (htok) CloseHandle(htok);
    free(wp);
    return rc;
}

int nt_sec_protect_string(const char *plain, char **out_wrapped) {
    if (!out_wrapped) return -1;
    *out_wrapped = NULL;
    if (!plain || !plain[0]) return -1;
    if (nt_sec_is_dpapi_wrapped(plain)) {
        *out_wrapped = nt_strdup(plain);
        return *out_wrapped ? 0 : -1;
    }
    if (load_dpapi() != 0) return -1;

    NtDataBlob in_blob;
    in_blob.cbData = (DWORD)strlen(plain);
    in_blob.pbData = (BYTE *)plain;

    NtDataBlob entropy;
    entropy.cbData = (DWORD)(sizeof(DPAPI_ENTROPY) - 1u);
    entropy.pbData = (BYTE *)DPAPI_ENTROPY;

    NtDataBlob out_blob;
    memset(&out_blob, 0, sizeof(out_blob));

    if (!g_pfn_protect(&in_blob, L"NTcode", &entropy, NULL, NULL,
                       NT_CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return -1;
    }

    NtStrBuf sb;
    nt_sb_init(&sb);
    nt_sb_append_str(&sb, DPAPI_PREFIX);
    int enc_rc = nt_base64_encode(out_blob.pbData, (size_t)out_blob.cbData, &sb);
    nt_sec_zero(out_blob.pbData, (size_t)out_blob.cbData);
    LocalFree(out_blob.pbData);
    if (enc_rc != 0) {
        nt_sb_free(&sb);
        return -1;
    }
    *out_wrapped = nt_sb_take(&sb);
    return *out_wrapped ? 0 : -1;
}

int nt_sec_unprotect_string(const char *stored, char **out_plain) {
    if (!out_plain) return -1;
    *out_plain = NULL;
    if (!stored || !stored[0]) {
        *out_plain = nt_strdup("");
        return *out_plain ? 0 : -1;
    }
    if (!nt_sec_is_dpapi_wrapped(stored)) {
        *out_plain = nt_strdup(stored);
        return *out_plain ? 0 : -1;
    }
    if (load_dpapi() != 0) return -1;

    unsigned char *raw = NULL;
    size_t raw_len = 0;
    if (b64_decode(stored + DPAPI_PREFIX_LEN, &raw, &raw_len) != 0) {
        return -1;
    }

    NtDataBlob in_blob;
    in_blob.cbData = (DWORD)raw_len;
    in_blob.pbData = raw;

    NtDataBlob entropy;
    entropy.cbData = (DWORD)(sizeof(DPAPI_ENTROPY) - 1u);
    entropy.pbData = (BYTE *)DPAPI_ENTROPY;

    NtDataBlob out_blob;
    memset(&out_blob, 0, sizeof(out_blob));

    BOOL ok = g_pfn_unprotect(&in_blob, NULL, &entropy, NULL, NULL,
                              NT_CRYPTPROTECT_UI_FORBIDDEN, &out_blob);
    nt_sec_zero(raw, raw_len);
    free(raw);
    if (!ok) return -1;

    char *plain = (char *)malloc((size_t)out_blob.cbData + 1u);
    if (!plain) {
        nt_sec_zero(out_blob.pbData, (size_t)out_blob.cbData);
        LocalFree(out_blob.pbData);
        return -1;
    }
    if (out_blob.cbData > 0) memcpy(plain, out_blob.pbData, (size_t)out_blob.cbData);
    plain[out_blob.cbData] = '\0';
    nt_sec_zero(out_blob.pbData, (size_t)out_blob.cbData);
    LocalFree(out_blob.pbData);
    *out_plain = plain;
    return 0;
}

#else /* non-_WIN32 host tests */

int nt_sec_protect_string(const char *plain, char **out_wrapped) {
    (void)plain;
    if (out_wrapped) *out_wrapped = NULL;
    return -1;
}

int nt_sec_unprotect_string(const char *stored, char **out_plain) {
    if (!out_plain) return -1;
    *out_plain = NULL;
    if (!stored) {
        *out_plain = nt_strdup("");
        return *out_plain ? 0 : -1;
    }
    if (nt_sec_is_dpapi_wrapped(stored)) {
        return -1;
    }
    *out_plain = nt_strdup(stored);
    return *out_plain ? 0 : -1;
}

#endif /* _WIN32 */

static int is_token_char(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == '+';
}

static size_t match_known_prefix(const char *p) {
    static const char *const PREFIXES[] = {
        "sk-proj-", "sk-ant-", "sk-or-v1-", "github_pat_", "ghp_", "AIza", NULL
    };
    for (int i = 0; PREFIXES[i]; ++i) {
        size_t pl = strlen(PREFIXES[i]);
        if (strncmp(p, PREFIXES[i], pl) == 0) {
            size_t j = pl;
            while (is_token_char((unsigned char)p[j])) ++j;
            if (j - pl >= 16u) return j;
        }
    }
    return 0;
}

static size_t match_auth_header(const char *p) {
    static const char *const AUTH[] = {
        "Authorization: Bearer ",
        "Authorization: Basic ",
        "Authorization:Bearer ",
        "Authorization:Basic ",
        NULL
    };
    for (int i = 0; AUTH[i]; ++i) {
        size_t pl = strlen(AUTH[i]);
        if (nt_strnicmp(p, AUTH[i], pl) == 0) {
            size_t j = pl;
            while (p[j] && p[j] != ' ' && p[j] != '\t' && p[j] != '\r' &&
                   p[j] != '\n' && p[j] != '"' && p[j] != '\'' && p[j] != ',') {
                ++j;
            }
            if (j > pl && strncmp(p + pl, "[REDACTED]", 10) != 0) {
                return pl; /* Keep prefix, redact token */
            }
        }
    }
    return 0;
}

void nt_sec_redact_text(const char *const *secrets, size_t secret_count,
                        const char *input, NtStrBuf *out) {
    if (!out) return;
    nt_sb_clear(out);
    if (!input || !input[0]) return;

    size_t i = 0;
    size_t in_len = strlen(input);
    while (i < in_len) {
        const char *p = input + i;
        size_t best_secret = 0;
        for (size_t s = 0; s < secret_count; ++s) {
            if (!secrets[s]) continue;
            size_t sl = strlen(secrets[s]);
            if (sl < 8u || sl <= best_secret) continue;
            if (i + sl <= in_len && memcmp(p, secrets[s], sl) == 0) {
                best_secret = sl;
            }
        }
        if (best_secret > 0) {
            nt_sb_append_str(out, "[REDACTED]");
            i += best_secret;
            continue;
        }

        size_t auth_pl = match_auth_header(p);
        if (auth_pl > 0) {
            nt_sb_append(out, p, auth_pl);
            nt_sb_append_str(out, "[REDACTED]");
            i += auth_pl;
            while (i < in_len && input[i] != ' ' && input[i] != '\t' &&
                   input[i] != '\r' && input[i] != '\n' &&
                   input[i] != '"' && input[i] != '\'' && input[i] != ',') {
                ++i;
            }
            continue;
        }

        size_t pfx_len = match_known_prefix(p);
        if (pfx_len > 0) {
            nt_sb_append_str(out, "[REDACTED]");
            i += pfx_len;
            continue;
        }

        nt_sb_append_char(out, input[i]);
        ++i;
    }
}

void nt_sec_redact_for_config(const struct NtConfig *cfg,
                              const char *input, NtStrBuf *out) {
    if (!out) return;
    if (!cfg) {
        nt_sec_redact_text(NULL, 0, input, out);
        return;
    }
    size_t cap = 1u + cfg->provider_count + cfg->mcp_server_count;
    const char **list = (const char **)calloc(cap, sizeof(const char *));
    size_t n = 0;
    if (list) {
        if (cfg->api_key[0] && strlen(cfg->api_key) >= 8u) list[n++] = cfg->api_key;
        for (size_t i = 0; i < cfg->provider_count; ++i) {
            if (cfg->providers[i].api_key[0] && strlen(cfg->providers[i].api_key) >= 8u) {
                list[n++] = cfg->providers[i].api_key;
            }
        }
        for (size_t i = 0; i < cfg->mcp_server_count; ++i) {
            if (cfg->mcp_servers[i].api_key[0] && strlen(cfg->mcp_servers[i].api_key) >= 8u) {
                list[n++] = cfg->mcp_servers[i].api_key;
            }
        }
    }
    nt_sec_redact_text(list, n, input, out);
    free(list);
}
