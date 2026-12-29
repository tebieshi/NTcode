#include "platform/install_helper.h"

#ifdef _WIN32

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/strbuf.h"
#include "platform/utf.h"
#include "tools/fs_tools.h"

/* Local ShellLink / IPersistFile GUIDs (zero libuuid quirks on MinGW). */
static const CLSID NT_CLSID_ShellLink =
    { 0x00021401, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const IID NT_IID_IShellLinkW =
    { 0x000214F9, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const IID NT_IID_IPersistFile =
    { 0x0000010B, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

int nt_install_get_global_dir(char *out, size_t out_len) {
    if (!out || out_len == 0) return -1;
    out[0] = '\0';

    wchar_t wdocs[MAX_PATH];
    memset(wdocs, 0, sizeof(wdocs));

    /* CSIDL_PERSONAL resolves natively to My Documents (Win2K/XP) or Documents (Vista/Win7). */
    if (!SHGetSpecialFolderPathW(NULL, wdocs, CSIDL_PERSONAL, FALSE) || !wdocs[0]) {
        wchar_t wprof[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"USERPROFILE", wprof, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) {
            return -1;
        }
        _snwprintf(wdocs, MAX_PATH - 1, L"%s\\My Documents", wprof);
        wdocs[MAX_PATH - 1] = L'\0';
    }

    char *docs_u = nt_utf16_to_utf8(wdocs);
    if (!docs_u) return -1;

    size_t dlen = strlen(docs_u);
    while (dlen > 0 && (docs_u[dlen - 1] == '\\' || docs_u[dlen - 1] == '/')) {
        docs_u[--dlen] = '\0';
    }
    int rc = snprintf(out, out_len, "%s\\NTcode", docs_u);
    free(docs_u);
    return (rc > 0 && (size_t)rc < out_len) ? 0 : -1;
}

int nt_install_get_global_config_path(char *out, size_t out_len) {
    if (!out || out_len == 0) return -1;
    char dir[MAX_PATH * 2];
    if (nt_install_get_global_dir(dir, sizeof(dir)) != 0) return -1;
    int rc = snprintf(out, out_len, "%s\\config.json", dir);
    return (rc > 0 && (size_t)rc < out_len) ? 0 : -1;
}

int nt_install_copy_exe_to_global(char *dest_exe_out, size_t dest_exe_len,
                                  char *errbuf, size_t errlen) {
    char dir[MAX_PATH * 2];
    if (nt_install_get_global_dir(dir, sizeof(dir)) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot resolve Documents\\NTcode folder");
        return -1;
    }
    if (nt_fs_mkdirs(dir) != 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot create %s", dir);
        return -1;
    }

    char dst_u[MAX_PATH * 2];
    if (snprintf(dst_u, sizeof(dst_u), "%s\\ntcode.exe", dir) >= (int)sizeof(dst_u)) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "install path too long");
        return -1;
    }

    wchar_t wsrc[MAX_PATH];
    memset(wsrc, 0, sizeof(wsrc));
    if (GetModuleFileNameW(NULL, wsrc, MAX_PATH) == 0) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "GetModuleFileNameW failed (err %lu)", (unsigned long)GetLastError());
        return -1;
    }

    wchar_t *wdst = nt_utf8_to_utf16(dst_u);
    if (!wdst) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "UTF-8 conversion failed");
        return -1;
    }

    if (_wcsicmp(wsrc, wdst) != 0) {
        if (!CopyFileW(wsrc, wdst, FALSE)) {
            DWORD e = GetLastError();
            free(wdst);
            if (errbuf && errlen) {
                snprintf(errbuf, errlen, "CopyFileW to %s failed (err %lu)", dst_u, (unsigned long)e);
            }
            return -1;
        }
    }
    free(wdst);

    if (dest_exe_out && dest_exe_len > 0) {
        snprintf(dest_exe_out, dest_exe_len, "%s", dst_u);
    }
    return 0;
}

