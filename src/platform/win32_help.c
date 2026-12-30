#include "platform/win32_help.h"

#ifdef _WIN32

#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/sec.h"
#include "platform/install_helper.h"
#include "platform/utf.h"
#include "tools/fs_tools.h"

#define ID_RES_CHM          202
#define HH_DISPLAY_TOPIC    0x0000u
#define HH_CLOSE_ALL        0x0012u

typedef HWND (WINAPI *PFN_HtmlHelpW)(HWND hwndCaller, LPCWSTR pszFile, UINT uCommand, DWORD_PTR dwData);

static HMODULE g_hhctrl = NULL;
static PFN_HtmlHelpW g_pfn_htmlhelp = NULL;

static int resolve_chm_path(char *out, size_t cap) {
    if (!out || cap == 0) return -1;
    out[0] = '\0';

    char gdir[MAX_PATH * 2];
    if (nt_install_get_global_dir(gdir, sizeof(gdir)) == 0 && gdir[0]) {
        nt_fs_mkdirs(gdir);
        int n = snprintf(out, cap, "%s\\ntcode.chm", gdir);
        if (n > 0 && (size_t)n < cap) return 0;
    }

    wchar_t wtmp[MAX_PATH * 2];
    DWORD tlen = GetTempPathW(MAX_PATH * 2, wtmp);
    if (tlen > 0 && tlen < MAX_PATH * 2) {
        char *utmp = nt_utf16_to_utf8(wtmp);
        if (utmp) {
            size_t l = strlen(utmp);
            while (l > 0 && (utmp[l - 1] == '\\' || utmp[l - 1] == '/')) utmp[--l] = '\0';
            int n = snprintf(out, cap, "%s\\ntcode.chm", utmp);
            free(utmp);
            if (n > 0 && (size_t)n < cap) return 0;
        }
    }
    return -1;
}

static int ensure_chm_extracted(HINSTANCE hinst, char *out_path, size_t out_cap) {
    if (!out_path || out_cap == 0) return -1;
    if (resolve_chm_path(out_path, out_cap) != 0) return -1;

    HRSRC hres = FindResourceW(hinst, MAKEINTRESOURCEW(ID_RES_CHM), MAKEINTRESOURCEW(10)); /* RT_RCDATA */
    if (!hres) return -1;
    HGLOBAL hglob = LoadResource(hinst, hres);
    DWORD res_sz = SizeofResource(hinst, hres);
    const unsigned char *res_ptr = hglob ? (const unsigned char *)LockResource(hglob) : NULL;
    if (!res_ptr || res_sz == 0) return -1;

    /* Skip disk write when an identical copy is already present (avoids churn & preserves mtime). */
    unsigned char *existing = NULL;
    size_t ex_len = 0;
    if (nt_fs_read_raw(out_path, &existing, &ex_len) == 0 && existing) {
        int same = (ex_len == (size_t)res_sz && memcmp(existing, res_ptr, ex_len) == 0);
        free(existing);
        if (same) return 0;
    } else {
        free(existing);
    }

    if (nt_fs_write_raw(out_path, res_ptr, (size_t)res_sz) != 0) {
        return -1;
    }
    return 0;
}

static int load_htmlhelp(void) {
    if (g_pfn_htmlhelp) return 0;
    if (!g_hhctrl) {
        g_hhctrl = nt_sec_load_system_dll(L"hhctrl.ocx");
    }
    if (!g_hhctrl) return -1;
    union {
        FARPROC fp;
        PFN_HtmlHelpW fn;
    } u;
    u.fp = GetProcAddress(g_hhctrl, "HtmlHelpW");
    if (!u.fn) return -1;
    g_pfn_htmlhelp = u.fn;
    return 0;
}

void nt_help_open_topic(HWND owner, HINSTANCE hinst, const char *topic_htm) {
    char chm_path[MAX_PATH * 2];
    if (ensure_chm_extracted(hinst, chm_path, sizeof(chm_path)) != 0) {
        MessageBoxW(owner,
                    L"Unable to extract embedded NTcode Help (ntcode.chm).",
                    L"NTcode Help", MB_OK | MB_ICONWARNING);
        return;
    }

    char target[MAX_PATH * 2 + 160];
    if (topic_htm && topic_htm[0]) {
        snprintf(target, sizeof(target), "%s::/%s", chm_path, topic_htm);
    } else {
        snprintf(target, sizeof(target), "%s", chm_path);
    }

    /* Primary launch: run stock hh.exe out-of-process so any host hhctrl.ocx quirk cannot crash NTcode. */
    char quoted[MAX_PATH * 2 + 168];
    snprintf(quoted, sizeof(quoted), "\"%s\"", target);
    wchar_t *wquoted = nt_utf8_to_utf16(quoted);
    int launched = 0;
    if (wquoted) {
        wchar_t hh_exe[MAX_PATH];
        const wchar_t *exe = (nt_sec_resolve_system_exe(L"hh.exe", 1, hh_exe, MAX_PATH) == 0)
                                 ? hh_exe : L"hh.exe";
        HINSTANCE sh = ShellExecuteW(NULL, L"open", exe, wquoted, NULL, SW_SHOWNORMAL);
        free(wquoted);
        if ((INT_PTR)sh > 32) {
            launched = 1;
        }
    }

    if (!launched) {
        /* Fallback: invoke hhctrl.ocx!HtmlHelpW in-process if hh.exe could not be launched. */
        wchar_t *wtarget = nt_utf8_to_utf16(target);
        if (!wtarget) return;
        if (load_htmlhelp() == 0 && g_pfn_htmlhelp) {
            g_pfn_htmlhelp(GetDesktopWindow(), wtarget, HH_DISPLAY_TOPIC, 0);
        }
        free(wtarget);
    }
}

void nt_help_close_all(void) {
    if (g_pfn_htmlhelp) {
        g_pfn_htmlhelp(NULL, NULL, HH_CLOSE_ALL, 0);
        g_pfn_htmlhelp = NULL;
    }
    /* Do not call FreeLibrary(g_hhctrl) during teardown to avoid Win2K/XP hhctrl.ocx unload races. */
}

#endif /* _WIN32 */
