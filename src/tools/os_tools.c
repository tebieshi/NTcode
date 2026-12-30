#include "tools/os_tools.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winsock2.h>
#include <tlhelp32.h>
#include <iphlpapi.h>

#include "core/sec.h"
#include "core/strbuf.h"
#include "platform/utf.h"
#include "tools/wmi_query.h"
#include "yyjson.h"

/* Ensure WoW64 registry view flags exist under _WIN32_WINNT=0x0500 headers. */
#ifndef KEY_WOW64_64KEY
#define KEY_WOW64_64KEY 0x0100
#endif
#ifndef KEY_WOW64_32KEY
#define KEY_WOW64_32KEY 0x0200
#endif
#ifndef REG_QWORD
#define REG_QWORD 11
#endif

static char *make_os_error(const char *msg) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    yyjson_mut_obj_add_str(doc, root, "error", msg ? msg : "OS tool error");
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

/* --- Hex helpers for REG_BINARY & registry undo snapshots --- */

static void bytes_to_hex(const unsigned char *data, size_t len, NtStrBuf *out) {
    static const char hx[] = "0123456789abcdef";
    nt_sb_reserve(out, len * 2);
    for (size_t i = 0; i < len; ++i) {
        char pair[2] = { hx[(data[i] >> 4) & 0x0fu], hx[data[i] & 0x0fu] };
        nt_sb_append(out, pair, 2);
    }
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_to_bytes(const char *hex, unsigned char **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0;
    if (!hex) return 0;

    NtStrBuf clean;
    nt_sb_init(&clean);
    for (const char *p = hex; *p; ++p) {
        if (*p == ' ' || *p == '\t' || *p == ':' || *p == '-') continue;
        if (hex_nibble(*p) < 0) {
            nt_sb_free(&clean);
            return -1;
        }
        nt_sb_append_char(&clean, *p);
    }
    if (clean.len % 2 != 0) {
        nt_sb_free(&clean);
        return -1;
    }
    size_t blen = clean.len / 2;
    unsigned char *buf = (unsigned char *)malloc(blen ? blen : 1);
    if (!buf) {
        nt_sb_free(&clean);
        return -1;
    }
    for (size_t i = 0; i < blen; ++i) {
        int hi = hex_nibble(clean.data[i * 2]);
        int lo = hex_nibble(clean.data[i * 2 + 1]);
        buf[i] = (unsigned char)((hi << 4) | lo);
    }
    nt_sb_free(&clean);
    *out_buf = buf;
    *out_len = blen;
    return 0;
}

/* --- Registry helpers (WoW64-safe on Win7 x64, flag-clean on 32-bit Win2K) --- */

static int parse_reg_key(const char *full_key, HKEY *root_out,
                         char *root_name_out, size_t root_name_sz,
                         const char **subkey_out) {
    if (!full_key || !*full_key) return -1;
    const char *sep = strchr(full_key, '\\');
    size_t hlen = sep ? (size_t)(sep - full_key) : strlen(full_key);

    HKEY hroot = NULL;
    const char *norm = NULL;
    if (hlen == 4 && nt_strnicmp(full_key, "HKLM", 4) == 0) { hroot = HKEY_LOCAL_MACHINE; norm = "HKLM"; }
    else if (hlen == 18 && nt_strnicmp(full_key, "HKEY_LOCAL_MACHINE", 18) == 0) { hroot = HKEY_LOCAL_MACHINE; norm = "HKLM"; }
    else if (hlen == 4 && nt_strnicmp(full_key, "HKCU", 4) == 0) { hroot = HKEY_CURRENT_USER; norm = "HKCU"; }
    else if (hlen == 17 && nt_strnicmp(full_key, "HKEY_CURRENT_USER", 17) == 0) { hroot = HKEY_CURRENT_USER; norm = "HKCU"; }
    else if (hlen == 4 && nt_strnicmp(full_key, "HKCR", 4) == 0) { hroot = HKEY_CLASSES_ROOT; norm = "HKCR"; }
    else if (hlen == 17 && nt_strnicmp(full_key, "HKEY_CLASSES_ROOT", 17) == 0) { hroot = HKEY_CLASSES_ROOT; norm = "HKCR"; }
    else if (hlen == 3 && nt_strnicmp(full_key, "HKU", 3) == 0) { hroot = HKEY_USERS; norm = "HKU"; }
    else if (hlen == 10 && nt_strnicmp(full_key, "HKEY_USERS", 10) == 0) { hroot = HKEY_USERS; norm = "HKU"; }
    else if (hlen == 4 && nt_strnicmp(full_key, "HKCC", 4) == 0) { hroot = HKEY_CURRENT_CONFIG; norm = "HKCC"; }
    else if (hlen == 19 && nt_strnicmp(full_key, "HKEY_CURRENT_CONFIG", 19) == 0) { hroot = HKEY_CURRENT_CONFIG; norm = "HKCC"; }
    else return -1;

    *root_out = hroot;
    if (root_name_out && root_name_sz) snprintf(root_name_out, root_name_sz, "%s", norm);
    *subkey_out = (sep && sep[1]) ? (sep + 1) : "";
    return 0;
}

static REGSAM reg_view_flags(const char *view, const NtOsCaps *caps) {
    /* CRITICAL: never pass KEY_WOW64_* flags on 32-bit Windows 2000. */
    if (!caps || !caps->is_64bit_os || !view) return 0;
    if (strcmp(view, "64") == 0) return KEY_WOW64_64KEY;
    if (strcmp(view, "32") == 0) return KEY_WOW64_32KEY;
    return 0;
}

static const char *reg_type_name(DWORD type) {
    switch (type) {
        case REG_SZ:        return "REG_SZ";
        case REG_EXPAND_SZ: return "REG_EXPAND_SZ";
        case REG_BINARY:    return "REG_BINARY";
        case REG_DWORD:     return "REG_DWORD";
        case REG_QWORD:     return "REG_QWORD";
        case REG_MULTI_SZ:  return "REG_MULTI_SZ";
        case REG_NONE:      return "REG_NONE";
        default:            return "REG_OTHER";
    }
}

static int parse_reg_type(const char *s, DWORD *out) {
    if (!s || !out) return -1;
    if (nt_stricmp(s, "REG_SZ") == 0 || nt_stricmp(s, "sz") == 0) { *out = REG_SZ; return 0; }
    if (nt_stricmp(s, "REG_EXPAND_SZ") == 0 || nt_stricmp(s, "expand_sz") == 0) { *out = REG_EXPAND_SZ; return 0; }
    if (nt_stricmp(s, "REG_DWORD") == 0 || nt_stricmp(s, "dword") == 0) { *out = REG_DWORD; return 0; }
    if (nt_stricmp(s, "REG_QWORD") == 0 || nt_stricmp(s, "qword") == 0) { *out = REG_QWORD; return 0; }
    if (nt_stricmp(s, "REG_MULTI_SZ") == 0 || nt_stricmp(s, "multi_sz") == 0) { *out = REG_MULTI_SZ; return 0; }
    if (nt_stricmp(s, "REG_BINARY") == 0 || nt_stricmp(s, "binary") == 0) { *out = REG_BINARY; return 0; }
    return -1;
}

static yyjson_mut_val *reg_data_to_json(yyjson_mut_doc *doc, DWORD type,
                                        const unsigned char *data, DWORD len) {
    if (type == REG_SZ || type == REG_EXPAND_SZ) {
        if (!data || len < sizeof(wchar_t)) return yyjson_mut_str(doc, "");
        size_t wlen = (size_t)len / sizeof(wchar_t);
        const wchar_t *wp = (const wchar_t *)data;
        while (wlen > 0 && wp[wlen - 1] == L'\0') --wlen;
        char *u = nt_utf16_to_utf8_n(wp, wlen);
        yyjson_mut_val *v = yyjson_mut_strcpy(doc, u ? u : "");
        free(u);
        return v;
    }
    if (type == REG_DWORD && len >= 4) {
        DWORD d = 0;
        memcpy(&d, data, 4);
        return yyjson_mut_uint(doc, (uint64_t)d);
    }
    if (type == REG_QWORD && len >= 8) {
        uint64_t q = 0;
        memcpy(&q, data, 8);
        return yyjson_mut_uint(doc, q);
    }
    if (type == REG_MULTI_SZ) {
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        if (data && len >= sizeof(wchar_t)) {
            const wchar_t *wp = (const wchar_t *)data;
            size_t total = (size_t)len / sizeof(wchar_t);
            size_t i = 0;
            while (i < total && wp[i] != L'\0') {
                size_t start = i;
                while (i < total && wp[i] != L'\0') ++i;
                char *u = nt_utf16_to_utf8_n(wp + start, i - start);
                yyjson_mut_arr_append(arr, yyjson_mut_strcpy(doc, u ? u : ""));
                free(u);
                if (i < total) ++i;
            }
        }
        return arr;
    }
    NtStrBuf hx;
    nt_sb_init(&hx);
    if (data && len > 0) bytes_to_hex(data, (size_t)(len > 512 ? 512 : len), &hx);
    yyjson_mut_val *v = yyjson_mut_strcpy(doc, hx.data ? hx.data : "");
    nt_sb_free(&hx);
    return v;
}

static char *build_reg_snapshot_json(const char *root_name, const char *subkey,
                                     const char *value_name, const char *view,
                                     int existed, DWORD type,
                                     const unsigned char *data, DWORD data_len) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "root", root_name);
    yyjson_mut_obj_add_str(doc, root, "subkey", subkey);
    yyjson_mut_obj_add_str(doc, root, "value", value_name);
    yyjson_mut_obj_add_str(doc, root, "view", view ? view : "default");
    if (existed) {
        yyjson_mut_obj_add_uint(doc, root, "type", type);
        NtStrBuf hx;
        nt_sb_init(&hx);
        if (data && data_len > 0) bytes_to_hex(data, (size_t)data_len, &hx);
        yyjson_mut_obj_add_strcpy(doc, root, "data_hex", hx.data ? hx.data : "");
        nt_sb_free(&hx);
    }
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