int nt_install_create_desktop_shortcut(const char *exe_path, const char *work_dir,
                                       char *lnk_path_out, size_t lnk_path_len,
                                       char *errbuf, size_t errlen) {
    if (!exe_path || !exe_path[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing exe path for shortcut");
        return -1;
    }

    wchar_t wdesk[MAX_PATH];
    memset(wdesk, 0, sizeof(wdesk));
    if (!SHGetSpecialFolderPathW(NULL, wdesk, CSIDL_DESKTOPDIRECTORY, TRUE) || !wdesk[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "cannot resolve Desktop folder");
        return -1;
    }

    wchar_t wlnk[MAX_PATH];
    _snwprintf(wlnk, MAX_PATH - 1, L"%s\\NTcode.lnk", wdesk);
    wlnk[MAX_PATH - 1] = L'\0';

    wchar_t *wexe = nt_utf8_to_utf16(exe_path);
    wchar_t *wwork = (work_dir && work_dir[0]) ? nt_utf8_to_utf16(work_dir) : NULL;
    if (!wexe) {
        free(wwork);
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid UTF-8 exe path");
        return -1;
    }

    HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_coinit = (hr_co == S_OK || hr_co == S_FALSE);

    IShellLinkW *psl = NULL;
    IPersistFile *ppf = NULL;
    HRESULT hr = CoCreateInstance(NT_CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                  NT_IID_IShellLinkW, (void **)&psl);
    if (SUCCEEDED(hr) && psl) {
        psl->SetPath(wexe);
        psl->SetArguments(L"--gui");
        if (wwork) psl->SetWorkingDirectory(wwork);
        psl->SetDescription(L"NTcode - Native AI Coding & Legacy Windows Automation");
        psl->SetIconLocation(wexe, 0);

        hr = psl->QueryInterface(NT_IID_IPersistFile, (void **)&ppf);
        if (SUCCEEDED(hr) && ppf) {
            hr = ppf->Save(wlnk, TRUE);
            ppf->Release();
        }
        psl->Release();
    }

    if (did_coinit) CoUninitialize();
    free(wexe);
    free(wwork);

    if (FAILED(hr)) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "shortcut creation failed (HRESULT 0x%08lx)", (unsigned long)hr);
        }
        return -1;
    }

    if (lnk_path_out && lnk_path_len > 0) {
        char *lu = nt_utf16_to_utf8(wlnk);
        if (lu) {
            snprintf(lnk_path_out, lnk_path_len, "%s", lu);
            free(lu);
        }
    }
    return 0;
}

