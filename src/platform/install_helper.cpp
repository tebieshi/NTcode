#include "platform/install_helper.h"

#ifdef _WIN32

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

#endif /* _WIN32 */