int nt_reg_restore_cb(const char *target_key,
                      int before_existed,
                      const void *blob_data,
                      size_t blob_len,
                      void *ctx) {
    (void)target_key;
    const NtOsCaps *caps = (const NtOsCaps *)ctx;
    if (!blob_data || blob_len == 0) return -1;

    yyjson_doc *doc = yyjson_read((const char *)blob_data, blob_len, 0);
    if (!doc) return -1;
    yyjson_val *root = yyjson_doc_get_root(doc);
    const char *rname = yyjson_get_str(yyjson_obj_get(root, "root"));
    const char *subkey = yyjson_get_str(yyjson_obj_get(root, "subkey"));
    const char *vname = yyjson_get_str(yyjson_obj_get(root, "value"));
    const char *view = yyjson_get_str(yyjson_obj_get(root, "view"));
    if (!rname || !subkey || !vname) {
        yyjson_doc_free(doc);
        return -1;
    }

    HKEY hroot = NULL;
    const char *dummy = NULL;
    if (parse_reg_key(rname, &hroot, NULL, 0, &dummy) != 0) {
        yyjson_doc_free(doc);
        return -1;
    }

    wchar_t *wsub = nt_utf8_to_utf16(subkey);
    wchar_t *wval = nt_utf8_to_utf16(vname);
    HKEY hkey = NULL;
    REGSAM sam = KEY_SET_VALUE | reg_view_flags(view, caps);
    LONG rc = RegOpenKeyExW(hroot, wsub ? wsub : L"", 0, sam, &hkey);
    if (rc != ERROR_SUCCESS) {
        free(wsub); free(wval); yyjson_doc_free(doc);
        return -1;
    }

    int ok = 0;
    if (before_existed) {
        DWORD type = (DWORD)yyjson_get_uint(yyjson_obj_get(root, "type"));
        const char *hex = yyjson_get_str(yyjson_obj_get(root, "data_hex"));
        unsigned char *raw = NULL;
        size_t raw_len = 0;
        if (hex_to_bytes(hex ? hex : "", &raw, &raw_len) == 0) {
            rc = RegSetValueExW(hkey, (wval && wval[0]) ? wval : NULL, 0, type,
                                raw ? raw : (const BYTE *)"", (DWORD)raw_len);
            ok = (rc == ERROR_SUCCESS);
            free(raw);
        }
    } else {
        rc = RegDeleteValueW(hkey, (wval && wval[0]) ? wval : NULL);
        ok = (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
    }

    RegCloseKey(hkey);
    free(wsub);
    free(wval);
    yyjson_doc_free(doc);
    return ok ? 0 : -1;
}

char *nt_tool_reg_query(const char *args_json, const NtOsCaps *caps) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_os_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *kv = yyjson_obj_get(root, "key");
    if (!yyjson_is_str(kv)) {
        yyjson_doc_free(doc);
        return make_os_error("missing required string parameter: key");
    }
    yyjson_val *vv = yyjson_obj_get(root, "value");
    yyjson_val *viewv = yyjson_obj_get(root, "view");
    const char *full_key = yyjson_get_str(kv);
    const char *view = yyjson_is_str(viewv) ? yyjson_get_str(viewv) : "default";

    HKEY hroot = NULL;
    char rname[16];
    const char *subkey = NULL;
    if (parse_reg_key(full_key, &hroot, rname, sizeof(rname), &subkey) != 0) {
        yyjson_doc_free(doc);
        return make_os_error("invalid registry root hive (use HKLM, HKCU, HKCR, HKU, HKCC)");
    }

    wchar_t *wsub = nt_utf8_to_utf16(subkey);
    HKEY hkey = NULL;
    REGSAM sam = KEY_READ | reg_view_flags(view, caps);
    LONG rc = RegOpenKeyExW(hroot, wsub ? wsub : L"", 0, sam, &hkey);
    free(wsub);
    if (rc != ERROR_SUCCESS) {
        char ebuf[160];
        snprintf(ebuf, sizeof(ebuf), "RegOpenKeyExW failed (err %ld)", rc);
        yyjson_doc_free(doc);
        return make_os_error(ebuf);
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);

    if (vv && yyjson_is_str(vv)) {
        const char *vname = yyjson_get_str(vv);
        wchar_t *wval = nt_utf8_to_utf16(vname);
        DWORD type = 0, sz = 0;
        rc = RegQueryValueExW(hkey, (wval && wval[0]) ? wval : NULL, NULL, &type, NULL, &sz);
        if (rc != ERROR_SUCCESS) {
            char ebuf[160];
            snprintf(ebuf, sizeof(ebuf), "value not found or unreadable (err %ld)", rc);
            RegCloseKey(hkey);
            free(wval);
            yyjson_mut_doc_free(mdoc);
            yyjson_doc_free(doc);
            return make_os_error(ebuf);
        }
        unsigned char *buf = (unsigned char *)calloc(1, sz ? sz + 4 : 4);
        rc = RegQueryValueExW(hkey, (wval && wval[0]) ? wval : NULL, NULL, &type, buf, &sz);
        free(wval);
        RegCloseKey(hkey);
        if (rc != ERROR_SUCCESS) {
            free(buf);
            yyjson_mut_doc_free(mdoc);
            yyjson_doc_free(doc);
            return make_os_error("RegQueryValueExW failed");
        }

        yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
        yyjson_mut_obj_add_str(mdoc, mroot, "key", full_key);
        yyjson_mut_obj_add_str(mdoc, mroot, "value", vname);
        yyjson_mut_obj_add_str(mdoc, mroot, "type", reg_type_name(type));
        yyjson_mut_obj_add_val(mdoc, mroot, "data", reg_data_to_json(mdoc, type, buf, sz));
        free(buf);
    } else {
        yyjson_mut_val *subkeys = yyjson_mut_arr(mdoc);
        yyjson_mut_val *values = yyjson_mut_arr(mdoc);
        wchar_t name_buf[512];

        for (DWORD i = 0; i < 200; ++i) {
            DWORD nlen = 512;
            rc = RegEnumKeyExW(hkey, i, name_buf, &nlen, NULL, NULL, NULL, NULL);
            if (rc != ERROR_SUCCESS) break;
            char *u = nt_utf16_to_utf8(name_buf);
            if (u) {
                yyjson_mut_arr_append(subkeys, yyjson_mut_strcpy(mdoc, u));
                free(u);
            }
        }

        DWORD max_val_len = 0;
        RegQueryInfoKeyW(hkey, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &max_val_len, NULL, NULL);
        if (max_val_len > 65536u) max_val_len = 65536u;
        unsigned char *vbuf = (unsigned char *)calloc(1, max_val_len + 4);

        for (DWORD i = 0; i < 200; ++i) {
            DWORD nlen = 512;
            DWORD type = 0;
            DWORD dlen = max_val_len;
            rc = RegEnumValueW(hkey, i, name_buf, &nlen, NULL, &type, vbuf, &dlen);
            if (rc == ERROR_MORE_DATA) {
                nlen = 512;
                dlen = 0;
                rc = RegEnumValueW(hkey, i, name_buf, &nlen, NULL, &type, NULL, &dlen);
                if (rc != ERROR_SUCCESS) break;
                dlen = 0;
            } else if (rc != ERROR_SUCCESS) {
                break;
            }
            char *uname = nt_utf16_to_utf8(name_buf);
            yyjson_mut_val *entry = yyjson_mut_obj(mdoc);
            yyjson_mut_obj_add_strcpy(mdoc, entry, "name", uname ? uname : "");
            yyjson_mut_obj_add_str(mdoc, entry, "type", reg_type_name(type));
            yyjson_mut_obj_add_val(mdoc, entry, "data", reg_data_to_json(mdoc, type, vbuf, dlen));
            yyjson_mut_arr_append(values, entry);
            free(uname);
        }

        free(vbuf);
        RegCloseKey(hkey);

        yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
        yyjson_mut_obj_add_str(mdoc, mroot, "key", full_key);
        yyjson_mut_obj_add_val(mdoc, mroot, "subkeys", subkeys);
        yyjson_mut_obj_add_val(mdoc, mroot, "values", values);
    }

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    yyjson_doc_free(doc);
    return res;
}