int nt_install_add_to_user_path(const char *dir, int *already_present_out,
                                char *errbuf, size_t errlen) {
    if (already_present_out) *already_present_out = 0;
    if (!dir || !dir[0]) {
        if (errbuf && errlen) snprintf(errbuf, errlen, "missing directory for PATH");
        return -1;
    }

    HKEY hk = NULL;
    LONG rc = RegCreateKeyExW(HKEY_CURRENT_USER, L"Environment", 0, NULL,
                              REG_OPTION_NON_VOLATILE,
                              KEY_QUERY_VALUE | KEY_SET_VALUE,
                              NULL, &hk, NULL);
    if (rc != ERROR_SUCCESS) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "cannot open HKCU\\Environment (err %ld)", rc);
        }
        return -1;
    }

    DWORD type = 0;
    DWORD byte_len = 0;
    char *existing_u = NULL;
    rc = RegQueryValueExW(hk, L"Path", NULL, &type, NULL, &byte_len);
    if (rc == ERROR_SUCCESS && byte_len > 0) {
        if (type != REG_SZ && type != REG_EXPAND_SZ) {
            RegCloseKey(hk);
            if (errbuf && errlen) {
                snprintf(errbuf, errlen, "unexpected HKCU\\Environment\\Path type (%lu)", (unsigned long)type);
            }
            return -1;
        }
        wchar_t *wbuf = (wchar_t *)calloc((byte_len / sizeof(wchar_t)) + 2, sizeof(wchar_t));
        if (!wbuf) {
            RegCloseKey(hk);
            if (errbuf && errlen) snprintf(errbuf, errlen, "out of memory");
            return -1;
        }
        DWORD actual = byte_len;
        DWORD type2 = 0;
        LONG rc2 = RegQueryValueExW(hk, L"Path", NULL, &type2, (LPBYTE)wbuf, &actual);
        if (rc2 != ERROR_SUCCESS || (type2 != REG_SZ && type2 != REG_EXPAND_SZ)) {
            free(wbuf);
            RegCloseKey(hk);
            if (errbuf && errlen) {
                snprintf(errbuf, errlen, "cannot read HKCU\\Environment\\Path (err %ld)", rc2);
            }
            return -1;
        }
        existing_u = nt_utf16_to_utf8(wbuf);
        free(wbuf);
        if (!existing_u) {
            RegCloseKey(hk);
            if (errbuf && errlen) snprintf(errbuf, errlen, "UTF-16 conversion failed");
            return -1;
        }
    } else if (rc != ERROR_FILE_NOT_FOUND && rc != ERROR_SUCCESS) {
        RegCloseKey(hk);
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "cannot read HKCU\\Environment\\Path (err %ld)", rc);
        }
        return -1;
    }

    NtStrBuf updated;
    nt_sb_init(&updated);
    int app_rc = nt_path_append_if_missing(existing_u ? existing_u : "", dir, &updated);
    free(existing_u);

    if (app_rc < 0) {
        nt_sb_free(&updated);
        RegCloseKey(hk);
        if (errbuf && errlen) snprintf(errbuf, errlen, "invalid PATH entry");
        return -1;
    }
    if (app_rc == 0) {
        nt_sb_free(&updated);
        RegCloseKey(hk);
        if (already_present_out) *already_present_out = 1;
        return 0;
    }

    wchar_t *wnew = nt_utf8_to_utf16(updated.data ? updated.data : dir);
    nt_sb_free(&updated);
    if (!wnew) {
        RegCloseKey(hk);
        if (errbuf && errlen) snprintf(errbuf, errlen, "UTF-8 conversion failed");
        return -1;
    }

    DWORD write_bytes = (DWORD)((wcslen(wnew) + 1) * sizeof(wchar_t));
    rc = RegSetValueExW(hk, L"Path", 0, REG_EXPAND_SZ, (const BYTE *)wnew, write_bytes);
    free(wnew);
    RegCloseKey(hk);

    if (rc != ERROR_SUCCESS) {
        if (errbuf && errlen) {
            snprintf(errbuf, errlen, "cannot write HKCU\\Environment\\Path (err %ld)", rc);
        }
        return -1;
    }

    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        (LPARAM)L"Environment", SMTO_ABORTIFHUNG, 1000, NULL);
    return 0;
}

#else

int nt_install_get_global_dir(char *out, size_t out_len) {
    (void)out; (void)out_len;
    return -1;
}

int nt_install_get_global_config_path(char *out, size_t out_len) {
    (void)out; (void)out_len;
    return -1;
}

int nt_install_copy_exe_to_global(char *dest_exe_out, size_t dest_exe_len,
                                  char *errbuf, size_t errlen) {
    (void)dest_exe_out; (void)dest_exe_len; (void)errbuf; (void)errlen;
    return -1;
}

int nt_install_create_desktop_shortcut(const char *exe_path, const char *work_dir,
                                       char *lnk_path_out, size_t lnk_path_len,
                                       char *errbuf, size_t errlen) {
    (void)exe_path; (void)work_dir; (void)lnk_path_out; (void)lnk_path_len; (void)errbuf; (void)errlen;
    return -1;
}

int nt_install_add_to_user_path(const char *dir, int *already_present_out,
                                char *errbuf, size_t errlen) {
    (void)dir; (void)already_present_out; (void)errbuf; (void)errlen;
    return -1;
}

#endif /* _WIN32 */
