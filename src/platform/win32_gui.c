#include "platform/win32_gui.h"

#ifdef _WIN32

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/agent_loop.h"
#include "core/diff.h"
#include "core/store.h"
#include "core/strbuf.h"
#include "platform/install_helper.h"
#include "platform/utf.h"
#include "tools/fs_tools.h"

#ifndef EM_EXLIMITTEXT
#define EM_EXLIMITTEXT (WM_USER + 53)
#endif
#ifndef EM_SETBKGNDCOLOR
#define EM_SETBKGNDCOLOR (WM_USER + 67)
#endif
#ifndef NOTIFYICONDATAW_V1_SIZE
#define NOTIFYICONDATAW_V1_SIZE FIELD_OFFSET(NOTIFYICONDATAW, szTip[64])
#endif

/* Window class names */
#define NTCODE_MAIN_CLASS      L"NTcodeMainWnd"
#define NTCODE_APPROVAL_CLASS  L"NTcodeApprovalDlg"
#define NTCODE_SETTINGS_CLASS  L"NTcodeSettingsDlg"
#define NTCODE_SESSIONS_CLASS  L"NTcodeSessionsDlg"
#define NTCODE_INSPECTOR_CLASS L"NTcodeInspectorDlg"
#define NTCODE_WIZARD_CLASS    L"NTcodeSetupWizard"

/* Custom messages */
#define WM_APP_APPEND     (WM_APP + 1)
#define WM_APP_USAGE      (WM_APP + 2)
#define WM_APP_STATUS     (WM_APP + 3)
#define WM_APP_MODE       (WM_APP + 4)
#define WM_APP_APPROVAL   (WM_APP + 5)
#define WM_APP_TURN_DONE  (WM_APP + 6)
#define WM_APP_TRAY       (WM_APP + 7)
#define WM_APP_CWD        (WM_APP + 8)

#define NTCODE_TRAY_ID    1
#define IDI_NTCODE        101

/* Control & menu IDs */
enum {
    ID_TREE = 1001,
    ID_MODE_COMBO,
    ID_BTN_UNDO,
    ID_BTN_CLEAR,
    ID_BTN_REFRESH,
    ID_BTN_CAPS,
    ID_TRANSCRIPT,
    ID_INPUT,
    ID_BTN_SEND,
    ID_BTN_STOP,
    ID_STATUSBAR,
    ID_LBL_WORKSPACE,
    ID_LBL_MODE,
    ID_LBL_TRANSCRIPT,
    ID_LBL_PROMPT,
    ID_SPLITTER,
    ID_BTN_OPEN_WS,

    /* Menu commands */
    IDM_FILE_OPEN_WORKSPACE = 2000,
    IDM_FILE_SESSIONS,
    IDM_FILE_SETTINGS,
    IDM_FILE_SAVE_WS_CONFIG,
    IDM_FILE_SETUP,
    IDM_FILE_OPEN_CONFIG,
    IDM_FILE_SAVE_TRANSCRIPT,
    IDM_FILE_HIDE_TRAY,
    IDM_FILE_EXIT,

    IDM_MODE_AUDIT,
    IDM_MODE_CONFIRM,
    IDM_MODE_YOLO,
    IDM_MODE_TRUST_CWD,

    IDM_TOOLS_UNDO,
    IDM_TOOLS_INSPECTOR,
    IDM_TOOLS_COMPACT,
    IDM_TOOLS_CLEAR,
    IDM_TOOLS_THINKING,
    IDM_TOOLS_TOKENS,
    IDM_TOOLS_CAPS,
    IDM_TOOLS_REFRESH,

    IDM_HELP_COMMANDS,
    IDM_HELP_ABOUT,

    /* Tray popup menu */
    IDM_TRAY_SHOW,
    IDM_TRAY_UNDO,
    IDM_TRAY_EXIT,

    /* Approval dialog controls */
    ID_APPR_YES = 3001,
    ID_APPR_TURN,
    ID_APPR_YOLO,
    ID_APPR_NO,

    /* Settings dialog controls */
    ID_SET_BASE_URL = 3101,
    ID_SET_API_KEY,
    ID_SET_SHOW_KEY,
    ID_SET_MODEL,
    ID_SET_EFFORT,
    ID_SET_TRUST_CWD,
    ID_SET_SAVE,
    ID_SET_OK,
    ID_SET_CANCEL,

    /* Setup wizard controls */
    ID_WIZ_BACK = 3201,
    ID_WIZ_NEXT,
    ID_WIZ_CANCEL,
    ID_WIZ_SHOW_KEY,

    /* Sessions dialog controls */
    ID_SESS_LIST = 3301,
    ID_SESS_RESUME,
    ID_SESS_NEW,
    ID_SESS_CLOSE,

    /* Undo / Mutations Inspector dialog controls */
    ID_INSP_ALL = 3401,
    ID_INSP_LIST,
    ID_INSP_DIFF,
    ID_INSP_RESTORE,
    ID_INSP_UNDO_TURN,
    ID_INSP_REFRESH,
    ID_INSP_CLOSE
};

typedef struct ApprovalReq {
    char *tool_name;
    char *args_preview;
    char *reason;
} ApprovalReq;

typedef struct GuiUsageMsg {
    NtUsage last;
    NtUsage total;
} GuiUsageMsg;

typedef struct ApprovalState {
    NtApprovalReply reply;
    int done;
} ApprovalState;

typedef struct SettingsState {
    NtConfig *cfg;
    HWND h_base_url;
    HWND h_api_key;
    HWND h_show_key;
    HWND h_model;
    HWND h_effort;
    HWND h_trust;
    int ok_pressed;
    int done;
} SettingsState;

typedef struct WorkerTask {
    struct GuiState *g;
    int is_slash;
    char *text;
} WorkerTask;

typedef struct GuiState {
    HINSTANCE hinst;
    HWND hwnd;
    HMENU hmenu;
    HMODULE h_riched;
    int use_riched;
    UINT wm_taskbar_created;
    int tray_added;

    HFONT font_ui;
    HFONT font_bold;
    HFONT font_mono;
    HICON icon_big;
    HICON icon_sm;
    int icon_big_owned;
    int icon_sm_owned;
    HCURSOR cur_split;

    int side_w;
    int dragging_split;
    int show_token_lines;

    HWND h_lbl_ws;
    HWND h_btn_open_ws;
    HWND h_tree;
    HWND h_lbl_mode;
    HWND h_mode_combo;
    HWND h_btn_undo;
    HWND h_btn_clear;
    HWND h_btn_refresh;
    HWND h_btn_caps;
    HWND h_splitter;
    HWND h_lbl_transcript;
    HWND h_transcript;
    HWND h_lbl_prompt;
    HWND h_input;
    HWND h_btn_send;
    HWND h_btn_stop;
    HWND h_status;

    WNDPROC orig_input_proc;

    NtConfig *cfg;
    const NtOsCaps *caps;
    NtAgentSession *session;
    NtStrBuf transcript_log;
    NtUsage last_total_usage;

    HANDLE h_worker;
    HANDLE cancel_event;
    HANDLE appr_done_event;
    NtApprovalReply appr_reply;
    volatile LONG cancel_flag;
    int is_busy;
    volatile LONG closing;
    char status_text[128];
} GuiState;

static GuiState *g_state = NULL;
static void print_welcome_banner(GuiState *g);

/* --- Utility helpers --- */

static void copy_wstr_trunc(wchar_t *dst, size_t dst_chars, const char *utf8) {
    if (!dst || dst_chars == 0) return;
    dst[0] = L'\0';
    if (!utf8 || !utf8[0]) return;
    wchar_t *w = nt_utf8_to_utf16(utf8);
    if (!w) return;
    size_t n = wcslen(w);
    if (n >= dst_chars) n = dst_chars - 1;
    memcpy(dst, w, n * sizeof(wchar_t));
    dst[n] = L'\0';
    free(w);
}

static void set_window_utf8(HWND hwnd, const char *utf8) {
    if (!hwnd) return;
    wchar_t *w = nt_utf8_to_utf16(utf8 ? utf8 : "");
    if (!w) return;
    SetWindowTextW(hwnd, w);
    free(w);
}

static char *get_window_utf8(HWND hwnd) {
    if (!hwnd) return nt_strdup("");
    int len = GetWindowTextLengthW(hwnd);
    if (len < 0) len = 0;
    wchar_t *w = (wchar_t *)calloc((size_t)len + 1, sizeof(wchar_t));
    if (!w) return nt_strdup("");
    if (len > 0) GetWindowTextW(hwnd, w, len + 1);
    char *u = nt_utf16_to_utf8(w);
    free(w);
    return u ? u : nt_strdup("");
}

static void center_on_owner(HWND hwnd, HWND owner, int w, int h) {
    RECT r;
    if (owner && IsWindow(owner) && IsWindowVisible(owner)) {
        GetWindowRect(owner, &r);
    } else {
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0)) {
            r.left = 0; r.top = 0;
            r.right = GetSystemMetrics(SM_CXSCREEN);
            r.bottom = GetSystemMetrics(SM_CYSCREEN);
        }
    }
    RECT wa;
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        wa.left = 0; wa.top = 0;
        wa.right = GetSystemMetrics(SM_CXSCREEN);
        wa.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    int x = r.left + ((r.right - r.left) - w) / 2;
    int y = r.top + ((r.bottom - r.top) - h) / 2;
    if (x + w > wa.right) x = wa.right - w;
    if (y + h > wa.bottom) y = wa.bottom - h;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void color_to_style(NtColor col, COLORREF *fg, int *bold) {
    *bold = 0;
    switch (col) {
        case NT_COL_BRIGHT:  *fg = RGB(0, 0, 0);     *bold = 1; break;
        case NT_COL_DIM:     *fg = RGB(110, 110, 110); break;
        case NT_COL_CYAN:    *fg = RGB(0, 88, 138);  *bold = 1; break;
        case NT_COL_YELLOW:  *fg = RGB(148, 92, 0);  *bold = 1; break;
        case NT_COL_GREEN:   *fg = RGB(0, 118, 0);   break;
        case NT_COL_RED:     *fg = RGB(185, 0, 0);   *bold = 1; break;
        case NT_COL_MAGENTA: *fg = RGB(128, 0, 128); *bold = 1; break;
        default:             *fg = RGB(20, 20, 20);  break;
    }
}

static void append_transcript(GuiState *g, NtColor col, const char *utf8) {
    if (!g || !g->h_transcript || !utf8 || !utf8[0]) return;

    NtStrBuf crlf;
    nt_sb_init(&crlf);
    nt_normalize_line_endings(utf8, strlen(utf8), 1, &crlf);
    if (crlf.len == 0) {
        nt_sb_free(&crlf);
        return;
    }

    nt_sb_append(&g->transcript_log, crlf.data, crlf.len);

    wchar_t *w = nt_utf8_to_utf16(crlf.data);
    nt_sb_free(&crlf);
    if (!w) return;

    /* Move selection to end without disturbing read-only protection */
    if (g->use_riched) {
        CHARRANGE cr = { -1, -1 };
        SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&cr);
    } else {
        int text_len = GetWindowTextLengthW(g->h_transcript);
        SendMessageW(g->h_transcript, EM_SETSEL, (WPARAM)text_len, (LPARAM)text_len);
    }

    if (g->use_riched) {
        COLORREF fg = RGB(20, 20, 20);
        int bold = 0;
        color_to_style(col, &fg, &bold);

        CHARFORMATW cf;
        memset(&cf, 0, sizeof(cf));
        cf.cbSize = sizeof(CHARFORMATW);
        cf.dwMask = CFM_COLOR | CFM_BOLD | CFM_FACE | CFM_SIZE;
        cf.crTextColor = fg;
        cf.dwEffects = bold ? CFE_BOLD : 0;
        cf.yHeight = 180; /* 9pt in twips */
        wcscpy(cf.szFaceName, L"Courier New");
        SendMessageW(g->h_transcript, EM_SETCHARFORMAT, (WPARAM)SCF_SELECTION, (LPARAM)&cf);
    }

    SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)w);
    free(w);
    SendMessageW(g->h_transcript, WM_VSCROLL, (WPARAM)SB_BOTTOM, 0);
}

static void append_transcript_line(GuiState *g, NtColor col, const char *utf8) {
    append_transcript(g, col, utf8 ? utf8 : "");
    append_transcript(g, col, "\n");
}

/* --- Status bar & tray icon --- */

static void update_title(GuiState *g) {
    if (!g || !g->hwnd) return;
    const char *cwd = g->session ? nt_session_cwd(g->session) : NULL;
    const char *leaf = NULL;
    if (cwd && cwd[0]) {
        const char *s1 = strrchr(cwd, '\\');
        const char *s2 = strrchr(cwd, '/');
        const char *sep = (s1 > s2) ? s1 : s2;
        leaf = (sep && sep[1]) ? (sep + 1) : cwd;
    }
    char title[384];
    if (leaf && leaf[0]) {
        snprintf(title, sizeof(title), "NTcode - %s - %s [%s]",
                 leaf,
                 g->cfg->model[0] ? g->cfg->model : "(no model)",
                 nt_config_mode_name(g->cfg->approval_mode));
    } else {
        snprintf(title, sizeof(title), "NTcode - %s [%s]",
                 g->cfg->model[0] ? g->cfg->model : "(no model)",
                 nt_config_mode_name(g->cfg->approval_mode));
    }
    set_window_utf8(g->hwnd, title);
}

static void update_tray_tooltip(GuiState *g) {
    if (!g || !g->hwnd || !g->tray_added) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = NOTIFYICONDATAW_V1_SIZE;
    nid.hWnd = g->hwnd;
    nid.uID = NTCODE_TRAY_ID;
    nid.uFlags = NIF_TIP;
    char tip[160];
    snprintf(tip, sizeof(tip), "NTcode - %s", g->status_text[0] ? g->status_text : "Ready");
    copy_wstr_trunc(nid.szTip, 64, tip);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void add_tray_icon(GuiState *g) {
    if (!g || !g->hwnd) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = NOTIFYICONDATAW_V1_SIZE;
    nid.hWnd = g->hwnd;
    nid.uID = NTCODE_TRAY_ID;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = g->icon_sm ? g->icon_sm : LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    char tip[160];
    snprintf(tip, sizeof(tip), "NTcode - %s", g->status_text[0] ? g->status_text : "Ready");
    copy_wstr_trunc(nid.szTip, 64, tip);
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        g->tray_added = 1;
    }
}

static void remove_tray_icon(GuiState *g) {
    if (!g || !g->hwnd || !g->tray_added) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = NOTIFYICONDATAW_V1_SIZE;
    nid.hWnd = g->hwnd;
    nid.uID = NTCODE_TRAY_ID;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g->tray_added = 0;
}

static void update_status_bar(GuiState *g) {
    if (!g || !g->h_status) return;
    char part0[96];
    char part1[160];
    char part2[64];
    char part3[192];

    snprintf(part0, sizeof(part0), "%s", g->caps ? g->caps->os_name : "Windows");
    snprintf(part1, sizeof(part1), "%s", g->cfg->model[0] ? g->cfg->model : "(no model)");
    snprintf(part2, sizeof(part2), "Mode: %s", nt_config_mode_name(g->cfg->approval_mode));

    if (g->last_total_usage.has_usage) {
        snprintf(part3, sizeof(part3), "%s | %lu tok (cache %lu)",
                 g->status_text[0] ? g->status_text : "Ready",
                 (unsigned long)g->last_total_usage.total_tokens,
                 (unsigned long)g->last_total_usage.cached_tokens);
    } else {
        snprintf(part3, sizeof(part3), "%s", g->status_text[0] ? g->status_text : "Ready");
    }

    const char *parts[4] = { part0, part1, part2, part3 };
    for (int i = 0; i < 4; ++i) {
        wchar_t *w = nt_utf8_to_utf16(parts[i]);
        if (w) {
            SendMessageW(g->h_status, SB_SETTEXTW, (WPARAM)i, (LPARAM)w);
            free(w);
        }
    }
    update_tray_tooltip(g);
}

static void set_status_text(GuiState *g, const char *text) {
    if (!g) return;
    snprintf(g->status_text, sizeof(g->status_text), "%s", text ? text : "Ready");
    update_status_bar(g);
}