static int build_reg_payload(DWORD type, yyjson_val *dv, unsigned char **out_buf, DWORD *out_len) {
    *out_buf = NULL;
    *out_len = 0;

    if (type == REG_SZ || type == REG_EXPAND_SZ) {
        const char *s = yyjson_is_str(dv) ? yyjson_get_str(dv) : "";
        wchar_t *ws = nt_utf8_to_utf16(s);
        if (!ws) return -1;
        size_t bytes = (wcslen(ws) + 1) * sizeof(wchar_t);
        *out_buf = (unsigned char *)ws;
        *out_len = (DWORD)bytes;
        return 0;
    }
    if (type == REG_DWORD) {
        uint32_t v = 0;
        if (yyjson_is_uint(dv)) v = (uint32_t)yyjson_get_uint(dv);
        else if (yyjson_is_int(dv)) v = (uint32_t)yyjson_get_int(dv);
        else if (yyjson_is_str(dv)) v = (uint32_t)strtoul(yyjson_get_str(dv), NULL, 0);
        else return -1;
        unsigned char *buf = (unsigned char *)malloc(4);
        if (!buf) return -1;
        memcpy(buf, &v, 4);
        *out_buf = buf;
        *out_len = 4;
        return 0;
    }
    if (type == REG_QWORD) {
        uint64_t v = 0;
        if (yyjson_is_uint(dv)) v = yyjson_get_uint(dv);
        else if (yyjson_is_int(dv)) v = (uint64_t)yyjson_get_int(dv);
        else if (yyjson_is_str(dv)) v = (uint64_t)strtoull(yyjson_get_str(dv), NULL, 0);
        else return -1;
        unsigned char *buf = (unsigned char *)malloc(8);
        if (!buf) return -1;
        memcpy(buf, &v, 8);
        *out_buf = buf;
        *out_len = 8;
        return 0;
    }
    if (type == REG_MULTI_SZ) {
        NtStrBuf wide;
        nt_sb_init(&wide);
        if (yyjson_is_arr(dv)) {
            size_t idx, max;
            yyjson_val *item;
            yyjson_arr_foreach(dv, idx, max, item) {
                if (!yyjson_is_str(item)) continue;
                wchar_t *ws = nt_utf8_to_utf16(yyjson_get_str(item));
                if (ws) {
                    nt_sb_append(&wide, (const char *)ws, (wcslen(ws) + 1) * sizeof(wchar_t));
                    free(ws);
                }
            }
        } else if (yyjson_is_str(dv)) {
            const char *s = yyjson_get_str(dv);
            const char *p = s;
            while (*p) {
                const char *nl = strchr(p, '\n');
                size_t len = nl ? (size_t)(nl - p) : strlen(p);
                if (len > 0 && p[len - 1] == '\r') --len;
                wchar_t *ws = nt_utf8_to_utf16_n(p, len);
                if (ws) {
                    nt_sb_append(&wide, (const char *)ws, (wcslen(ws) + 1) * sizeof(wchar_t));
                    free(ws);
                }
                if (!nl) break;
                p = nl + 1;
            }
        }
        wchar_t nul = L'\0';
        nt_sb_append(&wide, (const char *)&nul, sizeof(wchar_t));
        *out_buf = (unsigned char *)wide.data;
        *out_len = (DWORD)wide.len;
        return 0;
    }
    if (type == REG_BINARY) {
        if (!yyjson_is_str(dv)) return -1;
        size_t blen = 0;
        if (hex_to_bytes(yyjson_get_str(dv), out_buf, &blen) != 0) return -1;
        *out_len = (DWORD)blen;
        return 0;
    }
    return -1;
}

char *nt_tool_reg_write(const char *args_json, const NtOsCaps *caps,
                        NtStore *store, const char *session_id,
                        int turn_id, int *seq_io) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_os_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *kv = yyjson_obj_get(root, "key");
    yyjson_val *vv = yyjson_obj_get(root, "value");
    if (!yyjson_is_str(kv) || !yyjson_is_str(vv)) {
        yyjson_doc_free(doc);
        return make_os_error("reg_write requires string parameters: key, value");
    }

    const char *full_key = yyjson_get_str(kv);
    const char *vname = yyjson_get_str(vv);
    yyjson_val *delv = yyjson_obj_get(root, "delete_value");
    int do_delete = yyjson_is_bool(delv) ? (yyjson_get_bool(delv) ? 1 : 0) : 0;
    yyjson_val *viewv = yyjson_obj_get(root, "view");
    const char *view = yyjson_is_str(viewv) ? yyjson_get_str(viewv) : "default";

    HKEY hroot = NULL;
    char rname[16];
    const char *subkey = NULL;
    if (parse_reg_key(full_key, &hroot, rname, sizeof(rname), &subkey) != 0) {
        yyjson_doc_free(doc);
        return make_os_error("invalid registry root hive");
    }

    unsigned char *new_buf = NULL;
    DWORD new_len = 0;
    DWORD new_type = REG_SZ;
    if (!do_delete) {
        yyjson_val *tv = yyjson_obj_get(root, "type");
        yyjson_val *dv = yyjson_obj_get(root, "data");
        if (!yyjson_is_str(tv) || parse_reg_type(yyjson_get_str(tv), &new_type) != 0) {
            yyjson_doc_free(doc);
            return make_os_error("reg_write requires valid type (REG_SZ, REG_EXPAND_SZ, REG_DWORD, REG_QWORD, REG_MULTI_SZ, REG_BINARY)");
        }
        if (!dv) {
            yyjson_doc_free(doc);
            return make_os_error("reg_write requires data parameter");
        }
        if (build_reg_payload(new_type, dv, &new_buf, &new_len) != 0) {
            yyjson_doc_free(doc);
            return make_os_error("invalid registry data for specified type");
        }
    }

    wchar_t *wsub = nt_utf8_to_utf16(subkey);
    wchar_t *wval = nt_utf8_to_utf16(vname);
    HKEY hkey = NULL;
    REGSAM sam = KEY_READ | KEY_SET_VALUE | reg_view_flags(view, caps);
    LONG rc = do_delete
        ? RegOpenKeyExW(hroot, wsub ? wsub : L"", 0, sam, &hkey)
        : RegCreateKeyExW(hroot, wsub ? wsub : L"", 0, NULL, 0, sam, NULL, &hkey, NULL);
    if (rc != ERROR_SUCCESS) {
        char ebuf[160];
        snprintf(ebuf, sizeof(ebuf), "failed to open/create registry key (err %ld)", rc);
        free(new_buf); free(wsub); free(wval); yyjson_doc_free(doc);
        return make_os_error(ebuf);
    }

    /* Snapshot existing value before mutating for transactional /undo. */
    DWORD old_type = 0, old_len = 0;
    unsigned char *old_buf = NULL;
    int existed = 0;
    rc = RegQueryValueExW(hkey, (wval && wval[0]) ? wval : NULL, NULL, &old_type, NULL, &old_len);
    if (rc == ERROR_SUCCESS) {
        old_buf = (unsigned char *)calloc(1, old_len ? old_len + 4 : 4);
        if (old_buf && RegQueryValueExW(hkey, (wval && wval[0]) ? wval : NULL, NULL,
                                        &old_type, old_buf, &old_len) == ERROR_SUCCESS) {
            existed = 1;
        }
    }

    if (do_delete) {
        rc = RegDeleteValueW(hkey, (wval && wval[0]) ? wval : NULL);
    } else {
        rc = RegSetValueExW(hkey, (wval && wval[0]) ? wval : NULL, 0, new_type,
                            new_buf ? new_buf : (const BYTE *)"", new_len);
    }

    int backed_up = 0;
    if (rc == ERROR_SUCCESS && store && session_id) {
        char target_label[512];
        snprintf(target_label, sizeof(target_label), "%s\\%s [%s]",
                 rname, subkey, vname[0] ? vname : "(Default)");
        char *snap = build_reg_snapshot_json(rname, subkey, vname, view,
                                             existed, old_type, old_buf, old_len);
        if (snap) {
            int seq = seq_io ? (*seq_io)++ : 0;
            if (nt_store_record_reg_mutation(store, session_id, turn_id, seq,
                                             do_delete ? "reg_delete" : "reg_write",
                                             target_label, existed, snap,
                                             do_delete ? "deleted" : "updated") == 0) {
                backed_up = 1;
            }
            free(snap);
        }
    }
    free(old_buf);

    RegCloseKey(hkey);
    free(new_buf);
    free(wsub);
    free(wval);
    yyjson_doc_free(doc);

    if (rc != ERROR_SUCCESS) {
        char ebuf[160];
        snprintf(ebuf, sizeof(ebuf), "registry %s failed (err %ld)",
                 do_delete ? "delete" : "write", rc);
        return make_os_error(ebuf);
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "action", do_delete ? "delete" : "write");
    yyjson_mut_obj_add_bool(mdoc, mroot, "existed", existed != 0);
    yyjson_mut_obj_add_bool(mdoc, mroot, "backed_up", backed_up != 0);
    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