static void sync_mode_ui(GuiState *g) {
    if (!g) return;
    int idx = 1; /* confirm */
    if (g->cfg->approval_mode == NT_APPROVAL_AUDIT) idx = 0;
    else if (g->cfg->approval_mode == NT_APPROVAL_YOLO) idx = 2;
    if (g->h_mode_combo) {
        SendMessageW(g->h_mode_combo, CB_SETCURSEL, (WPARAM)idx, 0);
    }
    if (g->hmenu) {
        CheckMenuRadioItem(g->hmenu, IDM_MODE_AUDIT, IDM_MODE_YOLO,
                           IDM_MODE_AUDIT + idx, MF_BYCOMMAND);
        CheckMenuItem(g->hmenu, IDM_MODE_TRUST_CWD,
                      MF_BYCOMMAND | (g->cfg->trust_cwd ? MF_CHECKED : MF_UNCHECKED));
        int th = g->session ? nt_session_get_thinking(g->session) : 1;
        CheckMenuItem(g->hmenu, IDM_TOOLS_THINKING,
                      MF_BYCOMMAND | (th ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(g->hmenu, IDM_TOOLS_TOKENS,
                      MF_BYCOMMAND | (g->show_token_lines ? MF_CHECKED : MF_UNCHECKED));
    }
    update_title(g);
    update_status_bar(g);
}

static void set_busy_ui(GuiState *g, int busy) {
    g->is_busy = busy ? 1 : 0;
    BOOL idle = busy ? FALSE : TRUE;
    EnableWindow(g->h_btn_send, idle);
    EnableWindow(g->h_btn_stop, busy ? TRUE : FALSE);
    EnableWindow(g->h_btn_undo, idle);
    EnableWindow(g->h_btn_clear, idle);
    EnableWindow(g->h_btn_caps, idle);
    EnableWindow(g->h_btn_open_ws, idle);
    EnableWindow(g->h_mode_combo, idle);
    if (g->hmenu) {
        UINT mf = MF_BYCOMMAND | (idle ? MF_ENABLED : MF_GRAYED);
        EnableMenuItem(g->hmenu, IDM_FILE_OPEN_WORKSPACE, mf);
        EnableMenuItem(g->hmenu, IDM_FILE_SESSIONS, mf);
        EnableMenuItem(g->hmenu, IDM_FILE_SETTINGS, mf);
        EnableMenuItem(g->hmenu, IDM_FILE_SAVE_WS_CONFIG, mf);
        EnableMenuItem(g->hmenu, IDM_MODE_AUDIT, mf);
        EnableMenuItem(g->hmenu, IDM_MODE_CONFIRM, mf);
        EnableMenuItem(g->hmenu, IDM_MODE_YOLO, mf);
        EnableMenuItem(g->hmenu, IDM_MODE_TRUST_CWD, mf);
        EnableMenuItem(g->hmenu, IDM_TOOLS_UNDO, mf);
        EnableMenuItem(g->hmenu, IDM_TOOLS_INSPECTOR, mf);
        EnableMenuItem(g->hmenu, IDM_TOOLS_COMPACT, mf);
        EnableMenuItem(g->hmenu, IDM_TOOLS_CLEAR, mf);
        EnableMenuItem(g->hmenu, IDM_TOOLS_THINKING, mf);
        EnableMenuItem(g->hmenu, IDM_TOOLS_CAPS, mf);
    }
}

/* --- Workspace SysTreeView32 --- */

typedef struct DirItem {
    char *name;
    int is_dir;
} DirItem;

static int cmp_dir_item(const void *a, const void *b) {
    const DirItem *da = (const DirItem *)a;
    const DirItem *db = (const DirItem *)b;
    if (da->is_dir != db->is_dir) return db->is_dir - da->is_dir;
    return nt_stricmp(da->name, db->name);
}

static HTREEITEM tv_insert_node(HWND h_tree, HTREEITEM parent, const char *label, const char *rel_path, int add_dummy) {
    wchar_t *wl = nt_utf8_to_utf16(label ? label : "");
    if (!wl) return NULL;
    TVINSERTSTRUCTW tvi;
    memset(&tvi, 0, sizeof(tvi));
    tvi.hParent = parent;
    tvi.hInsertAfter = TVI_LAST;
    tvi.item.mask = TVIF_TEXT | TVIF_PARAM;
    tvi.item.pszText = wl;
    tvi.item.lParam = rel_path ? (LPARAM)(intptr_t)nt_strdup(rel_path) : 0;
    HTREEITEM h = (HTREEITEM)SendMessageW(h_tree, TVM_INSERTITEMW, 0, (LPARAM)&tvi);
    free(wl);

    if (h && add_dummy) {
        TVINSERTSTRUCTW dum;
        memset(&dum, 0, sizeof(dum));
        dum.hParent = h;
        dum.hInsertAfter = TVI_LAST;
        dum.item.mask = TVIF_TEXT | TVIF_PARAM;
        dum.item.pszText = L"";
        dum.item.lParam = 0; /* sentinel: unloaded placeholder */
        SendMessageW(h_tree, TVM_INSERTITEMW, 0, (LPARAM)&dum);
    }
    return h;
}

static void populate_tree_dir(GuiState *g, HTREEITEM parent, const char *rel_dir) {
    if (!g || !g->h_tree) return;
    const char *cwd = g->session ? nt_session_cwd(g->session) : ".";
    char full_pat[MAX_PATH * 2];
    if (rel_dir && rel_dir[0]) {
        snprintf(full_pat, sizeof(full_pat), "%s\\%s\\*", cwd, rel_dir);
    } else {
        snprintf(full_pat, sizeof(full_pat), "%s\\*", cwd);
    }

    wchar_t *wp = nt_utf8_to_utf16(full_pat);
    if (!wp) return;

    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(wp, &fd);
    free(wp);
    if (hf == INVALID_HANDLE_VALUE) return;

    DirItem items[200];
    int count = 0;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        char *name = nt_utf16_to_utf8(fd.cFileName);
        if (!name) continue;
        if (nt_stricmp(name, ".git") == 0) {
            free(name);
            continue;
        }
        if (count < 200) {
            items[count].name = name;
            items[count].is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
            ++count;
        } else {
            free(name);
            break;
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);

    if (count > 1) {
        qsort(items, (size_t)count, sizeof(DirItem), cmp_dir_item);
    }

    for (int i = 0; i < count; ++i) {
        char child_rel[MAX_PATH * 2];
        if (rel_dir && rel_dir[0]) {
            snprintf(child_rel, sizeof(child_rel), "%s\\%s", rel_dir, items[i].name);
        } else {
            snprintf(child_rel, sizeof(child_rel), "%s", items[i].name);
        }
        tv_insert_node(g->h_tree, parent, items[i].name, child_rel, items[i].is_dir);
        free(items[i].name);
    }
}

static void refresh_workspace_tree(GuiState *g) {
    if (!g || !g->h_tree) return;
    SendMessageW(g->h_tree, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g->h_tree, TVM_DELETEITEM, 0, (LPARAM)TVI_ROOT);

    const char *cwd = g->session ? nt_session_cwd(g->session) : ".";
    const char *leaf = strrchr(cwd, '\\');
    const char *label = (leaf && leaf[1]) ? (leaf + 1) : cwd;
    HTREEITEM root = tv_insert_node(g->h_tree, TVI_ROOT, label, "", 0);
    if (root) {
        populate_tree_dir(g, root, "");
        SendMessageW(g->h_tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)root);
    }
    SendMessageW(g->h_tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g->h_tree, NULL, TRUE);
}

static void on_tree_expanding(GuiState *g, NMTREEVIEWW *tv) {
    if (!g || !tv || tv->action != TVE_EXPAND) return;
    HTREEITEM h_item = tv->itemNew.hItem;
    HTREEITEM h_child = (HTREEITEM)SendMessageW(g->h_tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)h_item);
    if (!h_child) return;

    TVITEMW ci;
    memset(&ci, 0, sizeof(ci));
    ci.mask = TVIF_PARAM;
    ci.hItem = h_child;
    if (!SendMessageW(g->h_tree, TVM_GETITEMW, 0, (LPARAM)&ci)) return;
    if (ci.lParam != 0) return; /* already populated */

    TVITEMW pi;
    memset(&pi, 0, sizeof(pi));
    pi.mask = TVIF_PARAM;
    pi.hItem = h_item;
    if (!SendMessageW(g->h_tree, TVM_GETITEMW, 0, (LPARAM)&pi)) return;
    const char *rel = (const char *)(intptr_t)pi.lParam;
    if (!rel || !rel[0]) return;

    SendMessageW(g->h_tree, TVM_DELETEITEM, 0, (LPARAM)h_child);
    populate_tree_dir(g, h_item, rel);
}

static void on_tree_dblclk(GuiState *g) {
    if (!g || !g->h_tree || !g->h_input) return;
    HTREEITEM h_sel = (HTREEITEM)SendMessageW(g->h_tree, TVM_GETNEXTITEM, TVGN_CARET, 0);
    if (!h_sel) return;
    TVITEMW item;
    memset(&item, 0, sizeof(item));
    item.mask = TVIF_PARAM;
    item.hItem = h_sel;
    if (!SendMessageW(g->h_tree, TVM_GETITEMW, 0, (LPARAM)&item)) return;
    const char *rel = (const char *)(intptr_t)item.lParam;
    if (!rel || !rel[0]) return;

    /* Skip folders on double-click so user can still expand them cleanly. */
    const char *cwd = g->session ? nt_session_cwd(g->session) : ".";
    char full[MAX_PATH * 2];
    snprintf(full, sizeof(full), "%s\\%s", cwd, rel);
    wchar_t *wf = nt_utf8_to_utf16(full);
    if (wf) {
        DWORD attr = GetFileAttributesW(wf);
        free(wf);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return;
        }
    }

    char ins[MAX_PATH * 2 + 4];
    snprintf(ins, sizeof(ins), "%s ", rel);
    wchar_t *wi = nt_utf8_to_utf16(ins);
    if (wi) {
        SendMessageW(g->h_input, EM_REPLACESEL, TRUE, (LPARAM)wi);
        free(wi);
        SetFocus(g->h_input);
    }
}

/* --- Agent callbacks (invoked on worker thread) --- */

static void gui_cb_text(NtColor color, const char *text, size_t len, void *ctx) {
    GuiState *g = (GuiState *)ctx;
    if (!g || !g->hwnd || !text || len == 0) return;
    char *dup = nt_strndup(text, len);
    if (dup && !PostMessageW(g->hwnd, WM_APP_APPEND, (WPARAM)color, (LPARAM)dup)) {
        free(dup);
    }
}

static void gui_cb_usage(const NtUsage *u, void *ctx) {
    GuiState *g = (GuiState *)ctx;
    if (!g || !g->hwnd || !u) return;
    GuiUsageMsg *um = (GuiUsageMsg *)calloc(1, sizeof(GuiUsageMsg));
    if (um) {
        um->last = *u;
        const NtUsage *tot = g->session ? nt_session_total_usage(g->session) : NULL;
        if (tot) um->total = *tot;
        if (!PostMessageW(g->hwnd, WM_APP_USAGE, 0, (LPARAM)um)) {
            free(um);
        }
    }
}

static NtApprovalReply gui_cb_ask_approval(const char *tool_name,
                                           const char *args_preview,
                                           const char *reason,
                                           void *ctx) {
    GuiState *g = (GuiState *)ctx;
    if (!g || !g->hwnd || !g->appr_done_event || !g->cancel_event ||
        InterlockedCompareExchange(&g->closing, 0, 0) != 0 ||
        InterlockedCompareExchange(&g->cancel_flag, 0, 0) != 0) {
        return NT_REPLY_NO;
    }
    ApprovalReq *req = (ApprovalReq *)calloc(1, sizeof(ApprovalReq));
    if (!req) return NT_REPLY_NO;
    req->tool_name = nt_strdup(tool_name ? tool_name : "");
    req->args_preview = nt_strdup(args_preview ? args_preview : "");
    req->reason = nt_strdup(reason ? reason : "");

    ResetEvent(g->appr_done_event);
    g->appr_reply = NT_REPLY_NO;
    if (!PostMessageW(g->hwnd, WM_APP_APPROVAL, 0, (LPARAM)req)) {
        free(req->tool_name);
        free(req->args_preview);
        free(req->reason);
        free(req);
        return NT_REPLY_NO;
    }

    HANDLE wait_handles[2] = { g->appr_done_event, g->cancel_event };
    DWORD wr = WaitForMultipleObjects(2, wait_handles, FALSE, INFINITE);
    if (wr == WAIT_OBJECT_0) {
        return g->appr_reply;
    }
    return NT_REPLY_NO;
}

static void gui_cb_mode_changed(NtApprovalMode mode, void *ctx) {
    GuiState *g = (GuiState *)ctx;
    if (!g || !g->hwnd) return;
    PostMessageW(g->hwnd, WM_APP_MODE, (WPARAM)mode, 0);
}

static void gui_cb_cwd_changed(const char *new_cwd, void *ctx) {
    (void)new_cwd;
    GuiState *g = (GuiState *)ctx;
    if (!g || !g->hwnd) return;
    PostMessageW(g->hwnd, WM_APP_CWD, 0, 0);
}

static void gui_cb_status(const char *status_text, void *ctx) {
    GuiState *g = (GuiState *)ctx;
    if (!g || !g->hwnd) return;
    char *dup = nt_strdup(status_text ? status_text : "Ready");
    if (dup && !PostMessageW(g->hwnd, WM_APP_STATUS, 0, (LPARAM)dup)) {
        free(dup);
    }
}

static int gui_cb_should_cancel(void *ctx) {
    GuiState *g = (GuiState *)ctx;
    if (!g) return 0;
    return InterlockedCompareExchange(&g->cancel_flag, 0, 0) != 0 ? 1 : 0;
}

/* --- Worker thread --- */

static DWORD WINAPI worker_thread_proc(LPVOID param) {
    WorkerTask *task = (WorkerTask *)param;
    GuiState *g = task->g;
    if (task->is_slash) {
        int want_exit = nt_session_handle_slash(g->session, task->text);
        free(task->text);
        free(task);
        PostMessageW(g->hwnd, WM_APP_TURN_DONE, (WPARAM)want_exit, 0);
        return 0;
    }

    nt_session_run_turn(g->session, task->text, 1);
    free(task->text);
    free(task);
    PostMessageW(g->hwnd, WM_APP_TURN_DONE, 0, 0);
    return 0;
}

static void start_worker(GuiState *g, const char *text, int is_slash) {
    if (!g || g->is_busy || !text || !text[0]) return;
    WorkerTask *task = (WorkerTask *)calloc(1, sizeof(WorkerTask));
    if (!task) return;
    task->g = g;
    task->is_slash = is_slash;
    task->text = nt_strdup(text);
    if (!task->text) {
        free(task);
        return;
    }

    InterlockedExchange(&g->cancel_flag, 0);
    if (g->cancel_event) ResetEvent(g->cancel_event);
    set_busy_ui(g, 1);
    set_status_text(g, is_slash ? "Running command..." : "Thinking...");

    DWORD tid = 0;
    g->h_worker = CreateThread(NULL, 0, worker_thread_proc, task, 0, &tid);
    if (!g->h_worker) {
        free(task->text);
        free(task);
        set_busy_ui(g, 0);
        set_status_text(g, "Ready");
        append_transcript_line(g, NT_COL_RED, "[ERROR] failed to create worker thread");
    }
}

static void send_prompt_from_input(GuiState *g) {
    if (!g || g->is_busy) return;
    char *raw = get_window_utf8(g->h_input);
    if (!raw) return;

    char *p = raw;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    size_t len = strlen(p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' || p[len - 1] == '\n')) {
        p[--len] = '\0';
    }
    if (len == 0) {
        free(raw);
        return;
    }

    SetWindowTextW(g->h_input, L"");

    if (p[0] == '/') {
        append_transcript_line(g, NT_COL_CYAN, "");
        char echo[512];
        snprintf(echo, sizeof(echo), "> %s", p);
        append_transcript_line(g, NT_COL_CYAN, echo);
        start_worker(g, p, 1);
    } else {
        append_transcript(g, NT_COL_CYAN, "\nYou> ");
        append_transcript_line(g, NT_COL_DEFAULT, p);
        start_worker(g, p, 0);
    }
    free(raw);
}

/* --- Modal approval dialog --- */