/* --- SCM Services (inspect + manage) --- */

static const char *svc_state_name(DWORD s) {
    switch (s) {
        case SERVICE_STOPPED:          return "stopped";
        case SERVICE_START_PENDING:    return "start_pending";
        case SERVICE_STOP_PENDING:     return "stop_pending";
        case SERVICE_RUNNING:          return "running";
        case SERVICE_CONTINUE_PENDING: return "continue_pending";
        case SERVICE_PAUSE_PENDING:    return "pause_pending";
        case SERVICE_PAUSED:           return "paused";
        default:                       return "unknown";
    }
}

static const char *svc_start_type_name(DWORD st) {
    switch (st) {
        case SERVICE_BOOT_START:   return "boot";
        case SERVICE_SYSTEM_START: return "system";
        case SERVICE_AUTO_START:   return "auto";
        case SERVICE_DEMAND_START: return "demand";
        case SERVICE_DISABLED:     return "disabled";
        default:                   return "unknown";
    }
}

static int parse_start_type(const char *s, DWORD *out) {
    if (!s || !out) return -1;
    if (nt_stricmp(s, "auto") == 0)     { *out = SERVICE_AUTO_START;   return 0; }
    if (nt_stricmp(s, "demand") == 0 || nt_stricmp(s, "manual") == 0) {
        *out = SERVICE_DEMAND_START;
        return 0;
    }
    if (nt_stricmp(s, "disabled") == 0) { *out = SERVICE_DISABLED;     return 0; }
    return -1;
}

static char *inspect_services(const char *filter, int max_results) {
    if (max_results <= 0) max_results = 150;
    if (max_results > 500) max_results = 500;

    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm) return make_os_error("OpenSCManagerW failed");

    DWORD needed = 0, svc_count = 0, resume = 0;
    EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                          NULL, 0, &needed, &svc_count, &resume, NULL);
    if (needed == 0) {
        CloseServiceHandle(scm);
        return make_os_error("EnumServicesStatusExW returned 0 bytes");
    }

    unsigned char *buf = (unsigned char *)malloc(needed + 64);
    if (!buf) {
        CloseServiceHandle(scm);
        return make_os_error("out of memory enumerating services");
    }
    resume = 0;
    if (!EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                               buf, needed + 64, &needed, &svc_count, &resume, NULL)) {
        free(buf);
        CloseServiceHandle(scm);
        return make_os_error("EnumServicesStatusExW failed");
    }

    ENUM_SERVICE_STATUS_PROCESSW *svcs = (ENUM_SERVICE_STATUS_PROCESSW *)buf;
    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    int emitted = 0;
    int truncated = 0;
    char filter_low[128] = {0};
    if (filter && *filter) {
        size_t i = 0;
        for (; filter[i] && i + 1 < sizeof(filter_low); ++i) {
            filter_low[i] = (char)tolower((unsigned char)filter[i]);
        }
    }

    for (DWORD i = 0; i < svc_count; ++i) {
        char *name = nt_utf16_to_utf8(svcs[i].lpServiceName);
        char *disp = nt_utf16_to_utf8(svcs[i].lpDisplayName);
        if (filter_low[0]) {
            char nl[256] = {0}, dl[256] = {0};
            for (size_t k = 0; name && name[k] && k + 1 < sizeof(nl); ++k) nl[k] = (char)tolower((unsigned char)name[k]);
            for (size_t k = 0; disp && disp[k] && k + 1 < sizeof(dl); ++k) dl[k] = (char)tolower((unsigned char)disp[k]);
            if (!strstr(nl, filter_low) && !strstr(dl, filter_low)) {
                free(name); free(disp);
                continue;
            }
        }
        if (emitted >= max_results) {
            truncated = 1;
            free(name); free(disp);
            break;
        }

        const char *start_type = "unknown";
        char *bin_path = NULL;
        SC_HANDLE hs = OpenServiceW(scm, svcs[i].lpServiceName, SERVICE_QUERY_CONFIG);
        if (hs) {
            DWORD cneed = 0;
            QueryServiceConfigW(hs, NULL, 0, &cneed);
            if (cneed > 0 && cneed <= 8192) {
                unsigned char *cbuf = (unsigned char *)malloc(cneed);
                if (cbuf && QueryServiceConfigW(hs, (LPQUERY_SERVICE_CONFIGW)cbuf, cneed, &cneed)) {
                    LPQUERY_SERVICE_CONFIGW cfg = (LPQUERY_SERVICE_CONFIGW)cbuf;
                    start_type = svc_start_type_name(cfg->dwStartType);
                    if (cfg->lpBinaryPathName) bin_path = nt_utf16_to_utf8(cfg->lpBinaryPathName);
                }
                free(cbuf);
            }
            CloseServiceHandle(hs);
        }

        yyjson_mut_val *obj = yyjson_mut_obj(mdoc);
        yyjson_mut_obj_add_strcpy(mdoc, obj, "name", name ? name : "");
        yyjson_mut_obj_add_strcpy(mdoc, obj, "display_name", disp ? disp : "");
        yyjson_mut_obj_add_str(mdoc, obj, "state", svc_state_name(svcs[i].ServiceStatusProcess.dwCurrentState));
        yyjson_mut_obj_add_uint(mdoc, obj, "pid", svcs[i].ServiceStatusProcess.dwProcessId);
        yyjson_mut_obj_add_str(mdoc, obj, "start_type", start_type);
        yyjson_mut_obj_add_strcpy(mdoc, obj, "binary_path", bin_path ? bin_path : "");
        yyjson_mut_arr_append(arr, obj);
        ++emitted;

        free(name);
        free(disp);
        free(bin_path);
    }

    free(buf);
    CloseServiceHandle(scm);

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "kind", "services");
    yyjson_mut_obj_add_int(mdoc, mroot, "count", emitted);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "items", arr);

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

char *nt_tool_svc_manage(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_os_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *nv = yyjson_obj_get(root, "name");
    yyjson_val *av = yyjson_obj_get(root, "action");
    if (!yyjson_is_str(nv) || !yyjson_is_str(av)) {
        yyjson_doc_free(doc);
        return make_os_error("svc_manage requires string parameters: name, action");
    }

    const char *name = yyjson_get_str(nv);
    const char *action = yyjson_get_str(av);
    yyjson_val *stv = yyjson_obj_get(root, "start_type");

    DWORD access = SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG;
    DWORD new_st = 0;
    if (strcmp(action, "start") == 0) access |= SERVICE_START;
    else if (strcmp(action, "stop") == 0) access |= SERVICE_STOP;
    else if (strcmp(action, "set_start_type") == 0) {
        if (!yyjson_is_str(stv) || parse_start_type(yyjson_get_str(stv), &new_st) != 0) {
            yyjson_doc_free(doc);
            return make_os_error("set_start_type requires start_type: auto, demand, or disabled");
        }
        access |= SERVICE_CHANGE_CONFIG;
    } else {
        yyjson_doc_free(doc);
        return make_os_error("action must be start, stop, or set_start_type");
    }

    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) {
        yyjson_doc_free(doc);
        return make_os_error("OpenSCManagerW failed (need admin?)");
    }

    wchar_t *wname = nt_utf8_to_utf16(name);
    SC_HANDLE hs = OpenServiceW(scm, wname ? wname : L"", access);
    free(wname);
    if (!hs) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        yyjson_doc_free(doc);
        char ebuf[160];
        snprintf(ebuf, sizeof(ebuf), "OpenServiceW(%s) failed (err %lu)", name, (unsigned long)err);
        return make_os_error(ebuf);
    }

    SERVICE_STATUS st;
    memset(&st, 0, sizeof(st));
    const char *prev_state = QueryServiceStatus(hs, &st) ? svc_state_name(st.dwCurrentState) : "unknown";

    const char *prev_start = "unknown";
    DWORD cneed = 0;
    QueryServiceConfigW(hs, NULL, 0, &cneed);
    if (cneed > 0 && cneed <= 8192) {
        unsigned char *cbuf = (unsigned char *)malloc(cneed);
        if (cbuf && QueryServiceConfigW(hs, (LPQUERY_SERVICE_CONFIGW)cbuf, cneed, &cneed)) {
            prev_start = svc_start_type_name(((LPQUERY_SERVICE_CONFIGW)cbuf)->dwStartType);
        }
        free(cbuf);
    }

    BOOL ok = FALSE;
    DWORD err = 0;
    if (strcmp(action, "start") == 0) {
        ok = StartServiceW(hs, 0, NULL);
        if (!ok && GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) ok = TRUE;
    } else if (strcmp(action, "stop") == 0) {
        ok = ControlService(hs, SERVICE_CONTROL_STOP, &st);
        if (!ok && GetLastError() == ERROR_SERVICE_NOT_ACTIVE) ok = TRUE;
    } else {
        ok = ChangeServiceConfigW(hs, SERVICE_NO_CHANGE, new_st, SERVICE_NO_CHANGE,
                                  NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    }
    if (!ok) err = GetLastError();

    const char *new_state = QueryServiceStatus(hs, &st) ? svc_state_name(st.dwCurrentState) : "unknown";
    CloseServiceHandle(hs);
    CloseServiceHandle(scm);

    if (!ok) {
        char ebuf[160];
        snprintf(ebuf, sizeof(ebuf), "svc_manage %s(%s) failed (err %lu)",
                 action, name, (unsigned long)err);
        yyjson_doc_free(doc);
        return make_os_error(ebuf);
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "name", name);
    yyjson_mut_obj_add_str(mdoc, mroot, "action", action);
    yyjson_mut_obj_add_str(mdoc, mroot, "prev_state", prev_state);
    yyjson_mut_obj_add_str(mdoc, mroot, "new_state", new_state);
    yyjson_mut_obj_add_str(mdoc, mroot, "prev_start_type", prev_start);
    if (strcmp(action, "set_start_type") == 0) {
        yyjson_mut_obj_add_str(mdoc, mroot, "new_start_type", svc_start_type_name(new_st));
    }
    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    yyjson_doc_free(doc);
    return res;
}

/* --- Network Ports (dynamic iphlpapi.dll: Extended on XP SP2+, classic on Win2K) --- */

typedef struct NtMibTcpRowOwnerPid {
    DWORD dwState;
    DWORD dwLocalAddr;
    DWORD dwLocalPort;
    DWORD dwRemoteAddr;
    DWORD dwRemotePort;
    DWORD dwOwningPid;
} NtMibTcpRowOwnerPid;