static LRESULT CALLBACK approval_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ApprovalState *as = (ApprovalState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_COMMAND: {
            if (!as) break;
            int id = LOWORD(wp);
            if (id == ID_APPR_YES)  { as->reply = NT_REPLY_YES; as->done = 1; return 0; }
            if (id == ID_APPR_TURN) { as->reply = NT_REPLY_ALLOW_TURN; as->done = 1; return 0; }
            if (id == ID_APPR_YOLO) { as->reply = NT_REPLY_YOLO; as->done = 1; return 0; }
            if (id == ID_APPR_NO || id == IDCANCEL) { as->reply = NT_REPLY_NO; as->done = 1; return 0; }
            break;
        }
        case WM_CLOSE:
            if (as) {
                as->reply = NT_REPLY_NO;
                as->done = 1;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static NtApprovalReply show_approval_dialog(GuiState *g, const ApprovalReq *req) {
    if (!g || !req ||
        InterlockedCompareExchange(&g->closing, 0, 0) != 0 ||
        InterlockedCompareExchange(&g->cancel_flag, 0, 0) != 0) {
        return NT_REPLY_NO;
    }

    ApprovalState as;
    as.reply = NT_REPLY_NO;
    as.done = 0;

    DWORD dlg_style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD dlg_ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 492, 264 };
    AdjustWindowRectEx(&wr, dlg_style, FALSE, dlg_ex);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(
        dlg_ex,
        NTCODE_APPROVAL_CLASS,
        L"NTcode - Approve Tool Call",
        dlg_style,
        0, 0, win_w, win_h,
        g->hwnd, NULL, g->hinst, &as);
    if (!dlg) return NT_REPLY_NO;

    char head[320];
    snprintf(head, sizeof(head), "Tool: %s\nReason: %s",
             req->tool_name ? req->tool_name : "?",
             (req->reason && req->reason[0]) ? req->reason : "requires confirmation");

    wchar_t *wh = nt_utf8_to_utf16(head);
    HWND h_head = CreateWindowExW(0, L"STATIC", wh ? wh : L"",
                                  WS_CHILD | WS_VISIBLE | SS_LEFT,
                                  14, 12, 464, 34, dlg, NULL, g->hinst, NULL);
    free(wh);
    SendMessageW(h_head, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    HWND h_lbl = CreateWindowExW(0, L"STATIC", L"Arguments:",
                                 WS_CHILD | WS_VISIBLE,
                                 14, 52, 120, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(h_lbl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    NtStrBuf args_crlf;
    nt_sb_init(&args_crlf);
    const char *ap = req->args_preview ? req->args_preview : "{}";
    nt_normalize_line_endings(ap, strlen(ap), 1, &args_crlf);
    wchar_t *wa = nt_utf8_to_utf16(args_crlf.data ? args_crlf.data : "{}");
    nt_sb_free(&args_crlf);

    HWND h_args = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wa ? wa : L"{}",
                                  WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                  14, 70, 464, 140, dlg, NULL, g->hinst, NULL);
    free(wa);
    SendMessageW(h_args, WM_SETFONT, (WPARAM)g->font_mono, TRUE);

    const wchar_t *btexts[4] = { L"&Yes", L"Allow &Turn", L"&YOLO", L"&No" };
    int bids[4] = { ID_APPR_YES, ID_APPR_TURN, ID_APPR_YOLO, ID_APPR_NO };
    int bx = 14;
    for (int i = 0; i < 4; ++i) {
        DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | ((i == 0) ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON);
        int bw = (i == 1) ? 100 : 88;
        HWND hb = CreateWindowExW(0, L"BUTTON", btexts[i], style,
                                  bx, 224, bw, 26, dlg, (HMENU)(intptr_t)bids[i], g->hinst, NULL);
        SendMessageW(hb, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
        bx += bw + 10;
    }

    center_on_owner(dlg, g->hwnd, win_w, win_h);
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(GetDlgItem(dlg, ID_APPR_NO));

    MSG msg;
    while (!as.done) {
        if (InterlockedCompareExchange(&g->closing, 0, 0) != 0 ||
            InterlockedCompareExchange(&g->cancel_flag, 0, 0) != 0) {
            as.reply = NT_REPLY_NO;
            as.done = 1;
            break;
        }
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) {
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            as.reply = NT_REPLY_NO;
            as.done = 1;
            break;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (IsWindow(g->hwnd)) {
        EnableWindow(g->hwnd, TRUE);
        SetActiveWindow(g->hwnd);
    }
    DestroyWindow(dlg);
    return as.reply;
}

/* --- Modal settings dialog --- */

static void settings_apply_to_cfg(SettingsState *ss) {
    char *bu = get_window_utf8(ss->h_base_url);
    char *ak = get_window_utf8(ss->h_api_key);
    char *md = get_window_utf8(ss->h_model);
    char *ef = get_window_utf8(ss->h_effort);

    if (bu) { snprintf(ss->cfg->base_url, sizeof(ss->cfg->base_url), "%s", bu); free(bu); }
    if (ak) {
        if (ak[0] != '\0' || strcmp(ak, ss->cfg->api_key) != 0) {
            ss->cfg->api_key_from_env = 0;
        }
        snprintf(ss->cfg->api_key, sizeof(ss->cfg->api_key), "%s", ak);
        free(ak);
    }
    if (md) { snprintf(ss->cfg->model, sizeof(ss->cfg->model), "%s", md); free(md); }
    if (ef) {
        if (nt_stricmp(ef, "(none)") == 0 || nt_stricmp(ef, "none") == 0) {
            ss->cfg->reasoning_effort[0] = '\0';
        } else {
            snprintf(ss->cfg->reasoning_effort, sizeof(ss->cfg->reasoning_effort), "%s", ef);
        }
        free(ef);
    }
    ss->cfg->trust_cwd = (SendMessageW(ss->h_trust, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
}

static LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SettingsState *ss = (SettingsState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_COMMAND: {
            if (!ss) break;
            int id = LOWORD(wp);
            if (id == ID_SET_SHOW_KEY) {
                int show = (SendMessageW(ss->h_show_key, BM_GETCHECK, 0, 0) == BST_CHECKED);
                SendMessageW(ss->h_api_key, EM_SETPASSWORDCHAR, (WPARAM)(show ? 0 : L'*'), 0);
                InvalidateRect(ss->h_api_key, NULL, TRUE);
                return 0;
            }
            if (id == ID_SET_SAVE) {
                settings_apply_to_cfg(ss);
                char gpath[MAX_PATH * 3];
                const char *path = "ntcode.json";
                if (ss->cfg->config_path[0]) {
                    path = ss->cfg->config_path;
                } else if (nt_install_get_global_config_path(gpath, sizeof(gpath)) == 0) {
                    path = gpath;
                }
                char err[256] = {0};
                if (nt_config_save_file(ss->cfg, path, err, sizeof(err)) == 0) {
                    snprintf(ss->cfg->config_path, sizeof(ss->cfg->config_path), "%s", path);
                    char okmsg[MAX_PATH * 3 + 32];
                    snprintf(okmsg, sizeof(okmsg), "Saved settings to %s", path);
                    wchar_t *wm = nt_utf8_to_utf16(okmsg);
                    MessageBoxW(hwnd, wm ? wm : L"Saved.", L"NTcode Settings", MB_OK | MB_ICONINFORMATION);
                    free(wm);
                    ss->ok_pressed = 1;
                } else {
                    wchar_t *we = nt_utf8_to_utf16(err[0] ? err : "Failed to save config.");
                    MessageBoxW(hwnd, we ? we : L"Save failed.", L"NTcode Settings", MB_OK | MB_ICONERROR);
                    free(we);
                }
                return 0;
            }
            if (id == ID_SET_OK) {
                settings_apply_to_cfg(ss);
                ss->ok_pressed = 1;
                ss->done = 1;
                return 0;
            }
            if (id == ID_SET_CANCEL || id == IDCANCEL) {
                ss->done = 1;
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (ss) ss->done = 1;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void show_settings_dialog(GuiState *g) {
    if (!g || g->is_busy) return;

    SettingsState ss;
    memset(&ss, 0, sizeof(ss));
    ss.cfg = g->cfg;

    DWORD dlg_style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD dlg_ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 464, 222 };
    AdjustWindowRectEx(&wr, dlg_style, FALSE, dlg_ex);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(
        dlg_ex,
        NTCODE_SETTINGS_CLASS,
        L"NTcode - Settings / Connection",
        dlg_style,
        0, 0, win_w, win_h,
        g->hwnd, NULL, g->hinst, &ss);
    if (!dlg) return;

    int y = 16;
    HWND hl;

    hl = CreateWindowExW(0, L"STATIC", L"Base URL:", WS_CHILD | WS_VISIBLE,
                         14, y + 3, 95, 18, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_base_url = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                    114, y, 336, 22, dlg, (HMENU)(intptr_t)ID_SET_BASE_URL, g->hinst, NULL);
    SendMessageW(ss.h_base_url, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_base_url, g->cfg->base_url);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"API Key:", WS_CHILD | WS_VISIBLE,
                         14, y + 3, 95, 18, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_api_key = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
                                   114, y, 274, 22, dlg, (HMENU)(intptr_t)ID_SET_API_KEY, g->hinst, NULL);
    SendMessageW(ss.h_api_key, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_api_key, g->cfg->api_key);
    ss.h_show_key = CreateWindowExW(0, L"BUTTON", L"Show",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    396, y + 2, 54, 18, dlg, (HMENU)(intptr_t)ID_SET_SHOW_KEY, g->hinst, NULL);
    SendMessageW(ss.h_show_key, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Model:", WS_CHILD | WS_VISIBLE,
                         14, y + 3, 95, 18, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_model = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                 114, y, 336, 22, dlg, (HMENU)(intptr_t)ID_SET_MODEL, g->hinst, NULL);
    SendMessageW(ss.h_model, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_model, g->cfg->model);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Reasoning Effort:", WS_CHILD | WS_VISIBLE,
                         14, y + 3, 95, 18, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_effort = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                  114, y, 140, 140, dlg, (HMENU)(intptr_t)ID_SET_EFFORT, g->hinst, NULL);
    SendMessageW(ss.h_effort, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    const wchar_t *efforts[5] = { L"(none)", L"low", L"medium", L"high", L"xhigh" };
    int esel = 0;
    for (int i = 0; i < 5; ++i) {
        SendMessageW(ss.h_effort, CB_ADDSTRING, 0, (LPARAM)efforts[i]);
    }
    if (nt_stricmp(g->cfg->reasoning_effort, "low") == 0) esel = 1;
    else if (nt_stricmp(g->cfg->reasoning_effort, "medium") == 0) esel = 2;
    else if (nt_stricmp(g->cfg->reasoning_effort, "high") == 0) esel = 3;
    else if (nt_stricmp(g->cfg->reasoning_effort, "xhigh") == 0) esel = 4;
    SendMessageW(ss.h_effort, CB_SETCURSEL, (WPARAM)esel, 0);
    y += 32;

    ss.h_trust = CreateWindowExW(0, L"BUTTON", L"Trust current directory (auto-allow edits inside CWD)",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 114, y, 336, 20, dlg, (HMENU)(intptr_t)ID_SET_TRUST_CWD, g->hinst, NULL);
    SendMessageW(ss.h_trust, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_trust, BM_SETCHECK, g->cfg->trust_cwd ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 42;

    HWND hb_save = CreateWindowExW(0, L"BUTTON", L"Save Config",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   14, y, 148, 26, dlg, (HMENU)(intptr_t)ID_SET_SAVE, g->hinst, NULL);
    SendMessageW(hb_save, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    HWND hb_ok = CreateWindowExW(0, L"BUTTON", L"&OK",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 278, y, 80, 26, dlg, (HMENU)(intptr_t)ID_SET_OK, g->hinst, NULL);
    SendMessageW(hb_ok, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    HWND hb_cancel = CreateWindowExW(0, L"BUTTON", L"&Cancel",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     368, y, 82, 26, dlg, (HMENU)(intptr_t)ID_SET_CANCEL, g->hinst, NULL);
    SendMessageW(hb_cancel, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    center_on_owner(dlg, g->hwnd, win_w, win_h);
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(ss.h_base_url);

    MSG msg;
    while (!ss.done) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) {
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            ss.done = 1;
            break;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(g->hwnd, TRUE);
    SetActiveWindow(g->hwnd);
    DestroyWindow(dlg);

    if (ss.ok_pressed) {
        if (g->session) nt_session_sync_base_cfg(g->session);
        sync_mode_ui(g);
    }
}

/* --- Modal Sessions / Resume dialog --- */

typedef struct SessionsDlgState {
    GuiState *g;
    HWND h_list;
    NtSessionSummary *items;
    size_t count;
    int action; /* 0=close, 1=resume, 2=new */
    char chosen_id[48];
    int done;
} SessionsDlgState;

static void lv_add_column(HWND h_lv, int idx, const wchar_t *text, int width) {
    LVCOLUMNW col;
    memset(&col, 0, sizeof(col));
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    col.cx = width;
    col.pszText = (LPWSTR)text;
    col.iSubItem = idx;
    SendMessageW(h_lv, LVM_INSERTCOLUMNW, (WPARAM)idx, (LPARAM)&col);
}

static void lv_set_subitem_utf8(HWND h_lv, int row, int col, const char *utf8) {
    wchar_t *w = nt_utf8_to_utf16(utf8 ? utf8 : "");
    if (!w) return;
    LVITEMW lvi;
    memset(&lvi, 0, sizeof(lvi));
    lvi.iSubItem = col;
    lvi.pszText = w;
    SendMessageW(h_lv, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&lvi);
    free(w);
}

static int lv_get_selected_index(HWND h_lv) {
    return (int)SendMessageW(h_lv, LVM_GETNEXTITEM, (WPARAM)-1, (LPARAM)LVNI_SELECTED);
}

static void sessions_pick_selected(SessionsDlgState *ss) {
    int idx = lv_get_selected_index(ss->h_list);
    if (idx < 0 || (size_t)idx >= ss->count) return;
    snprintf(ss->chosen_id, sizeof(ss->chosen_id), "%s", ss->items[idx].id);
    ss->action = 1;
    ss->done = 1;
}

static LRESULT CALLBACK sessions_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SessionsDlgState *ss = (SessionsDlgState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_NOTIFY: {
            if (!ss) break;
            NMHDR *nh = (NMHDR *)lp;
            if (nh && nh->idFrom == ID_SESS_LIST && nh->code == NM_DBLCLK) {
                sessions_pick_selected(ss);
                return 0;
            }
            break;
        }
        case WM_COMMAND: {
            if (!ss) break;
            int id = LOWORD(wp);
            if (id == ID_SESS_RESUME) {
                sessions_pick_selected(ss);
                return 0;
            }
            if (id == ID_SESS_NEW) {
                ss->action = 2;
                ss->done = 1;
                return 0;
            }
            if (id == ID_SESS_CLOSE || id == IDCANCEL) {
                ss->action = 0;
                ss->done = 1;
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (ss) {
                ss->action = 0;
                ss->done = 1;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void show_sessions_dialog(GuiState *g) {
    if (!g || g->is_busy || !g->session) return;
    NtStore *store = nt_session_store(g->session);
    if (!store) {
        MessageBoxW(g->hwnd, L"SQLite session store is unavailable.", L"NTcode Sessions", MB_OK | MB_ICONWARNING);
        return;
    }

    SessionsDlgState ss;
    memset(&ss, 0, sizeof(ss));
    ss.g = g;
    nt_store_list_sessions(store, &ss.items, &ss.count, 50);

    DWORD dlg_style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD dlg_ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 560, 340 };
    AdjustWindowRectEx(&wr, dlg_style, FALSE, dlg_ex);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(dlg_ex, NTCODE_SESSIONS_CLASS, L"NTcode - Sessions / Resume",
                               dlg_style, 0, 0, win_w, win_h, g->hwnd, NULL, g->hinst, &ss);
    if (!dlg) {
        free(ss.items);
        return;
    }

    HWND h_lbl = CreateWindowExW(0, L"STATIC", L"Saved sessions in current workspace (.ntcode\\ntcode.db):",
                                 WS_CHILD | WS_VISIBLE, 12, 10, 536, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(h_lbl, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    ss.h_list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                12, 30, 536, 258, dlg, (HMENU)(intptr_t)ID_SESS_LIST, g->hinst, NULL);
    SendMessageW(ss.h_list, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                 (LPARAM)(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES));

    lv_add_column(ss.h_list, 0, L"Date", 112);
    lv_add_column(ss.h_list, 1, L"Msgs", 44);
    lv_add_column(ss.h_list, 2, L"Model", 142);
    lv_add_column(ss.h_list, 3, L"First Prompt", 230);

    for (size_t i = 0; i < ss.count; ++i) {
        time_t t = (time_t)ss.items[i].created_at;
        struct tm *tmv = localtime(&t);
        char dt[32] = "unknown";
        if (tmv) strftime(dt, sizeof(dt), "%Y-%m-%d %H:%M", tmv);
        wchar_t *wdt = nt_utf8_to_utf16(dt);
        LVITEMW lvi;
        memset(&lvi, 0, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = (int)i;
        lvi.pszText = wdt ? wdt : L"";
        SendMessageW(ss.h_list, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
        free(wdt);

        char mbuf[24];
        snprintf(mbuf, sizeof(mbuf), "%d", ss.items[i].message_count);
        lv_set_subitem_utf8(ss.h_list, (int)i, 1, mbuf);
        lv_set_subitem_utf8(ss.h_list, (int)i, 2, ss.items[i].model);
        lv_set_subitem_utf8(ss.h_list, (int)i, 3,
                            ss.items[i].preview[0] ? ss.items[i].preview : "(empty)");
    }
    if (ss.count > 0) {
        LVITEMW sel;
        memset(&sel, 0, sizeof(sel));
        sel.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        sel.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(ss.h_list, LVM_SETITEMSTATE, 0, (LPARAM)&sel);
    }

    HWND hb_res = CreateWindowExW(0, L"BUTTON", L"&Resume Session",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                  12, 300, 120, 26, dlg, (HMENU)(intptr_t)ID_SESS_RESUME, g->hinst, NULL);
    HWND hb_new = CreateWindowExW(0, L"BUTTON", L"&New Session",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  140, 300, 108, 26, dlg, (HMENU)(intptr_t)ID_SESS_NEW, g->hinst, NULL);
    HWND hb_cls = CreateWindowExW(0, L"BUTTON", L"&Close",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  468, 300, 80, 26, dlg, (HMENU)(intptr_t)ID_SESS_CLOSE, g->hinst, NULL);
    SendMessageW(hb_res, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_new, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_cls, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (ss.count == 0) EnableWindow(hb_res, FALSE);

    center_on_owner(dlg, g->hwnd, win_w, win_h);
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(ss.h_list);

    MSG msg;
    while (!ss.done) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) break;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            ss.action = 0;
            ss.done = 1;
            break;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(g->hwnd, TRUE);
    SetActiveWindow(g->hwnd);
    DestroyWindow(dlg);
    free(ss.items);

    if (ss.action == 1 && ss.chosen_id[0]) {
        nt_sb_clear(&g->transcript_log);
        SetWindowTextW(g->h_transcript, L"");
        char err[256] = {0};
        if (nt_session_resume(g->session, ss.chosen_id, err, sizeof(err)) != 0) {
            append_transcript_line(g, NT_COL_RED, err[0] ? err : "[ERROR] failed to resume session");
        }
        sync_mode_ui(g);
    } else if (ss.action == 2) {
        nt_session_new(g->session);
        nt_sb_clear(&g->transcript_log);
        SetWindowTextW(g->h_transcript, L"");
        print_welcome_banner(g);
        sync_mode_ui(g);
    }
}

/* --- Modal Undo / Mutations Diff Inspector dialog --- */

typedef struct InspectorDlgState {
    GuiState *g;
    HWND h_all;
    HWND h_list;
    HWND h_diff;
    HWND h_btn_restore;
    HWND h_btn_undo_turn;
    NtMutationInfo *items;
    size_t count;
    int done;
} InspectorDlgState;

static void inspector_show_diff(InspectorDlgState *is, int row) {
    if (!is || !is->h_diff) return;
    if (row < 0 || (size_t)row >= is->count) {
        SetWindowTextW(is->h_diff, L"Select a mutation above to inspect its backup diff.");
        EnableWindow(is->h_btn_restore, FALSE);
        EnableWindow(is->h_btn_undo_turn, FALSE);
        return;
    }

    EnableWindow(is->h_btn_restore, TRUE);
    EnableWindow(is->h_btn_undo_turn, TRUE);

    NtStore *store = nt_session_store(is->g->session);
    if (!store) return;

    NtMutationInfo mi;
    void *blob = NULL;
    size_t blob_len = 0;
    if (nt_store_get_mutation_before_blob(store, is->items[row].id, &mi, &blob, &blob_len) != 0) {
        SetWindowTextW(is->h_diff, L"(failed to load backup snapshot from SQLite)");
        return;
    }

    NtStrBuf text;
    nt_sb_init(&text);
    if (strncmp(mi.kind, "reg_", 4) == 0) {
        nt_diff_format_reg_snapshot(mi.target_path, mi.before_existed, (const char *)blob, &text);
    } else if (mi.before_existed && !mi.has_before_blob) {
        nt_sb_appendf(&text, "File: %s\n\n[backup blob unavailable or exceeded 4 MB backup cap]\n",
                      mi.target_path);
    } else {
        unsigned char *cur_data = NULL;
        size_t cur_len = 0;
        int cur_existed = (nt_fs_read_raw(mi.target_path, &cur_data, &cur_len) == 0) ? 1 : 0;
        nt_diff_unified(mi.target_path,
                        (const char *)blob, blob_len, mi.before_existed,
                        (const char *)cur_data, cur_len, cur_existed,
                        3, &text);
        free(cur_data);
    }
    free(blob);

    NtStrBuf crlf;
    nt_sb_init(&crlf);
    nt_normalize_line_endings(text.data ? text.data : "", text.len, 1, &crlf);
    nt_sb_free(&text);
    set_window_utf8(is->h_diff, crlf.data ? crlf.data : "");
    nt_sb_free(&crlf);
}

static void inspector_reload(InspectorDlgState *is) {
    if (!is || !is->h_list) return;
    free(is->items);
    is->items = NULL;
    is->count = 0;

    NtStore *store = nt_session_store(is->g->session);
    if (!store) return;

    int show_all = (SendMessageW(is->h_all, BM_GETCHECK, 0, 0) == BST_CHECKED);
    const char *sid = show_all ? NULL : nt_session_id(is->g->session);
    nt_store_list_mutations(store, sid, &is->items, &is->count);

    SendMessageW(is->h_list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(is->h_list, LVM_DELETEALLITEMS, 0, 0);
    for (size_t i = 0; i < is->count; ++i) {
        char tbuf[24];
        snprintf(tbuf, sizeof(tbuf), "%d", is->items[i].turn_id);
        wchar_t *wt = nt_utf8_to_utf16(tbuf);
        LVITEMW lvi;
        memset(&lvi, 0, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = (int)i;
        lvi.pszText = wt ? wt : L"";
        SendMessageW(is->h_list, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
        free(wt);

        lv_set_subitem_utf8(is->h_list, (int)i, 1, is->items[i].kind);
        lv_set_subitem_utf8(is->h_list, (int)i, 2, is->items[i].target_path);

        char bbuf[48];
        if (!is->items[i].before_existed) {
            snprintf(bbuf, sizeof(bbuf), "(new)");
        } else if (!is->items[i].has_before_blob) {
            snprintf(bbuf, sizeof(bbuf), "(no blob)");
        } else if (strncmp(is->items[i].kind, "reg_", 4) == 0) {
            snprintf(bbuf, sizeof(bbuf), "(snapshot)");
        } else {
            snprintf(bbuf, sizeof(bbuf), "%lu B", (unsigned long)is->items[i].before_size);
        }
        lv_set_subitem_utf8(is->h_list, (int)i, 3, bbuf);
    }
    SendMessageW(is->h_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(is->h_list, NULL, TRUE);

    if (is->count > 0) {
        LVITEMW sel;
        memset(&sel, 0, sizeof(sel));
        sel.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        sel.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(is->h_list, LVM_SETITEMSTATE, 0, (LPARAM)&sel);
        inspector_show_diff(is, 0);
    } else {
        inspector_show_diff(is, -1);
    }
}

static LRESULT CALLBACK inspector_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    InspectorDlgState *is = (InspectorDlgState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_NOTIFY: {
            if (!is) break;
            NMHDR *nh = (NMHDR *)lp;
            if (nh && nh->idFrom == ID_INSP_LIST && nh->code == LVN_ITEMCHANGED) {
                NMLISTVIEW *nmlv = (NMLISTVIEW *)lp;
                if ((nmlv->uNewState & LVIS_SELECTED) && !(nmlv->uOldState & LVIS_SELECTED)) {
                    inspector_show_diff(is, nmlv->iItem);
                }
                return 0;
            }
            break;
        }
        case WM_COMMAND: {
            if (!is) break;
            int id = LOWORD(wp);
            if (id == ID_INSP_ALL || id == ID_INSP_REFRESH) {
                inspector_reload(is);
                return 0;
            }
            if (id == ID_INSP_RESTORE) {
                int row = lv_get_selected_index(is->h_list);
                if (row >= 0 && (size_t)row < is->count) {
                    char sum[512] = {0};
                    int rc = nt_session_restore_mutation_by_id(is->g->session, is->items[row].id, sum, sizeof(sum));
                    append_transcript_line(is->g, rc == 0 ? NT_COL_GREEN : NT_COL_RED,
                                           sum[0] ? sum : "Restore failed.");
                    refresh_workspace_tree(is->g);
                    inspector_reload(is);
                }
                return 0;
            }
            if (id == ID_INSP_UNDO_TURN) {
                int row = lv_get_selected_index(is->h_list);
                if (row >= 0 && (size_t)row < is->count) {
                    char sum[1024] = {0};
                    int rc = nt_session_undo_turn_id(is->g->session,
                                                     is->items[row].session_id,
                                                     is->items[row].turn_id,
                                                     sum, sizeof(sum));
                    append_transcript_line(is->g, rc == 0 ? NT_COL_GREEN : NT_COL_RED,
                                           sum[0] ? sum : "Nothing to undo.");
                    refresh_workspace_tree(is->g);
                    inspector_reload(is);
                }
                return 0;
            }
            if (id == ID_INSP_CLOSE || id == IDCANCEL) {
                is->done = 1;
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (is) is->done = 1;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void show_inspector_dialog(GuiState *g) {
    if (!g || g->is_busy || !g->session) return;
    NtStore *store = nt_session_store(g->session);
    if (!store) {
        MessageBoxW(g->hwnd, L"SQLite undo store is unavailable.", L"NTcode Undo Inspector", MB_OK | MB_ICONWARNING);
        return;
    }

    InspectorDlgState is;
    memset(&is, 0, sizeof(is));
    is.g = g;

    DWORD dlg_style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD dlg_ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 660, 470 };
    AdjustWindowRectEx(&wr, dlg_style, FALSE, dlg_ex);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(dlg_ex, NTCODE_INSPECTOR_CLASS, L"NTcode - Undo / Mutations Inspector",
                               dlg_style, 0, 0, win_w, win_h, g->hwnd, NULL, g->hinst, &is);
    if (!dlg) return;

    HWND h_lbl = CreateWindowExW(0, L"STATIC", L"Recorded file & Registry mutations (newest first):",
                                 WS_CHILD | WS_VISIBLE, 12, 11, 360, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(h_lbl, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    is.h_all = CreateWindowExW(0, L"BUTTON", L"Show all workspace sessions",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                               458, 9, 190, 20, dlg, (HMENU)(intptr_t)ID_INSP_ALL, g->hinst, NULL);
    SendMessageW(is.h_all, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    /* Default to showing all workspace sessions when current session has no mutations yet. */
    if (nt_store_undo_turn_count(store, nt_session_id(g->session)) == 0) {
        SendMessageW(is.h_all, BM_SETCHECK, BST_CHECKED, 0);
    }

    is.h_list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                12, 32, 636, 168, dlg, (HMENU)(intptr_t)ID_INSP_LIST, g->hinst, NULL);
    SendMessageW(is.h_list, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(is.h_list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                 (LPARAM)(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES));
    lv_add_column(is.h_list, 0, L"Turn", 48);
    lv_add_column(is.h_list, 1, L"Kind", 82);
    lv_add_column(is.h_list, 2, L"Target", 408);
    lv_add_column(is.h_list, 3, L"Before", 90);

    HWND h_dlbl = CreateWindowExW(0, L"STATIC", L"Unified diff (SQLite backup vs. current state on disk):",
                                  WS_CHILD | WS_VISIBLE, 12, 208, 420, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(h_dlbl, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    is.h_diff = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL |
                                ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                                12, 226, 636, 198, dlg, (HMENU)(intptr_t)ID_INSP_DIFF, g->hinst, NULL);
    SendMessageW(is.h_diff, WM_SETFONT, (WPARAM)g->font_mono, TRUE);
    SendMessageW(is.h_diff, EM_LIMITTEXT, (WPARAM)(1024 * 1024), 0);

    is.h_btn_restore = CreateWindowExW(0, L"BUTTON", L"&Restore Selected",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                       12, 434, 124, 26, dlg, (HMENU)(intptr_t)ID_INSP_RESTORE, g->hinst, NULL);
    is.h_btn_undo_turn = CreateWindowExW(0, L"BUTTON", L"Undo Entire &Turn",
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                         144, 434, 124, 26, dlg, (HMENU)(intptr_t)ID_INSP_UNDO_TURN, g->hinst, NULL);
    HWND hb_ref = CreateWindowExW(0, L"BUTTON", L"&Refresh",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  276, 434, 82, 26, dlg, (HMENU)(intptr_t)ID_INSP_REFRESH, g->hinst, NULL);
    HWND hb_cls = CreateWindowExW(0, L"BUTTON", L"&Close",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                  568, 434, 80, 26, dlg, (HMENU)(intptr_t)ID_INSP_CLOSE, g->hinst, NULL);
    SendMessageW(is.h_btn_restore, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(is.h_btn_undo_turn, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_ref, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_cls, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    inspector_reload(&is);

    center_on_owner(dlg, g->hwnd, win_w, win_h);
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(is.h_list);

    MSG msg;
    while (!is.done) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) break;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            is.done = 1;
            break;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(g->hwnd, TRUE);
    SetActiveWindow(g->hwnd);
    DestroyWindow(dlg);
    free(is.items);
}

static void save_workspace_config_action(GuiState *g) {
    if (!g || g->is_busy) return;
    const char *ws_path = ".ntcode\\workspace.json";
    char err[256] = {0};
    if (nt_config_save_workspace(g->cfg, ws_path, err, sizeof(err)) == 0) {
        snprintf(g->cfg->workspace_config_path, sizeof(g->cfg->workspace_config_path), "%s", ws_path);
        char msg[320];
        snprintf(msg, sizeof(msg), "Saved workspace overrides (no API key) to %s", ws_path);
        append_transcript_line(g, NT_COL_GREEN, msg);
        wchar_t *wm = nt_utf8_to_utf16(msg);
        MessageBoxW(g->hwnd, wm ? wm : L"Saved.", L"NTcode Workspace Config", MB_OK | MB_ICONINFORMATION);
        free(wm);
    } else {
        wchar_t *we = nt_utf8_to_utf16(err[0] ? err : "Failed to save workspace config.");
        MessageBoxW(g->hwnd, we ? we : L"Save failed.", L"NTcode Workspace Config", MB_OK | MB_ICONERROR);
        free(we);
    }
}

/* --- File actions --- */

static void save_transcript(GuiState *g) {
    if (!g) return;
    nt_fs_mkdirs(".ntcode");
    char path[128];
    snprintf(path, sizeof(path), ".ntcode\\transcript_%lu.txt", (unsigned long)time(NULL));
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return;

    HANDLE h = CreateFileW(wp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wp);
    if (h == INVALID_HANDLE_VALUE) {
        append_transcript_line(g, NT_COL_RED, "[ERROR] failed to save transcript file.");
        return;
    }
    DWORD written = 0;
    if (g->transcript_log.data && g->transcript_log.len > 0) {
        WriteFile(h, g->transcript_log.data, (DWORD)g->transcript_log.len, &written, NULL);
    }
    CloseHandle(h);

    char msg[192];
    snprintf(msg, sizeof(msg), "Saved transcript to %s (%lu bytes)", path, (unsigned long)written);
    append_transcript_line(g, NT_COL_GREEN, msg);
}

static void open_config_in_notepad(GuiState *g) {
    if (!g) return;
    char gpath[MAX_PATH * 3];
    const char *path = "ntcode.json";
    if (g->cfg->config_path[0]) {
        path = g->cfg->config_path;
    } else if (nt_install_get_global_config_path(gpath, sizeof(gpath)) == 0) {
        path = gpath;
    }
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return;
    if (GetFileAttributesW(wp) == INVALID_FILE_ATTRIBUTES) {
        const char *sep = strrchr(path, '\\');
        if (sep && sep > path) {
            char *pdir = nt_strndup(path, (size_t)(sep - path));
            if (pdir) {
                nt_fs_mkdirs(pdir);
                free(pdir);
            }
        }
        char err[256] = {0};
        nt_config_write_starter(path, err, sizeof(err));
    }
    wchar_t cmd[640];
    _snwprintf(cmd, 639, L"notepad.exe \"%s\"", wp);
    cmd[639] = L'\0';
    free(wp);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    } else {
        append_transcript_line(g, NT_COL_RED, "[ERROR] failed to launch notepad.exe");
    }
}

static void do_undo_action(GuiState *g) {
    if (!g || g->is_busy || !g->session) return;
    char sum[512];
    int rc = nt_session_undo(g->session, sum, sizeof(sum));
    append_transcript_line(g, rc == 0 ? NT_COL_GREEN : NT_COL_RED,
                           sum[0] ? sum : "Nothing to undo.");
    refresh_workspace_tree(g);
}

static int CALLBACK ws_browse_cb(HWND hwnd, UINT msg, LPARAM lp, LPARAM data) {
    (void)lp;
    if (msg == BFFM_INITIALIZED && data) {
        SendMessageW(hwnd, BFFM_SETSELECTIONW, (WPARAM)TRUE, data);
    }
    return 0;
}

static void pick_and_switch_workspace(GuiState *g) {
    if (!g || g->is_busy || !g->session) return;

    const char *cur_cwd = nt_session_cwd(g->session);
    wchar_t *wcur = nt_utf8_to_utf16(cur_cwd ? cur_cwd : "");

    HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_coinit = (hr_co == S_OK || hr_co == S_FALSE);

    BROWSEINFOW bi;
    memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = g->hwnd;
    bi.lpszTitle = L"Select workspace folder for NTcode:";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    bi.lpfn = ws_browse_cb;
    bi.lParam = (LPARAM)wcur;

    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    wchar_t wpicked[MAX_PATH];
    memset(wpicked, 0, sizeof(wpicked));
    BOOL got = FALSE;
    if (pidl) {
        got = SHGetPathFromIDListW(pidl, wpicked);
        CoTaskMemFree(pidl);
    }

    if (did_coinit) CoUninitialize();
    free(wcur);

    if (!got || !wpicked[0]) return;

    char *picked_u = nt_utf16_to_utf8(wpicked);
    if (!picked_u) return;

    char err[256] = {0};
    if (nt_session_set_cwd(g->session, picked_u, err, sizeof(err)) == 0) {
        char msg[MAX_PATH * 3 + 64];
        snprintf(msg, sizeof(msg), "\n--- Workspace: %s (conversation reset) ---",
                 nt_session_cwd(g->session));
        append_transcript_line(g, NT_COL_CYAN, msg);
        sync_mode_ui(g);
        refresh_workspace_tree(g);
        update_title(g);
    } else {
        append_transcript_line(g, NT_COL_RED, err[0] ? err : "[ERROR] failed to open workspace folder");
    }
    free(picked_u);
}

static void do_clear_action(GuiState *g) {
    if (!g || g->is_busy || !g->session) return;
    nt_session_clear(g->session);
    nt_sb_clear(&g->transcript_log);
    SetWindowTextW(g->h_transcript, L"");
    append_transcript_line(g, NT_COL_GREEN, "Conversation cleared.");
}

/* --- Subclassed input box (Ctrl+Enter sends) --- */

static LRESULT CALLBACK input_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GuiState *g = g_state;
    if (!g) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_KEYDOWN && wp == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000)) {
        send_prompt_from_input(g);
        return 0;
    }
    if (msg == WM_CHAR && (wp == '\r' || wp == '\n') && (GetKeyState(VK_CONTROL) & 0x8000)) {
        return 0; /* swallow Ctrl+Enter newline & beep */
    }
    return CallWindowProcW(g->orig_input_proc, hwnd, msg, wp, lp);
}

/* --- Menu bar --- */

static HMENU build_menu_bar(void) {
    HMENU mbar = CreateMenu();

    HMENU m_file = CreatePopupMenu();
    AppendMenuW(m_file, MF_STRING, IDM_FILE_OPEN_WORKSPACE, L"Open &Workspace Folder...");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SESSIONS, L"S&essions / Resume...");
    AppendMenuW(m_file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SETTINGS, L"&Settings / Connection...");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SAVE_WS_CONFIG, L"Save Workspace &Overrides...");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SETUP, L"Run Setup &Wizard...");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_OPEN_CONFIG, L"&Open Config in Notepad");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_SAVE_TRANSCRIPT, L"Save &Transcript");
    AppendMenuW(m_file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_file, MF_STRING, IDM_FILE_HIDE_TRAY, L"Minimize to &Tray");
    AppendMenuW(m_file, MF_STRING, IDM_FILE_EXIT, L"E&xit");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_file, L"&File");

    HMENU m_mode = CreatePopupMenu();
    AppendMenuW(m_mode, MF_STRING, IDM_MODE_AUDIT, L"&Audit (read-only)");
    AppendMenuW(m_mode, MF_STRING, IDM_MODE_CONFIRM, L"&Confirm (ask on mutations)");
    AppendMenuW(m_mode, MF_STRING, IDM_MODE_YOLO, L"&YOLO (auto-approve + /undo)");
    AppendMenuW(m_mode, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_mode, MF_STRING, IDM_MODE_TRUST_CWD, L"&Trust Current Directory");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_mode, L"&Mode");

    HMENU m_tools = CreatePopupMenu();
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_UNDO, L"&Undo Last Turn");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_INSPECTOR, L"Undo / &Mutations Inspector...");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_COMPACT, L"C&ompact Conversation (/compact)");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_CLEAR, L"&Clear Conversation");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_THINKING, L"Show &Thinking Tokens");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_TOKENS, L"Show Token &Lines");
    AppendMenuW(m_tools, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_CAPS, L"&System Capabilities (/caps)");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_REFRESH, L"&Refresh Workspace Tree");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_tools, L"&Tools");

    HMENU m_help = CreatePopupMenu();
    AppendMenuW(m_help, MF_STRING, IDM_HELP_COMMANDS, L"&Slash Commands (/help)");
    AppendMenuW(m_help, MF_STRING, IDM_HELP_ABOUT, L"&About NTcode...");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_help, L"&Help");

    return mbar;
}

/* --- Layout --- */

static void layout_controls(GuiState *g, int cw, int ch) {
    if (!g || !g->h_status) return;
    SendMessageW(g->h_status, WM_SIZE, 0, 0);

    RECT sr;
    GetWindowRect(g->h_status, &sr);
    int sh = sr.bottom - sr.top;

    /* Status bar 4 parts */
    int w0 = (cw * 24) / 100; if (w0 < 140) w0 = 140;
    int w1 = (cw * 28) / 100; if (w1 < 140) w1 = 140;
    int w2 = 104;
    int parts[4] = { w0, w0 + w1, w0 + w1 + w2, -1 };
    SendMessageW(g->h_status, SB_SETPARTS, 4, (LPARAM)parts);

    int pad = 8;
    int split_gap = 10;
    int side_w = g->side_w;
    if (side_w < 140) side_w = 140;
    if (cw > 420 && side_w > cw - 260) side_w = cw - 260;
    int usable_h = ch - sh;
    if (usable_h < 200) usable_h = 200;

    /* Left sidebar */
    MoveWindow(g->h_lbl_ws, pad, pad + 1, (side_w > 60) ? (side_w - 58) : side_w, 16, TRUE);
    MoveWindow(g->h_btn_open_ws, pad + side_w - 54, pad - 2, 54, 20, TRUE);

    int btn_h = 24;
    int btn_w = (side_w - 6) / 2;
    int bottom_row2_y = usable_h - pad - btn_h;
    int bottom_row1_y = bottom_row2_y - 6 - btn_h;
    int mode_y = bottom_row1_y - 8 - 22;
    int tree_y = pad + 21;
    int tree_h = mode_y - 8 - tree_y;
    if (tree_h < 60) tree_h = 60;

    MoveWindow(g->h_tree, pad, tree_y, side_w, tree_h, TRUE);
    MoveWindow(g->h_lbl_mode, pad, mode_y + 4, 40, 16, TRUE);
    MoveWindow(g->h_mode_combo, pad + 42, mode_y, side_w - 42, 120, TRUE);

    MoveWindow(g->h_btn_undo, pad, bottom_row1_y, btn_w, btn_h, TRUE);
    MoveWindow(g->h_btn_clear, pad + btn_w + 6, bottom_row1_y, btn_w, btn_h, TRUE);
    MoveWindow(g->h_btn_refresh, pad, bottom_row2_y, btn_w, btn_h, TRUE);
    MoveWindow(g->h_btn_caps, pad + btn_w + 6, bottom_row2_y, btn_w, btn_h, TRUE);

    /* Vertical etched splitter grip */
    int split_x = pad + side_w + (split_gap / 2) - 1;
    MoveWindow(g->h_splitter, split_x, pad, 2, usable_h - (pad * 2), TRUE);

    /* Right main pane */
    int rx = pad + side_w + split_gap;
    int rw = cw - rx - pad;
    if (rw < 200) rw = 200;

    int input_h = 74;
    int send_w = 78;
    int input_y = usable_h - pad - input_h;
    int prompt_lbl_y = input_y - 18;
    int trans_y = pad + 18;
    int trans_h = prompt_lbl_y - 6 - trans_y;
    if (trans_h < 80) trans_h = 80;

    MoveWindow(g->h_lbl_transcript, rx, pad, rw, 16, TRUE);
    MoveWindow(g->h_transcript, rx, trans_y, rw, trans_h, TRUE);
    MoveWindow(g->h_lbl_prompt, rx, prompt_lbl_y, rw - send_w - 6, 16, TRUE);
    MoveWindow(g->h_input, rx, input_y, rw - send_w - 6, input_h, TRUE);

    int bx = rx + rw - send_w;
    MoveWindow(g->h_btn_send, bx, input_y, send_w, 34, TRUE);
    MoveWindow(g->h_btn_stop, bx, input_y + 40, send_w, 34, TRUE);

    update_status_bar(g);
}

static int point_in_splitter(GuiState *g, int x, int y) {
    if (!g || !g->hwnd) return 0;
    RECT cr;
    GetClientRect(g->hwnd, &cr);
    RECT sr;
    GetWindowRect(g->h_status, &sr);
    int sh = sr.bottom - sr.top;
    int pad = 8;
    int x0 = pad + g->side_w;
    int x1 = x0 + 10;
    int y0 = pad;
    int y1 = (cr.bottom - sh) - pad;
    return (x >= x0 && x <= x1 && y >= y0 && y <= y1);
}

static void show_tray_menu(GuiState *g) {
    POINT pt;
    GetCursorPos(&pt);
    HMENU pm = CreatePopupMenu();
    AppendMenuW(pm, MF_STRING, IDM_TRAY_SHOW, IsWindowVisible(g->hwnd) ? L"&Hide Window" : L"&Show Window");
    AppendMenuW(pm, MF_STRING | (g->is_busy ? MF_GRAYED : MF_ENABLED), IDM_TRAY_UNDO, L"&Undo Last Turn");
    AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
    AppendMenuW(pm, MF_STRING, IDM_TRAY_EXIT, L"E&xit");

    /* KB135788: ensure popup menu dismisses properly on click-outside */
    SetForegroundWindow(g->hwnd);
    TrackPopupMenu(pm, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g->hwnd, NULL);
    PostMessageW(g->hwnd, WM_NULL, 0, 0);
    DestroyMenu(pm);
}

static void restore_from_tray(GuiState *g) {
    ShowWindow(g->hwnd, SW_SHOW);
    if (IsIconic(g->hwnd)) ShowWindow(g->hwnd, SW_RESTORE);
    SetForegroundWindow(g->hwnd);
}

static void request_exit(GuiState *g) {
    if (!g) return;
    if (g->is_busy) {
        InterlockedExchange(&g->closing, 1);
        InterlockedExchange(&g->cancel_flag, 1);
        if (g->cancel_event) SetEvent(g->cancel_event);
        set_status_text(g, "Stopping...");
        EnableWindow(g->h_btn_stop, FALSE);
        return;
    }
    DestroyWindow(g->hwnd);
}

static void print_welcome_banner(GuiState *g) {
    char line[512];
    snprintf(line, sizeof(line), "NTcode %s  |  %s",
             nt_session_version(), g->caps ? g->caps->os_name : "Windows");
    append_transcript_line(g, NT_COL_CYAN, line);

    snprintf(line, sizeof(line), "CWD:   %s", g->session ? nt_session_cwd(g->session) : ".");
    append_transcript_line(g, NT_COL_DIM, line);

    snprintf(line, sizeof(line), "Model: %s  |  Mode: %s  |  Ctrl+Enter to send",
             g->cfg->model[0] ? g->cfg->model : "(none)",
             nt_config_mode_name(g->cfg->approval_mode));
    append_transcript_line(g, NT_COL_DIM, line);

    if (!g->cfg->api_key[0]) {
        append_transcript_line(g, NT_COL_YELLOW,
            "\n[tip] No API key configured yet. Use File -> Settings / Connection... "
            "or edit Documents\\NTcode\\config.json (for local Ollama/llama.cpp you can leave it blank).");
    }
    append_transcript_line(g, NT_COL_DEFAULT, "");
}

/* --- Main Window Procedure --- */

static void create_main_controls(GuiState *g) {
    g->h_lbl_ws = CreateWindowExW(0, L"STATIC", L"Workspace",
                                  WS_CHILD | WS_VISIBLE,
                                  0, 0, 100, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_WORKSPACE, g->hinst, NULL);
    SendMessageW(g->h_lbl_ws, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    g->h_btn_open_ws = CreateWindowExW(0, L"BUTTON", L"Open...",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                       0, 0, 54, 20, g->hwnd, (HMENU)(intptr_t)ID_BTN_OPEN_WS, g->hinst, NULL);
    SendMessageW(g->h_btn_open_ws, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_tree = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
                                0, 0, 100, 100, g->hwnd, (HMENU)(intptr_t)ID_TREE, g->hinst, NULL);
    SendMessageW(g->h_tree, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_lbl_mode = CreateWindowExW(0, L"STATIC", L"Mode:",
                                    WS_CHILD | WS_VISIBLE,
                                    0, 0, 40, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_MODE, g->hinst, NULL);
    SendMessageW(g->h_lbl_mode, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_mode_combo = CreateWindowExW(0, L"COMBOBOX", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                      0, 0, 120, 100, g->hwnd, (HMENU)(intptr_t)ID_MODE_COMBO, g->hinst, NULL);
    SendMessageW(g->h_mode_combo, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(g->h_mode_combo, CB_ADDSTRING, 0, (LPARAM)L"audit");
    SendMessageW(g->h_mode_combo, CB_ADDSTRING, 0, (LPARAM)L"confirm");
    SendMessageW(g->h_mode_combo, CB_ADDSTRING, 0, (LPARAM)L"yolo");

    g->h_btn_undo = CreateWindowExW(0, L"BUTTON", L"Undo",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    0, 0, 80, 24, g->hwnd, (HMENU)(intptr_t)ID_BTN_UNDO, g->hinst, NULL);
    g->h_btn_clear = CreateWindowExW(0, L"BUTTON", L"Clear",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     0, 0, 80, 24, g->hwnd, (HMENU)(intptr_t)ID_BTN_CLEAR, g->hinst, NULL);
    g->h_btn_refresh = CreateWindowExW(0, L"BUTTON", L"Refresh",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                       0, 0, 80, 24, g->hwnd, (HMENU)(intptr_t)ID_BTN_REFRESH, g->hinst, NULL);
    g->h_btn_caps = CreateWindowExW(0, L"BUTTON", L"Caps",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    0, 0, 80, 24, g->hwnd, (HMENU)(intptr_t)ID_BTN_CAPS, g->hinst, NULL);
    SendMessageW(g->h_btn_undo, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(g->h_btn_clear, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(g->h_btn_refresh, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(g->h_btn_caps, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    /* Etched vertical divider for draggable splitter */
    g->h_splitter = CreateWindowExW(0, L"STATIC", L"",
                                    WS_CHILD | WS_VISIBLE | SS_ETCHEDVERT,
                                    0, 0, 2, 100, g->hwnd, (HMENU)(intptr_t)ID_SPLITTER, g->hinst, NULL);

    /* Transcript label (directly precedes h_transcript for Win2K MSAA association) */
    g->h_lbl_transcript = CreateWindowExW(0, L"STATIC", L"Transcript",
                                          WS_CHILD | WS_VISIBLE,
                                          0, 0, 100, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_TRANSCRIPT, g->hinst, NULL);
    SendMessageW(g->h_lbl_transcript, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    /* Transcript pane: RichEdit20W if available, fallback to multiline EDIT */
    const wchar_t *tcls = g->use_riched ? RICHEDIT_CLASSW : L"EDIT";
    g->h_transcript = CreateWindowExW(
        WS_EX_CLIENTEDGE, tcls, L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        0, 0, 200, 200, g->hwnd, (HMENU)(intptr_t)ID_TRANSCRIPT, g->hinst, NULL);
    if (g->use_riched) {
        SendMessageW(g->h_transcript, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(255, 255, 255));
        SendMessageW(g->h_transcript, EM_EXLIMITTEXT, 0, (LPARAM)(4 * 1024 * 1024));
    } else {
        SendMessageW(g->h_transcript, WM_SETFONT, (WPARAM)g->font_mono, TRUE);
        SendMessageW(g->h_transcript, EM_LIMITTEXT, (WPARAM)(4 * 1024 * 1024), 0);
    }

    /* Prompt label (directly precedes h_input for Win2K MSAA association) */
    g->h_lbl_prompt = CreateWindowExW(0, L"STATIC", L"Prompt (Ctrl+Enter to send)",
                                      WS_CHILD | WS_VISIBLE,
                                      0, 0, 200, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_PROMPT, g->hinst, NULL);
    SendMessageW(g->h_lbl_prompt, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    /* Multiline prompt input box */
    g->h_input = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        0, 0, 200, 60, g->hwnd, (HMENU)(intptr_t)ID_INPUT, g->hinst, NULL);
    SendMessageW(g->h_input, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    g->orig_input_proc = (WNDPROC)(intptr_t)SetWindowLongW(g->h_input, GWL_WNDPROC,
                                                           (LONG)(intptr_t)input_subclass_proc);

    g->h_btn_send = CreateWindowExW(0, L"BUTTON", L"&Send",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                    0, 0, 78, 34, g->hwnd, (HMENU)(intptr_t)ID_BTN_SEND, g->hinst, NULL);
    g->h_btn_stop = CreateWindowExW(0, L"BUTTON", L"S&top",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    0, 0, 78, 34, g->hwnd, (HMENU)(intptr_t)ID_BTN_STOP, g->hinst, NULL);
    SendMessageW(g->h_btn_send, WM_SETFONT, (WPARAM)g->font_bold, TRUE);
    SendMessageW(g->h_btn_stop, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    EnableWindow(g->h_btn_stop, FALSE);

    g->h_status = CreateWindowExW(0, STATUSCLASSNAMEW, L"",
                                  WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                                  0, 0, 0, 0, g->hwnd, (HMENU)(intptr_t)ID_STATUSBAR, g->hinst, NULL);
    SendMessageW(g->h_status, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
}

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GuiState *g = g_state;
    if (g && g->wm_taskbar_created && msg == g->wm_taskbar_created) {
        g->tray_added = 0;
        add_tray_icon(g);
        return 0;
    }

    switch (msg) {
        case WM_CREATE:
            g->hwnd = hwnd;
            create_main_controls(g);
            return 0;

        case WM_SIZE:
            if (g && wp != SIZE_MINIMIZED) {
                layout_controls(g, LOWORD(lp), HIWORD(lp));
            }
            return 0;

        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lp;
            mmi->ptMinTrackSize.x = 620;
            mmi->ptMinTrackSize.y = 440;
            return 0;
        }

        case WM_SETCURSOR:
            if (g && LOWORD(lp) == HTCLIENT && g->cur_split) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (g->dragging_split || point_in_splitter(g, pt.x, pt.y)) {
                    SetCursor(g->cur_split);
                    return TRUE;
                }
            }
            break;

        case WM_LBUTTONDOWN:
            if (g && point_in_splitter(g, (int)(short)LOWORD(lp), (int)(short)HIWORD(lp))) {
                g->dragging_split = 1;
                SetCapture(hwnd);
                if (g->cur_split) SetCursor(g->cur_split);
                return 0;
            }
            break;

        case WM_MOUSEMOVE:
            if (g && g->dragging_split) {
                RECT cr;
                GetClientRect(hwnd, &cr);
                int nx = (int)(short)LOWORD(lp);
                int new_w = nx - 8 - 5;
                if (new_w < 140) new_w = 140;
                if (cr.right > 420 && new_w > cr.right - 260) new_w = cr.right - 260;
                if (new_w != g->side_w) {
                    g->side_w = new_w;
                    layout_controls(g, cr.right, cr.bottom);
                }
                return 0;
            }
            break;

        case WM_LBUTTONUP:
            if (g && g->dragging_split) {
                g->dragging_split = 0;
                ReleaseCapture();
                return 0;
            }
            break;

        case WM_CAPTURECHANGED:
            if (g) g->dragging_split = 0;
            return 0;

        case WM_NOTIFY: {
            NMHDR *nh = (NMHDR *)lp;
            if (nh && nh->idFrom == ID_TREE) {
                if (nh->code == TVN_ITEMEXPANDINGW) {
                    on_tree_expanding(g, (NMTREEVIEWW *)lp);
                    return 0;
                }
                if (nh->code == TVN_DELETEITEMW) {
                    NMTREEVIEWW *tv = (NMTREEVIEWW *)lp;
                    if (tv->itemOld.lParam != 0) {
                        free((void *)(intptr_t)tv->itemOld.lParam);
                    }
                    return 0;
                }
                if (nh->code == NM_DBLCLK) {
                    on_tree_dblclk(g);
                    return 0;
                }
            }
            break;
        }

        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);

            if (id == ID_MODE_COMBO && code == CBN_SELCHANGE) {
                int sel = (int)SendMessageW(g->h_mode_combo, CB_GETCURSEL, 0, 0);
                if (sel == 0) g->cfg->approval_mode = NT_APPROVAL_AUDIT;
                else if (sel == 2) g->cfg->approval_mode = NT_APPROVAL_YOLO;
                else g->cfg->approval_mode = NT_APPROVAL_CONFIRM;
                sync_mode_ui(g);
                char mmsg[96];
                snprintf(mmsg, sizeof(mmsg), "Approval mode: %s", nt_config_mode_name(g->cfg->approval_mode));
                append_transcript_line(g, NT_COL_GREEN, mmsg);
                return 0;
            }

            switch (id) {
                case ID_BTN_SEND:
                    send_prompt_from_input(g);
                    return 0;
                case ID_BTN_STOP:
                    if (g->is_busy) {
                        InterlockedExchange(&g->cancel_flag, 1);
                        if (g->cancel_event) SetEvent(g->cancel_event);
                        set_status_text(g, "Stopping...");
                    }
                    return 0;
                case ID_BTN_UNDO:
                case IDM_TOOLS_UNDO:
                case IDM_TRAY_UNDO:
                    do_undo_action(g);
                    return 0;
                case IDM_TOOLS_INSPECTOR:
                    show_inspector_dialog(g);
                    return 0;
                case IDM_TOOLS_COMPACT:
                    if (!g->is_busy) {
                        append_transcript_line(g, NT_COL_CYAN, "\n> /compact");
                        start_worker(g, "/compact", 1);
                    }
                    return 0;
                case ID_BTN_CLEAR:
                case IDM_TOOLS_CLEAR:
                    do_clear_action(g);
                    return 0;
                case ID_BTN_REFRESH:
                case IDM_TOOLS_REFRESH:
                    refresh_workspace_tree(g);
                    return 0;
                case ID_BTN_CAPS:
                case IDM_TOOLS_CAPS:
                    if (!g->is_busy) {
                        append_transcript_line(g, NT_COL_CYAN, "\n> /caps");
                        start_worker(g, "/caps", 1);
                    }
                    return 0;
                case IDM_HELP_COMMANDS:
                    if (!g->is_busy) {
                        append_transcript_line(g, NT_COL_CYAN, "\n> /help");
                        start_worker(g, "/help", 1);
                    }
                    return 0;
                case IDM_HELP_ABOUT: {
                    char about[320];
                    snprintf(about, sizeof(about),
                             "NTcode %s\n\n"
                             "Native AI coding & legacy OS automation harness\n"
                             "for Windows 2000 SP4 through Windows 7 SP1.\n\n"
                             "OS: %s\n"
                             "Transcript control: %s",
                             nt_session_version(),
                             g->caps ? g->caps->os_name : "Windows",
                             g->use_riched ? "RichEdit20W" : "Classic EDIT fallback");
                    wchar_t *wa = nt_utf8_to_utf16(about);
                    MessageBoxW(hwnd, wa ? wa : L"NTcode", L"About NTcode", MB_OK | MB_ICONINFORMATION);
                    free(wa);
                    return 0;
                }
                case IDM_FILE_OPEN_WORKSPACE:
                case ID_BTN_OPEN_WS:
                    pick_and_switch_workspace(g);
                    return 0;
                case IDM_FILE_SESSIONS:
                    show_sessions_dialog(g);
                    return 0;
                case IDM_FILE_SETTINGS:
                    show_settings_dialog(g);
                    return 0;
                case IDM_FILE_SAVE_WS_CONFIG:
                    save_workspace_config_action(g);
                    return 0;
                case IDM_FILE_SETUP:
                    if (!g->is_busy) {
                        nt_gui_run_setup_wizard(g->cfg, g->caps, 0, 1);
                        sync_mode_ui(g);
                    }
                    return 0;
                case IDM_FILE_OPEN_CONFIG:
                    open_config_in_notepad(g);
                    return 0;
                case IDM_FILE_SAVE_TRANSCRIPT:
                    save_transcript(g);
                    return 0;
                case IDM_FILE_HIDE_TRAY:
                    ShowWindow(hwnd, SW_HIDE);
                    return 0;
                case IDM_FILE_EXIT:
                case IDM_TRAY_EXIT:
                    request_exit(g);
                    return 0;
                case IDM_TRAY_SHOW:
                    if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) ShowWindow(hwnd, SW_HIDE);
                    else restore_from_tray(g);
                    return 0;
                case IDM_MODE_AUDIT:
                    if (!g->is_busy) {
                        g->cfg->approval_mode = NT_APPROVAL_AUDIT;
                        sync_mode_ui(g);
                        append_transcript_line(g, NT_COL_GREEN, "Approval mode: audit");
                    }
                    return 0;
                case IDM_MODE_CONFIRM:
                    if (!g->is_busy) {
                        g->cfg->approval_mode = NT_APPROVAL_CONFIRM;
                        sync_mode_ui(g);
                        append_transcript_line(g, NT_COL_GREEN, "Approval mode: confirm");
                    }
                    return 0;
                case IDM_MODE_YOLO:
                    if (!g->is_busy) {
                        g->cfg->approval_mode = NT_APPROVAL_YOLO;
                        sync_mode_ui(g);
                        append_transcript_line(g, NT_COL_GREEN, "Approval mode: yolo");
                    }
                    return 0;
                case IDM_MODE_TRUST_CWD:
                    if (!g->is_busy) {
                        g->cfg->trust_cwd = !g->cfg->trust_cwd;
                        sync_mode_ui(g);
                        append_transcript_line(g, NT_COL_GREEN,
                            g->cfg->trust_cwd ? "trust_cwd: enabled" : "trust_cwd: disabled");
                    }
                    return 0;
                case IDM_TOOLS_THINKING:
                    if (!g->is_busy && g->session) {
                        int next = !nt_session_get_thinking(g->session);
                        nt_session_set_thinking(g->session, next);
                        sync_mode_ui(g);
                        append_transcript_line(g, NT_COL_GREEN,
                            next ? "Thinking display: on" : "Thinking display: hidden");
                    }
                    return 0;
                case IDM_TOOLS_TOKENS:
                    g->show_token_lines = !g->show_token_lines;
                    sync_mode_ui(g);
                    append_transcript_line(g, NT_COL_GREEN,
                        g->show_token_lines ? "Token lines: shown" : "Token lines: hidden (see status bar)");
                    return 0;
            }
            break;
        }

        case WM_APP_APPEND: {
            char *text = (char *)lp;
            if (text) {
                append_transcript(g, (NtColor)wp, text);
                free(text);
            }
            return 0;
        }

        case WM_APP_USAGE: {
            GuiUsageMsg *um = (GuiUsageMsg *)lp;
            if (um) {
                if (um->total.has_usage) {
                    g->last_total_usage = um->total;
                }
                if (g->show_token_lines) {
                    char line[160];
                    snprintf(line, sizeof(line),
                             "[tokens: in=%lu (cached=%lu) out=%lu (reason=%lu) total=%lu]",
                             (unsigned long)um->last.prompt_tokens,
                             (unsigned long)um->last.cached_tokens,
                             (unsigned long)um->last.completion_tokens,
                             (unsigned long)um->last.reasoning_tokens,
                             (unsigned long)um->last.total_tokens);
                    append_transcript_line(g, NT_COL_DIM, line);
                }
                update_status_bar(g);
                free(um);
            }
            return 0;
        }

        case WM_APP_STATUS: {
            char *st = (char *)lp;
            if (st) {
                set_status_text(g, st);
                free(st);
            }
            return 0;
        }

        case WM_APP_MODE:
            sync_mode_ui(g);
            return 0;

        case WM_APP_CWD:
            sync_mode_ui(g);
            refresh_workspace_tree(g);
            update_title(g);
            return 0;

        case WM_APP_APPROVAL: {
            ApprovalReq *req = (ApprovalReq *)lp;
            NtApprovalReply rep = NT_REPLY_NO;
            if (req) {
                if (InterlockedCompareExchange(&g->closing, 0, 0) == 0 &&
                    InterlockedCompareExchange(&g->cancel_flag, 0, 0) == 0) {
                    rep = show_approval_dialog(g, req);
                }
                free(req->tool_name);
                free(req->args_preview);
                free(req->reason);
                free(req);
            }
            g->appr_reply = rep;
            if (g->appr_done_event) SetEvent(g->appr_done_event);
            return 0;
        }

        case WM_APP_TURN_DONE: {
            if (g->h_worker) {
                WaitForSingleObject(g->h_worker, 2000);
                CloseHandle(g->h_worker);
                g->h_worker = NULL;
            }
            set_busy_ui(g, 0);
            refresh_workspace_tree(g);
            sync_mode_ui(g);
            set_status_text(g, "Ready");
            if (InterlockedCompareExchange(&g->closing, 0, 0) != 0 || wp != 0) {
                DestroyWindow(hwnd);
                return 0;
            }
            SetFocus(g->h_input);
            return 0;
        }

        case WM_APP_TRAY:
            if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP) {
                restore_from_tray(g);
            } else if (lp == WM_RBUTTONUP) {
                show_tray_menu(g);
            }
            return 0;

        case WM_CLOSE:
            request_exit(g);
            return 0;

        case WM_DESTROY:
            remove_tray_icon(g);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

int nt_gui_run(NtConfig *cfg, const NtOsCaps *caps, int keep_console, const char *resume_id) {
    if (!cfg || !caps) return 1;

    if (!keep_console) {
        FreeConsole();
    }

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    GuiState g;
    memset(&g, 0, sizeof(g));
    g.hinst = GetModuleHandleW(NULL);
    g.cfg = cfg;
    g.caps = caps;
    g.side_w = 200;
    g.show_token_lines = 0;
    g.cur_split = LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE);
    strcpy(g.status_text, "Ready");
    nt_sb_init(&g.transcript_log);

    g.icon_big = (HICON)LoadImageW(g.hinst, MAKEINTRESOURCEW(IDI_NTCODE),
                                   IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
    if (g.icon_big) {
        g.icon_big_owned = 1;
    } else {
        g.icon_big = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    }
    g.icon_sm = (HICON)LoadImageW(g.hinst, MAKEINTRESOURCEW(IDI_NTCODE),
                                  IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    if (g.icon_sm) {
        g.icon_sm_owned = 1;
    } else {
        g.icon_sm = g.icon_big;
    }

    g.cancel_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    g.appr_done_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    g.appr_reply = NT_REPLY_NO;

    g.h_riched = LoadLibraryW(L"riched20.dll");
    g.use_riched = g.h_riched ? 1 : 0;

    g.font_ui = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    g.font_bold = CreateFontW(-11, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    g.font_mono = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, L"Courier New");

    g.wm_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    g_state = &g;

    int exit_code = 1;
    int menu_owned = 0;

    if (!g.cancel_event || !g.appr_done_event) {
        goto cleanup;
    }

    /* Register main, approval, and settings window classes */
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = g.hinst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hIcon = g.icon_big;
    wc.hIconSm = g.icon_sm;
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = NTCODE_MAIN_CLASS;
    if (!RegisterClassExW(&wc)) {
        goto cleanup;
    }

    WNDCLASSW wca;
    memset(&wca, 0, sizeof(wca));
    wca.lpfnWndProc = approval_wnd_proc;
    wca.hInstance = g.hinst;
    wca.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wca.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_QUESTION);
    wca.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wca.lpszClassName = NTCODE_APPROVAL_CLASS;
    RegisterClassW(&wca);

    WNDCLASSW wcs;
    memset(&wcs, 0, sizeof(wcs));
    wcs.lpfnWndProc = settings_wnd_proc;
    wcs.hInstance = g.hinst;
    wcs.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wcs.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wcs.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wcs.lpszClassName = NTCODE_SETTINGS_CLASS;
    RegisterClassW(&wcs);

    WNDCLASSW wcse;
    memset(&wcse, 0, sizeof(wcse));
    wcse.lpfnWndProc = sessions_wnd_proc;
    wcse.hInstance = g.hinst;
    wcse.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wcse.hIcon = g.icon_sm;
    wcse.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wcse.lpszClassName = NTCODE_SESSIONS_CLASS;
    RegisterClassW(&wcse);

    WNDCLASSW wci;
    memset(&wci, 0, sizeof(wci));
    wci.lpfnWndProc = inspector_wnd_proc;
    wci.hInstance = g.hinst;
    wci.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wci.hIcon = g.icon_sm;
    wci.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wci.lpszClassName = NTCODE_INSPECTOR_CLASS;
    RegisterClassW(&wci);

    g.hmenu = build_menu_bar();
    if (g.hmenu) menu_owned = 1;

    int win_w = 880;
    int win_h = 620;
    RECT wa;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        int max_w = (wa.right - wa.left) - 24;
        int max_h = (wa.bottom - wa.top) - 24;
        if (win_w > max_w && max_w >= 620) win_w = max_w;
        if (win_h > max_h && max_h >= 440) win_h = max_h;
    }

    HWND hwnd = CreateWindowExW(
        0, NTCODE_MAIN_CLASS, L"NTcode",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, win_w, win_h,
        NULL, g.hmenu, g.hinst, NULL);
    if (!hwnd) {
        goto cleanup;
    }
    menu_owned = 0; /* owned by hwnd from here on */

    center_on_owner(hwnd, NULL, win_w, win_h);
    add_tray_icon(&g);

    NtAgentCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.on_text = gui_cb_text;
    cbs.on_usage = gui_cb_usage;
    cbs.on_ask_approval = gui_cb_ask_approval;
    cbs.on_mode_changed = gui_cb_mode_changed;
    cbs.on_cwd_changed = gui_cb_cwd_changed;
    cbs.on_status = gui_cb_status;
    cbs.should_cancel = gui_cb_should_cancel;
    cbs.ctx = &g;

    g.session = nt_session_create(cfg, caps, &cbs);
    {
        RECT cr;
        GetClientRect(hwnd, &cr);
        layout_controls(&g, cr.right, cr.bottom);
    }
    sync_mode_ui(&g);
    refresh_workspace_tree(&g);
    print_welcome_banner(&g);

    if (resume_id && resume_id[0]) {
        char rerr[256] = {0};
        if (nt_session_resume(g.session, resume_id, rerr, sizeof(rerr)) != 0) {
            append_transcript_line(&g, NT_COL_RED, rerr[0] ? rerr : "[ERROR] failed to resume session");
        }
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetFocus(g.h_input);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    exit_code = (int)msg.wParam;

cleanup:
    {
        int worker_done = 1;
        if (g.h_worker) {
            worker_done = 0;
            InterlockedExchange(&g.closing, 1);
            InterlockedExchange(&g.cancel_flag, 1);
            if (g.cancel_event) SetEvent(g.cancel_event);
            DWORD deadline = GetTickCount() + 5000u;
            for (;;) {
                DWORD now = GetTickCount();
                DWORD remain = ((int32_t)(deadline - now) > 0) ? (deadline - now) : 0;
                DWORD wr = MsgWaitForMultipleObjects(1, &g.h_worker, FALSE, remain, QS_ALLINPUT);
                if (wr == WAIT_OBJECT_0) {
                    worker_done = 1;
                    break;
                }
                if (wr == WAIT_OBJECT_0 + 1) {
                    MSG pmsg;
                    while (PeekMessageW(&pmsg, NULL, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&pmsg);
                        DispatchMessageW(&pmsg);
                    }
                    if ((int32_t)(deadline - GetTickCount()) <= 0) {
                        break;
                    }
                    continue;
                }
                break;
            }
            CloseHandle(g.h_worker);
            g.h_worker = NULL;
        }
        if (g.session && worker_done) {
            nt_session_destroy(g.session);
            g.session = NULL;
        }
        if (worker_done) {
            if (g.cancel_event) { CloseHandle(g.cancel_event); g.cancel_event = NULL; }
            if (g.appr_done_event) { CloseHandle(g.appr_done_event); g.appr_done_event = NULL; }
        }
    }
    if (menu_owned && g.hmenu) {
        DestroyMenu(g.hmenu);
        g.hmenu = NULL;
    }
    nt_sb_free(&g.transcript_log);
    if (g.font_ui) DeleteObject(g.font_ui);
    if (g.font_bold) DeleteObject(g.font_bold);
    if (g.font_mono) DeleteObject(g.font_mono);
    if (g.icon_sm_owned && g.icon_sm) DestroyIcon(g.icon_sm);
    if (g.icon_big_owned && g.icon_big) DestroyIcon(g.icon_big);
    UnregisterClassW(NTCODE_INSPECTOR_CLASS, g.hinst);
    UnregisterClassW(NTCODE_SESSIONS_CLASS, g.hinst);
    if (g.h_riched) FreeLibrary(g.h_riched);
    g_state = NULL;
    return exit_code;
}

/* --- Classic Windows 2000 Wizard97-style First-Run Setup Wizard --- */

typedef struct WizState {
    NtConfig *cfg;
    const NtOsCaps *caps;
    int is_first_run;
    int inside_gui;
    int page; /* 0=Welcome, 1=API/Model, 2=Install/Shortcut, 3=Finish */
    int done;
    int canceled;
    int launch_after;

    HWND hwnd;
    HFONT font_ui;
    HFONT font_bold;
    HFONT font_title;
    HICON icon_big;
    HICON icon_sm;
    int icon_big_owned;
    int icon_sm_owned;

    /* Shared bottom buttons */
    HWND h_back;
    HWND h_next;
    HWND h_cancel;

    /* Page 0 (Welcome) */
    HWND p0[2];
    /* Page 1 (API & Model — manual entry only, no presets) */
    HWND p1[12];
    HWND h_base_url;
    HWND h_api_key;
    HWND h_show_key;
    HWND h_model;
    HWND h_effort;
    HWND h_mode;
    HWND h_trust;
    /* Page 2 (Install Location & Shortcut) */
    HWND p2[7];
    HWND h_chk_save_cfg;
    HWND h_chk_copy_exe;
    HWND h_chk_shortcut;
    HWND h_chk_path;
    /* Page 3 (Finish) */
    HWND p3[3];
    HWND h_summary;
    HWND h_chk_launch;

    char global_dir[MAX_PATH * 3];
    char global_cfg[MAX_PATH * 3];
} WizState;

static void wiz_show_arr(HWND *arr, int n, int show) {
    int cmd = show ? SW_SHOW : SW_HIDE;
    for (int i = 0; i < n; ++i) {
        if (arr[i]) ShowWindow(arr[i], cmd);
    }
}

static void wiz_apply_fields(WizState *ws) {
    char *bu = get_window_utf8(ws->h_base_url);
    char *ak = get_window_utf8(ws->h_api_key);
    char *md = get_window_utf8(ws->h_model);
    char *ef = get_window_utf8(ws->h_effort);
    if (bu) { snprintf(ws->cfg->base_url, sizeof(ws->cfg->base_url), "%s", bu); free(bu); }
    if (ak) {
        if (ak[0] != '\0' || strcmp(ak, ws->cfg->api_key) != 0) {
            ws->cfg->api_key_from_env = 0;
        }
        snprintf(ws->cfg->api_key, sizeof(ws->cfg->api_key), "%s", ak);
        free(ak);
    }
    if (md) { snprintf(ws->cfg->model, sizeof(ws->cfg->model), "%s", md); free(md); }
    if (ef) {
        if (nt_stricmp(ef, "(none)") == 0 || nt_stricmp(ef, "none") == 0) {
            ws->cfg->reasoning_effort[0] = '\0';
        } else {
            snprintf(ws->cfg->reasoning_effort, sizeof(ws->cfg->reasoning_effort), "%s", ef);
        }
        free(ef);
    }
    int msel = (int)SendMessageW(ws->h_mode, CB_GETCURSEL, 0, 0);
    if (msel == 1) ws->cfg->approval_mode = NT_APPROVAL_AUDIT;
    else if (msel == 2) ws->cfg->approval_mode = NT_APPROVAL_YOLO;
    else ws->cfg->approval_mode = NT_APPROVAL_CONFIRM;
    ws->cfg->trust_cwd = (SendMessageW(ws->h_trust, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
}

static void wiz_update_summary(WizState *ws) {
    wiz_apply_fields(ws);
    int do_save = (SendMessageW(ws->h_chk_save_cfg, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int do_copy = (SendMessageW(ws->h_chk_copy_exe, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int do_lnk  = (SendMessageW(ws->h_chk_shortcut, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int do_path = (SendMessageW(ws->h_chk_path, BM_GETCHECK, 0, 0) == BST_CHECKED);

    char sum[3072];
    snprintf(sum, sizeof(sum),
             "Endpoint:  %s\r\n"
             "API Key:   %s\r\n"
             "Model:     %s\r\n"
             "Effort:    %s\r\n"
             "Mode:      %s (trust_cwd=%s)\r\n"
             "\r\n"
             "Save config:       %s\r\n"
             "Copy ntcode.exe:   %s\r\n"
             "Desktop shortcut:  %s\r\n"
             "Add to user PATH:  %s",
             ws->cfg->base_url[0] ? ws->cfg->base_url : "(empty)",
             ws->cfg->api_key[0] ? "(configured)" : "(blank - local endpoint)",
             ws->cfg->model[0] ? ws->cfg->model : "(empty)",
             ws->cfg->reasoning_effort[0] ? ws->cfg->reasoning_effort : "(omitted)",
             nt_config_mode_name(ws->cfg->approval_mode),
             ws->cfg->trust_cwd ? "yes" : "no",
             do_save ? ws->global_cfg : "(skip)",
             do_copy ? ws->global_dir : "(skip)",
             do_lnk ? "Desktop\\NTcode.lnk" : "(skip)",
             do_path ? (do_copy ? ws->global_dir : "(current exe folder)") : "(skip)");
    set_window_utf8(ws->h_summary, sum);
}

static void wiz_set_page(WizState *ws, int page) {
    if (page < 0) page = 0;
    if (page > 3) page = 3;
    ws->page = page;

    wiz_show_arr(ws->p0, 2, page == 0);
    wiz_show_arr(ws->p1, 12, page == 1);
    if (ws->h_trust) ShowWindow(ws->h_trust, (page == 1) ? SW_SHOW : SW_HIDE);
    wiz_show_arr(ws->p2, 7, page == 2);
    wiz_show_arr(ws->p3, ws->inside_gui ? 2 : 3, page == 3);

    EnableWindow(ws->h_back, page > 0);
    SetWindowTextW(ws->h_next, (page == 3) ? L"&Finish" : L"&Next >");

    if (page == 3) {
        wiz_update_summary(ws);
    }

    RECT hdr = { 0, 0, 600, 58 };
    InvalidateRect(ws->hwnd, &hdr, TRUE);

    if (page == 1) SetFocus(ws->h_base_url);
    else SetFocus(ws->h_next);
}

static void wiz_finish(WizState *ws) {
    wiz_apply_fields(ws);
    int do_save = (SendMessageW(ws->h_chk_save_cfg, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int do_copy = (SendMessageW(ws->h_chk_copy_exe, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int do_lnk  = (SendMessageW(ws->h_chk_shortcut, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int do_path = (SendMessageW(ws->h_chk_path, BM_GETCHECK, 0, 0) == BST_CHECKED);
    ws->launch_after = (!ws->inside_gui &&
                        SendMessageW(ws->h_chk_launch, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;

    NtStrBuf errs;
    nt_sb_init(&errs);

    if (do_save && ws->global_cfg[0]) {
        char err[256] = {0};
        if (nt_config_save_file(ws->cfg, ws->global_cfg, err, sizeof(err)) == 0) {
            snprintf(ws->cfg->config_path, sizeof(ws->cfg->config_path), "%s", ws->global_cfg);
        } else {
            nt_sb_appendf(&errs, "Config save failed: %s\n", err[0] ? err : "unknown error");
        }
    }

    char target_exe[MAX_PATH * 2];
    target_exe[0] = '\0';
    wchar_t wself[MAX_PATH];
    if (GetModuleFileNameW(NULL, wself, MAX_PATH) > 0) {
        char *su = nt_utf16_to_utf8(wself);
        if (su) {
            snprintf(target_exe, sizeof(target_exe), "%s", su);
            free(su);
        }
    }

    if (do_copy) {
        char dest_exe[MAX_PATH * 2];
        char err[256] = {0};
        if (nt_install_copy_exe_to_global(dest_exe, sizeof(dest_exe), err, sizeof(err)) == 0) {
            snprintf(target_exe, sizeof(target_exe), "%s", dest_exe);
        } else {
            nt_sb_appendf(&errs, "Copy failed: %s\n", err[0] ? err : "unknown error");
        }
    }

    if (do_lnk && target_exe[0]) {
        char err[256] = {0};
        char lnk_out[MAX_PATH * 2];
        if (nt_install_create_desktop_shortcut(target_exe, ws->global_dir[0] ? ws->global_dir : NULL,
                                               lnk_out, sizeof(lnk_out), err, sizeof(err)) != 0) {
            nt_sb_appendf(&errs, "Shortcut failed: %s\n", err[0] ? err : "unknown error");
        }
    }

    if (do_path) {
        char path_dir[MAX_PATH * 3];
        path_dir[0] = '\0';
        if (do_copy && ws->global_dir[0]) {
            snprintf(path_dir, sizeof(path_dir), "%s", ws->global_dir);
        } else if (target_exe[0]) {
            snprintf(path_dir, sizeof(path_dir), "%s", target_exe);
            char *sep = strrchr(path_dir, '\\');
            if (sep) *sep = '\0';
        }
        if (path_dir[0]) {
            char err[256] = {0};
            int already = 0;
            if (nt_install_add_to_user_path(path_dir, &already, err, sizeof(err)) != 0) {
                nt_sb_appendf(&errs, "PATH update failed: %s\n", err[0] ? err : "unknown error");
            }
        }
    }

    if (errs.len > 0) {
        wchar_t *we = nt_utf8_to_utf16(errs.data);
        MessageBoxW(ws->hwnd, we ? we : L"Setup encountered an error.",
                    L"NTcode Setup", MB_OK | MB_ICONWARNING);
        free(we);
    }
    nt_sb_free(&errs);
    ws->done = 1;
}

static LRESULT CALLBACK wiz_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WizState *ws = (WizState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_PAINT: {
            if (!ws) break;
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT cr;
            GetClientRect(hwnd, &cr);
            RECT hdr = { 0, 0, cr.right, 58 };
            FillRect(hdc, &hdr, (HBRUSH)GetStockObject(WHITE_BRUSH));

            const wchar_t *titles[4] = {
                L"Welcome to the NTcode Setup Wizard",
                L"API Connection and Model",
                L"Configuration and Desktop Shortcut",
                L"Completing the NTcode Setup Wizard"
            };
            const wchar_t *subs[4] = {
                L"Set up your native AI coding harness for legacy Windows.",
                L"Enter your OpenAI-compatible endpoint and model settings.",
                L"Choose where to store your global config and shortcut.",
                L"Review your selections and click Finish to apply them."
            };
            int p = ws->page;
            if (p < 0 || p > 3) p = 0;

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(0, 0, 0));
            HGDIOBJ old_f = SelectObject(hdc, ws->font_title);
            RECT rt = { 20, 11, cr.right - 60, 30 };
            DrawTextW(hdc, titles[p], -1, &rt, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

            SelectObject(hdc, ws->font_ui);
            RECT rs = { 20, 31, cr.right - 60, 49 };
            DrawTextW(hdc, subs[p], -1, &rs, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            SelectObject(hdc, old_f);

            if (ws->icon_big) {
                DrawIconEx(hdc, cr.right - 46, 13, ws->icon_big, 32, 32, 0, NULL, DI_NORMAL);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_COMMAND: {
            if (!ws) break;
            int id = LOWORD(wp);
            if (id == ID_WIZ_SHOW_KEY) {
                int show = (SendMessageW(ws->h_show_key, BM_GETCHECK, 0, 0) == BST_CHECKED);
                SendMessageW(ws->h_api_key, EM_SETPASSWORDCHAR, (WPARAM)(show ? 0 : L'*'), 0);
                InvalidateRect(ws->h_api_key, NULL, TRUE);
                return 0;
            }
            if (id == ID_WIZ_BACK) {
                wiz_set_page(ws, ws->page - 1);
                return 0;
            }
            if (id == ID_WIZ_NEXT) {
                if (ws->page < 3) {
                    wiz_set_page(ws, ws->page + 1);
                } else {
                    wiz_finish(ws);
                }
                return 0;
            }
            if (id == ID_WIZ_CANCEL || id == IDCANCEL) {
                ws->canceled = 1;
                ws->done = 1;
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (ws) {
                ws->canceled = 1;
                ws->done = 1;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int nt_gui_run_setup_wizard(NtConfig *cfg, const NtOsCaps *caps,
                            int is_first_run, int keep_console) {
    if (!cfg || !caps) return -1;

    if (!keep_console) {
        FreeConsole();
    }

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    WizState ws;
    memset(&ws, 0, sizeof(ws));
    ws.cfg = cfg;
    ws.caps = caps;
    ws.is_first_run = is_first_run;
    ws.inside_gui = (g_state != NULL && g_state->hwnd != NULL);
    ws.launch_after = ws.inside_gui ? 0 : 1;

    HINSTANCE hinst = GetModuleHandleW(NULL);
    nt_install_get_global_dir(ws.global_dir, sizeof(ws.global_dir));
    nt_install_get_global_config_path(ws.global_cfg, sizeof(ws.global_cfg));

    ws.font_ui = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    ws.font_bold = CreateFontW(-11, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    ws.font_title = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");

    ws.icon_big = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_NTCODE),
                                    IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
    if (ws.icon_big) {
        ws.icon_big_owned = 1;
    } else {
        ws.icon_big = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    }
    ws.icon_sm = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_NTCODE),
                                   IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    if (ws.icon_sm) {
        ws.icon_sm_owned = 1;
    } else {
        ws.icon_sm = ws.icon_big;
    }

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wiz_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hIcon = ws.icon_big;
    wc.hIconSm = ws.icon_sm;
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = NTCODE_WIZARD_CLASS;
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, 504, 366 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;
    HWND owner = ws.inside_gui ? g_state->hwnd : NULL;

    HWND hwnd = CreateWindowExW(0, NTCODE_WIZARD_CLASS, L"NTcode Setup Wizard",
                                style, 0, 0, win_w, win_h,
                                owner, NULL, hinst, &ws);
    if (!hwnd) {
        UnregisterClassW(NTCODE_WIZARD_CLASS, hinst);
        if (ws.font_ui) DeleteObject(ws.font_ui);
        if (ws.font_bold) DeleteObject(ws.font_bold);
        if (ws.font_title) DeleteObject(ws.font_title);
        if (ws.icon_sm_owned && ws.icon_sm) DestroyIcon(ws.icon_sm);
        if (ws.icon_big_owned && ws.icon_big) DestroyIcon(ws.icon_big);
        return -1;
    }
    ws.hwnd = hwnd;

    /* Etched header & footer dividers */
    CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ,
                    0, 58, 504, 2, hwnd, NULL, hinst, NULL);
    CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ,
                    0, 314, 504, 2, hwnd, NULL, hinst, NULL);

    /* Bottom wizard buttons */
    ws.h_back = CreateWindowExW(0, L"BUTTON", L"< &Back",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                236, 326, 78, 24, hwnd, (HMENU)(intptr_t)ID_WIZ_BACK, hinst, NULL);
    ws.h_next = CreateWindowExW(0, L"BUTTON", L"&Next >",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                318, 326, 78, 24, hwnd, (HMENU)(intptr_t)ID_WIZ_NEXT, hinst, NULL);
    ws.h_cancel = CreateWindowExW(0, L"BUTTON", L"&Cancel",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  410, 326, 78, 24, hwnd, (HMENU)(intptr_t)ID_WIZ_CANCEL, hinst, NULL);
    SendMessageW(ws.h_back, WM_SETFONT, (WPARAM)ws.font_ui, TRUE);
    SendMessageW(ws.h_next, WM_SETFONT, (WPARAM)ws.font_ui, TRUE);
    SendMessageW(ws.h_cancel, WM_SETFONT, (WPARAM)ws.font_ui, TRUE);

    /* --- Page 0: Welcome --- */
    ws.p0[0] = CreateWindowExW(0, L"STATIC",
        L"This wizard will guide you through setting up NTcode on this computer.\r\n\r\n"
        L"It will help you:\r\n"
        L"  - Enter your OpenAI-compatible API endpoint, key, and model\r\n"
        L"  - Save your global config inside your Documents\\NTcode folder\r\n"
        L"  - Optionally copy ntcode.exe there and create a Desktop shortcut\r\n\r\n"
        L"No files or registry settings will be changed until you click Finish.",
        WS_CHILD | SS_LEFT, 24, 78, 456, 134, hwnd, NULL, hinst, NULL);
    SendMessageW(ws.p0[0], WM_SETFONT, (WPARAM)ws.font_ui, TRUE);

    char os_info[256];
    snprintf(os_info, sizeof(os_info),
             "Detected environment: %s (NT %u.%u build %u)\r\n"
             "Hardware: %u CPU(s), %u MB RAM  |  Admin: %s",
             caps->os_name, caps->major, caps->minor, caps->build,
             caps->cpu_count, caps->ram_total_mb, caps->is_admin ? "yes" : "no");
    wchar_t *wos = nt_utf8_to_utf16(os_info);
    ws.p0[1] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wos ? wos : L"",
        WS_CHILD | ES_MULTILINE | ES_READONLY, 24, 226, 456, 46, hwnd, NULL, hinst, NULL);
    free(wos);
    SendMessageW(ws.p0[1], WM_SETFONT, (WPARAM)ws.font_ui, TRUE);

    /* --- Page 1: API & Model (manual entry only, no presets) --- */
    int y = 78;
    ws.p1[0] = CreateWindowExW(0, L"STATIC", L"Base URL:", WS_CHILD, 24, y + 3, 96, 18, hwnd, NULL, hinst, NULL);
    ws.h_base_url = ws.p1[1] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 126, y, 354, 22, hwnd, NULL, hinst, NULL);
    set_window_utf8(ws.h_base_url, cfg->base_url);
    y += 32;

    ws.p1[2] = CreateWindowExW(0, L"STATIC", L"API Key:", WS_CHILD, 24, y + 3, 96, 18, hwnd, NULL, hinst, NULL);
    ws.h_api_key = ws.p1[3] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, 126, y, 290, 22, hwnd, NULL, hinst, NULL);
    set_window_utf8(ws.h_api_key, cfg->api_key);
    ws.h_show_key = ws.p1[4] = CreateWindowExW(0, L"BUTTON", L"Show",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 424, y + 2, 56, 18, hwnd, (HMENU)(intptr_t)ID_WIZ_SHOW_KEY, hinst, NULL);
    y += 24;

    ws.p1[5] = CreateWindowExW(0, L"STATIC", L"Leave blank for local endpoints (e.g. Ollama / llama.cpp).",
        WS_CHILD, 126, y, 354, 16, hwnd, NULL, hinst, NULL);
    y += 24;

    ws.p1[6] = CreateWindowExW(0, L"STATIC", L"Model:", WS_CHILD, 24, y + 3, 96, 18, hwnd, NULL, hinst, NULL);
    ws.h_model = ws.p1[7] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 126, y, 354, 22, hwnd, NULL, hinst, NULL);
    set_window_utf8(ws.h_model, cfg->model);
    y += 34;

    ws.p1[8] = CreateWindowExW(0, L"STATIC", L"Reasoning Effort:", WS_CHILD, 24, y + 3, 96, 18, hwnd, NULL, hinst, NULL);
    ws.h_effort = ws.p1[9] = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 126, y, 120, 120, hwnd, NULL, hinst, NULL);
    const wchar_t *efforts[5] = { L"(none)", L"low", L"medium", L"high", L"xhigh" };
    int esel = 0;
    for (int i = 0; i < 5; ++i) SendMessageW(ws.h_effort, CB_ADDSTRING, 0, (LPARAM)efforts[i]);
    if (nt_stricmp(cfg->reasoning_effort, "low") == 0) esel = 1;
    else if (nt_stricmp(cfg->reasoning_effort, "medium") == 0) esel = 2;
    else if (nt_stricmp(cfg->reasoning_effort, "high") == 0) esel = 3;
    else if (nt_stricmp(cfg->reasoning_effort, "xhigh") == 0) esel = 4;
    SendMessageW(ws.h_effort, CB_SETCURSEL, (WPARAM)esel, 0);

    ws.p1[10] = CreateWindowExW(0, L"STATIC", L"Mode:", WS_CHILD, 272, y + 3, 44, 18, hwnd, NULL, hinst, NULL);
    ws.h_mode = ws.p1[11] = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 320, y, 160, 120, hwnd, NULL, hinst, NULL);
    SendMessageW(ws.h_mode, CB_ADDSTRING, 0, (LPARAM)L"confirm");
    SendMessageW(ws.h_mode, CB_ADDSTRING, 0, (LPARAM)L"audit");
    SendMessageW(ws.h_mode, CB_ADDSTRING, 0, (LPARAM)L"yolo");
    int msel = 0;
    if (cfg->approval_mode == NT_APPROVAL_AUDIT) msel = 1;
    else if (cfg->approval_mode == NT_APPROVAL_YOLO) msel = 2;
    SendMessageW(ws.h_mode, CB_SETCURSEL, (WPARAM)msel, 0);
    y += 38;

    ws.h_trust = CreateWindowExW(0, L"BUTTON", L"Trust current directory (auto-allow edits inside CWD)",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 126, y, 354, 20, hwnd, NULL, hinst, NULL);
    SendMessageW(ws.h_trust, BM_SETCHECK, cfg->trust_cwd ? BST_CHECKED : BST_UNCHECKED, 0);
    for (int i = 0; i < 12; ++i) SendMessageW(ws.p1[i], WM_SETFONT, (WPARAM)ws.font_ui, TRUE);
    SendMessageW(ws.h_trust, WM_SETFONT, (WPARAM)ws.font_ui, TRUE);

    /* --- Page 2: Install Location & Shortcut --- */
    ws.p2[0] = CreateWindowExW(0, L"STATIC",
        L"Global configuration folder (per-user, keeps API keys out of workspaces):",
        WS_CHILD, 24, 80, 456, 18, hwnd, NULL, hinst, NULL);
    ws.p2[1] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | ES_READONLY | ES_AUTOHSCROLL, 24, 102, 456, 22, hwnd, NULL, hinst, NULL);
    set_window_utf8(ws.p2[1], ws.global_cfg[0] ? ws.global_cfg : "ntcode.json");

    ws.h_chk_save_cfg = ws.p2[2] = CreateWindowExW(0, L"BUTTON",
        L"Save global configuration to config.json",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 24, 140, 456, 20, hwnd, NULL, hinst, NULL);
    ws.h_chk_copy_exe = ws.p2[3] = CreateWindowExW(0, L"BUTTON",
        L"Copy ntcode.exe into the global NTcode folder (no admin required)",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 24, 166, 456, 20, hwnd, NULL, hinst, NULL);
    ws.h_chk_shortcut = ws.p2[4] = CreateWindowExW(0, L"BUTTON",
        L"Create an \"NTcode\" shortcut on the Desktop",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 24, 192, 456, 20, hwnd, NULL, hinst, NULL);
    ws.h_chk_path = ws.p2[5] = CreateWindowExW(0, L"BUTTON",
        L"Add NTcode folder to your user PATH (run \"ntcode\" from any cmd.exe)",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 24, 218, 456, 20, hwnd, NULL, hinst, NULL);
    ws.p2[6] = CreateWindowExW(0, L"STATIC",
        L"Tip: You can re-run this wizard anytime via File -> Run Setup Wizard... or ntcode --setup.",
        WS_CHILD, 24, 254, 456, 30, hwnd, NULL, hinst, NULL);
    for (int i = 0; i < 7; ++i) SendMessageW(ws.p2[i], WM_SETFONT, (WPARAM)ws.font_ui, TRUE);
    SendMessageW(ws.h_chk_save_cfg, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(ws.h_chk_copy_exe, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(ws.h_chk_shortcut, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(ws.h_chk_path, BM_SETCHECK, BST_CHECKED, 0);

    /* --- Page 3: Finish --- */
    ws.p3[0] = CreateWindowExW(0, L"STATIC", L"Setup summary:",
        WS_CHILD, 24, 78, 200, 18, hwnd, NULL, hinst, NULL);
    SendMessageW(ws.p3[0], WM_SETFONT, (WPARAM)ws.font_bold, TRUE);
    ws.h_summary = ws.p3[1] = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        24, 100, 456, 152, hwnd, NULL, hinst, NULL);
    SendMessageW(ws.h_summary, WM_SETFONT, (WPARAM)ws.font_ui, TRUE);
    ws.h_chk_launch = ws.p3[2] = CreateWindowExW(0, L"BUTTON",
        L"Launch NTcode after clicking Finish",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 24, 266, 320, 20, hwnd, NULL, hinst, NULL);
    SendMessageW(ws.h_chk_launch, WM_SETFONT, (WPARAM)ws.font_ui, TRUE);
    SendMessageW(ws.h_chk_launch, BM_SETCHECK, BST_CHECKED, 0);

    center_on_owner(hwnd, owner, win_w, win_h);
    if (owner) EnableWindow(owner, FALSE);
    wiz_set_page(&ws, 0);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (!ws.done) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        if (gm < 0) {
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            ws.canceled = 1;
            ws.done = 1;
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (owner) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    DestroyWindow(hwnd);
    UnregisterClassW(NTCODE_WIZARD_CLASS, hinst);
    if (ws.font_ui) DeleteObject(ws.font_ui);
    if (ws.font_bold) DeleteObject(ws.font_bold);
    if (ws.font_title) DeleteObject(ws.font_title);
    if (ws.icon_sm_owned && ws.icon_sm) DestroyIcon(ws.icon_sm);
    if (ws.icon_big_owned && ws.icon_big) DestroyIcon(ws.icon_big);

    if (ws.canceled) return -1;
    return ws.launch_after ? 1 : 0;
}

#else

int nt_gui_run(NtConfig *cfg, const NtOsCaps *caps, int keep_console) {
    (void)cfg;
    (void)caps;
    (void)keep_console;
    return 1;
}

int nt_gui_run_setup_wizard(NtConfig *cfg, const NtOsCaps *caps,
                            int is_first_run, int keep_console) {
    (void)cfg;
    (void)caps;
    (void)is_first_run;
    (void)keep_console;
    return -1;
}

#endif /* _WIN32 */