typedef struct NtMibTcpTableOwnerPid {
    DWORD dwNumEntries;
    NtMibTcpRowOwnerPid table[1];
} NtMibTcpTableOwnerPid;

typedef struct NtMibUdpRowOwnerPid {
    DWORD dwLocalAddr;
    DWORD dwLocalPort;
    DWORD dwOwningPid;
} NtMibUdpRowOwnerPid;

typedef struct NtMibUdpTableOwnerPid {
    DWORD dwNumEntries;
    NtMibUdpRowOwnerPid table[1];
} NtMibUdpTableOwnerPid;

typedef DWORD (WINAPI *PFN_GetExtendedTcpTable)(PVOID, PDWORD, BOOL, ULONG, int, ULONG);
typedef DWORD (WINAPI *PFN_GetExtendedUdpTable)(PVOID, PDWORD, BOOL, ULONG, int, ULONG);
typedef DWORD (WINAPI *PFN_GetTcpTable)(PMIB_TCPTABLE, PDWORD, BOOL);
typedef DWORD (WINAPI *PFN_GetUdpTable)(PMIB_UDPTABLE, PDWORD, BOOL);

static void fmt_ipv4(DWORD net_addr, char out[32]) {
    unsigned char *b = (unsigned char *)&net_addr;
    snprintf(out, 32, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

static uint16_t net_port_to_host(DWORD raw) {
    return (uint16_t)(((raw & 0xFFu) << 8) | ((raw >> 8) & 0xFFu));
}

static const char *tcp_state_name(DWORD s) {
    switch (s) {
        case 1:  return "CLOSED";
        case 2:  return "LISTEN";
        case 3:  return "SYN_SENT";
        case 4:  return "SYN_RCVD";
        case 5:  return "ESTABLISHED";
        case 6:  return "FIN_WAIT1";
        case 7:  return "FIN_WAIT2";
        case 8:  return "CLOSE_WAIT";
        case 9:  return "CLOSING";
        case 10: return "LAST_ACK";
        case 11: return "TIME_WAIT";
        case 12: return "DELETE_TCB";
        default: return "UNKNOWN";
    }
}

static char *inspect_ports(int max_results) {
    if (max_results <= 0) max_results = 150;
    if (max_results > 500) max_results = 500;

    HMODULE iph = nt_sec_load_system_dll(L"iphlpapi.dll");
    if (!iph) return make_os_error("failed to load iphlpapi.dll");

    PFN_GetExtendedTcpTable pExtTcp = (PFN_GetExtendedTcpTable)(void *)GetProcAddress(iph, "GetExtendedTcpTable");
    PFN_GetExtendedUdpTable pExtUdp = (PFN_GetExtendedUdpTable)(void *)GetProcAddress(iph, "GetExtendedUdpTable");
    PFN_GetTcpTable pTcp = (PFN_GetTcpTable)(void *)GetProcAddress(iph, "GetTcpTable");
    PFN_GetUdpTable pUdp = (PFN_GetUdpTable)(void *)GetProcAddress(iph, "GetUdpTable");

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    int count = 0;
    int truncated = 0;
    char la[32], ra[32];

    /* TCP table */
    if (pExtTcp) {
        DWORD sz = 0;
        pExtTcp(NULL, &sz, TRUE, AF_INET, 5 /* TCP_TABLE_OWNER_PID_ALL */, 0);
        if (sz > 0) {
            sz += 64;
            NtMibTcpTableOwnerPid *tbl = (NtMibTcpTableOwnerPid *)malloc(sz);
            if (tbl && pExtTcp(tbl, &sz, TRUE, AF_INET, 5, 0) == NO_ERROR) {
                for (DWORD i = 0; i < tbl->dwNumEntries; ++i) {
                    if (count >= max_results) { truncated = 1; break; }
                    fmt_ipv4(tbl->table[i].dwLocalAddr, la);
                    fmt_ipv4(tbl->table[i].dwRemoteAddr, ra);
                    yyjson_mut_val *o = yyjson_mut_obj(mdoc);
                    yyjson_mut_obj_add_str(mdoc, o, "proto", "tcp");
                    yyjson_mut_obj_add_strcpy(mdoc, o, "local_addr", la);
                    yyjson_mut_obj_add_uint(mdoc, o, "local_port", net_port_to_host(tbl->table[i].dwLocalPort));
                    yyjson_mut_obj_add_strcpy(mdoc, o, "remote_addr", ra);
                    yyjson_mut_obj_add_uint(mdoc, o, "remote_port", net_port_to_host(tbl->table[i].dwRemotePort));
                    yyjson_mut_obj_add_str(mdoc, o, "state", tcp_state_name(tbl->table[i].dwState));
                    yyjson_mut_obj_add_uint(mdoc, o, "pid", tbl->table[i].dwOwningPid);
                    yyjson_mut_arr_append(arr, o);
                    ++count;
                }
            }
            free(tbl);
        }
    } else if (pTcp) {
        DWORD sz = 0;
        pTcp(NULL, &sz, TRUE);
        if (sz > 0) {
            sz += 64;
            PMIB_TCPTABLE tbl = (PMIB_TCPTABLE)malloc(sz);
            if (tbl && pTcp(tbl, &sz, TRUE) == NO_ERROR) {
                for (DWORD i = 0; i < tbl->dwNumEntries; ++i) {
                    if (count >= max_results) { truncated = 1; break; }
                    fmt_ipv4(tbl->table[i].dwLocalAddr, la);
                    fmt_ipv4(tbl->table[i].dwRemoteAddr, ra);
                    yyjson_mut_val *o = yyjson_mut_obj(mdoc);
                    yyjson_mut_obj_add_str(mdoc, o, "proto", "tcp");
                    yyjson_mut_obj_add_strcpy(mdoc, o, "local_addr", la);
                    yyjson_mut_obj_add_uint(mdoc, o, "local_port", net_port_to_host(tbl->table[i].dwLocalPort));
                    yyjson_mut_obj_add_strcpy(mdoc, o, "remote_addr", ra);
                    yyjson_mut_obj_add_uint(mdoc, o, "remote_port", net_port_to_host(tbl->table[i].dwRemotePort));
                    yyjson_mut_obj_add_str(mdoc, o, "state", tcp_state_name(tbl->table[i].dwState));
                    yyjson_mut_obj_add_null(mdoc, o, "pid");
                    yyjson_mut_arr_append(arr, o);
                    ++count;
                }
            }
            free(tbl);
        }
    }

    /* UDP table */
    if (!truncated && pExtUdp) {
        DWORD sz = 0;
        pExtUdp(NULL, &sz, TRUE, AF_INET, 1 /* UDP_TABLE_OWNER_PID */, 0);
        if (sz > 0) {
            sz += 64;
            NtMibUdpTableOwnerPid *tbl = (NtMibUdpTableOwnerPid *)malloc(sz);
            if (tbl && pExtUdp(tbl, &sz, TRUE, AF_INET, 1, 0) == NO_ERROR) {
                for (DWORD i = 0; i < tbl->dwNumEntries; ++i) {
                    if (count >= max_results) { truncated = 1; break; }
                    fmt_ipv4(tbl->table[i].dwLocalAddr, la);
                    yyjson_mut_val *o = yyjson_mut_obj(mdoc);
                    yyjson_mut_obj_add_str(mdoc, o, "proto", "udp");
                    yyjson_mut_obj_add_strcpy(mdoc, o, "local_addr", la);
                    yyjson_mut_obj_add_uint(mdoc, o, "local_port", net_port_to_host(tbl->table[i].dwLocalPort));
                    yyjson_mut_obj_add_str(mdoc, o, "remote_addr", "*");
                    yyjson_mut_obj_add_uint(mdoc, o, "remote_port", 0);
                    yyjson_mut_obj_add_str(mdoc, o, "state", "OPEN");
                    yyjson_mut_obj_add_uint(mdoc, o, "pid", tbl->table[i].dwOwningPid);
                    yyjson_mut_arr_append(arr, o);
                    ++count;
                }
            }
            free(tbl);
        }
    } else if (!truncated && pUdp) {
        DWORD sz = 0;
        pUdp(NULL, &sz, TRUE);
        if (sz > 0) {
            sz += 64;
            PMIB_UDPTABLE tbl = (PMIB_UDPTABLE)malloc(sz);
            if (tbl && pUdp(tbl, &sz, TRUE) == NO_ERROR) {
                for (DWORD i = 0; i < tbl->dwNumEntries; ++i) {
                    if (count >= max_results) { truncated = 1; break; }
                    fmt_ipv4(tbl->table[i].dwLocalAddr, la);
                    yyjson_mut_val *o = yyjson_mut_obj(mdoc);
                    yyjson_mut_obj_add_str(mdoc, o, "proto", "udp");
                    yyjson_mut_obj_add_strcpy(mdoc, o, "local_addr", la);
                    yyjson_mut_obj_add_uint(mdoc, o, "local_port", net_port_to_host(tbl->table[i].dwLocalPort));
                    yyjson_mut_obj_add_str(mdoc, o, "remote_addr", "*");
                    yyjson_mut_obj_add_uint(mdoc, o, "remote_port", 0);
                    yyjson_mut_obj_add_str(mdoc, o, "state", "OPEN");
                    yyjson_mut_obj_add_null(mdoc, o, "pid");
                    yyjson_mut_arr_append(arr, o);
                    ++count;
                }
            }
            free(tbl);
        }
    }

    FreeLibrary(iph);

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "kind", "ports");
    yyjson_mut_obj_add_int(mdoc, mroot, "count", count);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "items", arr);

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

/* --- Processes (Win2K-native Toolhelp32) --- */

static char *inspect_processes(int max_results) {
    if (max_results <= 0) max_results = 150;
    if (max_results > 500) max_results = 500;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return make_os_error("CreateToolhelp32Snapshot failed");
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof(pe));
    pe.dwSize = sizeof(pe);
    int count = 0;
    int truncated = 0;

    if (Process32FirstW(snap, &pe)) {
        do {
            if (count >= max_results) { truncated = 1; break; }
            char *name = nt_utf16_to_utf8(pe.szExeFile);
            yyjson_mut_val *o = yyjson_mut_obj(mdoc);
            yyjson_mut_obj_add_uint(mdoc, o, "pid", pe.th32ProcessID);
            yyjson_mut_obj_add_uint(mdoc, o, "ppid", pe.th32ParentProcessID);
            yyjson_mut_obj_add_uint(mdoc, o, "threads", pe.cntThreads);
            yyjson_mut_obj_add_strcpy(mdoc, o, "name", name ? name : "");
            yyjson_mut_arr_append(arr, o);
            free(name);
            ++count;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "kind", "processes");
    yyjson_mut_obj_add_int(mdoc, mroot, "count", count);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "items", arr);

    char *res = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return res;
}

/* --- sys_inspect router --- */

char *nt_tool_sys_inspect(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_os_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *kv = yyjson_obj_get(root, "kind");
    if (!yyjson_is_str(kv)) {
        yyjson_doc_free(doc);
        return make_os_error("missing required string parameter: kind (services, ports, processes, wmi)");
    }
    const char *kind = yyjson_get_str(kv);
    yyjson_val *fv = yyjson_obj_get(root, "filter");
    yyjson_val *qv = yyjson_obj_get(root, "query");
    yyjson_val *nsv = yyjson_obj_get(root, "namespace");
    yyjson_val *mv = yyjson_obj_get(root, "max_results");
    int max_res = (yyjson_is_int(mv) && yyjson_get_int(mv) > 0) ? (int)yyjson_get_int(mv) : 0;

    char *res = NULL;
    if (strcmp(kind, "services") == 0) {
        res = inspect_services(yyjson_is_str(fv) ? yyjson_get_str(fv) : NULL, max_res);
    } else if (strcmp(kind, "ports") == 0) {
        res = inspect_ports(max_res);
    } else if (strcmp(kind, "processes") == 0) {
        res = inspect_processes(max_res);
    } else if (strcmp(kind, "wmi") == 0) {
        res = nt_wmi_query_json(yyjson_is_str(qv) ? yyjson_get_str(qv) : NULL,
                                yyjson_is_str(nsv) ? yyjson_get_str(nsv) : NULL,
                                max_res);
    } else {
        res = make_os_error("unknown kind (expected: services, ports, processes, wmi)");
    }

    yyjson_doc_free(doc);
    return res;
}
