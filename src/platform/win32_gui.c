#include "platform/win32_gui.h"

#ifdef _WIN32

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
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
#include "core/md_lite.h"
#include "core/sec.h"
#include "core/skills.h"
#include "core/store.h"
#include "core/strbuf.h"
#include "core/tools_dispatch.h"
#include "net/mcp_client.h"
#include "platform/install_helper.h"
#include "platform/utf.h"
#include "platform/win32_help.h"
#include "platform/win32_imgview.h"
#include "platform/win32_riched_img.h"
#include "tools/fs_tools.h"

#ifndef EM_EXLIMITTEXT
#define EM_EXLIMITTEXT (WM_USER + 53)
#endif
#ifndef EM_SETBKGNDCOLOR
#define EM_SETBKGNDCOLOR (WM_USER + 67)
#endif
#ifndef EM_SETBKGNDCOLOR
#define EM_SETBKGNDCOLOR (WM_USER + 67)
#endif
#ifndef EM_FINDTEXTEXW
#define EM_FINDTEXTEXW (WM_USER + 124)
#endif
#ifndef EM_GETTEXTRANGE
#define EM_GETTEXTRANGE (WM_USER + 75)
#endif
#ifndef CFM_BACKCOLOR
#define CFM_BACKCOLOR 0x04000000
#endif
#ifndef CFE_AUTOBACKCOLOR
#define CFE_AUTOBACKCOLOR 0x04000000
#endif
#ifndef FR_DOWN
#define FR_DOWN 0x00000001
#endif
#ifndef FR_MATCHCASE
#define FR_MATCHCASE 0x00000004
#endif
#ifndef NOTIFYICONDATAW_V1_SIZE
#define NOTIFYICONDATAW_V1_SIZE FIELD_OFFSET(NOTIFYICONDATAW, szTip[64])
#endif
#ifndef NOTIFYICONDATAW_V2_SIZE
#define NOTIFYICONDATAW_V2_SIZE (FIELD_OFFSET(NOTIFYICONDATAW, dwInfoFlags) + sizeof(DWORD))
#endif
#ifndef NIF_INFO
#define NIF_INFO 0x00000010
#endif
#ifndef NIIF_INFO
#define NIIF_INFO 0x00000001
#endif
#ifndef NIIF_WARNING
#define NIIF_WARNING 0x00000002
#endif
#ifndef NIIF_ERROR
#define NIIF_ERROR 0x00000003
#endif
#ifndef NIN_BALLOONUSERCLICK
#define NIN_BALLOONUSERCLICK (WM_USER + 5)
#endif
#ifndef IDC_HAND
#define IDC_HAND MAKEINTRESOURCE(32649)
#endif

/* Window class names */
#define NTCODE_MAIN_CLASS      L"NTcodeMainWnd"
#define NTCODE_APPROVAL_CLASS  L"NTcodeApprovalDlg"
#define NTCODE_SETTINGS_CLASS  L"NTcodeSettingsDlg"
#define NTCODE_TABPAGE_CLASS   L"NTcodeTabPage"
#define NTCODE_SESSIONS_CLASS  L"NTcodeSessionsDlg"
#define NTCODE_INSPECTOR_CLASS L"NTcodeInspectorDlg"
#define NTCODE_PROVIDER_CLASS  L"NTcodeProviderDlg"
#define NTCODE_MCP_CLASS       L"NTcodeMcpDlg"
#define NTCODE_PROMPT_CLASS    L"NTcodePromptDlg"
#define NTCODE_FIND_CLASS      L"NTcodeFindDlg"
#define NTCODE_LOGVIEW_CLASS   L"NTcodeLogViewDlg"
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
#define WM_APP_CAP_CHECK  (WM_APP + 9)
#define WM_APP_BG_EVENT   (WM_APP + 10)

#define IDT_ACTIVITY_TIMER 10
#define IDT_LOGVIEW_TIMER  11

#define NTCODE_TRAY_ID     1
#define IDI_NTCODE         101
#define IDI_CAP_PROVIDERS  102
#define IDI_CAP_MODEL      103
#define IDI_CAP_MODEL_AGT  104
#define IDI_CAP_MODEL_SUB  105
#define IDI_CAP_TOOLS      106
#define IDI_CAP_MCP        107
#define IDI_CAP_SKILLS     108
#define IDI_CAP_ITEM       109

#ifndef EM_SETZOOM
#define EM_SETZOOM (WM_USER + 225)
#endif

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
    ID_HSPLITTER,
    ID_LBL_CAPS,
    ID_CAP_TREE,
    ID_RSPLITTER,
    ID_LBL_SUBS,
    ID_BTN_CLEAR_SUBS,
    ID_LV_SUBS,
    ID_RHSPLITTER,
    ID_LBL_TASKS,
    ID_BTN_CLEAR_TASKS,
    ID_LV_TASKS,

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
    IDM_MODE_JUDGE,

    IDM_VIEW_FIND,
    IDM_VIEW_FIND_NEXT,
    IDM_VIEW_RESET_ZOOM,
    IDM_VIEW_THEME_PAPER,
    IDM_VIEW_THEME_GREEN,
    IDM_VIEW_THEME_AMBER,
    IDM_VIEW_INLINE_IMG,
    IDM_VIEW_ACTIVITY,

    IDM_TOOLS_UNDO,
    IDM_TOOLS_INSPECTOR,
    IDM_TOOLS_COMPACT,
    IDM_TOOLS_CLEAR,
    IDM_TOOLS_THINKING,
    IDM_TOOLS_TOKENS,
    IDM_TOOLS_CAPS,
    IDM_TOOLS_REFRESH,
    IDM_TOOLS_ACTIVITY,
    IDM_TOOLS_TLS_PROXY,
    IDM_TOOLS_MEM_REINDEX,

    IDM_HELP_TOPICS,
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
    ID_SET_TAB = 3100,
    ID_SET_BASE_URL = 3101,
    ID_SET_API_KEY,
    ID_SET_SHOW_KEY,
    ID_SET_MODEL,
    ID_SET_EFFORT,
    ID_SET_TRUST_CWD,
    ID_SET_MAX_TURNS,
    ID_SET_MAX_SUBAGENTS,
    ID_SET_MCP_TIMEOUT,
    ID_SET_LLM_TIMEOUT,
    ID_SET_VERIFY_TLS,
    ID_SET_PROXY_EN,
    ID_SET_PROXY_PORT,
    ID_SET_REASON_HIST,
    ID_SET_CACHE_KEY,
    ID_SET_THEME,
    ID_SET_INLINE_IMG,
    ID_SET_ENC_SESS,
    ID_SET_N_TURN,
    ID_SET_N_APPR,
    ID_SET_N_CTRL,
    ID_SET_N_BG,
    ID_SET_N_UNFOCUS,
    ID_SET_N_SND_TURN,
    ID_SET_N_SND_STYLE,
    ID_SET_N_TEST,
    ID_SET_N_SND_APPR,
    ID_SET_N_FLASH,
    ID_SET_MEM_EN,
    ID_SET_MEM_WS,
    ID_SET_MEM_DISTILL,
    ID_SET_EMBED_MODE,
    ID_SET_EMBED_PROV,
    ID_SET_EMBED_MODEL,
    ID_SET_EMBED_STATIC,
    ID_SET_EMBED_BROWSE,
    ID_SET_GLOBAL_PATH,
    ID_SET_WS_PATH,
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
    ID_SESS_DELETE,
    ID_SESS_PURGE,
    ID_SESS_CLOSE,

    /* Undo / Mutations Inspector dialog controls */
    ID_INSP_ALL = 3401,
    ID_INSP_LIST,
    ID_INSP_DIFF,
    ID_INSP_RESTORE,
    ID_INSP_UNDO_TURN,
    ID_INSP_REFRESH,
    ID_INSP_CLOSE,

    /* Provider / MCP / Prompt dialog controls */
    ID_PRV_NAME = 3501,
    ID_PRV_URL,
    ID_PRV_KEY,
    ID_PRV_SHOW_KEY,
    ID_PRV_MODEL,
    ID_PRV_OK,
    ID_PRV_CANCEL,

    ID_MCP_PRESET = 3601,
    ID_MCP_NAME,
    ID_MCP_URL,
    ID_MCP_TRANSPORT,
    ID_MCP_AUTH_HDR,
    ID_MCP_AUTH_PFX,
    ID_MCP_KEY,
    ID_MCP_SHOW_KEY,
    ID_MCP_CONNECT,
    ID_MCP_OK,
    ID_MCP_CANCEL,

    ID_PMT_EDIT = 3701,
    ID_PMT_OK,
    ID_PMT_CANCEL,

    ID_FIND_EDIT = 3801,
    ID_FIND_CASE,
    ID_FIND_NEXT,
    ID_FIND_CLOSE,

    /* Live log / transcript viewer controls */
    ID_LOGV_META = 3901,
    ID_LOGV_EDIT,
    ID_LOGV_STOP,
    ID_LOGV_NOTEPAD,
    ID_LOGV_REFRESH,
    ID_LOGV_CLOSE,

    /* Activity panel context menu */
    IDM_ACT_VIEW = 4001,
    IDM_ACT_STOP,
    IDM_ACT_NOTEPAD,
    IDM_ACT_CLEAR_DONE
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

typedef struct GuiBgEventMsg {
    int is_subagent;
    int item_id;
    char label[96];
    char role[16];
    char state_name[24];
    unsigned long exit_code;
    int want_wakeup;
    char summary[320];
} GuiBgEventMsg;

typedef struct ApprovalState {
    NtApprovalReply reply;
    int done;
} ApprovalState;

typedef struct SettingsState {
    struct GuiState *gui;
    NtConfig *cfg;
    HWND h_tab;
    HWND h_page[5];
    int active_tab;
    HWND h_base_url;
    HWND h_api_key;
    HWND h_show_key;
    HWND h_model;
    HWND h_effort;
    HWND h_trust;
    HWND h_max_turns;
    HWND h_max_subagents;
    HWND h_reason_hist;
    HWND h_cache_key;
    HWND h_mcp_timeout;
    HWND h_llm_timeout;
    HWND h_verify_tls;
    HWND h_proxy_en;
    HWND h_proxy_port;
    HWND h_theme;
    HWND h_inline_img;
    HWND h_enc_sess;
    HWND h_n_turn;
    HWND h_n_appr;
    HWND h_n_ctrl;
    HWND h_n_bg;
    HWND h_n_unfocus;
    HWND h_n_snd_turn;
    HWND h_n_snd_style;
    HWND h_n_test;
    HWND h_n_snd_appr;
    HWND h_n_flash;
    HWND h_mem_en;
    HWND h_mem_ws;
    HWND h_mem_distill;
    HWND h_embed_mode;
    HWND h_embed_prov;
    HWND h_embed_model;
    HWND h_embed_static;
    HWND h_global_path;
    HWND h_ws_path;
    int ok_pressed;
    int done;
} SettingsState;

typedef struct NtTranscriptChunk {
    NtColor col;
    char *text;
    size_t len;
} NtTranscriptChunk;

#define GUI_MAX_INLINE_THUMBS 10
#define GUI_THUMB_MAX_W       320
#define GUI_THUMB_MAX_H       200

typedef struct NtTranscriptLink {
    long cp_min;
    long cp_max;
    char *url;
    int is_titled;
    int is_thumb;
    int thumb_w;
    int thumb_h;
} NtTranscriptLink;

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
    HCURSOR cur_hsplit;
    HCURSOR cur_hand;
    HIMAGELIST h_cap_iml;
    HANDLE h_sym_font;

    int side_w;
    int ws_pane_h;
    int show_activity;
    int right_w;
    int right_sub_h;
    int last_cw;
    int last_ch;
    int dragging_split;
    int dragging_hsplit;
    int dragging_rsplit;
    int dragging_rhsplit;
    int show_token_lines;

    HWND h_lbl_ws;
    HWND h_btn_open_ws;
    HWND h_tree;
    HWND h_hsplit;
    HWND h_lbl_caps;
    HWND h_cap_tree;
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
    HWND h_rsplit;
    HWND h_lbl_subs;
    HWND h_btn_clear_subs;
    HWND h_lv_subs;
    HWND h_rhsplit;
    HWND h_lbl_tasks;
    HWND h_btn_clear_tasks;
    HWND h_lv_tasks;
    HWND h_status;

    WNDPROC orig_input_proc;
    WNDPROC orig_transcript_proc;

    NtConfig *cfg;
    const NtOsCaps *caps;
    NtAgentSession *session;
    NtStrBuf transcript_log;
    NtTranscriptChunk *chunks;
    size_t chunk_count;
    size_t chunk_cap;
    NtMdState md_state;
    NtStrBuf md_line_buf;
    int md_line_active;
    long md_line_start;
    int in_thinking_block;
    NtStrBuf dim_line_buf;
    int dim_line_active;
    long dim_line_start;
    char **md_tbl_rows;
    size_t md_tbl_count;
    size_t md_tbl_cap;
    int md_tbl_confirmed;
    NtTranscriptLink *links;
    size_t link_count;
    size_t link_cap;
    int inline_thumb_count;
    char last_turn_thumb_path[MAX_PATH * 2];
    const char *pressed_thumb_url;
    DWORD last_ctrl_notify_tick;
    HWND h_find_dlg;
    HWND h_find_edit;
    HWND h_find_case;
    char find_query[128];
    int find_match_case;
    NtUsage last_total_usage;
    NtUsage last_turn_usage;

    HANDLE h_worker;
    HANDLE cancel_event;
    HANDLE appr_done_event;
    CRITICAL_SECTION appr_cs;
    int appr_cs_init;
    NtApprovalReply appr_reply;
    struct PendingWakeup *pending_wakeups;
    size_t pending_wakeup_count;
    int last_bg_tasks;
    int last_bg_subs;
    volatile LONG cancel_flag;
    int is_busy;
    volatile LONG closing;
    char status_text[128];
} GuiState;

static GuiState *g_state = NULL;
static void print_welcome_banner(GuiState *g);
static void set_status_text(GuiState *g, const char *text);
static void refresh_activity_lists(GuiState *g);
static void toggle_activity_panel(GuiState *g);
static void clear_pending_wakeups(GuiState *g);
static void layout_controls(GuiState *g, int cw, int ch);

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

typedef struct GuiThemePalette {
    COLORREF bg;
    COLORREF def_fg;
    COLORREF bright_fg;
    COLORREF dim_fg;
    COLORREF cyan_fg;
    COLORREF yellow_fg;
    COLORREF green_fg;
    COLORREF red_fg;
    COLORREF magenta_fg;
    COLORREF code_fg;
    COLORREF code_bg;
    COLORREF block_fg;
    COLORREF block_bg;
    COLORREF heading_fg;
    COLORREF link_fg;
} GuiThemePalette;

static const GuiThemePalette *get_theme_palette(const GuiState *g) {
    static const GuiThemePalette P_PAPER = {
        RGB(255, 255, 255), RGB(20, 20, 20), RGB(12, 12, 12), RGB(110, 110, 110),
        RGB(0, 88, 138), RGB(148, 92, 0), RGB(0, 118, 0), RGB(185, 0, 0), RGB(128, 0, 128),
        RGB(132, 32, 64), RGB(240, 240, 244), RGB(24, 24, 32), RGB(244, 244, 248),
        RGB(0, 56, 112), RGB(0, 72, 168)
    };
    static const GuiThemePalette P_CRT_GREEN = {
        RGB(14, 20, 16), RGB(170, 235, 180), RGB(196, 255, 198), RGB(96, 148, 108),
        RGB(112, 230, 224), RGB(236, 212, 92), RGB(92, 245, 122), RGB(255, 106, 102), RGB(220, 132, 255),
        RGB(150, 255, 165), RGB(24, 38, 28), RGB(164, 255, 178), RGB(20, 32, 24),
        RGB(118, 255, 162), RGB(108, 218, 255)
    };
    static const GuiThemePalette P_CRT_AMBER = {
        RGB(22, 16, 10), RGB(242, 198, 120), RGB(255, 214, 128), RGB(158, 118, 64),
        RGB(255, 226, 148), RGB(255, 186, 66), RGB(178, 232, 118), RGB(255, 104, 88), RGB(242, 148, 198),
        RGB(255, 206, 108), RGB(40, 28, 16), RGB(255, 212, 120), RGB(34, 24, 14),
        RGB(255, 198, 72), RGB(255, 232, 156)
    };
    NtUiTheme t = (g && g->cfg) ? g->cfg->ui_theme : NT_THEME_PAPER;
    if (t == NT_THEME_CRT_GREEN) return &P_CRT_GREEN;
    if (t == NT_THEME_CRT_AMBER) return &P_CRT_AMBER;
    return &P_PAPER;
}

static void color_to_style_themed(const GuiState *g, NtColor col, COLORREF *fg, int *bold) {
    const GuiThemePalette *p = get_theme_palette(g);
    *bold = 0;
    switch (col) {
        case NT_COL_BRIGHT:  *fg = p->bright_fg;  *bold = 1; break;
        case NT_COL_DIM:     *fg = p->dim_fg;     break;
        case NT_COL_CYAN:    *fg = p->cyan_fg;    *bold = 1; break;
        case NT_COL_YELLOW:  *fg = p->yellow_fg;  *bold = 1; break;
        case NT_COL_GREEN:   *fg = p->green_fg;   break;
        case NT_COL_RED:     *fg = p->red_fg;     *bold = 1; break;
        case NT_COL_MAGENTA: *fg = p->magenta_fg; *bold = 1; break;
        default:             *fg = p->def_fg;     break;
    }
}

static void free_transcript_links(GuiState *g) {
    if (!g) return;
    for (size_t i = 0; i < g->link_count; ++i) free(g->links[i].url);
    free(g->links);
    g->links = NULL;
    g->link_count = 0;
    g->link_cap = 0;
    g->inline_thumb_count = 0;
    g->last_turn_thumb_path[0] = '\0';
    g->pressed_thumb_url = NULL;
}

static void prune_transcript_links_from(GuiState *g, long cp_start) {
    if (!g) return;
    while (g->link_count > 0 && g->links[g->link_count - 1].cp_max > cp_start) {
        free(g->links[g->link_count - 1].url);
        g->link_count--;
    }
}

static void record_transcript_link_ex(GuiState *g, long cp_min, long cp_max,
                                      const char *url, size_t url_len,
                                      int is_titled, int is_thumb,
                                      int thumb_w, int thumb_h) {
    if (!g || !url || url_len == 0 || cp_max <= cp_min) return;
    if (g->link_count >= g->link_cap) {
        size_t nc = g->link_cap ? g->link_cap * 2 : 32;
        NtTranscriptLink *nl = (NtTranscriptLink *)realloc(g->links, nc * sizeof(NtTranscriptLink));
        if (!nl) return;
        g->links = nl;
        g->link_cap = nc;
    }
    char *copy = (char *)malloc(url_len + 1);
    if (!copy) return;
    memcpy(copy, url, url_len);
    copy[url_len] = '\0';
    g->links[g->link_count].cp_min = cp_min;
    g->links[g->link_count].cp_max = cp_max;
    g->links[g->link_count].url = copy;
    g->links[g->link_count].is_titled = is_titled ? 1 : 0;
    g->links[g->link_count].is_thumb = is_thumb ? 1 : 0;
    g->links[g->link_count].thumb_w = thumb_w;
    g->links[g->link_count].thumb_h = thumb_h;
    g->link_count++;
}

static void record_transcript_link(GuiState *g, long cp_min, long cp_max,
                                   const char *url, size_t url_len, int is_titled) {
    record_transcript_link_ex(g, cp_min, cp_max, url, url_len, is_titled, 0, 0, 0);
}

static int copy_utf8_to_clipboard(HWND owner, const char *utf8) {
    if (!utf8 || !utf8[0]) return -1;
    wchar_t *w = nt_utf8_to_utf16(utf8);
    if (!w) return -1;
    size_t bytes = (wcslen(w) + 1) * sizeof(wchar_t);
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hmem) {
        free(w);
        return -1;
    }
    void *dst = GlobalLock(hmem);
    if (!dst) {
        GlobalFree(hmem);
        free(w);
        return -1;
    }
    memcpy(dst, w, bytes);
    GlobalUnlock(hmem);
    free(w);

    if (!OpenClipboard(owner)) {
        GlobalFree(hmem);
        return -1;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hmem)) {
        CloseClipboard();
        GlobalFree(hmem);
        return -1;
    }
    CloseClipboard();
    return 0;
}

static const char *find_thumb_link_at_point(GuiState *g, int x, int y) {
    if (!g || !g->h_transcript || !g->use_riched || g->link_count == 0) return NULL;
    for (size_t i = 0; i < g->link_count; ++i) {
        const NtTranscriptLink *lk = &g->links[i];
        if (!lk->is_thumb || !lk->url || lk->thumb_w <= 0 || lk->thumb_h <= 0) continue;
        POINTL chpt = { 0, 0 };
        SendMessageW(g->h_transcript, EM_POSFROMCHAR, (WPARAM)&chpt, (LPARAM)lk->cp_min);
        if (x >= chpt.x - 2 && x <= chpt.x + lk->thumb_w + 4 &&
            y >= chpt.y - 2 && y <= chpt.y + lk->thumb_h + 4) {
            return lk->url;
        }
    }
    return NULL;
}

static const char *find_link_at_point(GuiState *g, int x, int y) {
    if (!g || !g->h_transcript || !g->use_riched || g->link_count == 0) return NULL;
    const char *thumb = find_thumb_link_at_point(g, x, y);
    if (thumb) return thumb;
    POINTL ptl = { x, y };
    LRESULT idx = SendMessageW(g->h_transcript, EM_CHARFROMPOS, 0, (LPARAM)&ptl);
    if (idx < 0) return NULL;
    long cp = (long)idx;
    const char *found = NULL;
    for (size_t i = 0; i < g->link_count; ++i) {
        if (cp >= g->links[i].cp_min && cp < g->links[i].cp_max) {
            found = g->links[i].url;
            break;
        }
    }
    if (!found) return NULL;
    /* Guard against clicks on trailing empty whitespace past the end of a line. */
    POINTL chpt = { 0, 0 };
    SendMessageW(g->h_transcript, EM_POSFROMCHAR, (WPARAM)&chpt, (LPARAM)cp);
    int dy = (int)(ptl.y - chpt.y);
    if (dy < -4 || dy > 22) return NULL;
    if (ptl.x < chpt.x - 4 || ptl.x > chpt.x + 28) return NULL;
    return found;
}

static void append_wbuf_clean(const wchar_t *wbuf, long start, long end, NtStrBuf *out) {
    if (!wbuf || end <= start || !out) return;
    size_t n = (size_t)(end - start);
    wchar_t *tmp = (wchar_t *)malloc((n + 1) * sizeof(wchar_t));
    if (!tmp) return;
    size_t wlen = 0;
    for (long i = start; i < end; ++i) {
        if (wbuf[i] != 0xFFFCu) tmp[wlen++] = wbuf[i];
    }
    tmp[wlen] = L'\0';
    if (wlen > 0) {
        char *u = nt_utf16_to_utf8(tmp);
        if (u) {
            nt_normalize_line_endings(u, strlen(u), 1, out);
            free(u);
        }
    }
    free(tmp);
}

static int copy_transcript_selection_with_urls(GuiState *g) {
    if (!g || !g->h_transcript || !g->use_riched) return -1;
    CHARRANGE cr = { 0, 0 };
    SendMessageW(g->h_transcript, EM_EXGETSEL, 0, (LPARAM)&cr);
    if (cr.cpMax <= cr.cpMin) return 0;

    int needs_custom = 0;
    for (size_t i = 0; i < g->link_count; ++i) {
        const NtTranscriptLink *lk = &g->links[i];
        if ((lk->is_titled || lk->is_thumb) && lk->cp_max > cr.cpMin && lk->cp_min < cr.cpMax) {
            needs_custom = 1;
            break;
        }
    }
    if (!needs_custom) return -1; /* let RichEdit handle plain selection copy */

    size_t span = (size_t)(cr.cpMax - cr.cpMin);
    wchar_t *wbuf = (wchar_t *)calloc(span + 2, sizeof(wchar_t));
    if (!wbuf) return -1;
    TEXTRANGEW tr;
    tr.chrg = cr;
    tr.lpstrText = wbuf;
    LRESULT got_l = SendMessageW(g->h_transcript, EM_GETTEXTRANGE, 0, (LPARAM)&tr);
    if (got_l <= 0) {
        free(wbuf);
        return -1;
    }
    long got = (long)got_l;

    NtStrBuf out;
    nt_sb_init(&out);
    long cursor = 0;
    for (size_t i = 0; i < g->link_count; ++i) {
        const NtTranscriptLink *lk = &g->links[i];
        if (!lk->is_titled || lk->is_thumb || !lk->url || !lk->url[0]) continue;
        if (lk->cp_max <= cr.cpMin || lk->cp_min >= cr.cpMax) continue;
        long e = (lk->cp_max < cr.cpMax) ? (lk->cp_max - cr.cpMin) : got;
        if (e > cursor) {
            append_wbuf_clean(wbuf, cursor, e, &out);
            cursor = e;
        }
        nt_sb_append_str(&out, " (");
        nt_sb_append_str(&out, lk->url);
        nt_sb_append_char(&out, ')');
    }
    if (cursor < got) {
        append_wbuf_clean(wbuf, cursor, got, &out);
    }
    free(wbuf);

    int rc = copy_utf8_to_clipboard(g->hwnd, out.data ? out.data : "");
    nt_sb_free(&out);
    return (rc == 0) ? 0 : -1;
}

static const char *path_basename_utf8(const char *path) {
    if (!path) return "";
    const char *last = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') last = p + 1;
    }
    return last;
}

static void resolve_workspace_path(GuiState *g, const char *rel_or_abs, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!rel_or_abs || !rel_or_abs[0]) return;
    int is_abs = 0;
    if ((rel_or_abs[0] == '\\' && rel_or_abs[1] == '\\') ||
        (((rel_or_abs[0] >= 'A' && rel_or_abs[0] <= 'Z') || (rel_or_abs[0] >= 'a' && rel_or_abs[0] <= 'z')) &&
         rel_or_abs[1] == ':')) {
        is_abs = 1;
    }
    if (is_abs) {
        size_t rl = strlen(rel_or_abs);
        if (rl >= cap) rl = cap - 1;
        memcpy(out, rel_or_abs, rl);
        out[rl] = '\0';
    } else {
        const char *cwd = (g && g->session) ? nt_session_cwd(g->session) : ".";
        size_t cl = strlen(cwd);
        if (cl + 1 < cap) {
            memcpy(out, cwd, cl);
            out[cl] = '\\';
            size_t avail = cap - cl - 2;
            size_t rl = strlen(rel_or_abs);
            if (rl > avail) rl = avail;
            memcpy(out + cl + 1, rel_or_abs, rl);
            out[cl + 1 + rl] = '\0';
        }
    }
}

static void open_or_copy_link_target(GuiState *g, const char *url) {
    if (!g || !url || !url[0]) return;
    char img_rel[MAX_PATH * 2];
    if (!(GetKeyState(VK_SHIFT) & 0x8000) &&
        nt_md_is_local_image_target(url, strlen(url), img_rel, sizeof(img_rel))) {
        char full[MAX_PATH * 2];
        resolve_workspace_path(g, img_rel, full, sizeof(full));
        wchar_t *wfull = nt_utf8_to_utf16(full);
        DWORD attr = INVALID_FILE_ATTRIBUTES;
        if (wfull) {
            attr = GetFileAttributesW(wfull);
            free(wfull);
        }
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            nt_imgview_open(g->hwnd, g->hinst, g->font_ui, g->font_bold, full);
            char msgbuf[128];
            snprintf(msgbuf, sizeof(msgbuf), "Opened image: %.105s", path_basename_utf8(full));
            set_status_text(g, msgbuf);
        } else if (copy_utf8_to_clipboard(g->hwnd, url) == 0) {
            char msgbuf[128];
            snprintf(msgbuf, sizeof(msgbuf), "Image not found (copied path): %.90s", url);
            set_status_text(g, msgbuf);
        }
    } else if (copy_utf8_to_clipboard(g->hwnd, url) == 0) {
        char msgbuf[128];
        snprintf(msgbuf, sizeof(msgbuf), "Copied URL: %.100s", url);
        set_status_text(g, msgbuf);
    } else {
        set_status_text(g, "Failed to copy URL to clipboard");
    }
}

static LRESULT CALLBACK transcript_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GuiState *g = g_state;
    if (!g) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_COPY) {
        if (copy_transcript_selection_with_urls(g) == 0) return 0;
    } else if (msg == WM_KEYDOWN && (wp == 'C' || wp == VK_INSERT) &&
               (GetKeyState(VK_CONTROL) & 0x8000)) {
        if (copy_transcript_selection_with_urls(g) == 0) return 0;
    } else if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT && g->cur_hand) {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        if (find_link_at_point(g, pt.x, pt.y)) {
            SetCursor(g->cur_hand);
            return TRUE;
        }
    } else if (msg == WM_LBUTTONDOWN) {
        int mx = (int)(short)LOWORD(lp);
        int my = (int)(short)HIWORD(lp);
        const char *thumb = find_thumb_link_at_point(g, mx, my);
        if (thumb) {
            g->pressed_thumb_url = thumb;
            SetFocus(hwnd);
            return 0; /* avoid ugly RichEdit OLE resize handles on click */
        }
        g->pressed_thumb_url = NULL;
    } else if (msg == WM_LBUTTONUP) {
        if (g->pressed_thumb_url) {
            int mx = (int)(short)LOWORD(lp);
            int my = (int)(short)HIWORD(lp);
            const char *want = g->pressed_thumb_url;
            g->pressed_thumb_url = NULL;
            const char *now = find_thumb_link_at_point(g, mx, my);
            if (now && now == want) {
                open_or_copy_link_target(g, want);
            }
            return 0;
        }
        LRESULT res = CallWindowProcW(g->orig_transcript_proc, hwnd, msg, wp, lp);
        CHARRANGE cr = { 0, 0 };
        SendMessageW(hwnd, EM_EXGETSEL, 0, (LPARAM)&cr);
        if (cr.cpMin == cr.cpMax) {
            int mx = (int)(short)LOWORD(lp);
            int my = (int)(short)HIWORD(lp);
            const char *url = find_link_at_point(g, mx, my);
            open_or_copy_link_target(g, url);
        }
        return res;
    }
    return CallWindowProcW(g->orig_transcript_proc, hwnd, msg, wp, lp);
}

static int is_sym_fallback_wchar(wchar_t ch) {
    return (ch >= 0x2190 && ch <= 0x27BF) || ch == 0x2139;
}

static void riched_append_fmt_link(GuiState *g, const char *utf8, size_t len,
                                   COLORREF fg, int has_bg, COLORREF bg,
                                   int bold, int italic, int underline,
                                   int mono, int y_height,
                                   const char *link_url, size_t link_url_len,
                                   int link_is_titled) {
    if (!g || !g->h_transcript || !utf8 || len == 0) return;
    int has_sym = (g->h_sym_font != NULL);
    NtStrBuf norm;
    nt_sb_init(&norm);
    nt_md_normalize_display_glyphs(utf8, len, has_sym, &norm);
    wchar_t *w = nt_utf8_to_utf16(norm.data ? norm.data : "");
    nt_sb_free(&norm);
    if (!w) return;
    if (w[0] == L'\0') {
        free(w);
        return;
    }

    CHARRANGE cr = { -1, -1 };
    SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&cr);
    long cp_start = 0;
    if (link_url && link_url_len > 0) {
        SendMessageW(g->h_transcript, EM_EXGETSEL, 0, (LPARAM)&cr);
        cp_start = cr.cpMax;
    }

    CHARFORMAT2W cf;
    memset(&cf, 0, sizeof(cf));
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_FACE | CFM_SIZE;
    cf.crTextColor = fg;
    cf.crBackColor = has_bg ? bg : fg;
    cf.dwEffects = (bold ? CFE_BOLD : 0) |
                   (italic ? CFE_ITALIC : 0) |
                   (underline ? CFE_UNDERLINE : 0) |
                   (has_bg ? 0 : CFE_AUTOBACKCOLOR);
    cf.yHeight = y_height;

    const wchar_t *base_face = mono ? L"Courier New" : L"Tahoma";
    if (!has_sym) {
        wcscpy(cf.szFaceName, base_face);
        SendMessageW(g->h_transcript, EM_SETCHARFORMAT, (WPARAM)SCF_SELECTION, (LPARAM)&cf);
        SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)w);
    } else {
        size_t pos = 0;
        while (w[pos]) {
            int want_sym = is_sym_fallback_wchar(w[pos]);
            size_t end = pos + 1;
            while (w[end] && is_sym_fallback_wchar(w[end]) == want_sym) ++end;
            wchar_t saved = w[end];
            w[end] = L'\0';
            wcscpy(cf.szFaceName, want_sym ? L"DejaVu Sans" : base_face);
            SendMessageW(g->h_transcript, EM_SETCHARFORMAT, (WPARAM)SCF_SELECTION, (LPARAM)&cf);
            SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)(w + pos));
            w[end] = saved;
            pos = end;
        }
    }
    free(w);

    if (link_url && link_url_len > 0) {
        CHARRANGE cr_end = { -1, -1 };
        SendMessageW(g->h_transcript, EM_EXGETSEL, 0, (LPARAM)&cr_end);
        record_transcript_link(g, cp_start, cr_end.cpMax, link_url, link_url_len, link_is_titled);
    }
}

static void riched_append_fmt(GuiState *g, const char *utf8, size_t len,
                              COLORREF fg, int has_bg, COLORREF bg,
                              int bold, int italic, int underline,
                              int mono, int y_height) {
    riched_append_fmt_link(g, utf8, len, fg, has_bg, bg, bold, italic, underline, mono, y_height, NULL, 0, 0);
}

static void riched_emit_inline_spans(GuiState *g, const NtMdParsedLine *pl, int mono_base,
                                     int has_row_bg, COLORREF row_bg, int bold_base) {
    const GuiThemePalette *p = get_theme_palette(g);
    int base_yh = mono_base ? 175 : 185;
    for (size_t i = 0; i < pl->count; ++i) {
        const NtMdSpan *sp = &pl->spans[i];
        const char *txt = pl->arena.data + sp->offset;
        const char *url = sp->url_len > 0 ? (pl->arena.data + sp->url_offset) : NULL;
        int is_bold = bold_base || ((sp->flags & NT_MD_FLAG_BOLD) != 0);
        int is_italic = ((sp->flags & NT_MD_FLAG_ITALIC) != 0);
        int is_code = ((sp->flags & NT_MD_FLAG_CODE) != 0);
        switch (sp->kind) {
            case NT_MD_HEADING: {
                int yh = (pl->heading_level == 1) ? 220 : (pl->heading_level == 2 ? 205 : 190);
                riched_append_fmt(g, txt, sp->len, p->heading_fg, 0, 0, 1, 0, 0, 0, yh);
                break;
            }
            case NT_MD_BOLD:
                riched_append_fmt(g, txt, sp->len, p->bright_fg, has_row_bg, row_bg, 1, is_italic, 0, mono_base, base_yh);
                break;
            case NT_MD_ITALIC:
                riched_append_fmt(g, txt, sp->len, is_bold ? p->bright_fg : p->def_fg, has_row_bg, row_bg, is_bold, 1, 0, mono_base, base_yh);
                break;
            case NT_MD_CODE_INLINE:
                riched_append_fmt(g, txt, sp->len, p->code_fg, 1, p->code_bg, is_bold, is_italic, 0, 1, 175);
                break;
            case NT_MD_CODE_BLOCK:
                riched_append_fmt(g, txt, sp->len, p->block_fg, 1, p->block_bg, 0, 0, 0, 1, 175);
                break;
            case NT_MD_FENCE:
                riched_append_fmt(g, txt, sp->len, p->dim_fg, 0, 0, 0, 0, 0, 1, 165);
                break;
            case NT_MD_LINK_TEXT:
                if (is_code) {
                    riched_append_fmt_link(g, txt, sp->len, p->link_fg, 1, p->code_bg,
                                           is_bold, is_italic, 1, 1, 175, url, sp->url_len, 1);
                } else {
                    riched_append_fmt_link(g, txt, sp->len, p->link_fg, has_row_bg, row_bg,
                                           is_bold, is_italic, 1, mono_base, base_yh, url, sp->url_len, 1);
                }
                break;
            case NT_MD_LINK_URL:
                riched_append_fmt_link(g, txt, sp->len, p->link_fg, has_row_bg, row_bg,
                                       is_bold, is_italic, 1, mono_base, 170, url, sp->url_len, 0);
                break;
            default:
                riched_append_fmt(g, txt, sp->len, is_bold ? p->bright_fg : p->def_fg,
                                  has_row_bg, row_bg, is_bold, is_italic, 0, mono_base, base_yh);
                break;
        }
    }
}

static void riched_append_inline_thumb_ex(GuiState *g, const char *raw_target, int dedupe_same_turn) {
    if (!g || !g->h_transcript || !g->use_riched || !raw_target || !raw_target[0]) return;
    if (!g->cfg || !g->cfg->show_inline_images) return;
    if (g->inline_thumb_count >= GUI_MAX_INLINE_THUMBS) return;

    char img_norm[MAX_PATH * 2];
    if (!nt_md_is_local_image_target(raw_target, strlen(raw_target), img_norm, sizeof(img_norm))) return;
    char full[MAX_PATH * 2];
    resolve_workspace_path(g, img_norm, full, sizeof(full));
    if (dedupe_same_turn && g->last_turn_thumb_path[0] &&
        nt_stricmp(g->last_turn_thumb_path, full) == 0) {
        return;
    }
    wchar_t *wfull = nt_utf8_to_utf16(full);
    DWORD attr = INVALID_FILE_ATTRIBUTES;
    if (wfull) {
        attr = GetFileAttributesW(wfull);
        free(wfull);
    }
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return;

    CHARRANGE cr = { -1, -1 };
    SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&cr);
    SendMessageW(g->h_transcript, EM_EXGETSEL, 0, (LPARAM)&cr);
    long cp_start = cr.cpMax;

    int tw = 0, th = 0;
    SendMessageW(g->h_transcript, EM_SETREADONLY, FALSE, 0);
    int irc = nt_riched_insert_image_thumb(g->h_transcript, full,
                                           GUI_THUMB_MAX_W, GUI_THUMB_MAX_H,
                                           &tw, &th);
    SendMessageW(g->h_transcript, EM_SETREADONLY, TRUE, 0);
    if (irc == 0) {
        record_transcript_link_ex(g, cp_start, cp_start + 1, raw_target, strlen(raw_target),
                                  0, 1, tw, th);
        g->inline_thumb_count++;
        snprintf(g->last_turn_thumb_path, sizeof(g->last_turn_thumb_path), "%s", full);
        const GuiThemePalette *p = get_theme_palette(g);
        riched_append_fmt(g, "\r\n", 2, p->def_fg, 0, 0, 0, 0, 0, 0, 120);
    }
}

static void riched_append_inline_thumb(GuiState *g, const char *raw_target) {
    riched_append_inline_thumb_ex(g, raw_target, 0);
}

static void riched_emit_md_line(GuiState *g, const char *line, size_t len, int add_newline) {
    const GuiThemePalette *p = get_theme_palette(g);
    NtMdParsedLine pl;
    nt_md_line_init(&pl);
    nt_md_parse_line(&g->md_state, line ? line : "", len, &pl);
    riched_emit_inline_spans(g, &pl, 0, 0, 0, 0);
    if (add_newline) {
        if (pl.is_code_block) {
            riched_append_fmt(g, "\r\n", 2, p->block_fg, 1, p->block_bg, 0, 0, 0, 1, 175);
        } else {
            riched_append_fmt(g, "\r\n", 2, p->def_fg, 0, 0, 0, 0, 0, 0, 185);
        }
    }
    if (!pl.is_code_block && g->cfg && g->cfg->show_inline_images &&
        g->inline_thumb_count < GUI_MAX_INLINE_THUMBS) {
        char imgs[2][MAX_PATH * 2];
        int nimgs = 0;
        for (size_t i = 0; i < pl.count && nimgs < 2; ++i) {
            const NtMdSpan *sp = &pl.spans[i];
            if (sp->kind != NT_MD_LINK_TEXT || sp->url_len == 0) continue;
            const char *url = pl.arena.data + sp->url_offset;
            char norm[MAX_PATH * 2];
            if (!nt_md_is_local_image_target(url, sp->url_len, norm, sizeof(norm))) continue;
            int dup = 0;
            for (int k = 0; k < nimgs; ++k) {
                if (strcmp(imgs[k], norm) == 0) { dup = 1; break; }
            }
            if (!dup) {
                snprintf(imgs[nimgs], sizeof(imgs[nimgs]), "%s", norm);
                nimgs++;
            }
        }
        for (int k = 0; k < nimgs; ++k) {
            if (!add_newline) {
                riched_append_fmt(g, "\r\n", 2, p->def_fg, 0, 0, 0, 0, 0, 0, 120);
            }
            riched_append_inline_thumb_ex(g, imgs[k], 1);
        }
    }
    nt_md_line_free(&pl);
}

static void free_md_table(GuiState *g) {
    if (!g) return;
    for (size_t i = 0; i < g->md_tbl_count; ++i) free(g->md_tbl_rows[i]);
    free(g->md_tbl_rows);
    g->md_tbl_rows = NULL;
    g->md_tbl_count = 0;
    g->md_tbl_cap = 0;
    g->md_tbl_confirmed = 0;
}

static void md_table_push_row(GuiState *g, const char *line, size_t len) {
    if (!g || !line) return;
    if (g->md_tbl_count >= g->md_tbl_cap) {
        size_t nc = g->md_tbl_cap ? g->md_tbl_cap * 2 : 8;
        char **na = (char **)realloc(g->md_tbl_rows, nc * sizeof(char *));
        if (!na) return;
        g->md_tbl_rows = na;
        g->md_tbl_cap = nc;
    }
    char *copy = (char *)malloc(len + 1);
    if (!copy) return;
    memcpy(copy, line, len);
    copy[len] = '\0';
    g->md_tbl_rows[g->md_tbl_count++] = copy;
}

static void append_repeat_char(GuiState *g, char ch, size_t n, COLORREF fg, int has_bg, COLORREF bg, int yh) {
    if (n == 0) return;
    char buf[128];
    if (n > sizeof(buf)) n = sizeof(buf);
    memset(buf, ch, n);
    riched_append_fmt(g, buf, n, fg, has_bg, bg, 0, 0, 0, 1, yh);
}

static void riched_emit_md_table(GuiState *g) {
    if (!g || g->md_tbl_count == 0) return;
    const GuiThemePalette *p = get_theme_palette(g);
    size_t nrows = g->md_tbl_count;
    char ***grid = (char ***)calloc(nrows, sizeof(char **));
    size_t *ccount = (size_t *)calloc(nrows, sizeof(size_t));
    if (!grid || !ccount) {
        free(grid);
        free(ccount);
        return;
    }

    size_t max_cols = 0;
    for (size_t r = 0; r < nrows; ++r) {
        if (nt_md_split_table_row(g->md_tbl_rows[r], strlen(g->md_tbl_rows[r]), &grid[r], &ccount[r]) == 0) {
            if (ccount[r] > max_cols) max_cols = ccount[r];
        }
    }
    if (max_cols == 0) goto done;
    if (max_cols > 12) max_cols = 12;

    size_t col_w[12] = {0};
    size_t max_cell = 0;
    for (size_t r = 0; r < nrows; ++r) {
        for (size_t c = 0; c < ccount[r] && c < max_cols; ++c) {
            size_t vw = nt_md_inline_visible_len(grid[r][c], strlen(grid[r][c]));
            if (vw > col_w[c]) col_w[c] = vw;
            if (vw > max_cell) max_cell = vw;
        }
    }
    size_t total_w = (max_cols > 1) ? ((max_cols - 1) * 3) : 0;
    for (size_t c = 0; c < max_cols; ++c) total_w += col_w[c];

    NtMdParsedLine pl;
    nt_md_line_init(&pl);

    if (total_w <= 74 && max_cell <= 44) {
        /* Compact aligned monospace grid */
        for (size_t r = 0; r < nrows; ++r) {
            int is_hdr = (r == 0);
            int has_bg = is_hdr ? 1 : 0;
            COLORREF rbg = p->block_bg;
            for (size_t c = 0; c < max_cols; ++c) {
                if (c > 0) riched_append_fmt(g, " | ", 3, p->dim_fg, has_bg, rbg, 0, 0, 0, 1, 175);
                const char *cell = (c < ccount[r]) ? grid[r][c] : "";
                size_t clen = strlen(cell);
                size_t vw = 0;
                if (clen > 0) {
                    nt_md_parse_inline(cell, clen, &pl);
                    for (size_t s = 0; s < pl.count; ++s) vw += pl.spans[s].len;
                    riched_emit_inline_spans(g, &pl, 1, has_bg, rbg, is_hdr);
                }
                if (vw < col_w[c]) append_repeat_char(g, ' ', col_w[c] - vw, p->def_fg, has_bg, rbg, 175);
            }
            riched_append_fmt(g, "\r\n", 2, p->def_fg, has_bg, rbg, 0, 0, 0, 1, 175);
            if (is_hdr) {
                for (size_t c = 0; c < max_cols; ++c) {
                    if (c > 0) riched_append_fmt(g, "-+-", 3, p->dim_fg, 0, 0, 0, 0, 0, 1, 165);
                    append_repeat_char(g, '-', col_w[c] > 0 ? col_w[c] : 1, p->dim_fg, 0, 0, 165);
                }
                riched_append_fmt(g, "\r\n", 2, p->dim_fg, 0, 0, 0, 0, 0, 1, 165);
            }
        }
    } else {
        /* Wide / prose-heavy card layout */
        riched_append_fmt(g, "----------------------------------------\r\n", 42, p->dim_fg, 0, 0, 0, 0, 0, 1, 155);
        for (size_t r = 1; r < nrows; ++r) {
            if (ccount[r] > 0 && grid[r][0][0]) {
                riched_append_fmt(g, "  \xE2\x80\xA2 ", 6, p->heading_fg, 0, 0, 1, 0, 0, 0, 185);
                nt_md_parse_inline(grid[r][0], strlen(grid[r][0]), &pl);
                riched_emit_inline_spans(g, &pl, 0, 0, 0, 1);
                riched_append_fmt(g, "\r\n", 2, p->def_fg, 0, 0, 0, 0, 0, 0, 185);
            }
            for (size_t c = 1; c < ccount[r] && c < max_cols; ++c) {
                if (!grid[r][c][0]) continue;
                const char *hdr = (c < ccount[0] && grid[0][c][0]) ? grid[0][c] : "Value";
                riched_append_fmt(g, "    ", 4, p->def_fg, 0, 0, 0, 0, 0, 0, 180);
                riched_append_fmt(g, hdr, strlen(hdr), p->dim_fg, 0, 0, 1, 0, 0, 0, 175);
                riched_append_fmt(g, ": ", 2, p->dim_fg, 0, 0, 1, 0, 0, 0, 175);
                nt_md_parse_inline(grid[r][c], strlen(grid[r][c]), &pl);
                riched_emit_inline_spans(g, &pl, 0, 0, 0, 0);
                riched_append_fmt(g, "\r\n", 2, p->def_fg, 0, 0, 0, 0, 0, 0, 180);
            }
            riched_append_fmt(g, "----------------------------------------\r\n", 42, p->dim_fg, 0, 0, 0, 0, 0, 1, 155);
        }
    }
    nt_md_line_free(&pl);

done:
    for (size_t r = 0; r < nrows; ++r) nt_md_free_cells(grid[r], ccount[r]);
    free(grid);
    free(ccount);
}

static void flush_md_table(GuiState *g) {
    if (!g || g->md_tbl_count == 0) return;
    if (g->md_tbl_confirmed) {
        riched_emit_md_table(g);
    } else {
        for (size_t i = 0; i < g->md_tbl_count; ++i) {
            riched_emit_md_line(g, g->md_tbl_rows[i], strlen(g->md_tbl_rows[i]), 1);
        }
    }
    free_md_table(g);
}

static void riched_process_bright_line(GuiState *g, const char *line, size_t len) {
    if (!g->md_state.in_code_fence) {
        if (g->md_tbl_count == 0) {
            if (nt_md_is_table_row(line, len)) {
                md_table_push_row(g, line, len);
                return;
            }
        } else if (!g->md_tbl_confirmed) {
            if (nt_md_is_table_sep(line, len)) {
                g->md_tbl_confirmed = 1;
                return;
            }
            flush_md_table(g);
            if (nt_md_is_table_row(line, len)) {
                md_table_push_row(g, line, len);
                return;
            }
        } else {
            if (nt_md_is_table_row(line, len)) {
                md_table_push_row(g, line, len);
                return;
            }
            flush_md_table(g);
        }
    } else if (g->md_tbl_count > 0) {
        flush_md_table(g);
    }
    riched_emit_md_line(g, line, len, 1);
}

static void riched_emit_dim_thinking_line(GuiState *g, const char *line, size_t len, int add_newline) {
    const GuiThemePalette *p = get_theme_palette(g);
    size_t i = 0;
    size_t run_start = 0;
    while (i < len) {
        if (i + 3 < len && line[i] == '*' && line[i + 1] == '*') {
            size_t close = i + 2;
            int found = 0;
            while (close + 1 < len) {
                if (line[close] == '*' && line[close + 1] == '*') {
                    found = 1;
                    break;
                }
                ++close;
            }
            if (found && close > i + 2) {
                int all_ws = 1;
                for (size_t k = i + 2; k < close; ++k) {
                    if (line[k] != ' ' && line[k] != '\t') { all_ws = 0; break; }
                }
                if (!all_ws) {
                    if (i > run_start) {
                        riched_append_fmt(g, line + run_start, i - run_start,
                                          p->dim_fg, 0, 0, 0, 0, 0, 1, 180);
                    }
                    riched_append_fmt(g, line + i + 2, close - (i + 2),
                                      p->dim_fg, 0, 0, 1, 0, 0, 1, 180);
                    i = close + 2;
                    run_start = i;
                    continue;
                }
            }
        }
        ++i;
    }
    if (len > run_start) {
        riched_append_fmt(g, line + run_start, len - run_start,
                          p->dim_fg, 0, 0, 0, 0, 0, 1, 180);
    }
    if (add_newline) {
        riched_append_fmt(g, "\r\n", 2, p->dim_fg, 0, 0, 0, 0, 0, 1, 180);
    }
}

static void flush_dim_pending_line(GuiState *g, int reset_thinking) {
    if (!g || !g->use_riched) return;
    if (g->dim_line_active) {
        CHARRANGE cr = { g->dim_line_start, -1 };
        SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&cr);
        SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)L"");
        if (g->dim_line_buf.len > 0) {
            riched_emit_dim_thinking_line(g, g->dim_line_buf.data, g->dim_line_buf.len, 0);
        }
        nt_sb_clear(&g->dim_line_buf);
        g->dim_line_active = 0;
        g->dim_line_start = 0;
    }
    if (reset_thinking) {
        g->in_thinking_block = 0;
    }
}

static void flush_md_pending_line(GuiState *g, int reset_fence) {
    if (!g || !g->use_riched) return;
    flush_dim_pending_line(g, reset_fence);
    if (g->md_line_active) {
        prune_transcript_links_from(g, g->md_line_start);
        CHARRANGE cr = { g->md_line_start, -1 };
        SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&cr);
        SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)L"");
        if (g->md_line_buf.len > 0) {
            if (g->md_tbl_count > 0 && !g->md_state.in_code_fence &&
                (g->md_tbl_confirmed ? nt_md_is_table_row(g->md_line_buf.data, g->md_line_buf.len)
                                     : nt_md_is_table_sep(g->md_line_buf.data, g->md_line_buf.len))) {
                riched_process_bright_line(g, g->md_line_buf.data, g->md_line_buf.len);
            } else {
                flush_md_table(g);
                riched_emit_md_line(g, g->md_line_buf.data, g->md_line_buf.len, 0);
            }
        }
        nt_sb_clear(&g->md_line_buf);
        g->md_line_active = 0;
        g->md_line_start = 0;
    }
    flush_md_table(g);
    if (reset_fence) {
        nt_md_state_init(&g->md_state);
    }
}

static void render_transcript_chunk(GuiState *g, NtColor col, const char *data, size_t len) {
    if (!g || !g->h_transcript || !data || len == 0) return;

    if (!g->use_riched) {
        wchar_t *w = nt_utf8_to_utf16(data);
        if (!w) return;
        int text_len = GetWindowTextLengthW(g->h_transcript);
        SendMessageW(g->h_transcript, EM_SETSEL, (WPARAM)text_len, (LPARAM)text_len);
        SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)w);
        free(w);
        return;
    }

    if (col == NT_COL_BRIGHT) {
        flush_dim_pending_line(g, 1);
        size_t pos = 0;
        while (pos < len) {
            const char *nl = (const char *)memchr(data + pos, '\n', len - pos);
            if (nl) {
                size_t seg = (size_t)(nl - (data + pos));
                while (seg > 0 && data[pos + seg - 1] == '\r') --seg;
                if (g->md_line_active) {
                    if (seg > 0) nt_sb_append(&g->md_line_buf, data + pos, seg);
                    prune_transcript_links_from(g, g->md_line_start);
                    CHARRANGE cr = { g->md_line_start, -1 };
                    SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&cr);
                    SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)L"");
                    riched_process_bright_line(g, g->md_line_buf.data, g->md_line_buf.len);
                    nt_sb_clear(&g->md_line_buf);
                    g->md_line_active = 0;
                } else {
                    riched_process_bright_line(g, data + pos, seg);
                }
                pos = (size_t)(nl - data) + 1;
            } else {
                size_t seg = len - pos;
                if (!g->md_line_active) {
                    CHARRANGE end_cr = { -1, -1 };
                    SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&end_cr);
                    SendMessageW(g->h_transcript, EM_EXGETSEL, 0, (LPARAM)&end_cr);
                    g->md_line_start = end_cr.cpMax;
                    g->md_line_active = 1;
                }
                nt_sb_append(&g->md_line_buf, data + pos, seg);
                const GuiThemePalette *p = get_theme_palette(g);
                if (g->md_state.in_code_fence) {
                    riched_append_fmt(g, data + pos, seg, p->block_fg, 1, p->block_bg, 0, 0, 0, 1, 175);
                } else {
                    riched_append_fmt(g, data + pos, seg, p->def_fg, 0, 0, 0, 0, 0, 0, 185);
                }
                break;
            }
        }
        return;
    }

    if (col == NT_COL_DIM) {
        if (g->md_line_active) flush_md_pending_line(g, 0);
        const GuiThemePalette *p = get_theme_palette(g);
        size_t pos = 0;
        while (pos < len) {
            const char *nl = (const char *)memchr(data + pos, '\n', len - pos);
            if (!g->in_thinking_block) {
                size_t seg = nl ? (size_t)(nl - (data + pos)) : (len - pos);
                size_t clean = seg;
                while (clean > 0 && data[pos + clean - 1] == '\r') --clean;
                if (clean == 10 && memcmp(data + pos, "[thinking]", 10) == 0) {
                    riched_append_fmt(g, data + pos, seg, p->dim_fg, 0, 0, 0, 0, 0, 1, 180);
                    if (nl) {
                        riched_append_fmt(g, "\r\n", 2, p->dim_fg, 0, 0, 0, 0, 0, 1, 180);
                        pos = (size_t)(nl - data) + 1;
                    } else {
                        pos = len;
                    }
                    g->in_thinking_block = 1;
                    continue;
                }
                riched_append_fmt(g, data + pos, len - pos, p->dim_fg, 0, 0, 0, 0, 0, 1, 180);
                break;
            }
            if (nl) {
                size_t seg = (size_t)(nl - (data + pos));
                while (seg > 0 && data[pos + seg - 1] == '\r') --seg;
                if (g->dim_line_active) {
                    if (seg > 0) nt_sb_append(&g->dim_line_buf, data + pos, seg);
                    CHARRANGE cr = { g->dim_line_start, -1 };
                    SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&cr);
                    SendMessageW(g->h_transcript, EM_REPLACESEL, (WPARAM)FALSE, (LPARAM)L"");
                    riched_emit_dim_thinking_line(g, g->dim_line_buf.data, g->dim_line_buf.len, 1);
                    nt_sb_clear(&g->dim_line_buf);
                    g->dim_line_active = 0;
                    g->dim_line_start = 0;
                } else {
                    riched_emit_dim_thinking_line(g, data + pos, seg, 1);
                }
                pos = (size_t)(nl - data) + 1;
            } else {
                size_t seg = len - pos;
                if (!g->dim_line_active) {
                    CHARRANGE end_cr = { -1, -1 };
                    SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&end_cr);
                    SendMessageW(g->h_transcript, EM_EXGETSEL, 0, (LPARAM)&end_cr);
                    g->dim_line_start = end_cr.cpMax;
                    g->dim_line_active = 1;
                }
                nt_sb_append(&g->dim_line_buf, data + pos, seg);
                riched_append_fmt(g, data + pos, seg, p->dim_fg, 0, 0, 0, 0, 0, 1, 180);
                break;
            }
        }
        return;
    }
    flush_md_pending_line(g, 1);
    if (col == NT_COL_DEFAULT) {
        const GuiThemePalette *p = get_theme_palette(g);
        NtMdParsedLine pl;
        nt_md_line_init(&pl);
        size_t pos = 0;
        while (pos < len) {
            const char *nl = (const char *)memchr(data + pos, '\n', len - pos);
            size_t seg = nl ? (size_t)(nl - (data + pos)) : (len - pos);
            size_t clean = seg;
            while (clean > 0 && data[pos + clean - 1] == '\r') --clean;
            if (clean > 0) {
                nt_md_parse_inline(data + pos, clean, &pl);
                riched_emit_inline_spans(g, &pl, 1, 0, 0, 0);
            }
            if (nl) {
                riched_append_fmt(g, "\r\n", 2, p->def_fg, 0, 0, 0, 0, 0, 1, 180);
                pos = (size_t)(nl - data) + 1;
            } else {
                break;
            }
        }
        nt_md_line_free(&pl);
        return;
    }
    COLORREF fg = RGB(20, 20, 20);
    int bold = 0;
    color_to_style_themed(g, col, &fg, &bold);
    if (col == NT_COL_GREEN && len > 8 && memchr(data, '[', len)) {
        size_t trim = len;
        while (trim > 0 && (data[trim - 1] == '\r' || data[trim - 1] == '\n')) --trim;
        if (trim > 4 && data[trim - 1] == ']') {
            size_t lb = trim - 1;
            while (lb > 0 && data[lb] != '[') --lb;
            if (lb > 1 && data[lb - 1] == ' ' && data[lb] == '[') {
                const char *cand = data + lb + 1;
                size_t cand_len = (trim - 1) - (lb + 1);
                char img_norm[MAX_PATH * 2];
                int has_img_tag = 0;
                for (size_t k = 0; k + 4 <= lb; ++k) {
                    if (memcmp(data + k, "PNG,", 4) == 0 ||
                        memcmp(data + k, "BMP,", 4) == 0 ||
                        memcmp(data + k, "GIF,", 4) == 0 ||
                        (k + 5 <= lb && memcmp(data + k, "JPEG,", 5) == 0) ||
                        (k + 6 <= lb && memcmp(data + k, "Image,", 6) == 0)) {
                        has_img_tag = 1;
                        break;
                    }
                }
                if (has_img_tag && nt_md_is_local_image_target(cand, cand_len, img_norm, sizeof(img_norm))) {
                    const GuiThemePalette *p = get_theme_palette(g);
                    riched_append_fmt(g, data, lb, fg, 0, 0, bold, 0, 0, 1, 180);
                    char label[MAX_PATH + 16];
                    snprintf(label, sizeof(label), "[View %.250s]", path_basename_utf8(img_norm));
                    riched_append_fmt_link(g, label, strlen(label), p->link_fg, 0, 0,
                                           0, 0, 1, 1, 180, cand, cand_len, 1);
                    if (trim < len) {
                        riched_append_fmt(g, data + trim, len - trim, fg, 0, 0, bold, 0, 0, 1, 180);
                    } else {
                        riched_append_fmt(g, "\r\n", 2, fg, 0, 0, bold, 0, 0, 1, 180);
                    }
                    riched_append_inline_thumb(g, img_norm);
                    return;
                }
            }
        }
    }
    riched_append_fmt(g, data, len, fg, 0, 0, bold, 0, 0, 1, 180);
}

static void free_transcript_chunks(GuiState *g) {
    if (!g) return;
    for (size_t i = 0; i < g->chunk_count; ++i) {
        free(g->chunks[i].text);
    }
    free(g->chunks);
    g->chunks = NULL;
    g->chunk_count = 0;
    g->chunk_cap = 0;
}

static void clear_transcript_ui(GuiState *g) {
    if (!g) return;
    nt_sb_clear(&g->transcript_log);
    free_transcript_chunks(g);
    free_transcript_links(g);
    free_md_table(g);
    nt_sb_clear(&g->md_line_buf);
    g->md_line_active = 0;
    g->md_line_start = 0;
    nt_sb_clear(&g->dim_line_buf);
    g->dim_line_active = 0;
    g->dim_line_start = 0;
    g->in_thinking_block = 0;
    nt_md_state_init(&g->md_state);
    if (g->h_transcript) SetWindowTextW(g->h_transcript, L"");
}

static void record_transcript_chunk(GuiState *g, NtColor col, const char *data, size_t len) {
    if (!g || !data || len == 0) return;
    if (g->chunk_count > 0 && g->chunks[g->chunk_count - 1].col == col) {
        NtTranscriptChunk *last = &g->chunks[g->chunk_count - 1];
        if (last->len + len <= 65536u) {
            char *nt = (char *)realloc(last->text, last->len + len + 1);
            if (nt) {
                memcpy(nt + last->len, data, len);
                nt[last->len + len] = '\0';
                last->text = nt;
                last->len += len;
                return;
            }
        }
    }
    if (g->chunk_count >= g->chunk_cap) {
        size_t nc = g->chunk_cap ? g->chunk_cap * 2 : 32;
        NtTranscriptChunk *na = (NtTranscriptChunk *)realloc(g->chunks, nc * sizeof(NtTranscriptChunk));
        if (!na) return;
        g->chunks = na;
        g->chunk_cap = nc;
    }
    char *copy = (char *)malloc(len + 1);
    if (!copy) return;
    memcpy(copy, data, len);
    copy[len] = '\0';
    g->chunks[g->chunk_count].col = col;
    g->chunks[g->chunk_count].text = copy;
    g->chunks[g->chunk_count].len = len;
    g->chunk_count++;
}

static void apply_transcript_theme(GuiState *g) {
    if (!g || !g->h_transcript) return;
    const GuiThemePalette *p = get_theme_palette(g);
    SendMessageW(g->h_transcript, WM_SETREDRAW, FALSE, 0);
    if (g->use_riched) {
        SendMessageW(g->h_transcript, EM_SETBKGNDCOLOR, 0, (LPARAM)p->bg);
    }
    SetWindowTextW(g->h_transcript, L"");
    free_transcript_links(g);
    free_md_table(g);
    nt_sb_clear(&g->md_line_buf);
    g->md_line_active = 0;
    g->md_line_start = 0;
    nt_sb_clear(&g->dim_line_buf);
    g->dim_line_active = 0;
    g->dim_line_start = 0;
    g->in_thinking_block = 0;
    nt_md_state_init(&g->md_state);
    for (size_t i = 0; i < g->chunk_count; ++i) {
        render_transcript_chunk(g, g->chunks[i].col, g->chunks[i].text, g->chunks[i].len);
    }
    flush_md_pending_line(g, 1);
    SendMessageW(g->h_transcript, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g->h_transcript, NULL, TRUE);
    SendMessageW(g->h_transcript, WM_VSCROLL, (WPARAM)SB_BOTTOM, 0);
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
    record_transcript_chunk(g, col, crlf.data, crlf.len);
    render_transcript_chunk(g, col, crlf.data, crlf.len);
    nt_sb_free(&crlf);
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

static int is_ntcode_foreground(GuiState *g) {
    if (!g || !g->hwnd) return 0;
    if (!IsWindowVisible(g->hwnd) || IsIconic(g->hwnd)) return 0;
    HWND fg = GetForegroundWindow();
    if (!fg) return 0;
    if (fg == g->hwnd) return 1;
    HWND ow = GetWindow(fg, GW_OWNER);
    return (ow == g->hwnd) ? 1 : 0;
}

static void play_notify_sound(NtNotifySound style) {
    switch (style) {
        case NT_SOUND_DEFAULT:     MessageBeep(MB_OK);              break;
        case NT_SOUND_ASTERISK:    MessageBeep(MB_ICONASTERISK);    break;
        case NT_SOUND_EXCLAMATION: MessageBeep(MB_ICONEXCLAMATION); break;
        default: break;
    }
}

static void flash_if_unfocused(GuiState *g) {
    if (!g || !g->hwnd || !g->cfg || !g->cfg->notify_flash_taskbar) return;
    if (is_ntcode_foreground(g)) return;
    FLASHWINFO fi;
    memset(&fi, 0, sizeof(fi));
    fi.cbSize = sizeof(fi);
    fi.hwnd = g->hwnd;
    fi.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
    fi.uCount = 3;
    fi.dwTimeout = 0;
    FlashWindowEx(&fi);
}

static void show_tray_balloon(GuiState *g, const char *title, const char *body,
                              DWORD info_flags, int force_even_if_focused) {
    if (!g || !g->hwnd || !g->tray_added || !g->cfg) return;
    if (!force_even_if_focused && g->cfg->notify_only_unfocused && is_ntcode_foreground(g)) return;
    NOTIFYICONDATAW nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = NOTIFYICONDATAW_V2_SIZE;
    nid.hWnd = g->hwnd;
    nid.uID = NTCODE_TRAY_ID;
    nid.uFlags = NIF_INFO;
    copy_wstr_trunc(nid.szInfoTitle, 64, (title && title[0]) ? title : "NTcode");
    copy_wstr_trunc(nid.szInfo, 256, (body && body[0]) ? body : "");
    nid.uTimeout = 6000;
    nid.dwInfoFlags = info_flags;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void fmt_compact_tok(uint32_t n, char *buf, size_t sz) {
    if (n >= 1000000u) {
        snprintf(buf, sz, "%.2fM", (double)n / 1000000.0);
    } else if (n >= 1000u) {
        snprintf(buf, sz, "%.1fk", (double)n / 1000.0);
    } else {
        snprintf(buf, sz, "%lu", (unsigned long)n);
    }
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

    int nt = 0, ns = 0;
    if (g->session) nt_session_bg_running_counts(g->session, &nt, &ns);
    g->last_bg_tasks = nt;
    g->last_bg_subs = ns;
    char bgbuf[64] = {0};
    if (nt > 0 && ns > 0) snprintf(bgbuf, sizeof(bgbuf), " | BG: %d task, %d sub", nt, ns);
    else if (nt > 0) snprintf(bgbuf, sizeof(bgbuf), " | BG: %d task%s", nt, nt == 1 ? "" : "s");
    else if (ns > 0) snprintf(bgbuf, sizeof(bgbuf), " | BG: %d sub%s", ns, ns == 1 ? "" : "s");
    int prun = 0;
    uint16_t pport = 0;
    if (g->session) nt_session_proxy_status(g->session, &prun, &pport, NULL, NULL);
    char pxbuf[64] = {0};
    if (prun) snprintf(pxbuf, sizeof(pxbuf), " | TLS:%u", (unsigned)pport);
    if (g->cfg && !g->cfg->verify_tls) {
        size_t pl = strlen(pxbuf);
        snprintf(pxbuf + pl, sizeof(pxbuf) - pl, " | TLS-UNVERIFIED");
    }
    if (g->cfg && g->cfg->ephemeral_mode) {
        size_t pl = strlen(pxbuf);
        snprintf(pxbuf + pl, sizeof(pxbuf) - pl, " | EPHEMERAL");
    }

    if (g->last_total_usage.has_usage) {
        char sum_s[24];
        fmt_compact_tok(g->last_total_usage.total_tokens, sum_s, sizeof(sum_s));
        char cache_s[32] = {0};
        if (g->last_total_usage.cached_tokens > 0 && g->last_total_usage.total_tokens > 0) {
            unsigned pct = (unsigned)(((uint64_t)g->last_total_usage.cached_tokens * 100u) /
                                      (uint64_t)g->last_total_usage.total_tokens);
            if (pct > 100u) pct = 100u;
            snprintf(cache_s, sizeof(cache_s), " (%u%% cache)", pct);
        }
        if (g->last_turn_usage.has_usage && g->last_turn_usage.prompt_tokens > 0) {
            char ctx_s[24];
            fmt_compact_tok(g->last_turn_usage.prompt_tokens, ctx_s, sizeof(ctx_s));
            snprintf(part3, sizeof(part3), "%s | ctx %s | sum %s%s%s%s",
                     g->status_text[0] ? g->status_text : "Ready",
                     ctx_s, sum_s, cache_s, bgbuf, pxbuf);
        } else {
            snprintf(part3, sizeof(part3), "%s | sum %s%s%s%s",
                     g->status_text[0] ? g->status_text : "Ready",
                     sum_s, cache_s, bgbuf, pxbuf);
        }
    } else {
        snprintf(part3, sizeof(part3), "%s%s%s",
                 g->status_text[0] ? g->status_text : "Ready",
                 bgbuf, pxbuf);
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
        CheckMenuItem(g->hmenu, IDM_MODE_JUDGE,
                      MF_BYCOMMAND | (g->cfg->approval_judge ? MF_CHECKED : MF_UNCHECKED));
        int th = g->session ? nt_session_get_thinking(g->session) : 1;
        CheckMenuItem(g->hmenu, IDM_TOOLS_THINKING,
                      MF_BYCOMMAND | (th ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(g->hmenu, IDM_TOOLS_TOKENS,
                      MF_BYCOMMAND | (g->show_token_lines ? MF_CHECKED : MF_UNCHECKED));
        UINT tid = IDM_VIEW_THEME_PAPER;
        if (g->cfg->ui_theme == NT_THEME_CRT_GREEN) tid = IDM_VIEW_THEME_GREEN;
        else if (g->cfg->ui_theme == NT_THEME_CRT_AMBER) tid = IDM_VIEW_THEME_AMBER;
        CheckMenuRadioItem(g->hmenu, IDM_VIEW_THEME_PAPER, IDM_VIEW_THEME_AMBER, tid, MF_BYCOMMAND);
        CheckMenuItem(g->hmenu, IDM_VIEW_INLINE_IMG,
                      MF_BYCOMMAND | (g->cfg->show_inline_images ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(g->hmenu, IDM_VIEW_ACTIVITY,
                      MF_BYCOMMAND | (g->show_activity ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(g->hmenu, IDM_TOOLS_ACTIVITY,
                      MF_BYCOMMAND | (g->show_activity ? MF_CHECKED : MF_UNCHECKED));
        int prun = 0;
        if (g->session) nt_session_proxy_status(g->session, &prun, NULL, NULL, NULL);
        CheckMenuItem(g->hmenu, IDM_TOOLS_TLS_PROXY,
                      MF_BYCOMMAND | (prun ? MF_CHECKED : MF_UNCHECKED));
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
        EnableMenuItem(g->hmenu, IDM_MODE_JUDGE, mf);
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

    char img_norm[MAX_PATH * 2];
    if (nt_md_is_local_image_target(rel, strlen(rel), img_norm, sizeof(img_norm))) {
        nt_imgview_open(g->hwnd, g->hinst, g->font_ui, g->font_bold, full);
        return;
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

static void insert_path_in_prompt(GuiState *g, const char *path) {
    if (!g || !g->h_input || !path || !path[0]) return;
    int need_q = (strchr(path, ' ') != NULL);
    char ins[MAX_PATH * 2 + 8];
    if (need_q) snprintf(ins, sizeof(ins), "\"%s\" ", path);
    else snprintf(ins, sizeof(ins), "%s ", path);
    wchar_t *wi = nt_utf8_to_utf16(ins);
    if (wi) {
        SendMessageW(g->h_input, EM_REPLACESEL, TRUE, (LPARAM)wi);
        free(wi);
        SetFocus(g->h_input);
    }
}

static void launch_cmd_in_dir(const char *full_dir) {
    if (!full_dir || !full_dir[0]) return;
    wchar_t *wdir = nt_utf8_to_utf16(full_dir);
    if (!wdir) return;
    wchar_t cmdline[MAX_PATH + 16];
    wchar_t cmd_exe[MAX_PATH];
    if (nt_sec_resolve_system_exe(L"cmd.exe", 0, cmd_exe, MAX_PATH) == 0) {
        _snwprintf(cmdline, MAX_PATH + 15, L"\"%s\" /K", cmd_exe);
        cmdline[MAX_PATH + 15] = L'\0';
    } else {
        wcscpy(cmdline, L"cmd.exe /K");
    }
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (CreateProcessW(NULL, cmdline, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, wdir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    free(wdir);
}

static void launch_powershell_in_dir(const GuiState *g, const char *full_dir) {
    if (!full_dir || !full_dir[0]) return;
    wchar_t *wdir = nt_utf8_to_utf16(full_dir);
    if (!wdir) return;
    const char *ps = (g && g->caps && g->caps->powershell_path[0])
        ? g->caps->powershell_path
        : "powershell.exe";
    char cmd_u[MAX_PATH * 2 + 32];
    snprintf(cmd_u, sizeof(cmd_u), "\"%s\" -NoExit", ps);
    wchar_t *wcmd = nt_utf8_to_utf16(cmd_u);
    if (wcmd) {
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        memset(&pi, 0, sizeof(pi));
        if (CreateProcessW(NULL, wcmd, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, wdir, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        free(wcmd);
    }
    free(wdir);
}

static void launch_notepad_on_file(const char *full_path) {
    if (!full_path || !full_path[0]) return;
    wchar_t np_exe[MAX_PATH];
    const wchar_t *np = (nt_sec_resolve_system_exe(L"notepad.exe", 0, np_exe, MAX_PATH) == 0)
                            ? np_exe : L"notepad.exe";
    wchar_t *wfp = nt_utf8_to_utf16(full_path);
    if (wfp) {
        wchar_t cmd_w[MAX_PATH * 3 + 32];
        _snwprintf(cmd_w, MAX_PATH * 3 + 31, L"\"%s\" \"%s\"", np, wfp);
        cmd_w[MAX_PATH * 3 + 31] = L'\0';
        free(wfp);
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        memset(&pi, 0, sizeof(pi));
        if (CreateProcessW(NULL, cmd_w, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
}

static void on_ws_tree_rclick(GuiState *g) {
    if (!g || !g->h_tree) return;
    DWORD mp = GetMessagePos();
    POINT pt = { (int)(short)LOWORD(mp), (int)(short)HIWORD(mp) };
    POINT cpt = pt;
    ScreenToClient(g->h_tree, &cpt);

    TVHITTESTINFO ht;
    memset(&ht, 0, sizeof(ht));
    ht.pt = cpt;
    HTREEITEM h_hit = (HTREEITEM)SendMessageW(g->h_tree, TVM_HITTEST, 0, (LPARAM)&ht);
    if (!h_hit) return;
    SendMessageW(g->h_tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)h_hit);

    TVITEMW ti;
    memset(&ti, 0, sizeof(ti));
    ti.mask = TVIF_PARAM;
    ti.hItem = h_hit;
    if (!SendMessageW(g->h_tree, TVM_GETITEMW, 0, (LPARAM)&ti)) return;
    const char *rel = (const char *)(intptr_t)ti.lParam;
    if (!rel) return;

    const char *cwd = g->session ? nt_session_cwd(g->session) : ".";
    char full[MAX_PATH * 2];
    if (rel[0]) snprintf(full, sizeof(full), "%s\\%s", cwd, rel);
    else snprintf(full, sizeof(full), "%s", cwd);

    int is_dir = (rel[0] == '\0');
    if (rel[0]) {
        wchar_t *wf = nt_utf8_to_utf16(full);
        if (wf) {
            DWORD attr = GetFileAttributesW(wf);
            free(wf);
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                is_dir = 1;
            }
        }
    }

    int is_image = (!is_dir && nt_md_is_local_image_target(rel, strlen(rel), NULL, 0));
    HMENU pm = CreatePopupMenu();
    if (is_image) {
        AppendMenuW(pm, MF_STRING, 6, L"&View Image");
        SetMenuDefaultItem(pm, 6, FALSE);
        AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(pm, MF_STRING, 1, L"&Reveal in Explorer");

    HMENU sub = CreatePopupMenu();
    if (!is_dir) {
        AppendMenuW(sub, MF_STRING, 2, L"&Notepad");
    } else {
        AppendMenuW(sub, MF_STRING, 3, L"&Command Prompt (cmd)");
        if (g->caps && g->caps->has_powershell) {
            AppendMenuW(sub, MF_STRING, 4, L"&PowerShell");
        }
    }
    AppendMenuW(pm, MF_POPUP, (UINT_PTR)sub, L"&Open in");

    if (rel[0]) {
        AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
        AppendMenuW(pm, MF_STRING, 5, L"&Insert Path in Prompt");
    }

    UINT cmd = (UINT)TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g->hwnd, NULL);
    PostMessageW(g->hwnd, WM_NULL, 0, 0);
    DestroyMenu(pm); /* destroys attached submenu too */

    if (cmd == 6) {
        nt_imgview_open(g->hwnd, g->hinst, g->font_ui, g->font_bold, full);
    } else if (cmd == 1) {
        char arg_u[MAX_PATH * 2 + 16];
        if (rel[0]) snprintf(arg_u, sizeof(arg_u), "/select,\"%s\"", full);
        else snprintf(arg_u, sizeof(arg_u), "\"%s\"", full);
        wchar_t *warg = nt_utf8_to_utf16(arg_u);
        if (warg) {
            wchar_t exp_exe[MAX_PATH];
            const wchar_t *exe = (nt_sec_resolve_system_exe(L"explorer.exe", 1, exp_exe, MAX_PATH) == 0)
                                     ? exp_exe : L"explorer.exe";
            ShellExecuteW(g->hwnd, L"open", exe, warg, NULL, SW_SHOWNORMAL);
            free(warg);
        }
    } else if (cmd == 2) {
        launch_notepad_on_file(full);
    } else if (cmd == 3) {
        launch_cmd_in_dir(full);
    } else if (cmd == 4) {
        launch_powershell_in_dir(g, full);
    } else if (cmd == 5) {
        insert_path_in_prompt(g, rel);
    }
}

static void handle_drop_files(GuiState *g, HDROP hdrop) {
    if (!g || !hdrop) return;
    UINT count = DragQueryFileW(hdrop, 0xFFFFFFFFu, NULL, 0);
    const char *cwd = g->session ? nt_session_cwd(g->session) : "";
    size_t cwd_len = strlen(cwd);
    while (cwd_len > 0 && (cwd[cwd_len - 1] == '\\' || cwd[cwd_len - 1] == '/')) --cwd_len;

    for (UINT i = 0; i < count; ++i) {
        UINT wlen = DragQueryFileW(hdrop, i, NULL, 0);
        if (wlen == 0) continue;
        wchar_t *wbuf = (wchar_t *)calloc((size_t)wlen + 1, sizeof(wchar_t));
        if (!wbuf) continue;
        DragQueryFileW(hdrop, i, wbuf, wlen + 1);
        char *u = nt_utf16_to_utf8(wbuf);
        free(wbuf);
        if (!u) continue;

        const char *ins = u;
        if (cwd_len > 0 && nt_strnicmp(u, cwd, cwd_len) == 0 &&
            (u[cwd_len] == '\\' || u[cwd_len] == '/') && u[cwd_len + 1] != '\0') {
            ins = u + cwd_len + 1;
        }
        insert_path_in_prompt(g, ins);
        free(u);
    }
    DragFinish(hdrop);
}

/* --- Modeless Find in Transcript dialog (Ctrl+F / F3) --- */

static void find_next_in_transcript(GuiState *g) {
    if (!g || !g->h_transcript) return;
    if (g->h_find_edit && IsWindow(g->h_find_edit)) {
        char *q = get_window_utf8(g->h_find_edit);
        if (q) {
            snprintf(g->find_query, sizeof(g->find_query), "%s", q);
            free(q);
        }
    }
    if (g->h_find_case && IsWindow(g->h_find_case)) {
        g->find_match_case = (SendMessageW(g->h_find_case, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    }
    if (!g->find_query[0]) return;

    wchar_t *wq = nt_utf8_to_utf16(g->find_query);
    if (!wq) return;

    if (g->use_riched) {
        CHARRANGE cur = { 0, 0 };
        SendMessageW(g->h_transcript, EM_EXGETSEL, 0, (LPARAM)&cur);
        FINDTEXTEXW ft;
        memset(&ft, 0, sizeof(ft));
        ft.chrg.cpMin = cur.cpMax;
        ft.chrg.cpMax = -1;
        ft.lpstrText = wq;
        WPARAM flags = FR_DOWN | (g->find_match_case ? FR_MATCHCASE : 0);
        LRESULT pos = SendMessageW(g->h_transcript, EM_FINDTEXTEXW, flags, (LPARAM)&ft);
        if (pos == -1 && cur.cpMax > 0) {
            ft.chrg.cpMin = 0;
            ft.chrg.cpMax = -1;
            pos = SendMessageW(g->h_transcript, EM_FINDTEXTEXW, flags, (LPARAM)&ft);
        }
        if (pos != -1) {
            SendMessageW(g->h_transcript, EM_EXSETSEL, 0, (LPARAM)&ft.chrgText);
            SendMessageW(g->h_transcript, EM_SCROLLCARET, 0, 0);
            set_status_text(g, "Match found");
        } else {
            char msg[128];
            snprintf(msg, sizeof(msg), "Not found: %.100s", g->find_query);
            set_status_text(g, msg);
        }
    } else {
        DWORD start = 0, end = 0;
        SendMessageW(g->h_transcript, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
        int tlen = GetWindowTextLengthW(g->h_transcript);
        if (tlen > 0) {
            wchar_t *buf = (wchar_t *)calloc((size_t)tlen + 1, sizeof(wchar_t));
            if (buf) {
                GetWindowTextW(g->h_transcript, buf, tlen + 1);
                size_t qlen = wcslen(wq);
                size_t from = (end <= (DWORD)tlen) ? (size_t)end : 0;
                const wchar_t *hit = NULL;
                for (int pass = 0; pass < 2 && !hit; ++pass) {
                    size_t s0 = (pass == 0) ? from : 0;
                    for (size_t i = s0; i + qlen <= (size_t)tlen; ++i) {
                        int ok = g->find_match_case
                            ? (wcsncmp(buf + i, wq, qlen) == 0)
                            : (_wcsnicmp(buf + i, wq, qlen) == 0);
                        if (ok) { hit = buf + i; break; }
                    }
                }
                if (hit) {
                    size_t idx = (size_t)(hit - buf);
                    SendMessageW(g->h_transcript, EM_SETSEL, (WPARAM)idx, (LPARAM)(idx + qlen));
                    SendMessageW(g->h_transcript, EM_SCROLLCARET, 0, 0);
                    set_status_text(g, "Match found");
                } else {
                    set_status_text(g, "Not found");
                }
                free(buf);
            }
        }
    }
    free(wq);
}

static LRESULT CALLBACK find_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GuiState *g = g_state;
    switch (msg) {
        case WM_COMMAND: {
            if (!g) break;
            int id = LOWORD(wp);
            if (id == ID_FIND_NEXT) {
                find_next_in_transcript(g);
                return 0;
            }
            if (id == ID_FIND_CLOSE || id == IDCANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (g && g->h_find_dlg == hwnd) {
                g->h_find_dlg = NULL;
                g->h_find_edit = NULL;
                g->h_find_case = NULL;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void show_find_dialog(GuiState *g) {
    if (!g || !g->hwnd) return;
    if (g->h_find_dlg && IsWindow(g->h_find_dlg)) {
        SetActiveWindow(g->h_find_dlg);
        if (g->h_find_edit) {
            SendMessageW(g->h_find_edit, EM_SETSEL, 0, -1);
            SetFocus(g->h_find_edit);
        }
        return;
    }

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 356, 86 };
    AdjustWindowRectEx(&wr, style, FALSE, ex);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(ex, NTCODE_FIND_CLASS, L"Find in Transcript",
                               style, 0, 0, win_w, win_h, g->hwnd, NULL, g->hinst, NULL);
    if (!dlg) return;

    HWND hl = CreateWindowExW(0, L"STATIC", L"Find what:", WS_CHILD | WS_VISIBLE,
                              10, 15, 62, 18, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_find_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                     74, 12, 190, 22, dlg, (HMENU)(intptr_t)ID_FIND_EDIT, g->hinst, NULL);
    SendMessageW(g->h_find_edit, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(g->h_find_edit, g->find_query);

    g->h_find_case = CreateWindowExW(0, L"BUTTON", L"Match &case",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     74, 44, 120, 20, dlg, (HMENU)(intptr_t)ID_FIND_CASE, g->hinst, NULL);
    SendMessageW(g->h_find_case, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(g->h_find_case, BM_SETCHECK, g->find_match_case ? BST_CHECKED : BST_UNCHECKED, 0);

    HWND hb_next = CreateWindowExW(0, L"BUTTON", L"&Find Next",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                   272, 11, 74, 24, dlg, (HMENU)(intptr_t)ID_FIND_NEXT, g->hinst, NULL);
    HWND hb_cls = CreateWindowExW(0, L"BUTTON", L"Close",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  272, 41, 74, 24, dlg, (HMENU)(intptr_t)ID_FIND_CLOSE, g->hinst, NULL);
    SendMessageW(hb_next, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_cls, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_find_dlg = dlg;
    center_on_owner(dlg, g->hwnd, win_w, win_h);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SendMessageW(g->h_find_edit, EM_SETSEL, 0, -1);
    SetFocus(g->h_find_edit);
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

    if (g->appr_cs_init) EnterCriticalSection(&g->appr_cs);
    ResetEvent(g->appr_done_event);
    g->appr_reply = NT_REPLY_NO;
    if (!PostMessageW(g->hwnd, WM_APP_APPROVAL, 0, (LPARAM)req)) {
        if (g->appr_cs_init) LeaveCriticalSection(&g->appr_cs);
        free(req->tool_name);
        free(req->args_preview);
        free(req->reason);
        free(req);
        return NT_REPLY_NO;
    }

    HANDLE wait_handles[2] = { g->appr_done_event, g->cancel_event };
    DWORD wr = WaitForMultipleObjects(2, wait_handles, FALSE, INFINITE);
    NtApprovalReply reply = (wr == WAIT_OBJECT_0) ? g->appr_reply : NT_REPLY_NO;
    if (g->appr_cs_init) LeaveCriticalSection(&g->appr_cs);
    return reply;
}

static void gui_cb_bg_event(int is_subagent, int item_id, const char *label,
                            const char *role, const char *state_name,
                            unsigned long exit_code, int want_wakeup,
                            const char *summary, void *ctx) {
    GuiState *g = (GuiState *)ctx;
    if (!g || !g->hwnd || InterlockedCompareExchange(&g->closing, 0, 0) != 0) return;
    GuiBgEventMsg *ev = (GuiBgEventMsg *)calloc(1, sizeof(GuiBgEventMsg));
    if (!ev) return;
    ev->is_subagent = is_subagent;
    ev->item_id = item_id;
    snprintf(ev->label, sizeof(ev->label), "%s", label ? label : "");
    snprintf(ev->role, sizeof(ev->role), "%s", role ? role : "");
    snprintf(ev->state_name, sizeof(ev->state_name), "%s", state_name ? state_name : "done");
    ev->exit_code = exit_code;
    ev->want_wakeup = want_wakeup;
    snprintf(ev->summary, sizeof(ev->summary), "%s", summary ? summary : "");
    if (!PostMessageW(g->hwnd, WM_APP_BG_EVENT, 0, (LPARAM)ev)) {
        free(ev);
    }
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
    g->last_turn_thumb_path[0] = '\0';
    g->last_ctrl_notify_tick = 0;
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

    char head[512];
    snprintf(head, sizeof(head), "Tool: %s\nReason: %s",
             req->tool_name ? req->tool_name : "?",
             (req->reason && req->reason[0]) ? req->reason : "requires confirmation");

    wchar_t *wh = nt_utf8_to_utf16(head);
    int head_h = 34;
    if (wh) {
        HDC hdc = GetDC(NULL);
        if (hdc) {
            HGDIOBJ old_f = SelectObject(hdc, g->font_bold);
            RECT mrc = { 0, 0, 464, 0 };
            DrawTextW(hdc, wh, -1, &mrc, DT_CALCRECT | DT_WORDBREAK);
            SelectObject(hdc, old_f);
            ReleaseDC(NULL, hdc);
            int calc_h = (mrc.bottom - mrc.top) + 4;
            if (calc_h > head_h) head_h = calc_h;
            if (head_h > 140) head_h = 140;
        }
    }
    int extra = head_h - 34;

    DWORD dlg_style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD dlg_ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 492, 264 + extra };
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
    if (!dlg) {
        free(wh);
        return NT_REPLY_NO;
    }

    HWND h_head = CreateWindowExW(0, L"STATIC", wh ? wh : L"",
                                  WS_CHILD | WS_VISIBLE | SS_LEFT,
                                  14, 12, 464, head_h, dlg, NULL, g->hinst, NULL);
    free(wh);
    SendMessageW(h_head, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    HWND h_lbl = CreateWindowExW(0, L"STATIC", L"Arguments:",
                                 WS_CHILD | WS_VISIBLE,
                                 14, 52 + extra, 120, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(h_lbl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    NtStrBuf args_crlf;
    nt_sb_init(&args_crlf);
    const char *ap = req->args_preview ? req->args_preview : "{}";
    nt_normalize_line_endings(ap, strlen(ap), 1, &args_crlf);
    wchar_t *wa = nt_utf8_to_utf16(args_crlf.data ? args_crlf.data : "{}");
    nt_sb_free(&args_crlf);

    HWND h_args = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wa ? wa : L"{}",
                                  WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                  14, 70 + extra, 464, 140, dlg, NULL, g->hinst, NULL);
    free(wa);
    SendMessageW(h_args, WM_SETFONT, (WPARAM)g->font_mono, TRUE);

    const wchar_t *btexts[4] = { L"&Yes", L"Allow &Turn", L"&YOLO", L"&No" };
    int bids[4] = { ID_APPR_YES, ID_APPR_TURN, ID_APPR_YOLO, ID_APPR_NO };
    int bx = 14;
    for (int i = 0; i < 4; ++i) {
        DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | ((i == 0) ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON);
        int bw = (i == 1) ? 100 : 88;
        HWND hb = CreateWindowExW(0, L"BUTTON", btexts[i], style,
                                  bx, 224 + extra, bw, 26, dlg, (HMENU)(intptr_t)bids[i], g->hinst, NULL);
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

/* --- Modal tabbed settings dialog --- */

static LRESULT CALLBACK settings_tabpage_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND) {
        return SendMessageW(GetParent(hwnd), msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void settings_select_tab(SettingsState *ss, int tab) {
    if (!ss) return;
    if (tab < 0) tab = 0;
    if (tab > 4) tab = 4;
    ss->active_tab = tab;
    for (int i = 0; i < 5; ++i) {
        if (ss->h_page[i]) ShowWindow(ss->h_page[i], tab == i ? SW_SHOW : SW_HIDE);
    }
}

static void settings_apply_to_cfg(SettingsState *ss) {
    char *bu = get_window_utf8(ss->h_base_url);
    char *ak = get_window_utf8(ss->h_api_key);
    char *md = get_window_utf8(ss->h_model);
    char *ef = get_window_utf8(ss->h_effort);
    char *mt = get_window_utf8(ss->h_max_turns);
    char *ms = get_window_utf8(ss->h_max_subagents);
    char *rh = get_window_utf8(ss->h_reason_hist);
    char *ck = get_window_utf8(ss->h_cache_key);
    char *mcpt = get_window_utf8(ss->h_mcp_timeout);
    char *llmt = get_window_utf8(ss->h_llm_timeout);
    char *pxp = get_window_utf8(ss->h_proxy_port);

    if (bu) { snprintf(ss->cfg->base_url, sizeof(ss->cfg->base_url), "%s", bu); free(bu); }
    if (ak) {
        if (ss->cfg->api_key_from_env) {
            /* Only overwrite env-supplied key if the user explicitly typed a new value. */
            if (ak[0] != '\0') {
                ss->cfg->api_key_from_env = 0;
                snprintf(ss->cfg->api_key, sizeof(ss->cfg->api_key), "%s", ak);
            }
        } else {
            snprintf(ss->cfg->api_key, sizeof(ss->cfg->api_key), "%s", ak);
        }
        nt_sec_zero(ak, strlen(ak));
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

    if (mt) {
        if (mt[0]) {
            int val = atoi(mt);
            if (val < 1) val = 1;
            if (val > 500) val = 500;
            ss->cfg->max_turns = val;
        }
        free(mt);
    }
    if (ms) {
        if (ms[0]) {
            int val = atoi(ms);
            if (val < 1) val = 1;
            if (val > 4) val = 4;
            ss->cfg->max_subagents = val;
        }
        free(ms);
    }
    if (rh) {
        NtReasoningHistory parsed;
        if (nt_config_parse_reasoning_history(rh, &parsed) == 0) {
            ss->cfg->reasoning_history = parsed;
        }
        free(rh);
    }
    if (ck) {
        snprintf(ss->cfg->prompt_cache_key, sizeof(ss->cfg->prompt_cache_key), "%s", ck);
        free(ck);
    }
    if (mcpt) {
        if (mcpt[0]) {
            int secs = atoi(mcpt);
            if (secs < 5) secs = 5;
            if (secs > 600) secs = 600;
            ss->cfg->mcp_timeout_ms = (uint32_t)secs * 1000u;
        }
        free(mcpt);
    }
    if (llmt) {
        if (llmt[0]) {
            int secs = atoi(llmt);
            if (secs < 10) secs = 10;
            if (secs > 600) secs = 600;
            ss->cfg->timeout_ms = (uint32_t)secs * 1000u;
        }
        free(llmt);
    }
    ss->cfg->verify_tls = (SendMessageW(ss->h_verify_tls, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_proxy_en) {
        ss->cfg->tls_proxy_enabled = (SendMessageW(ss->h_proxy_en, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    }
    if (pxp) {
        if (pxp[0]) {
            int pv = atoi(pxp);
            if (pv < 1024) pv = 1024;
            if (pv > 65535) pv = 65535;
            ss->cfg->tls_proxy_port = (uint16_t)pv;
        }
        free(pxp);
    }
    if (ss->h_theme) {
        int ts = (int)SendMessageW(ss->h_theme, CB_GETCURSEL, 0, 0);
        if (ts == 1) ss->cfg->ui_theme = NT_THEME_CRT_GREEN;
        else if (ts == 2) ss->cfg->ui_theme = NT_THEME_CRT_AMBER;
        else ss->cfg->ui_theme = NT_THEME_PAPER;
    }
    if (ss->h_inline_img) {
        ss->cfg->show_inline_images = (SendMessageW(ss->h_inline_img, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    }
    if (ss->h_enc_sess) {
        ss->cfg->encrypt_sessions = (SendMessageW(ss->h_enc_sess, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    }
    if (ss->h_n_turn)
        ss->cfg->notify_balloon_turn = (SendMessageW(ss->h_n_turn, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_n_appr)
        ss->cfg->notify_balloon_approval = (SendMessageW(ss->h_n_appr, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_n_ctrl)
        ss->cfg->notify_balloon_control = (SendMessageW(ss->h_n_ctrl, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_n_bg)
        ss->cfg->notify_balloon_bg = (SendMessageW(ss->h_n_bg, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_n_unfocus)
        ss->cfg->notify_only_unfocused = (SendMessageW(ss->h_n_unfocus, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_n_snd_turn)
        ss->cfg->notify_sound_turn = (SendMessageW(ss->h_n_snd_turn, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_n_snd_style) {
        int ns = (int)SendMessageW(ss->h_n_snd_style, CB_GETCURSEL, 0, 0);
        if (ns >= 0 && ns <= 3) ss->cfg->notify_sound_style = (NtNotifySound)ns;
    }
    if (ss->h_n_snd_appr)
        ss->cfg->notify_sound_approval = (SendMessageW(ss->h_n_snd_appr, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_n_flash)
        ss->cfg->notify_flash_taskbar = (SendMessageW(ss->h_n_flash, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_mem_en)
        ss->cfg->memory_enabled = (SendMessageW(ss->h_mem_en, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_mem_ws)
        ss->cfg->memory_index_workspace = (SendMessageW(ss->h_mem_ws, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_mem_distill)
        ss->cfg->memory_auto_distill = (SendMessageW(ss->h_mem_distill, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    if (ss->h_embed_mode) {
        int em = (int)SendMessageW(ss->h_embed_mode, CB_GETCURSEL, 0, 0);
        if (em == 1) snprintf(ss->cfg->embed_mode, sizeof(ss->cfg->embed_mode), "api");
        else if (em == 2) snprintf(ss->cfg->embed_mode, sizeof(ss->cfg->embed_mode), "static");
        else snprintf(ss->cfg->embed_mode, sizeof(ss->cfg->embed_mode), "none");
    }
    if (ss->h_embed_prov) {
        char *v = get_window_utf8(ss->h_embed_prov);
        if (v) { snprintf(ss->cfg->embed_provider, sizeof(ss->cfg->embed_provider), "%s", v); free(v); }
    }
    if (ss->h_embed_model) {
        char *v = get_window_utf8(ss->h_embed_model);
        if (v) { snprintf(ss->cfg->embed_model, sizeof(ss->cfg->embed_model), "%s", v); free(v); }
    }
    if (ss->h_embed_static) {
        char *v = get_window_utf8(ss->h_embed_static);
        if (v) { snprintf(ss->cfg->embed_static_path, sizeof(ss->cfg->embed_static_path), "%s", v); free(v); }
    }
}

static LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SettingsState *ss = (SettingsState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_NOTIFY: {
            if (!ss || !lp) break;
            NMHDR *hdr = (NMHDR *)lp;
            if (hdr->idFrom == ID_SET_TAB && hdr->code == TCN_SELCHANGE) {
                int sel = (int)SendMessageW(ss->h_tab, TCM_GETCURSEL, 0, 0);
                settings_select_tab(ss, sel);
                return 0;
            }
            break;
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
            if (id == ID_SET_N_TEST) {
                int ns = ss->h_n_snd_style ? (int)SendMessageW(ss->h_n_snd_style, CB_GETCURSEL, 0, 0) : NT_SOUND_ASTERISK;
                if (ns < 0 || ns > 3) ns = NT_SOUND_ASTERISK;
                play_notify_sound((NtNotifySound)ns);
                if (ss->gui) {
                    show_tray_balloon(ss->gui, "NTcode Notifications Test",
                                      "Windows tray balloons and alert sounds are working!",
                                      NIIF_INFO, 1);
                }
                return 0;
            }
            if (id == ID_SET_EMBED_BROWSE) {
                HMODULE h_cd = LoadLibraryA("comdlg32.dll");
                typedef BOOL (WINAPI *GetOpenFileNameWFn)(LPOPENFILENAMEW);
                GetOpenFileNameWFn pGetOpen = h_cd
                    ? (GetOpenFileNameWFn)(void *)GetProcAddress(h_cd, "GetOpenFileNameW")
                    : NULL;
                if (!pGetOpen) {
                    if (h_cd) FreeLibrary(h_cd);
                    MessageBoxW(hwnd, L"Unable to load comdlg32.dll file picker.",
                                L"NTcode Settings", MB_OK | MB_ICONERROR);
                    return 0;
                }
                wchar_t wfile[MAX_PATH * 2];
                memset(wfile, 0, sizeof(wfile));
                wchar_t winit[MAX_PATH * 2];
                memset(winit, 0, sizeof(winit));
                if (ss->h_embed_static) {
                    char *cur = get_window_utf8(ss->h_embed_static);
                    if (cur && cur[0]) {
                        wchar_t *wcur = nt_utf8_to_utf16(cur);
                        if (wcur) {
                            wchar_t *sep = wcsrchr(wcur, L'\\');
                            wchar_t *fsep = wcsrchr(wcur, L'/');
                            if (fsep && (!sep || fsep > sep)) sep = fsep;
                            if (sep) {
                                size_t dlen = (size_t)(sep - wcur);
                                if (dlen > 0 && dlen < MAX_PATH * 2 - 1) {
                                    memcpy(winit, wcur, dlen * sizeof(wchar_t));
                                    winit[dlen] = L'\0';
                                }
                            }
                            free(wcur);
                        }
                    }
                    free(cur);
                }
                if (!winit[0]) {
                    char gdir[MAX_PATH * 2];
                    if (nt_install_get_global_dir(gdir, sizeof(gdir)) == 0 && gdir[0]) {
                        char mdir[MAX_PATH * 2 + 16];
                        snprintf(mdir, sizeof(mdir), "%s\\models", gdir);
                        wchar_t *wmdir = nt_utf8_to_utf16(mdir);
                        DWORD attr = wmdir ? GetFileAttributesW(wmdir) : INVALID_FILE_ATTRIBUTES;
                        if (wmdir && attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                            wcsncpy(winit, wmdir, MAX_PATH * 2 - 1);
                            winit[MAX_PATH * 2 - 1] = L'\0';
                        } else {
                            wchar_t *wgdir = nt_utf8_to_utf16(gdir);
                            if (wgdir) {
                                wcsncpy(winit, wgdir, MAX_PATH * 2 - 1);
                                winit[MAX_PATH * 2 - 1] = L'\0';
                                free(wgdir);
                            }
                        }
                        free(wmdir);
                    }
                }
                OPENFILENAMEW ofn;
                memset(&ofn, 0, sizeof(ofn));
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFilter = L"NTcode Embedding Tables (*.nte1;*.bin)\0*.nte1;*.bin\0All Files (*.*)\0*.*\0";
                ofn.lpstrFile = wfile;
                ofn.nMaxFile = MAX_PATH * 2;
                ofn.lpstrInitialDir = winit[0] ? winit : NULL;
                ofn.lpstrTitle = L"Select Offline Static Embedding Table (.nte1 / .bin)";
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
                if (pGetOpen(&ofn) && wfile[0]) {
                    char *picked = nt_utf16_to_utf8(wfile);
                    if (picked) {
                        if (ss->h_embed_static) set_window_utf8(ss->h_embed_static, picked);
                        if (ss->h_embed_mode) {
                            int em = (int)SendMessageW(ss->h_embed_mode, CB_GETCURSEL, 0, 0);
                            if (em == 0) SendMessageW(ss->h_embed_mode, CB_SETCURSEL, 2, 0);
                        }
                        free(picked);
                    }
                }
                FreeLibrary(h_cd);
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

    NtUiTheme prev_theme = g->cfg->ui_theme;
    int prev_inline = g->cfg->show_inline_images;

    SettingsState ss;
    memset(&ss, 0, sizeof(ss));
    ss.gui = g;
    ss.cfg = g->cfg;

    DWORD dlg_style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD dlg_ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 472, 380 };
    AdjustWindowRectEx(&wr, dlg_style, FALSE, dlg_ex);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(
        dlg_ex,
        NTCODE_SETTINGS_CLASS,
        L"NTcode - Settings",
        dlg_style,
        0, 0, win_w, win_h,
        g->hwnd, NULL, g->hinst, &ss);
    if (!dlg) return;

    ss.h_tab = CreateWindowExW(0, WC_TABCONTROLW, L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                               10, 10, 452, 322, dlg, (HMENU)(intptr_t)ID_SET_TAB, g->hinst, NULL);
    SendMessageW(ss.h_tab, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    TCITEMW tci;
    memset(&tci, 0, sizeof(tci));
    tci.mask = TCIF_TEXT;
    tci.pszText = L"Connection";
    SendMessageW(ss.h_tab, TCM_INSERTITEMW, 0, (LPARAM)&tci);
    tci.pszText = L"Agent";
    SendMessageW(ss.h_tab, TCM_INSERTITEMW, 1, (LPARAM)&tci);
    tci.pszText = L"Appearance";
    SendMessageW(ss.h_tab, TCM_INSERTITEMW, 2, (LPARAM)&tci);
    tci.pszText = L"Notifications";
    SendMessageW(ss.h_tab, TCM_INSERTITEMW, 3, (LPARAM)&tci);
    tci.pszText = L"Memory";
    SendMessageW(ss.h_tab, TCM_INSERTITEMW, 4, (LPARAM)&tci);

    RECT trc = { 10, 10, 462, 332 };
    SendMessageW(ss.h_tab, TCM_ADJUSTRECT, FALSE, (LPARAM)&trc);
    int pw = trc.right - trc.left;
    int ph = trc.bottom - trc.top;

    for (int i = 0; i < 5; ++i) {
        ss.h_page[i] = CreateWindowExW(WS_EX_CONTROLPARENT, NTCODE_TABPAGE_CLASS, L"",
                                       WS_CHILD | WS_CLIPSIBLINGS,
                                       trc.left, trc.top, pw, ph, dlg, NULL, g->hinst, NULL);
    }
    SetWindowPos(ss.h_tab, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    /* --- Tab 0: Connection --- */
    HWND p0 = ss.h_page[0];
    HWND hg0 = CreateWindowExW(0, L"BUTTON", L"OpenAI-Compatible Endpoint",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 4, pw - 12, 152, p0, NULL, g->hinst, NULL);
    SendMessageW(hg0, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    int fx = 112;
    int fw = pw - 12 - fx - 8;
    int y = 24;
    HWND hl;

    hl = CreateWindowExW(0, L"STATIC", L"Base URL:", WS_CHILD | WS_VISIBLE,
                         16, y + 3, 92, 18, p0, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_base_url = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                    fx, y, fw, 22, p0, (HMENU)(intptr_t)ID_SET_BASE_URL, g->hinst, NULL);
    SendMessageW(ss.h_base_url, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_base_url, g->cfg->base_url);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"API Key:", WS_CHILD | WS_VISIBLE,
                         16, y + 3, 92, 18, p0, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_api_key = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
                                   fx, y, fw - 60, 22, p0, (HMENU)(intptr_t)ID_SET_API_KEY, g->hinst, NULL);
    SendMessageW(ss.h_api_key, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    /* Do not populate env-supplied API key into the edit box (prevents accidental disk save). */
    set_window_utf8(ss.h_api_key, g->cfg->api_key_from_env ? "" : g->cfg->api_key);
    ss.h_show_key = CreateWindowExW(0, L"BUTTON", L"Show",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    fx + fw - 52, y + 2, 52, 18, p0, (HMENU)(intptr_t)ID_SET_SHOW_KEY, g->hinst, NULL);
    SendMessageW(ss.h_show_key, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Model:", WS_CHILD | WS_VISIBLE,
                         16, y + 3, 92, 18, p0, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_model = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                 fx, y, fw, 22, p0, (HMENU)(intptr_t)ID_SET_MODEL, g->hinst, NULL);
    SendMessageW(ss.h_model, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_model, g->cfg->model);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Reasoning Effort:", WS_CHILD | WS_VISIBLE,
                         16, y + 3, 92, 18, p0, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_effort = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                  fx, y, 140, 140, p0, (HMENU)(intptr_t)ID_SET_EFFORT, g->hinst, NULL);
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

    ss.h_trust = CreateWindowExW(0, L"BUTTON", L"Always trust workspace (auto-allow edits inside CWD)",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 12, 166, pw - 24, 20, p0, (HMENU)(intptr_t)ID_SET_TRUST_CWD, g->hinst, NULL);
    SendMessageW(ss.h_trust, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_trust, BM_SETCHECK, g->cfg->trust_cwd ? BST_CHECKED : BST_UNCHECKED, 0);

    /* --- Tab 1: Agent --- */
    HWND p1 = ss.h_page[1];
    HWND hg1 = CreateWindowExW(0, L"BUTTON", L"Turn && Context Limits (Global)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 4, pw - 12, 140, p1, NULL, g->hinst, NULL);
    SendMessageW(hg1, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    char numbuf[32];
    hl = CreateWindowExW(0, L"STATIC", L"Max tool steps / turn:", WS_CHILD | WS_VISIBLE,
                         16, 26, 118, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_max_turns = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                     140, 23, 64, 22, p1, (HMENU)(intptr_t)ID_SET_MAX_TURNS, g->hinst, NULL);
    SendMessageW(ss.h_max_turns, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    snprintf(numbuf, sizeof(numbuf), "%d", g->cfg->max_turns > 0 ? g->cfg->max_turns : 25);
    set_window_utf8(ss.h_max_turns, numbuf);
    hl = CreateWindowExW(0, L"STATIC", L"(1 - 500; stops runaway loops)", WS_CHILD | WS_VISIBLE,
                         212, 26, pw - 228, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    hl = CreateWindowExW(0, L"STATIC", L"Max subagents:", WS_CHILD | WS_VISIBLE,
                         16, 56, 118, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_max_subagents = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                         140, 53, 64, 22, p1, (HMENU)(intptr_t)ID_SET_MAX_SUBAGENTS, g->hinst, NULL);
    SendMessageW(ss.h_max_subagents, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    snprintf(numbuf, sizeof(numbuf), "%d", (g->cfg->max_subagents >= 1 && g->cfg->max_subagents <= 4) ? g->cfg->max_subagents : 2);
    set_window_utf8(ss.h_max_subagents, numbuf);
    hl = CreateWindowExW(0, L"STATIC", L"(1 - 4; default 2 for low-RAM PCs)", WS_CHILD | WS_VISIBLE,
                         212, 56, pw - 228, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    hl = CreateWindowExW(0, L"STATIC", L"Reasoning history:", WS_CHILD | WS_VISIBLE,
                         16, 84, 118, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_reason_hist = CreateWindowExW(0, L"COMBOBOX", L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                       140, 81, 140, 90, p1, (HMENU)(intptr_t)ID_SET_REASON_HIST, g->hinst, NULL);
    SendMessageW(ss.h_reason_hist, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_reason_hist, CB_ADDSTRING, 0, (LPARAM)L"interleaved");
    SendMessageW(ss.h_reason_hist, CB_ADDSTRING, 0, (LPARAM)L"always");
    SendMessageW(ss.h_reason_hist, CB_ADDSTRING, 0, (LPARAM)L"drop");
    int rhsel = 0;
    if (g->cfg->reasoning_history == NT_REASON_ALWAYS) rhsel = 1;
    else if (g->cfg->reasoning_history == NT_REASON_DROP) rhsel = 2;
    SendMessageW(ss.h_reason_hist, CB_SETCURSEL, (WPARAM)rhsel, 0);

    hl = CreateWindowExW(0, L"STATIC", L"Prompt cache key:", WS_CHILD | WS_VISIBLE,
                         16, 114, 118, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_cache_key = CreateWindowExW(0, L"COMBOBOX", L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL,
                                     140, 111, 140, 90, p1, (HMENU)(intptr_t)ID_SET_CACHE_KEY, g->hinst, NULL);
    SendMessageW(ss.h_cache_key, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_cache_key, CB_ADDSTRING, 0, (LPARAM)L"auto");
    SendMessageW(ss.h_cache_key, CB_ADDSTRING, 0, (LPARAM)L"none");
    set_window_utf8(ss.h_cache_key, g->cfg->prompt_cache_key);
    hl = CreateWindowExW(0, L"STATIC", L"(auto, none, or custom)", WS_CHILD | WS_VISIBLE,
                         288, 114, pw - 304, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    HWND hg2 = CreateWindowExW(0, L"BUTTON", L"Network Timeouts && TLS (Global)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 150, pw - 12, 136, p1, NULL, g->hinst, NULL);
    SendMessageW(hg2, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    hl = CreateWindowExW(0, L"STATIC", L"MCP timeout (sec):", WS_CHILD | WS_VISIBLE,
                         16, 174, 118, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_mcp_timeout = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                       140, 171, 64, 22, p1, (HMENU)(intptr_t)ID_SET_MCP_TIMEOUT, g->hinst, NULL);
    SendMessageW(ss.h_mcp_timeout, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    uint32_t mcp_s = (g->cfg->mcp_timeout_ms >= 1000u) ? ((g->cfg->mcp_timeout_ms + 500u) / 1000u) : 60u;
    snprintf(numbuf, sizeof(numbuf), "%u", (unsigned)mcp_s);
    set_window_utf8(ss.h_mcp_timeout, numbuf);
    hl = CreateWindowExW(0, L"STATIC", L"(5 - 600; remote MCP servers)", WS_CHILD | WS_VISIBLE,
                         212, 174, pw - 228, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    hl = CreateWindowExW(0, L"STATIC", L"LLM timeout (sec):", WS_CHILD | WS_VISIBLE,
                         16, 202, 118, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_llm_timeout = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                       140, 199, 64, 22, p1, (HMENU)(intptr_t)ID_SET_LLM_TIMEOUT, g->hinst, NULL);
    SendMessageW(ss.h_llm_timeout, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    uint32_t llm_s = (g->cfg->timeout_ms >= 1000u) ? ((g->cfg->timeout_ms + 500u) / 1000u) : 120u;
    snprintf(numbuf, sizeof(numbuf), "%u", (unsigned)llm_s);
    set_window_utf8(ss.h_llm_timeout, numbuf);
    hl = CreateWindowExW(0, L"STATIC", L"(10 - 600; chat completions API)", WS_CHILD | WS_VISIBLE,
                         212, 202, pw - 228, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    ss.h_verify_tls = CreateWindowExW(0, L"BUTTON", L"Verify TLS certificates using embedded root CAs",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      16, 228, pw - 32, 20, p1, (HMENU)(intptr_t)ID_SET_VERIFY_TLS, g->hinst, NULL);
    SendMessageW(ss.h_verify_tls, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_verify_tls, BM_SETCHECK, g->cfg->verify_tls ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_proxy_en = CreateWindowExW(0, L"BUTTON", L"TLS 1.3 Proxy Bridge on 127.0.0.1:",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    16, 256, 224, 20, p1, (HMENU)(intptr_t)ID_SET_PROXY_EN, g->hinst, NULL);
    SendMessageW(ss.h_proxy_en, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_proxy_en, BM_SETCHECK, g->cfg->tls_proxy_enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_proxy_port = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                      244, 255, 62, 22, p1, (HMENU)(intptr_t)ID_SET_PROXY_PORT, g->hinst, NULL);
    SendMessageW(ss.h_proxy_port, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    snprintf(numbuf, sizeof(numbuf), "%u",
             (unsigned)(g->cfg->tls_proxy_port >= 1024u ? g->cfg->tls_proxy_port : NT_PROXY_DEFAULT_PORT));
    set_window_utf8(ss.h_proxy_port, numbuf);

    hl = CreateWindowExW(0, L"STATIC", L"(1024-65535)", WS_CHILD | WS_VISIBLE,
                         312, 258, pw - 324, 18, p1, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    /* --- Tab 2: Appearance & Paths --- */
    HWND p2 = ss.h_page[2];
    HWND hg3 = CreateWindowExW(0, L"BUTTON", L"Transcript && Privacy (Global)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 4, pw - 12, 108, p2, NULL, g->hinst, NULL);
    SendMessageW(hg3, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    hl = CreateWindowExW(0, L"STATIC", L"Color theme:", WS_CHILD | WS_VISIBLE,
                         16, 31, 96, 18, p2, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_theme = CreateWindowExW(0, L"COMBOBOX", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                 118, 28, 190, 90, p2, (HMENU)(intptr_t)ID_SET_THEME, g->hinst, NULL);
    SendMessageW(ss.h_theme, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_theme, CB_ADDSTRING, 0, (LPARAM)L"Classic Paper (White)");
    SendMessageW(ss.h_theme, CB_ADDSTRING, 0, (LPARAM)L"CRT Terminal (Phosphor Green)");
    SendMessageW(ss.h_theme, CB_ADDSTRING, 0, (LPARAM)L"CRT Terminal (Amber)");
    int thsel = (g->cfg->ui_theme == NT_THEME_CRT_GREEN) ? 1 : (g->cfg->ui_theme == NT_THEME_CRT_AMBER ? 2 : 0);
    SendMessageW(ss.h_theme, CB_SETCURSEL, (WPARAM)thsel, 0);

    ss.h_inline_img = CreateWindowExW(0, L"BUTTON",
                                      L"Show inline image thumbnails in transcript (max 10/session)",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      16, 58, pw - 36, 20, p2, (HMENU)(intptr_t)ID_SET_INLINE_IMG, g->hinst, NULL);
    SendMessageW(ss.h_inline_img, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_inline_img, BM_SETCHECK, g->cfg->show_inline_images ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_enc_sess = CreateWindowExW(0, L"BUTTON",
                                    L"Encrypt session history in SQLite (DPAPI, user-bound)",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    16, 82, pw - 36, 20, p2, (HMENU)(intptr_t)ID_SET_ENC_SESS, g->hinst, NULL);
    SendMessageW(ss.h_enc_sess, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_enc_sess, BM_SETCHECK, g->cfg->encrypt_sessions ? BST_CHECKED : BST_UNCHECKED, 0);

    HWND hg4 = CreateWindowExW(0, L"BUTTON", L"Configuration Files (Read-Only)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 122, pw - 12, 118, p2, NULL, g->hinst, NULL);
    SendMessageW(hg4, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    char gpath_buf[MAX_PATH * 3] = {0};
    const char *gpath_show = g->cfg->config_path;
    if (!gpath_show[0] && nt_install_get_global_config_path(gpath_buf, sizeof(gpath_buf)) == 0) {
        gpath_show = gpath_buf;
    }
    hl = CreateWindowExW(0, L"STATIC", L"Global config:", WS_CHILD | WS_VISIBLE,
                         16, 146, 120, 16, p2, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_global_path = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL,
                                       16, 164, pw - 36, 22, p2, (HMENU)(intptr_t)ID_SET_GLOBAL_PATH, g->hinst, NULL);
    SendMessageW(ss.h_global_path, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_global_path, gpath_show[0] ? gpath_show : "(not saved yet)");

    hl = CreateWindowExW(0, L"STATIC", L"Workspace config:", WS_CHILD | WS_VISIBLE,
                         16, 192, 140, 16, p2, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_ws_path = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL,
                                   16, 210, pw - 36, 22, p2, (HMENU)(intptr_t)ID_SET_WS_PATH, g->hinst, NULL);
    SendMessageW(ss.h_ws_path, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_ws_path, g->cfg->workspace_config_path[0] ? g->cfg->workspace_config_path : "(none)");

    /* --- Tab 3: Notifications --- */
    HWND p3 = ss.h_page[3];
    HWND hg5 = CreateWindowExW(0, L"BUTTON", L"System Tray Balloons (Global)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 4, pw - 12, 142, p3, NULL, g->hinst, NULL);
    SendMessageW(hg5, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    ss.h_n_turn = CreateWindowExW(0, L"BUTTON", L"Turn completed",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                  16, 24, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_TURN, g->hinst, NULL);
    SendMessageW(ss.h_n_turn, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_turn, BM_SETCHECK, g->cfg->notify_balloon_turn ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_n_appr = CreateWindowExW(0, L"BUTTON", L"Tool approval required",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                  16, 46, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_APPR, g->hinst, NULL);
    SendMessageW(ss.h_n_appr, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_appr, BM_SETCHECK, g->cfg->notify_balloon_approval ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_n_ctrl = CreateWindowExW(0, L"BUTTON", L"Desktop / UI control active (win32_ui, input_send)",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                  16, 68, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_CTRL, g->hinst, NULL);
    SendMessageW(ss.h_n_ctrl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_ctrl, BM_SETCHECK, g->cfg->notify_balloon_control ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_n_bg = CreateWindowExW(0, L"BUTTON", L"Background task or subagent finished",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                16, 90, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_BG, g->hinst, NULL);
    SendMessageW(ss.h_n_bg, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_bg, BM_SETCHECK, g->cfg->notify_balloon_bg ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_n_unfocus = CreateWindowExW(0, L"BUTTON", L"Only show balloons when NTcode is unfocused / minimized",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     16, 116, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_UNFOCUS, g->hinst, NULL);
    SendMessageW(ss.h_n_unfocus, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_unfocus, BM_SETCHECK, g->cfg->notify_only_unfocused ? BST_CHECKED : BST_UNCHECKED, 0);

    HWND hg6 = CreateWindowExW(0, L"BUTTON", L"Sounds && Taskbar Alerts (Global)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 154, pw - 12, 126, p3, NULL, g->hinst, NULL);
    SendMessageW(hg6, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    ss.h_n_snd_turn = CreateWindowExW(0, L"BUTTON", L"Play sound when turn completes",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      16, 174, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_SND_TURN, g->hinst, NULL);
    SendMessageW(ss.h_n_snd_turn, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_snd_turn, BM_SETCHECK, g->cfg->notify_sound_turn ? BST_CHECKED : BST_UNCHECKED, 0);

    hl = CreateWindowExW(0, L"STATIC", L"Turn sound:", WS_CHILD | WS_VISIBLE,
                         16, 201, 78, 18, p3, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_n_snd_style = CreateWindowExW(0, L"COMBOBOX", L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                       98, 198, 156, 110, p3, (HMENU)(intptr_t)ID_SET_N_SND_STYLE, g->hinst, NULL);
    SendMessageW(ss.h_n_snd_style, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    const wchar_t *snd_labels[4] = { L"None (Silent)", L"Default Beep", L"Info / Asterisk", L"Exclamation" };
    for (int i = 0; i < 4; ++i) SendMessageW(ss.h_n_snd_style, CB_ADDSTRING, 0, (LPARAM)snd_labels[i]);
    int ssel = (int)g->cfg->notify_sound_style;
    if (ssel < 0 || ssel > 3) ssel = (int)NT_SOUND_ASTERISK;
    SendMessageW(ss.h_n_snd_style, CB_SETCURSEL, (WPARAM)ssel, 0);

    ss.h_n_test = CreateWindowExW(0, L"BUTTON", L"Test",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  264, 197, 72, 23, p3, (HMENU)(intptr_t)ID_SET_N_TEST, g->hinst, NULL);
    SendMessageW(ss.h_n_test, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    ss.h_n_snd_appr = CreateWindowExW(0, L"BUTTON", L"Play sound when approval is needed",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      16, 226, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_SND_APPR, g->hinst, NULL);
    SendMessageW(ss.h_n_snd_appr, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_snd_appr, BM_SETCHECK, g->cfg->notify_sound_approval ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_n_flash = CreateWindowExW(0, L"BUTTON", L"Flash taskbar button when unfocused",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                   16, 248, pw - 36, 20, p3, (HMENU)(intptr_t)ID_SET_N_FLASH, g->hinst, NULL);
    SendMessageW(ss.h_n_flash, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_n_flash, BM_SETCHECK, g->cfg->notify_flash_taskbar ? BST_CHECKED : BST_UNCHECKED, 0);

    /* --- Tab 4: Memory --- */
    HWND p4 = ss.h_page[4];
    HWND hg7 = CreateWindowExW(0, L"BUTTON", L"Cross-Thread Memory (Global)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 4, pw - 12, 94, p4, NULL, g->hinst, NULL);
    SendMessageW(hg7, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    ss.h_mem_en = CreateWindowExW(0, L"BUTTON", L"Enable cross-thread memory (SQLite FTS5 + Markdown notes)",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                  16, 24, pw - 36, 20, p4, (HMENU)(intptr_t)ID_SET_MEM_EN, g->hinst, NULL);
    SendMessageW(ss.h_mem_en, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_mem_en, BM_SETCHECK, g->cfg->memory_enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_mem_ws = CreateWindowExW(0, L"BUTTON", L"Index workspace source && docs incrementally",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                  16, 46, pw - 36, 20, p4, (HMENU)(intptr_t)ID_SET_MEM_WS, g->hinst, NULL);
    SendMessageW(ss.h_mem_ws, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_mem_ws, BM_SETCHECK, g->cfg->memory_index_workspace ? BST_CHECKED : BST_UNCHECKED, 0);

    ss.h_mem_distill = CreateWindowExW(0, L"BUTTON", L"Auto-distill /compact summaries into session memory",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                       16, 68, pw - 36, 20, p4, (HMENU)(intptr_t)ID_SET_MEM_DISTILL, g->hinst, NULL);
    SendMessageW(ss.h_mem_distill, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_mem_distill, BM_SETCHECK, g->cfg->memory_auto_distill ? BST_CHECKED : BST_UNCHECKED, 0);

    HWND hg8 = CreateWindowExW(0, L"BUTTON", L"Hybrid Vector Embeddings (Optional, Global)",
                               WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                               6, 106, pw - 12, 148, p4, NULL, g->hinst, NULL);
    SendMessageW(hg8, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    hl = CreateWindowExW(0, L"STATIC", L"Embed mode:", WS_CHILD | WS_VISIBLE,
                         16, 130, 92, 18, p4, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_embed_mode = CreateWindowExW(0, L"COMBOBOX", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                      112, 127, 250, 96, p4, (HMENU)(intptr_t)ID_SET_EMBED_MODE, g->hinst, NULL);
    SendMessageW(ss.h_embed_mode, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ss.h_embed_mode, CB_ADDSTRING, 0, (LPARAM)L"Disabled (FTS5 lexical only)");
    SendMessageW(ss.h_embed_mode, CB_ADDSTRING, 0, (LPARAM)L"OpenAI /v1/embeddings API");
    SendMessageW(ss.h_embed_mode, CB_ADDSTRING, 0, (LPARAM)L"Offline static table (.nte1 / .bin)");
    int emsel = 0;
    if (nt_stricmp(g->cfg->embed_mode, "api") == 0) emsel = 1;
    else if (nt_stricmp(g->cfg->embed_mode, "static") == 0) emsel = 2;
    SendMessageW(ss.h_embed_mode, CB_SETCURSEL, (WPARAM)emsel, 0);

    hl = CreateWindowExW(0, L"STATIC", L"Provider:", WS_CHILD | WS_VISIBLE,
                         16, 160, 92, 18, p4, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_embed_prov = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                      112, 157, pw - 132, 22, p4, (HMENU)(intptr_t)ID_SET_EMBED_PROV, g->hinst, NULL);
    SendMessageW(ss.h_embed_prov, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_embed_prov, g->cfg->embed_provider);

    hl = CreateWindowExW(0, L"STATIC", L"Embed model:", WS_CHILD | WS_VISIBLE,
                         16, 188, 92, 18, p4, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_embed_model = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                       112, 185, pw - 132, 22, p4, (HMENU)(intptr_t)ID_SET_EMBED_MODEL, g->hinst, NULL);
    SendMessageW(ss.h_embed_model, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_embed_model, g->cfg->embed_model);

    hl = CreateWindowExW(0, L"STATIC", L"Static table:", WS_CHILD | WS_VISIBLE,
                         16, 216, 92, 18, p4, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ss.h_embed_static = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                        112, 213, pw - 208, 22, p4, (HMENU)(intptr_t)ID_SET_EMBED_STATIC, g->hinst, NULL);
    SendMessageW(ss.h_embed_static, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ss.h_embed_static, g->cfg->embed_static_path);

    HWND hb_embed_browse = CreateWindowExW(0, L"BUTTON", L"Browse...",
                                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                           pw - 90, 212, 70, 24, p4, (HMENU)(intptr_t)ID_SET_EMBED_BROWSE, g->hinst, NULL);
    SendMessageW(hb_embed_browse, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    hl = CreateWindowExW(0, L"STATIC",
                         L"DPAPI-encrypted sessions stay out of plaintext FTS5. --ephemeral never indexes.",
                         WS_CHILD | WS_VISIBLE,
                         12, 262, pw - 24, 18, p4, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    /* --- Bottom buttons --- */
    HWND hb_save = CreateWindowExW(0, L"BUTTON", L"Save Global Config",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   10, 342, 142, 26, dlg, (HMENU)(intptr_t)ID_SET_SAVE, g->hinst, NULL);
    SendMessageW(hb_save, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    HWND hb_ok = CreateWindowExW(0, L"BUTTON", L"&OK",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 294, 342, 80, 26, dlg, (HMENU)(intptr_t)ID_SET_OK, g->hinst, NULL);
    SendMessageW(hb_ok, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    HWND hb_cancel = CreateWindowExW(0, L"BUTTON", L"&Cancel",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     382, 342, 80, 26, dlg, (HMENU)(intptr_t)ID_SET_CANCEL, g->hinst, NULL);
    SendMessageW(hb_cancel, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    settings_select_tab(&ss, 0);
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
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_F1) {
            nt_help_open_topic(dlg, g->hinst, "getting-started.htm");
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && (GetKeyState(VK_CONTROL) & 0x8000)) {
            int dir = (GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1;
            int next_tab = (ss.active_tab + dir + 4) % 4;
            SendMessageW(ss.h_tab, TCM_SETCURSEL, (WPARAM)next_tab, 0);
            settings_select_tab(&ss, next_tab);
            continue;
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
        if (g->session) {
            nt_session_sync_base_cfg(g->session);
            if (g->cfg->tls_proxy_enabled) {
                char perr[256] = {0};
                if (nt_session_proxy_start(g->session, g->cfg->tls_proxy_port, perr, sizeof(perr)) != 0) {
                    wchar_t *we = nt_utf8_to_utf16(perr[0] ? perr : "Failed to start TLS proxy.");
                    MessageBoxW(g->hwnd, we ? we : L"Proxy failed.", L"NTcode TLS Proxy", MB_OK | MB_ICONWARNING);
                    free(we);
                    g->cfg->tls_proxy_enabled = 0;
                }
            } else {
                nt_session_proxy_stop(g->session);
            }
            nt_session_proxy_sync_options(g->session);
        }
        if (g->cfg->ui_theme != prev_theme || g->cfg->show_inline_images != prev_inline) {
            apply_transcript_theme(g);
        }
        if (g->session) {
            NtStore *st = nt_session_store(g->session);
            if (st) nt_store_set_encrypt(st, g->cfg->encrypt_sessions);
            NtBgTaskMgr *bm = nt_session_bg_mgr(g->session);
            if (bm) nt_bg_mgr_set_redact_config(bm, g->cfg);
        }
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

static void sessions_populate_list(SessionsDlgState *ss) {
    SendMessageW(ss->h_list, LVM_DELETEALLITEMS, 0, 0);
    free(ss->items);
    ss->items = NULL;
    ss->count = 0;
    NtStore *store = ss->g && ss->g->session ? nt_session_store(ss->g->session) : NULL;
    if (!store) return;
    nt_store_list_sessions(store, &ss->items, &ss->count, 50);
    for (size_t i = 0; i < ss->count; ++i) {
        time_t t = (time_t)ss->items[i].created_at;
        struct tm *tmv = localtime(&t);
        char dt[32] = "unknown";
        if (tmv) strftime(dt, sizeof(dt), "%Y-%m-%d %H:%M", tmv);
        wchar_t *wdt = nt_utf8_to_utf16(dt);
        LVITEMW lvi;
        memset(&lvi, 0, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = (int)i;
        lvi.pszText = wdt ? wdt : L"";
        SendMessageW(ss->h_list, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
        free(wdt);

        char mbuf[24];
        snprintf(mbuf, sizeof(mbuf), "%d", ss->items[i].message_count);
        lv_set_subitem_utf8(ss->h_list, (int)i, 1, mbuf);
        lv_set_subitem_utf8(ss->h_list, (int)i, 2, ss->items[i].model);
        lv_set_subitem_utf8(ss->h_list, (int)i, 3,
                            ss->items[i].preview[0] ? ss->items[i].preview : "(empty)");
    }
    if (ss->count > 0) {
        LVITEMW sel;
        memset(&sel, 0, sizeof(sel));
        sel.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        sel.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(ss->h_list, LVM_SETITEMSTATE, 0, (LPARAM)&sel);
    }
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
            if (id == ID_SESS_DELETE) {
                int idx = lv_get_selected_index(ss->h_list);
                NtStore *store = ss->g && ss->g->session ? nt_session_store(ss->g->session) : NULL;
                if (!store || idx < 0 || (size_t)idx >= ss->count) return 0;
                const char *active_id = nt_session_id(ss->g->session);
                if (active_id && strcmp(ss->items[idx].id, active_id) == 0) {
                    MessageBoxW(hwnd, L"Cannot delete the currently active session.", L"NTcode Sessions", MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                if (MessageBoxW(hwnd, L"Delete selected session and GC orphaned backup blobs?",
                                L"Delete Session", MB_YESNO | MB_ICONWARNING) == IDYES) {
                    nt_store_delete_session(store, ss->items[idx].id);
                    sessions_populate_list(ss);
                }
                return 0;
            }
            if (id == ID_SESS_PURGE) {
                NtStore *store = ss->g && ss->g->session ? nt_session_store(ss->g->session) : NULL;
                if (!store) return 0;
                if (MessageBoxW(hwnd, L"Delete ALL other sessions, GC orphan blobs, and VACUUM the database?",
                                L"Purge Sessions", MB_YESNO | MB_ICONWARNING) == IDYES) {
                    nt_store_purge_sessions(store, nt_session_id(ss->g->session));
                    sessions_populate_list(ss);
                }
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
                                  12, 300, 114, 26, dlg, (HMENU)(intptr_t)ID_SESS_RESUME, g->hinst, NULL);
    HWND hb_new = CreateWindowExW(0, L"BUTTON", L"&New",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  132, 300, 68, 26, dlg, (HMENU)(intptr_t)ID_SESS_NEW, g->hinst, NULL);
    HWND hb_del = CreateWindowExW(0, L"BUTTON", L"&Delete",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  206, 300, 72, 26, dlg, (HMENU)(intptr_t)ID_SESS_DELETE, g->hinst, NULL);
    HWND hb_prg = CreateWindowExW(0, L"BUTTON", L"&Purge Others",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  284, 300, 102, 26, dlg, (HMENU)(intptr_t)ID_SESS_PURGE, g->hinst, NULL);
    HWND hb_cls = CreateWindowExW(0, L"BUTTON", L"&Close",
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                  468, 300, 80, 26, dlg, (HMENU)(intptr_t)ID_SESS_CLOSE, g->hinst, NULL);
    SendMessageW(hb_res, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_new, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_del, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_prg, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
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
        clear_transcript_ui(g);
        char err[256] = {0};
        if (nt_session_resume(g->session, ss.chosen_id, err, sizeof(err)) != 0) {
            append_transcript_line(g, NT_COL_RED, err[0] ? err : "[ERROR] failed to resume session");
        }
        sync_mode_ui(g);
    } else if (ss.action == 2) {
        nt_session_new(g->session);
        clear_transcript_ui(g);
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

    HWND h_lbl = CreateWindowExW(0, L"STATIC", L"Recorded file && Registry mutations (newest first):",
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
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_F1) {
            nt_help_open_topic(dlg, g->hinst, "safety.htm");
            continue;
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

/* --- Capabilities SysTreeView32 (Providers & Models, Tools, MCP Servers, Skills) --- */

enum {
    CAP_CAT_PROVIDERS = 1,
    CAP_PROVIDER,
    CAP_MODEL,
    CAP_CAT_TOOLS,
    CAP_TOOL,
    CAP_CAT_MCP,
    CAP_MCP_SERVER,
    CAP_MCP_TOOL,
    CAP_CAT_SKILLS,
    CAP_SKILL
};

enum {
    IC_PROVIDERS = 0,
    IC_MODEL,
    IC_MODEL_AGENT,
    IC_MODEL_SUB,
    IC_TOOLS,
    IC_MCP,
    IC_SKILLS,
    IC_ITEM
};

typedef struct CapNodeData {
    int kind;
    char name[128];   /* tool/mcp/skill/provider name, or model id */
    char parent[64];  /* provider name for CAP_MODEL, server name for CAP_MCP_TOOL */
    char path[780];   /* file path for CAP_SKILL */
    int is_workspace; /* 1 for workspace skill */
} CapNodeData;

static void save_global_config_quiet(GuiState *g) {
    if (!g || !g->cfg) return;
    char gpath[MAX_PATH * 3];
    const char *path = NULL;
    if (g->cfg->config_path[0]) {
        path = g->cfg->config_path;
    } else if (nt_install_get_global_config_path(gpath, sizeof(gpath)) == 0) {
        path = gpath;
    } else {
        path = "ntcode.json";
    }
    char err[256] = {0};
    if (nt_config_save_file(g->cfg, path, err, sizeof(err)) == 0) {
        snprintf(g->cfg->config_path, sizeof(g->cfg->config_path), "%s", path);
    } else if (err[0]) {
        append_transcript_line(g, NT_COL_RED, err);
    }
}

static void save_workspace_config_quiet(GuiState *g) {
    if (!g || !g->cfg) return;
    const char *ws_path = ".ntcode\\workspace.json";
    char err[256] = {0};
    if (nt_config_save_workspace(g->cfg, ws_path, err, sizeof(err)) == 0) {
        snprintf(g->cfg->workspace_config_path, sizeof(g->cfg->workspace_config_path), "%s", ws_path);
    } else if (err[0]) {
        append_transcript_line(g, NT_COL_RED, err);
    }
}

static void launch_notepad_file(GuiState *g, const char *path) {
    if (!g || !path || !path[0]) return;
    wchar_t *wp = nt_utf8_to_utf16(path);
    if (!wp) return;
    wchar_t np_exe[MAX_PATH];
    const wchar_t *np = (nt_sec_resolve_system_exe(L"notepad.exe", 0, np_exe, MAX_PATH) == 0)
                            ? np_exe : L"notepad.exe";
    wchar_t cmd[1200];
    _snwprintf(cmd, 1199, L"\"%s\" \"%s\"", np, wp);
    cmd[1199] = L'\0';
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

/* --- Reusable single-field prompt dialog --- */

typedef struct PromptDlgState {
    HWND h_edit;
    int ok;
    int done;
    char value[256];
} PromptDlgState;

static LRESULT CALLBACK prompt_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PromptDlgState *ps = (PromptDlgState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_COMMAND: {
            if (!ps) break;
            int id = LOWORD(wp);
            if (id == ID_PMT_OK) {
                char *v = get_window_utf8(ps->h_edit);
                if (v) {
                    snprintf(ps->value, sizeof(ps->value), "%s", v);
                    free(v);
                }
                ps->ok = 1;
                ps->done = 1;
                return 0;
            }
            if (id == ID_PMT_CANCEL || id == IDCANCEL) {
                ps->done = 1;
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (ps) ps->done = 1;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int show_prompt_dialog(GuiState *g, const wchar_t *title, const wchar_t *label,
                              const char *initial, char *out, size_t out_len) {
    if (!g || !out || out_len == 0) return 0;
    out[0] = '\0';
    PromptDlgState ps;
    memset(&ps, 0, sizeof(ps));

    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 380, 108 };
    AdjustWindowRectEx(&wr, st, FALSE, ex);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(ex, NTCODE_PROMPT_CLASS, title, st, 0, 0, ww, wh,
                               g->hwnd, NULL, g->hinst, &ps);
    if (!dlg) return 0;

    HWND hl = CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE,
                              14, 14, 352, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    ps.h_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                14, 34, 352, 22, dlg, (HMENU)(intptr_t)ID_PMT_EDIT, g->hinst, NULL);
    SendMessageW(ps.h_edit, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (initial && initial[0]) set_window_utf8(ps.h_edit, initial);

    HWND hb_ok = CreateWindowExW(0, L"BUTTON", L"&OK",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 198, 68, 78, 26, dlg, (HMENU)(intptr_t)ID_PMT_OK, g->hinst, NULL);
    HWND hb_cn = CreateWindowExW(0, L"BUTTON", L"&Cancel",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 286, 68, 80, 26, dlg, (HMENU)(intptr_t)ID_PMT_CANCEL, g->hinst, NULL);
    SendMessageW(hb_ok, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_cn, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    center_on_owner(dlg, g->hwnd, ww, wh);
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(ps.h_edit);

    MSG msg;
    while (!ps.done) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) { PostQuitMessage((int)msg.wParam); break; }
        if (gm < 0) break;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { ps.done = 1; break; }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g->hwnd, TRUE);
    SetActiveWindow(g->hwnd);
    DestroyWindow(dlg);

    if (ps.ok) {
        size_t n = strlen(ps.value);
        if (n >= out_len) n = out_len - 1;
        memcpy(out, ps.value, n);
        out[n] = '\0';
        return 1;
    }
    return 0;
}

/* --- Add/Edit Provider dialog --- */

typedef struct ProviderDlgState {
    HWND h_name;
    HWND h_url;
    HWND h_key;
    HWND h_show;
    HWND h_model;
    int is_edit;
    int ok;
    int done;
    char name[64];
    char url[256];
    char key[256];
    char model[128];
} ProviderDlgState;

static LRESULT CALLBACK provider_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ProviderDlgState *ps = (ProviderDlgState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_COMMAND: {
            if (!ps) break;
            int id = LOWORD(wp);
            if (id == ID_PRV_SHOW_KEY) {
                int show = (SendMessageW(ps->h_show, BM_GETCHECK, 0, 0) == BST_CHECKED);
                SendMessageW(ps->h_key, EM_SETPASSWORDCHAR, (WPARAM)(show ? 0 : L'*'), 0);
                InvalidateRect(ps->h_key, NULL, TRUE);
                return 0;
            }
            if (id == ID_PRV_OK) {
                char *n = get_window_utf8(ps->h_name);
                char *u = get_window_utf8(ps->h_url);
                char *k = get_window_utf8(ps->h_key);
                char *m = ps->h_model ? get_window_utf8(ps->h_model) : NULL;
                if (n) { snprintf(ps->name, sizeof(ps->name), "%s", n); free(n); }
                if (u) { snprintf(ps->url, sizeof(ps->url), "%s", u); free(u); }
                if (k) { snprintf(ps->key, sizeof(ps->key), "%s", k); free(k); }
                if (m) { snprintf(ps->model, sizeof(ps->model), "%s", m); free(m); }
                if (!ps->name[0] || !ps->url[0]) {
                    MessageBoxW(hwnd, L"Provider Name and Base URL are required.", L"NTcode Provider", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                ps->ok = 1;
                ps->done = 1;
                return 0;
            }
            if (id == ID_PRV_CANCEL || id == IDCANCEL) { ps->done = 1; return 0; }
            break;
        }
        case WM_CLOSE:
            if (ps) ps->done = 1;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int show_provider_dialog(GuiState *g, const NtProviderConfig *existing) {
    if (!g) return 0;
    ProviderDlgState ps;
    memset(&ps, 0, sizeof(ps));
    ps.is_edit = existing ? 1 : 0;

    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 446, existing ? 160 : 190 };
    AdjustWindowRectEx(&wr, st, FALSE, ex);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(ex, NTCODE_PROVIDER_CLASS,
                               existing ? L"NTcode - Edit Provider" : L"NTcode - Add Provider",
                               st, 0, 0, ww, wh, g->hwnd, NULL, g->hinst, &ps);
    if (!dlg) return 0;

    int y = 14;
    HWND hl;
    hl = CreateWindowExW(0, L"STATIC", L"Name:", WS_CHILD | WS_VISIBLE, 14, y + 3, 86, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ps.h_name = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (existing ? ES_READONLY : 0),
                                104, y, 326, 22, dlg, (HMENU)(intptr_t)ID_PRV_NAME, g->hinst, NULL);
    SendMessageW(ps.h_name, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (existing) set_window_utf8(ps.h_name, existing->name);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Base URL:", WS_CHILD | WS_VISIBLE, 14, y + 3, 86, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ps.h_url = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                               104, y, 326, 22, dlg, (HMENU)(intptr_t)ID_PRV_URL, g->hinst, NULL);
    SendMessageW(ps.h_url, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    set_window_utf8(ps.h_url, existing ? existing->base_url : "https://openrouter.ai/api/v1");
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"API Key:", WS_CHILD | WS_VISIBLE, 14, y + 3, 86, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ps.h_key = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
                               104, y, 266, 22, dlg, (HMENU)(intptr_t)ID_PRV_KEY, g->hinst, NULL);
    SendMessageW(ps.h_key, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (existing) set_window_utf8(ps.h_key, existing->api_key);
    ps.h_show = CreateWindowExW(0, L"BUTTON", L"Show",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                378, y + 2, 54, 18, dlg, (HMENU)(intptr_t)ID_PRV_SHOW_KEY, g->hinst, NULL);
    SendMessageW(ps.h_show, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    y += 30;

    if (!existing) {
        hl = CreateWindowExW(0, L"STATIC", L"Initial Model:", WS_CHILD | WS_VISIBLE, 14, y + 3, 86, 16, dlg, NULL, g->hinst, NULL);
        SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
        ps.h_model = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                     104, y, 326, 22, dlg, (HMENU)(intptr_t)ID_PRV_MODEL, g->hinst, NULL);
        SendMessageW(ps.h_model, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
        y += 32;
    } else {
        y += 6;
    }

    HWND hb_ok = CreateWindowExW(0, L"BUTTON", L"&Save",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 260, y, 80, 26, dlg, (HMENU)(intptr_t)ID_PRV_OK, g->hinst, NULL);
    HWND hb_cn = CreateWindowExW(0, L"BUTTON", L"&Cancel",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 350, y, 80, 26, dlg, (HMENU)(intptr_t)ID_PRV_CANCEL, g->hinst, NULL);
    SendMessageW(hb_ok, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_cn, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    center_on_owner(dlg, g->hwnd, ww, wh);
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(existing ? ps.h_url : ps.h_name);

    MSG msg;
    while (!ps.done) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) { PostQuitMessage((int)msg.wParam); break; }
        if (gm < 0) break;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { ps.done = 1; break; }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g->hwnd, TRUE);
    SetActiveWindow(g->hwnd);
    DestroyWindow(dlg);

    if (ps.ok) {
        nt_config_add_or_update_provider(g->cfg, ps.name, ps.url, ps.key);
        if (ps.model[0]) {
            nt_config_provider_add_model(g->cfg, ps.name, ps.model);
        }
        save_global_config_quiet(g);
        if (g->session) nt_session_sync_base_cfg(g->session);
        return 1;
    }
    return 0;
}

/* --- Add/Edit Remote Hosted MCP Server dialog --- */

typedef struct McpDlgState {
    HWND h_preset;
    HWND h_name;
    HWND h_url;
    HWND h_transport;
    HWND h_auth_hdr;
    HWND h_auth_pfx;
    HWND h_key;
    HWND h_show;
    HWND h_connect;
    int is_edit;
    int connect_now;
    int ok;
    int done;
    NtMcpServerConfig srv;
} McpDlgState;

static LRESULT CALLBACK mcp_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    McpDlgState *ms = (McpDlgState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_COMMAND: {
            if (!ms) break;
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            if (id == ID_MCP_PRESET && code == CBN_SELCHANGE && ms->h_preset) {
                int sel = (int)SendMessageW(ms->h_preset, CB_GETCURSEL, 0, 0);
                if (sel >= 1) {
                    const NtMcpPreset *pr = nt_mcp_preset_get((size_t)(sel - 1));
                    if (pr) {
                        set_window_utf8(ms->h_name, pr->name);
                        set_window_utf8(ms->h_url, pr->url);
                        set_window_utf8(ms->h_auth_hdr, pr->auth_header);
                        set_window_utf8(ms->h_auth_pfx, pr->auth_prefix);
                        int tsel = 0;
                        if (strcmp(pr->transport, "streamable") == 0) tsel = 1;
                        else if (strcmp(pr->transport, "sse") == 0) tsel = 2;
                        SendMessageW(ms->h_transport, CB_SETCURSEL, (WPARAM)tsel, 0);
                    }
                }
                return 0;
            }
            if (id == ID_MCP_SHOW_KEY) {
                int show = (SendMessageW(ms->h_show, BM_GETCHECK, 0, 0) == BST_CHECKED);
                SendMessageW(ms->h_key, EM_SETPASSWORDCHAR, (WPARAM)(show ? 0 : L'*'), 0);
                InvalidateRect(ms->h_key, NULL, TRUE);
                return 0;
            }
            if (id == ID_MCP_OK) {
                memset(&ms->srv, 0, sizeof(ms->srv));
                char *n = get_window_utf8(ms->h_name);
                char *u = get_window_utf8(ms->h_url);
                char *ah = get_window_utf8(ms->h_auth_hdr);
                char *ap = get_window_utf8(ms->h_auth_pfx);
                char *k = get_window_utf8(ms->h_key);
                if (n) { snprintf(ms->srv.name, sizeof(ms->srv.name), "%s", n); free(n); }
                if (u) { snprintf(ms->srv.url, sizeof(ms->srv.url), "%s", u); free(u); }
                if (ah) { snprintf(ms->srv.auth_header, sizeof(ms->srv.auth_header), "%s", ah); free(ah); }
                if (ap) { snprintf(ms->srv.auth_prefix, sizeof(ms->srv.auth_prefix), "%s", ap); free(ap); }
                if (k) { snprintf(ms->srv.api_key, sizeof(ms->srv.api_key), "%s", k); free(k); }
                int tsel = (int)SendMessageW(ms->h_transport, CB_GETCURSEL, 0, 0);
                snprintf(ms->srv.transport, sizeof(ms->srv.transport), "%s",
                         tsel == 1 ? "streamable" : (tsel == 2 ? "sse" : "auto"));
                ms->connect_now = (SendMessageW(ms->h_connect, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
                if (!ms->srv.name[0] || !ms->srv.url[0]) {
                    MessageBoxW(hwnd, L"Server Name and URL are required.", L"NTcode MCP", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                ms->ok = 1;
                ms->done = 1;
                return 0;
            }
            if (id == ID_MCP_CANCEL || id == IDCANCEL) { ms->done = 1; return 0; }
            break;
        }
        case WM_CLOSE:
            if (ms) ms->done = 1;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int show_mcp_dialog(GuiState *g, const NtMcpServerConfig *existing,
                           char *connect_name_out, size_t connect_name_len) {
    if (connect_name_out && connect_name_len) connect_name_out[0] = '\0';
    if (!g) return 0;
    McpDlgState ms;
    memset(&ms, 0, sizeof(ms));
    ms.is_edit = existing ? 1 : 0;

    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_DLGMODALFRAME;
    RECT wr = { 0, 0, 468, existing ? 256 : 288 };
    AdjustWindowRectEx(&wr, st, FALSE, ex);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;

    HWND dlg = CreateWindowExW(ex, NTCODE_MCP_CLASS,
                               existing ? L"NTcode - Edit Remote MCP Server" : L"NTcode - Add Remote MCP Server",
                               st, 0, 0, ww, wh, g->hwnd, NULL, g->hinst, &ms);
    if (!dlg) return 0;

    int y = 14;
    HWND hl;
    if (!existing) {
        hl = CreateWindowExW(0, L"STATIC", L"Preset:", WS_CHILD | WS_VISIBLE, 14, y + 3, 92, 16, dlg, NULL, g->hinst, NULL);
        SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
        ms.h_preset = CreateWindowExW(0, L"COMBOBOX", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                      110, y, 344, 140, dlg, (HMENU)(intptr_t)ID_MCP_PRESET, g->hinst, NULL);
        SendMessageW(ms.h_preset, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
        SendMessageW(ms.h_preset, CB_ADDSTRING, 0, (LPARAM)L"Custom Remote MCP");
        for (size_t i = 0; i < nt_mcp_preset_count(); ++i) {
            const NtMcpPreset *pr = nt_mcp_preset_get(i);
            wchar_t *wl = nt_utf8_to_utf16(pr->label);
            SendMessageW(ms.h_preset, CB_ADDSTRING, 0, (LPARAM)(wl ? wl : L"Preset"));
            free(wl);
        }
        SendMessageW(ms.h_preset, CB_SETCURSEL, 0, 0);
        y += 32;
    }

    hl = CreateWindowExW(0, L"STATIC", L"Name:", WS_CHILD | WS_VISIBLE, 14, y + 3, 92, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ms.h_name = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (existing ? ES_READONLY : 0),
                                110, y, 344, 22, dlg, (HMENU)(intptr_t)ID_MCP_NAME, g->hinst, NULL);
    SendMessageW(ms.h_name, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (existing) set_window_utf8(ms.h_name, existing->name);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Server URL:", WS_CHILD | WS_VISIBLE, 14, y + 3, 92, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ms.h_url = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                               110, y, 344, 22, dlg, (HMENU)(intptr_t)ID_MCP_URL, g->hinst, NULL);
    SendMessageW(ms.h_url, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (existing) set_window_utf8(ms.h_url, existing->url);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Transport:", WS_CHILD | WS_VISIBLE, 14, y + 3, 92, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ms.h_transport = CreateWindowExW(0, L"COMBOBOX", L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                     110, y, 160, 120, dlg, (HMENU)(intptr_t)ID_MCP_TRANSPORT, g->hinst, NULL);
    SendMessageW(ms.h_transport, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ms.h_transport, CB_ADDSTRING, 0, (LPARAM)L"auto (try streamable)");
    SendMessageW(ms.h_transport, CB_ADDSTRING, 0, (LPARAM)L"streamable (HTTP)");
    SendMessageW(ms.h_transport, CB_ADDSTRING, 0, (LPARAM)L"sse (legacy HTTP+SSE)");
    int tsel = 0;
    if (existing && nt_stricmp(existing->transport, "streamable") == 0) tsel = 1;
    else if (existing && nt_stricmp(existing->transport, "sse") == 0) tsel = 2;
    SendMessageW(ms.h_transport, CB_SETCURSEL, (WPARAM)tsel, 0);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"Auth Header:", WS_CHILD | WS_VISIBLE, 14, y + 3, 92, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ms.h_auth_hdr = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                    110, y, 150, 22, dlg, (HMENU)(intptr_t)ID_MCP_AUTH_HDR, g->hinst, NULL);
    SendMessageW(ms.h_auth_hdr, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (existing) set_window_utf8(ms.h_auth_hdr, existing->auth_header);

    hl = CreateWindowExW(0, L"STATIC", L"Prefix:", WS_CHILD | WS_VISIBLE, 272, y + 3, 44, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ms.h_auth_pfx = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                    320, y, 134, 22, dlg, (HMENU)(intptr_t)ID_MCP_AUTH_PFX, g->hinst, NULL);
    SendMessageW(ms.h_auth_pfx, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (existing) set_window_utf8(ms.h_auth_pfx, existing->auth_prefix);
    y += 30;

    hl = CreateWindowExW(0, L"STATIC", L"API Key:", WS_CHILD | WS_VISIBLE, 14, y + 3, 92, 16, dlg, NULL, g->hinst, NULL);
    SendMessageW(hl, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    ms.h_key = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
                               110, y, 284, 22, dlg, (HMENU)(intptr_t)ID_MCP_KEY, g->hinst, NULL);
    SendMessageW(ms.h_key, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (existing) set_window_utf8(ms.h_key, existing->api_key);
    ms.h_show = CreateWindowExW(0, L"BUTTON", L"Show",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                402, y + 2, 52, 18, dlg, (HMENU)(intptr_t)ID_MCP_SHOW_KEY, g->hinst, NULL);
    SendMessageW(ms.h_show, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    y += 30;

    ms.h_connect = CreateWindowExW(0, L"BUTTON", L"Connect and discover tools immediately after saving",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                   110, y, 344, 20, dlg, (HMENU)(intptr_t)ID_MCP_CONNECT, g->hinst, NULL);
    SendMessageW(ms.h_connect, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(ms.h_connect, BM_SETCHECK, BST_CHECKED, 0);
    y += 34;

    HWND hb_ok = CreateWindowExW(0, L"BUTTON", L"&Save",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 284, y, 80, 26, dlg, (HMENU)(intptr_t)ID_MCP_OK, g->hinst, NULL);
    HWND hb_cn = CreateWindowExW(0, L"BUTTON", L"&Cancel",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 374, y, 80, 26, dlg, (HMENU)(intptr_t)ID_MCP_CANCEL, g->hinst, NULL);
    SendMessageW(hb_ok, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(hb_cn, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    center_on_owner(dlg, g->hwnd, ww, wh);
    EnableWindow(g->hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    SetFocus(existing ? ms.h_url : ms.h_preset);

    MSG msg;
    while (!ms.done) {
        BOOL gm = GetMessageW(&msg, NULL, 0, 0);
        if (gm == 0) { PostQuitMessage((int)msg.wParam); break; }
        if (gm < 0) break;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) { ms.done = 1; break; }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g->hwnd, TRUE);
    SetActiveWindow(g->hwnd);
    DestroyWindow(dlg);

    if (ms.ok) {
        nt_config_add_or_update_mcp(g->cfg, &ms.srv);
        save_global_config_quiet(g);
        if (g->session) nt_session_sync_base_cfg(g->session);
        if (ms.connect_now && connect_name_out && connect_name_len) {
            snprintf(connect_name_out, connect_name_len, "%s", ms.srv.name);
        }
        return 1;
    }
    return 0;
}

static HTREEITEM cap_insert_node(HWND h_tree, HTREEITEM parent, const char *label,
                                 int icon_idx, int has_checkbox, int checked,
                                 int bold, CapNodeData *data) {
    wchar_t *wl = nt_utf8_to_utf16(label ? label : "");
    if (!wl) { free(data); return NULL; }

    TVINSERTSTRUCTW tvi;
    memset(&tvi, 0, sizeof(tvi));
    tvi.hParent = parent;
    tvi.hInsertAfter = TVI_LAST;
    tvi.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_PARAM | TVIF_STATE;
    tvi.item.pszText = wl;
    tvi.item.iImage = icon_idx;
    tvi.item.iSelectedImage = icon_idx;
    tvi.item.lParam = (LPARAM)(intptr_t)data;
    tvi.item.stateMask = TVIS_STATEIMAGEMASK | (bold ? TVIS_BOLD : 0);
    tvi.item.state = has_checkbox
        ? INDEXTOSTATEIMAGEMASK(checked ? 2 : 1)
        : INDEXTOSTATEIMAGEMASK(0);
    if (bold) tvi.item.state |= TVIS_BOLD;

    HTREEITEM h = (HTREEITEM)SendMessageW(h_tree, TVM_INSERTITEMW, 0, (LPARAM)&tvi);
    free(wl);
    if (!h) {
        free(data);
        return NULL;
    }

    /* Classic Win2K comctl32.dll v5.81 ignores state=0 on TVS_CHECKBOXES during insert;
     * explicitly apply TVM_SETITEMW afterwards so headers/models render with NO checkbox. */
    TVITEMW st;
    memset(&st, 0, sizeof(st));
    st.mask = TVIF_STATE;
    st.hItem = h;
    st.stateMask = TVIS_STATEIMAGEMASK;
    st.state = has_checkbox
        ? INDEXTOSTATEIMAGEMASK(checked ? 2 : 1)
        : INDEXTOSTATEIMAGEMASK(0);
    SendMessageW(h_tree, TVM_SETITEMW, 0, (LPARAM)&st);
    return h;
}

static void refresh_capabilities_tree(GuiState *g) {
    if (!g || !g->h_cap_tree || !g->cfg) return;

    /* Preserve expanded state of the 4 top-level categories across refreshes. */
    int exp_prov = 1, exp_tools = 0, exp_mcp = 1, exp_skills = 1;
    HTREEITEM h_cur = (HTREEITEM)SendMessageW(g->h_cap_tree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
    while (h_cur) {
        TVITEMW ti;
        memset(&ti, 0, sizeof(ti));
        ti.mask = TVIF_PARAM | TVIF_STATE;
        ti.hItem = h_cur;
        if (SendMessageW(g->h_cap_tree, TVM_GETITEMW, 0, (LPARAM)&ti) && ti.lParam) {
            CapNodeData *nd = (CapNodeData *)(intptr_t)ti.lParam;
            int is_exp = (ti.state & TVIS_EXPANDED) ? 1 : 0;
            if (nd->kind == CAP_CAT_PROVIDERS) exp_prov = is_exp;
            else if (nd->kind == CAP_CAT_TOOLS) exp_tools = is_exp;
            else if (nd->kind == CAP_CAT_MCP) exp_mcp = is_exp;
            else if (nd->kind == CAP_CAT_SKILLS) exp_skills = is_exp;
        }
        h_cur = (HTREEITEM)SendMessageW(g->h_cap_tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)h_cur);
    }

    SendMessageW(g->h_cap_tree, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g->h_cap_tree, TVM_DELETEITEM, 0, (LPARAM)TVI_ROOT);

    /* 1. Providers & Models */
    CapNodeData *dp = (CapNodeData *)calloc(1, sizeof(CapNodeData));
    if (dp) dp->kind = CAP_CAT_PROVIDERS;
    HTREEITEM hp_root = cap_insert_node(g->h_cap_tree, TVI_ROOT, "Providers & Models",
                                        IC_PROVIDERS, 0, 0, 1, dp);
    if (hp_root) {
        if (g->cfg->provider_count == 0) {
            CapNodeData *dd = (CapNodeData *)calloc(1, sizeof(CapNodeData));
            if (dd) dd->kind = CAP_CAT_PROVIDERS;
            HTREEITEM h_act = cap_insert_node(g->h_cap_tree, hp_root, "(Active Endpoint)",
                                              IC_PROVIDERS, 0, 0, 0, dd);
            if (h_act && g->cfg->model[0]) {
                char ml[192];
                snprintf(ml, sizeof(ml), "%s [Agent]", g->cfg->model);
                CapNodeData *dm = (CapNodeData *)calloc(1, sizeof(CapNodeData));
                if (dm) { dm->kind = CAP_MODEL; snprintf(dm->name, sizeof(dm->name), "%s", g->cfg->model); }
                cap_insert_node(g->h_cap_tree, h_act, ml, IC_MODEL_AGENT, 0, 0, 1, dm);
                SendMessageW(g->h_cap_tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)h_act);
            }
        } else {
            for (size_t i = 0; i < g->cfg->provider_count; ++i) {
                const NtProviderConfig *p = &g->cfg->providers[i];
                CapNodeData *dn = (CapNodeData *)calloc(1, sizeof(CapNodeData));
                if (dn) {
                    dn->kind = CAP_PROVIDER;
                    snprintf(dn->name, sizeof(dn->name), "%s", p->name);
                }
                HTREEITEM h_p = cap_insert_node(g->h_cap_tree, hp_root, p->name, IC_PROVIDERS, 0, 0, 0, dn);
                if (!h_p) continue;
                int any_active = 0;
                for (size_t j = 0; j < p->model_count; ++j) {
                    const char *mid = p->models[j];
                    int is_agent = (nt_stricmp(g->cfg->base_url, p->base_url) == 0 &&
                                    nt_stricmp(g->cfg->model, mid) == 0);
                    int is_sub = (nt_stricmp(g->cfg->subagent_provider, p->name) == 0 &&
                                  nt_stricmp(g->cfg->subagent_model, mid) == 0);
                    int is_jdg = (nt_stricmp(g->cfg->judge_provider, p->name) == 0 &&
                                  nt_stricmp(g->cfg->judge_model, mid) == 0);
                    if (is_agent || is_sub || is_jdg) any_active = 1;
                    char ml[220];
                    char tags[64] = {0};
                    if (is_agent) strcat(tags, "Agent");
                    if (is_sub) { if (tags[0]) strcat(tags, ", "); strcat(tags, "Sub"); }
                    if (is_jdg) { if (tags[0]) strcat(tags, ", "); strcat(tags, "Judge"); }
                    if (tags[0]) snprintf(ml, sizeof(ml), "%s [%s]", mid, tags);
                    else snprintf(ml, sizeof(ml), "%s", mid);
                    int ic = is_agent ? IC_MODEL_AGENT : (is_sub ? IC_MODEL_SUB : IC_MODEL);
                    CapNodeData *dm = (CapNodeData *)calloc(1, sizeof(CapNodeData));
                    if (dm) {
                        dm->kind = CAP_MODEL;
                        snprintf(dm->name, sizeof(dm->name), "%s", mid);
                        snprintf(dm->parent, sizeof(dm->parent), "%s", p->name);
                    }
                    cap_insert_node(g->h_cap_tree, h_p, ml, ic, 0, 0, is_agent, dm);
                }
                if (any_active || g->cfg->provider_count == 1) {
                    SendMessageW(g->h_cap_tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)h_p);
                }
            }
        }
        if (exp_prov) SendMessageW(g->h_cap_tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)hp_root);
    }

    /* 2. Built-in Tools */
    size_t bt_count = 0;
    const char *const *bt_names = nt_tools_builtin_names(&bt_count);
    size_t bt_enabled = 0;
    for (size_t i = 0; i < bt_count; ++i) {
        if (!nt_config_is_tool_disabled(g->cfg, bt_names[i])) ++bt_enabled;
    }
    char tlbl[64];
    snprintf(tlbl, sizeof(tlbl), "Tools (%lu/%lu)", (unsigned long)bt_enabled, (unsigned long)bt_count);
    CapNodeData *dt = (CapNodeData *)calloc(1, sizeof(CapNodeData));
    if (dt) dt->kind = CAP_CAT_TOOLS;
    HTREEITEM ht_root = cap_insert_node(g->h_cap_tree, TVI_ROOT, tlbl, IC_TOOLS, 0, 0, 1, dt);
    if (ht_root) {
        for (size_t i = 0; i < bt_count; ++i) {
            int enabled = !nt_config_is_tool_disabled(g->cfg, bt_names[i]);
            CapNodeData *dn = (CapNodeData *)calloc(1, sizeof(CapNodeData));
            if (dn) {
                dn->kind = CAP_TOOL;
                snprintf(dn->name, sizeof(dn->name), "%s", bt_names[i]);
            }
            cap_insert_node(g->h_cap_tree, ht_root, bt_names[i], IC_ITEM, 1, enabled, 0, dn);
        }
        if (exp_tools) SendMessageW(g->h_cap_tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)ht_root);
    }

    /* 3. Remote Hosted MCP Servers */
    char mlbl[64];
    snprintf(mlbl, sizeof(mlbl), "MCP Servers (%lu)", (unsigned long)g->cfg->mcp_server_count);
    CapNodeData *dmcp = (CapNodeData *)calloc(1, sizeof(CapNodeData));
    if (dmcp) dmcp->kind = CAP_CAT_MCP;
    HTREEITEM hm_root = cap_insert_node(g->h_cap_tree, TVI_ROOT, mlbl, IC_MCP, 0, 0, 1, dmcp);
    if (hm_root) {
        NtMcpRegistry *reg = g->session ? nt_session_mcp(g->session) : NULL;
        for (size_t i = 0; i < g->cfg->mcp_server_count; ++i) {
            const NtMcpServerConfig *ms = &g->cfg->mcp_servers[i];
            const NtMcpServerState *st = reg ? nt_mcp_registry_find(reg, ms->name) : NULL;
            int enabled = !nt_config_is_mcp_disabled(g->cfg, ms->name);
            char slbl[160];
            if (st && st->connected == 1) {
                snprintf(slbl, sizeof(slbl), "%s (%lu tools)", ms->name, (unsigned long)st->tool_count);
            } else if (st && st->connected == -1) {
                snprintf(slbl, sizeof(slbl), "%s (error)", ms->name);
            } else {
                snprintf(slbl, sizeof(slbl), "%s (idle)", ms->name);
            }
            CapNodeData *dn = (CapNodeData *)calloc(1, sizeof(CapNodeData));
            if (dn) {
                dn->kind = CAP_MCP_SERVER;
                snprintf(dn->name, sizeof(dn->name), "%s", ms->name);
            }
            HTREEITEM h_s = cap_insert_node(g->h_cap_tree, hm_root, slbl, IC_MCP, 1, enabled, 0, dn);
            if (h_s && st && st->connected == 1) {
                for (size_t j = 0; j < st->tool_count; ++j) {
                    CapNodeData *td = (CapNodeData *)calloc(1, sizeof(CapNodeData));
                    if (td) {
                        td->kind = CAP_MCP_TOOL;
                        snprintf(td->name, sizeof(td->name), "%s", st->tools[j].orig_name);
                        snprintf(td->parent, sizeof(td->parent), "%s", ms->name);
                    }
                    cap_insert_node(g->h_cap_tree, h_s, st->tools[j].orig_name, IC_ITEM, 0, 0, 0, td);
                }
            }
        }
        if (exp_mcp) SendMessageW(g->h_cap_tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)hm_root);
    }

    /* 4. Agent Skills */
    const NtSkillList *skills = g->session ? nt_session_skills(g->session) : NULL;
    char slbl[64];
    snprintf(slbl, sizeof(slbl), "Skills (%lu)", (unsigned long)(skills ? skills->count : 0));
    CapNodeData *dsk = (CapNodeData *)calloc(1, sizeof(CapNodeData));
    if (dsk) dsk->kind = CAP_CAT_SKILLS;
    HTREEITEM hs_root = cap_insert_node(g->h_cap_tree, TVI_ROOT, slbl, IC_SKILLS, 0, 0, 1, dsk);
    if (hs_root && skills) {
        for (size_t i = 0; i < skills->count; ++i) {
            const NtSkill *sk = &skills->items[i];
            int enabled = !nt_config_is_skill_disabled(g->cfg, sk->name);
            char item_lbl[112];
            snprintf(item_lbl, sizeof(item_lbl), "%s [%s]", sk->name, sk->is_workspace ? "ws" : "global");
            CapNodeData *dn = (CapNodeData *)calloc(1, sizeof(CapNodeData));
            if (dn) {
                dn->kind = CAP_SKILL;
                snprintf(dn->name, sizeof(dn->name), "%s", sk->name);
                snprintf(dn->path, sizeof(dn->path), "%s", sk->path);
                dn->is_workspace = sk->is_workspace;
            }
            cap_insert_node(g->h_cap_tree, hs_root, item_lbl, IC_SKILLS, 1, enabled, 0, dn);
        }
        if (exp_skills) SendMessageW(g->h_cap_tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)hs_root);
    }

    SendMessageW(g->h_cap_tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g->h_cap_tree, NULL, TRUE);
}

static void cap_apply_model_for_agent(GuiState *g, const char *provider_name, const char *model_id) {
    if (!g || g->is_busy || !model_id || !model_id[0]) return;
    if (provider_name && provider_name[0]) {
        for (size_t i = 0; i < g->cfg->provider_count; ++i) {
            if (nt_stricmp(g->cfg->providers[i].name, provider_name) == 0) {
                snprintf(g->cfg->base_url, sizeof(g->cfg->base_url), "%s", g->cfg->providers[i].base_url);
                snprintf(g->cfg->api_key, sizeof(g->cfg->api_key), "%s", g->cfg->providers[i].api_key);
                g->cfg->api_key_from_env = 0;
                break;
            }
        }
    }
    snprintf(g->cfg->model, sizeof(g->cfg->model), "%s", model_id);
    if (g->session) nt_session_sync_base_cfg(g->session);
    save_global_config_quiet(g);
    sync_mode_ui(g);
    refresh_capabilities_tree(g);
    char msg[220];
    snprintf(msg, sizeof(msg), "Agent model: %s%s%s",
             (provider_name && provider_name[0]) ? provider_name : "",
             (provider_name && provider_name[0]) ? " / " : "",
             model_id);
    append_transcript_line(g, NT_COL_GREEN, msg);
}

static void cap_handle_check(GuiState *g, HTREEITEM h_item) {
    if (!g || !g->h_cap_tree || !h_item || g->is_busy) return;
    TVITEMW ti;
    memset(&ti, 0, sizeof(ti));
    ti.mask = TVIF_PARAM | TVIF_STATE;
    ti.hItem = h_item;
    if (!SendMessageW(g->h_cap_tree, TVM_GETITEMW, 0, (LPARAM)&ti) || !ti.lParam) return;
    CapNodeData *nd = (CapNodeData *)(intptr_t)ti.lParam;
    int checked = (((ti.state >> 12) & 0xF) == 2);

    if (nd->kind == CAP_TOOL) {
        nt_config_set_tool_disabled(g->cfg, nd->name, !checked);
        save_workspace_config_quiet(g);
        refresh_capabilities_tree(g);
    } else if (nd->kind == CAP_MCP_SERVER) {
        char mname[128];
        snprintf(mname, sizeof(mname), "%s", nd->name);
        nt_config_set_mcp_disabled(g->cfg, mname, !checked);
        save_workspace_config_quiet(g);
        refresh_capabilities_tree(g);
        if (checked && !g->is_busy && g->session) {
            NtMcpRegistry *reg = nt_session_mcp(g->session);
            const NtMcpServerState *st = reg ? nt_mcp_registry_find(reg, mname) : NULL;
            if (!st || st->connected == 0) {
                char scmd[160];
                snprintf(scmd, sizeof(scmd), "/mcp refresh %s", mname);
                start_worker(g, scmd, 1);
            }
        }
    } else if (nd->kind == CAP_SKILL) {
        nt_config_set_skill_disabled(g->cfg, nd->name, !checked);
        save_workspace_config_quiet(g);
        if (g->session) nt_session_refresh_system_prompt(g->session);
        refresh_capabilities_tree(g);
    } else {
        /* Never allow Win2K to re-enable a checkbox on non-toggleable nodes (e.g. via Space). */
        TVITEMW st;
        memset(&st, 0, sizeof(st));
        st.mask = TVIF_STATE;
        st.hItem = h_item;
        st.stateMask = TVIS_STATEIMAGEMASK;
        st.state = INDEXTOSTATEIMAGEMASK(0);
        SendMessageW(g->h_cap_tree, TVM_SETITEMW, 0, (LPARAM)&st);
    }
}

static wchar_t *escape_menu_ampersands_w(const wchar_t *src) {
    if (!src) return NULL;
    size_t len = 0;
    size_t amps = 0;
    for (const wchar_t *p = src; *p; ++p) {
        ++len;
        if (*p == L'&') ++amps;
    }
    wchar_t *out = (wchar_t *)malloc((len + amps + 1) * sizeof(wchar_t));
    if (!out) return NULL;
    wchar_t *w = out;
    for (const wchar_t *p = src; *p; ++p) {
        if (*p == L'&') *w++ = L'&';
        *w++ = *p;
    }
    *w = L'\0';
    return out;
}

static void on_cap_tree_rclick(GuiState *g) {
    if (!g || !g->h_cap_tree || g->is_busy) return;
    DWORD mp = GetMessagePos();
    POINT pt = { (int)(short)LOWORD(mp), (int)(short)HIWORD(mp) };
    POINT cpt = pt;
    ScreenToClient(g->h_cap_tree, &cpt);

    TVHITTESTINFO ht;
    memset(&ht, 0, sizeof(ht));
    ht.pt = cpt;
    HTREEITEM h_hit = (HTREEITEM)SendMessageW(g->h_cap_tree, TVM_HITTEST, 0, (LPARAM)&ht);
    if (!h_hit) return;
    SendMessageW(g->h_cap_tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)h_hit);

    TVITEMW ti;
    memset(&ti, 0, sizeof(ti));
    ti.mask = TVIF_PARAM;
    ti.hItem = h_hit;
    if (!SendMessageW(g->h_cap_tree, TVM_GETITEMW, 0, (LPARAM)&ti) || !ti.lParam) return;
    CapNodeData nd = *(CapNodeData *)(intptr_t)ti.lParam; /* copy safely before menu actions mutate tree */

    HMENU pm = CreatePopupMenu();
    if (!pm) return;
    switch (nd.kind) {
        case CAP_CAT_PROVIDERS:
            AppendMenuW(pm, MF_STRING, 1, L"&Add Provider...");
            break;
        case CAP_PROVIDER:
            AppendMenuW(pm, MF_STRING, 1, L"Add &Model...");
            AppendMenuW(pm, MF_STRING, 2, L"&Edit Provider...");
            AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
            AppendMenuW(pm, MF_STRING, 3, L"&Remove Provider");
            break;
        case CAP_MODEL:
            AppendMenuW(pm, MF_STRING, 1, L"Use for &Agent");
            if (nd.parent[0]) {
                AppendMenuW(pm, MF_STRING, 2, L"Use for &Sub-agent(s)");
                AppendMenuW(pm, MF_STRING, 4, L"Use for Approval &Judge");
                AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
                AppendMenuW(pm, MF_STRING, 3, L"&Remove Model");
            }
            break;
        case CAP_CAT_TOOLS:
            AppendMenuW(pm, MF_STRING, 1, L"&Enable All Tools");
            AppendMenuW(pm, MF_STRING, 2, L"&Save Workspace Overrides");
            break;
        case CAP_CAT_MCP:
            AppendMenuW(pm, MF_STRING, 1, L"&Add MCP Server...");
            AppendMenuW(pm, MF_STRING, 2, L"&Connect / Refresh All");
            break;
        case CAP_MCP_SERVER:
            AppendMenuW(pm, MF_STRING, 1, L"&Connect / Refresh");
            AppendMenuW(pm, MF_STRING, 2, L"&Edit Server...");
            AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
            AppendMenuW(pm, MF_STRING, 3, L"&Remove Server");
            break;
        case CAP_CAT_SKILLS: {
            AppendMenuW(pm, MF_STRING, 1, L"&New Workspace Skill...");
            HMENU pbm = CreatePopupMenu();
            size_t pb_count = 0;
            const NtBuiltinPlaybook *pbs = nt_skills_builtin_playbooks(&pb_count);
            wchar_t w_all_ws[80], w_all_gl[80];
            swprintf(w_all_ws, 80, L"Install &All %u Playbooks (Workspace)", (unsigned)pb_count);
            swprintf(w_all_gl, 80, L"Install All %u Playbooks (&Global)", (unsigned)pb_count);
            AppendMenuW(pbm, MF_STRING, 10, w_all_ws);
            AppendMenuW(pbm, MF_STRING, 11, w_all_gl);
            AppendMenuW(pbm, MF_SEPARATOR, 0, NULL);
            for (size_t i = 0; i < pb_count && i < 16; ++i) {
                wchar_t *wt = nt_utf8_to_utf16(pbs[i].title);
                wchar_t *wesc = wt ? escape_menu_ampersands_w(wt) : NULL;
                AppendMenuW(pbm, MF_STRING, (UINT_PTR)(20 + i),
                            wesc ? wesc : (wt ? wt : L"Playbook"));
                free(wesc);
                free(wt);
            }
            AppendMenuW(pm, MF_POPUP, (UINT_PTR)pbm, L"Install Built-in &Playbooks");
            AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
            AppendMenuW(pm, MF_STRING, 2, L"&Reload Skills");
            break;
        }
        case CAP_SKILL:
            AppendMenuW(pm, MF_STRING, 1, L"&Open in Notepad");
            AppendMenuW(pm, MF_STRING, 2, L"&Reload Skills");
            if (nd.is_workspace) {
                AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
                AppendMenuW(pm, MF_STRING, 3, L"Remo&ve Skill");
            }
            break;
        default:
            DestroyMenu(pm);
            return;
    }

    SetForegroundWindow(g->hwnd);
    UINT cmd = (UINT)TrackPopupMenu(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g->hwnd, NULL);
    PostMessageW(g->hwnd, WM_NULL, 0, 0);
    DestroyMenu(pm);
    if (cmd == 0) return;

    if (nd.kind == CAP_CAT_PROVIDERS && cmd == 1) {
        if (show_provider_dialog(g, NULL)) refresh_capabilities_tree(g);
    } else if (nd.kind == CAP_PROVIDER) {
        if (cmd == 1) {
            char mid[128] = {0};
            if (show_prompt_dialog(g, L"NTcode - Add Model", L"Model ID (e.g. qwen/qwen3-coder):", "", mid, sizeof(mid)) && mid[0]) {
                nt_config_provider_add_model(g->cfg, nd.name, mid);
                save_global_config_quiet(g);
                if (g->session) nt_session_sync_base_cfg(g->session);
                refresh_capabilities_tree(g);
            }
        } else if (cmd == 2) {
            for (size_t i = 0; i < g->cfg->provider_count; ++i) {
                if (nt_stricmp(g->cfg->providers[i].name, nd.name) == 0) {
                    if (show_provider_dialog(g, &g->cfg->providers[i])) refresh_capabilities_tree(g);
                    break;
                }
            }
        } else if (cmd == 3) {
            nt_config_remove_provider(g->cfg, nd.name);
            save_global_config_quiet(g);
            if (g->session) nt_session_sync_base_cfg(g->session);
            refresh_capabilities_tree(g);
        }
    } else if (nd.kind == CAP_MODEL) {
        if (cmd == 1) {
            cap_apply_model_for_agent(g, nd.parent, nd.name);
        } else if (cmd == 2) {
            snprintf(g->cfg->subagent_provider, sizeof(g->cfg->subagent_provider), "%s", nd.parent);
            snprintf(g->cfg->subagent_model, sizeof(g->cfg->subagent_model), "%s", nd.name);
            save_global_config_quiet(g);
            if (g->session) nt_session_sync_base_cfg(g->session);
            refresh_capabilities_tree(g);
            char msg[220];
            snprintf(msg, sizeof(msg), "Sub-agent model: %s / %s", nd.parent, nd.name);
            append_transcript_line(g, NT_COL_GREEN, msg);
        } else if (cmd == 4) {
            snprintf(g->cfg->judge_provider, sizeof(g->cfg->judge_provider), "%s", nd.parent);
            snprintf(g->cfg->judge_model, sizeof(g->cfg->judge_model), "%s", nd.name);
            save_global_config_quiet(g);
            if (g->session) nt_session_sync_base_cfg(g->session);
            refresh_capabilities_tree(g);
            char msg[220];
            snprintf(msg, sizeof(msg), "Approval judge model: %s / %s", nd.parent, nd.name);
            append_transcript_line(g, NT_COL_GREEN, msg);
        } else if (cmd == 3) {
            nt_config_provider_remove_model(g->cfg, nd.parent, nd.name);
            save_global_config_quiet(g);
            if (g->session) nt_session_sync_base_cfg(g->session);
            refresh_capabilities_tree(g);
        }
    } else if (nd.kind == CAP_CAT_TOOLS) {
        if (cmd == 1) {
            nt_config_clear_disabled_tools(g->cfg);
            save_workspace_config_quiet(g);
            refresh_capabilities_tree(g);
        } else if (cmd == 2) {
            save_workspace_config_action(g);
        }
    } else if (nd.kind == CAP_CAT_MCP) {
        if (cmd == 1) {
            char conn_name[64] = {0};
            if (show_mcp_dialog(g, NULL, conn_name, sizeof(conn_name))) {
                refresh_capabilities_tree(g);
                if (conn_name[0]) {
                    char scmd[128];
                    snprintf(scmd, sizeof(scmd), "/mcp refresh %s", conn_name);
                    start_worker(g, scmd, 1);
                }
            }
        } else if (cmd == 2) {
            start_worker(g, "/mcp refresh", 1);
        }
    } else if (nd.kind == CAP_MCP_SERVER) {
        if (cmd == 1) {
            char scmd[160];
            snprintf(scmd, sizeof(scmd), "/mcp refresh %s", nd.name);
            start_worker(g, scmd, 1);
        } else if (cmd == 2) {
            for (size_t i = 0; i < g->cfg->mcp_server_count; ++i) {
                if (nt_stricmp(g->cfg->mcp_servers[i].name, nd.name) == 0) {
                    char conn_name[64] = {0};
                    if (show_mcp_dialog(g, &g->cfg->mcp_servers[i], conn_name, sizeof(conn_name))) {
                        refresh_capabilities_tree(g);
                        if (conn_name[0]) {
                            char scmd[128];
                            snprintf(scmd, sizeof(scmd), "/mcp refresh %s", conn_name);
                            start_worker(g, scmd, 1);
                        }
                    }
                    break;
                }
            }
        } else if (cmd == 3) {
            nt_config_remove_mcp(g->cfg, nd.name);
            save_global_config_quiet(g);
            if (g->session) nt_session_sync_base_cfg(g->session);
            refresh_capabilities_tree(g);
        }
    } else if (nd.kind == CAP_CAT_SKILLS) {
        if (cmd == 1) {
            char sname[64] = {0};
            if (show_prompt_dialog(g, L"NTcode - New Workspace Skill", L"Skill name (e.g. win2k-iis):", "", sname, sizeof(sname)) && sname[0]) {
                char out_path[780] = {0};
                char err[256] = {0};
                if (nt_skills_create_workspace_starter(nt_session_cwd(g->session), sname,
                                                       out_path, sizeof(out_path), err, sizeof(err)) == 0) {
                    nt_session_reload_skills(g->session);
                    refresh_capabilities_tree(g);
                    refresh_workspace_tree(g);
                    launch_notepad_file(g, out_path);
                } else {
                    append_transcript_line(g, NT_COL_RED, err[0] ? err : "[ERROR] failed to create skill");
                }
            }
        } else if (cmd == 2) {
            if (g->session) nt_session_reload_skills(g->session);
            refresh_capabilities_tree(g);
        } else if (cmd == 10 || cmd == 11 || (cmd >= 20 && cmd < 36)) {
            int global_scope = (cmd == 11) ? 1 : 0;
            const char *pb_name = "all";
            if (cmd >= 20) {
                size_t pb_count = 0;
                const NtBuiltinPlaybook *pbs = nt_skills_builtin_playbooks(&pb_count);
                size_t idx = (size_t)(cmd - 20);
                if (idx < pb_count) pb_name = pbs[idx].name;
            }
            int installed = 0;
            char perr[256] = {0};
            if (nt_skills_install_playbook(nt_session_cwd(g->session), pb_name, global_scope,
                                           &installed, perr, sizeof(perr)) == 0) {
                if (g->session) nt_session_reload_skills(g->session);
                refresh_capabilities_tree(g);
                refresh_workspace_tree(g);
                char msg[160];
                snprintf(msg, sizeof(msg), "[skills] Installed %d built-in playbook(s) (%s).",
                         installed, global_scope ? "global" : "workspace");
                append_transcript_line(g, NT_COL_GREEN, msg);
            } else {
                append_transcript_line(g, NT_COL_RED, perr[0] ? perr : "[ERROR] failed to install playbook");
            }
        }
    } else if (nd.kind == CAP_SKILL) {
        if (cmd == 1) {
            launch_notepad_file(g, nd.path);
        } else if (cmd == 2) {
            if (g->session) nt_session_reload_skills(g->session);
            refresh_capabilities_tree(g);
        } else if (cmd == 3 && nd.is_workspace) {
            nt_fs_delete_raw(nd.path);
            if (g->session) nt_session_reload_skills(g->session);
            refresh_capabilities_tree(g);
            refresh_workspace_tree(g);
        }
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
    BOOL wok = TRUE;
    NtStrBuf redacted;
    nt_sb_init(&redacted);
    const char *out_ptr = "";
    DWORD out_len = 0;
    if (g->transcript_log.data && g->transcript_log.len > 0) {
        nt_sec_redact_for_config(g->cfg, g->transcript_log.data, &redacted);
        out_ptr = (redacted.data && redacted.len > 0) ? redacted.data : g->transcript_log.data;
        out_len = (DWORD)((redacted.data && redacted.len > 0) ? redacted.len : g->transcript_log.len);
        wok = WriteFile(h, out_ptr, out_len, &written, NULL);
    }
    nt_sb_free(&redacted);
    CloseHandle(h);
    nt_sec_restrict_file_acl(path);

    if (!wok || written != out_len) {
        append_transcript_line(g, NT_COL_RED, "[ERROR] failed to write full transcript file.");
        return;
    }
    char msg[192];
    snprintf(msg, sizeof(msg), "Saved redacted transcript to %s (%lu bytes)", path, (unsigned long)written);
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
    wchar_t np_exe[MAX_PATH];
    const wchar_t *np = (nt_sec_resolve_system_exe(L"notepad.exe", 0, np_exe, MAX_PATH) == 0)
                            ? np_exe : L"notepad.exe";
    wchar_t cmd[960];
    _snwprintf(cmd, 959, L"\"%s\" \"%s\"", np, wp);
    cmd[959] = L'\0';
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
        clear_pending_wakeups(g);
        clear_transcript_ui(g);
        char msg[MAX_PATH * 3 + 64];
        snprintf(msg, sizeof(msg), "--- Workspace: %s (conversation reset) ---",
                 nt_session_cwd(g->session));
        append_transcript_line(g, NT_COL_CYAN, msg);
        sync_mode_ui(g);
        refresh_workspace_tree(g);
        refresh_capabilities_tree(g);
        update_title(g);
    } else {
        append_transcript_line(g, NT_COL_RED, err[0] ? err : "[ERROR] failed to open workspace folder");
    }
    free(picked_u);
}

static void do_clear_action(GuiState *g) {
    if (!g || g->is_busy || !g->session) return;
    clear_pending_wakeups(g);
    nt_session_clear(g->session);
    clear_transcript_ui(g);
    append_transcript_line(g, NT_COL_GREEN, "Conversation cleared.");
}

/* --- Pending async wakeup queue --- */

typedef struct PendingWakeup {
    int is_subagent;
    int item_id;
    char *prompt;
} PendingWakeup;

static void clear_pending_wakeups(GuiState *g) {
    if (!g) return;
    for (size_t i = 0; i < g->pending_wakeup_count; ++i) {
        free(g->pending_wakeups[i].prompt);
    }
    free(g->pending_wakeups);
    g->pending_wakeups = NULL;
    g->pending_wakeup_count = 0;
}

static void enqueue_wakeup(GuiState *g, int is_subagent, int item_id, const char *prompt) {
    if (!g || !prompt || !prompt[0]) return;
    if (g->pending_wakeup_count >= 16) return;
    char *dup = nt_strdup(prompt);
    if (!dup) return;
    PendingWakeup *na = (PendingWakeup *)realloc(
        g->pending_wakeups, (g->pending_wakeup_count + 1) * sizeof(PendingWakeup));
    if (!na) { free(dup); return; }
    g->pending_wakeups = na;
    g->pending_wakeups[g->pending_wakeup_count].is_subagent = is_subagent;
    g->pending_wakeups[g->pending_wakeup_count].item_id = item_id;
    g->pending_wakeups[g->pending_wakeup_count].prompt = dup;
    g->pending_wakeup_count++;
}

static int pop_wakeup(GuiState *g, PendingWakeup *out) {
    if (!g || !out || g->pending_wakeup_count == 0) return 0;
    *out = g->pending_wakeups[0];
    for (size_t i = 1; i < g->pending_wakeup_count; ++i) {
        g->pending_wakeups[i - 1] = g->pending_wakeups[i];
    }
    g->pending_wakeup_count--;
    if (g->pending_wakeup_count == 0) {
        free(g->pending_wakeups);
        g->pending_wakeups = NULL;
    }
    return 1;
}

/* --- Modeless Live Log / Subagent Transcript Viewer --- */

typedef struct LogViewState {
    GuiState *g;
    int is_subagent;
    int item_id;
    char label[96];
    char log_path[580];
    uint64_t last_bytes;
    int last_state;
    HWND hwnd;
    HWND h_meta;
    HWND h_edit;
    HWND h_btn_stop;
    HWND h_btn_notepad;
    HWND h_btn_refresh;
    HWND h_btn_close;
} LogViewState;

static void logview_layout(LogViewState *lv, int cw, int ch) {
    if (!lv) return;
    int pad = 8;
    int btn_h = 24;
    int btn_y = ch - pad - btn_h;
    int edit_y = pad + 22;
    int edit_h = btn_y - pad - edit_y;
    if (edit_h < 60) edit_h = 60;
    if (lv->h_meta) MoveWindow(lv->h_meta, pad, pad, cw - pad * 2, 18, TRUE);
    if (lv->h_edit) MoveWindow(lv->h_edit, pad, edit_y, cw - pad * 2, edit_h, TRUE);
    if (lv->h_btn_stop) MoveWindow(lv->h_btn_stop, pad, btn_y, 74, btn_h, TRUE);
    if (lv->h_btn_notepad) MoveWindow(lv->h_btn_notepad, pad + 80, btn_y, 118, btn_h, TRUE);
    if (lv->h_btn_refresh) MoveWindow(lv->h_btn_refresh, cw - pad - 156, btn_y, 74, btn_h, TRUE);
    if (lv->h_btn_close) MoveWindow(lv->h_btn_close, cw - pad - 76, btn_y, 76, btn_h, TRUE);
}

static void logview_refresh(LogViewState *lv, int force) {
    if (!lv || !lv->g || !lv->g->session || !lv->h_edit) return;
    char meta[320] = {0};
    int is_running = 0;
    uint64_t cur_bytes = 0;
    int cur_state = -1;

    NtStrBuf body;
    nt_sb_init(&body);

    if (lv->is_subagent) {
        NtSubagentMgr *sm = nt_session_sub_mgr(lv->g->session);
        NtSubagentInfo info;
        if (!sm || nt_sub_get_info(sm, lv->item_id, &info) != 0) {
            set_window_utf8(lv->h_meta, "Subagent no longer available.");
            if (lv->h_btn_stop) EnableWindow(lv->h_btn_stop, FALSE);
            nt_sb_free(&body);
            return;
        }
        is_running = (info.state == NT_SUB_RUNNING);
        cur_bytes = info.output_bytes;
        cur_state = (int)info.state;
        snprintf(meta, sizeof(meta),
                 "#%d [%s] role=%s | model=%s | %lus | %u tok",
                 info.id, nt_sub_state_name(info.state), info.role,
                 info.model, info.elapsed_sec, info.total_tokens);
        set_window_utf8(lv->h_meta, meta);
        if (lv->h_btn_stop) EnableWindow(lv->h_btn_stop, is_running ? TRUE : FALSE);
        if (!force && cur_bytes == lv->last_bytes && cur_state == lv->last_state) {
            nt_sb_free(&body);
            return;
        }
        NtSubagentState st_dummy;
        nt_sub_get_output(sm, lv->item_id, 1, &body, &st_dummy, NULL, 0);
    } else {
        NtBgTaskMgr *bm = nt_session_bg_mgr(lv->g->session);
        NtBgTaskInfo info;
        if (!bm || nt_bg_task_get_info(bm, lv->item_id, &info) != 0) {
            set_window_utf8(lv->h_meta, "Background task no longer available.");
            if (lv->h_btn_stop) EnableWindow(lv->h_btn_stop, FALSE);
            nt_sb_free(&body);
            return;
        }
        is_running = (info.state == NT_BG_RUNNING);
        cur_bytes = info.total_bytes;
        cur_state = (int)info.state;
        snprintf(lv->log_path, sizeof(lv->log_path), "%s", info.log_path);
        snprintf(meta, sizeof(meta),
                 "#%d [%s%s] PID %lu | exit=%lu | %lus | %llu B",
                 info.id, nt_bg_state_name(info.state),
                 info.is_daemon ? ",daemon" : "",
                 info.pid, info.exit_code, info.elapsed_sec,
                 (unsigned long long)info.total_bytes);
        set_window_utf8(lv->h_meta, meta);
        if (lv->h_btn_stop) EnableWindow(lv->h_btn_stop, is_running ? TRUE : FALSE);
        if (lv->h_btn_notepad) EnableWindow(lv->h_btn_notepad, lv->log_path[0] ? TRUE : FALSE);
        if (!force && cur_bytes == lv->last_bytes && cur_state == lv->last_state) {
            nt_sb_free(&body);
            return;
        }
        nt_bg_task_read_output(bm, lv->item_id, 65536u, &body, NULL, NULL, NULL, NULL);
    }

    lv->last_bytes = cur_bytes;
    lv->last_state = cur_state;

    NtStrBuf crlf;
    nt_sb_init(&crlf);
    nt_normalize_line_endings(body.data ? body.data : "", body.len, 1, &crlf);
    nt_sb_free(&body);

    set_window_utf8(lv->h_edit, crlf.data ? crlf.data : "");
    nt_sb_free(&crlf);

    int tlen = GetWindowTextLengthW(lv->h_edit);
    SendMessageW(lv->h_edit, EM_SETSEL, (WPARAM)tlen, (LPARAM)tlen);
    SendMessageW(lv->h_edit, EM_SCROLLCARET, 0, 0);
}

static LRESULT CALLBACK logview_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LogViewState *lv = (LogViewState *)(intptr_t)GetWindowLongW(hwnd, GWL_USERDATA);
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongW(hwnd, GWL_USERDATA, (LONG)(intptr_t)cs->lpCreateParams);
            return 0;
        }
        case WM_SIZE:
            if (lv && wp != SIZE_MINIMIZED) {
                logview_layout(lv, LOWORD(lp), HIWORD(lp));
            }
            return 0;
        case WM_TIMER:
            if (lv && wp == IDT_LOGVIEW_TIMER) {
                logview_refresh(lv, 0);
            }
            return 0;
        case WM_COMMAND:
            if (!lv) break;
            switch (LOWORD(wp)) {
                case ID_LOGV_STOP:
                    if (lv->g && lv->g->session) {
                        if (lv->is_subagent) nt_sub_stop(nt_session_sub_mgr(lv->g->session), lv->item_id);
                        else nt_bg_task_stop(nt_session_bg_mgr(lv->g->session), lv->item_id);
                        logview_refresh(lv, 1);
                        refresh_activity_lists(lv->g);
                    }
                    return 0;
                case ID_LOGV_NOTEPAD:
                    if (!lv->is_subagent && lv->log_path[0]) {
                        wchar_t *wp_path = nt_utf8_to_utf16(lv->log_path);
                        if (wp_path) {
                            wchar_t np_exe[MAX_PATH];
                            const wchar_t *np = (nt_sec_resolve_system_exe(L"notepad.exe", 0, np_exe, MAX_PATH) == 0)
                                                    ? np_exe : L"notepad.exe";
                            size_t qlen = wcslen(wp_path) + 4;
                            wchar_t *wq = (wchar_t *)malloc(qlen * sizeof(wchar_t));
                            if (wq) {
                                _snwprintf(wq, qlen - 1, L"\"%s\"", wp_path);
                                wq[qlen - 1] = L'\0';
                                ShellExecuteW(hwnd, L"open", np, wq, NULL, SW_SHOWNORMAL);
                                free(wq);
                            }
                            free(wp_path);
                        }
                    }
                    return 0;
                case ID_LOGV_REFRESH:
                    logview_refresh(lv, 1);
                    return 0;
                case ID_LOGV_CLOSE:
                case IDCANCEL:
                    DestroyWindow(hwnd);
                    return 0;
            }
            break;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, IDT_LOGVIEW_TIMER);
            if (lv) {
                SetWindowLongW(hwnd, GWL_USERDATA, 0);
                free(lv);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void open_log_viewer(GuiState *g, int is_subagent, int item_id) {
    if (!g || !g->session || item_id <= 0) return;
    LogViewState *lv = (LogViewState *)calloc(1, sizeof(LogViewState));
    if (!lv) return;
    lv->g = g;
    lv->is_subagent = is_subagent;
    lv->item_id = item_id;
    lv->last_state = -1;

    char title[160];
    if (is_subagent) {
        NtSubagentInfo info;
        if (nt_sub_get_info(nt_session_sub_mgr(g->session), item_id, &info) == 0) {
            snprintf(lv->label, sizeof(lv->label), "%s", info.label);
        }
        snprintf(title, sizeof(title), "Subagent #%d - %s", item_id, lv->label[0] ? lv->label : "Transcript");
    } else {
        NtBgTaskInfo info;
        if (nt_bg_task_get_info(nt_session_bg_mgr(g->session), item_id, &info) == 0) {
            snprintf(lv->label, sizeof(lv->label), "%s", info.label);
            snprintf(lv->log_path, sizeof(lv->log_path), "%s", info.log_path);
        }
        snprintf(title, sizeof(title), "Background Task #%d - %s", item_id, lv->label[0] ? lv->label : "Log");
    }

    wchar_t *wtitle = nt_utf8_to_utf16(title);
    int win_w = 640, win_h = 420;
    HWND dlg = CreateWindowExW(
        0, NTCODE_LOGVIEW_CLASS, wtitle ? wtitle : L"Live Log",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, win_w, win_h,
        g->hwnd, NULL, g->hinst, lv);
    free(wtitle);
    if (!dlg) { free(lv); return; }
    lv->hwnd = dlg;

    lv->h_meta = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP,
                                 0, 0, 100, 18, dlg, (HMENU)(intptr_t)ID_LOGV_META, g->hinst, NULL);
    SendMessageW(lv->h_meta, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    DWORD edit_style = WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL;
    if (!is_subagent) edit_style |= WS_HSCROLL | ES_AUTOHSCROLL;
    lv->h_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 edit_style,
                                 0, 0, 100, 100, dlg, (HMENU)(intptr_t)ID_LOGV_EDIT, g->hinst, NULL);
    SendMessageW(lv->h_edit, WM_SETFONT, (WPARAM)g->font_mono, TRUE);
    SendMessageW(lv->h_edit, EM_LIMITTEXT, (WPARAM)(256 * 1024), 0);

    lv->h_btn_stop = CreateWindowExW(0, L"BUTTON", L"&Stop",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     0, 0, 74, 24, dlg, (HMENU)(intptr_t)ID_LOGV_STOP, g->hinst, NULL);
    SendMessageW(lv->h_btn_stop, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    lv->h_btn_notepad = CreateWindowExW(0, L"BUTTON", L"Open in &Notepad",
                                        WS_CHILD | (is_subagent ? 0 : WS_VISIBLE) | WS_TABSTOP | BS_PUSHBUTTON,
                                        0, 0, 118, 24, dlg, (HMENU)(intptr_t)ID_LOGV_NOTEPAD, g->hinst, NULL);
    SendMessageW(lv->h_btn_notepad, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    lv->h_btn_refresh = CreateWindowExW(0, L"BUTTON", L"&Refresh",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                        0, 0, 74, 24, dlg, (HMENU)(intptr_t)ID_LOGV_REFRESH, g->hinst, NULL);
    SendMessageW(lv->h_btn_refresh, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    lv->h_btn_close = CreateWindowExW(0, L"BUTTON", L"&Close",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                      0, 0, 76, 24, dlg, (HMENU)(intptr_t)ID_LOGV_CLOSE, g->hinst, NULL);
    SendMessageW(lv->h_btn_close, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    RECT cr;
    GetClientRect(dlg, &cr);
    logview_layout(lv, cr.right, cr.bottom);
    logview_refresh(lv, 1);
    center_on_owner(dlg, g->hwnd, win_w, win_h);
    SetTimer(dlg, IDT_LOGVIEW_TIMER, 500, NULL);
    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
}

/* --- Right-side Activity Panel (Subagents + Background Tasks) --- */

static int lv_get_selected_lparam(HWND h_lv) {
    if (!h_lv) return 0;
    int sel = (int)SendMessageW(h_lv, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
    if (sel < 0) return 0;
    LVITEMW li;
    memset(&li, 0, sizeof(li));
    li.mask = LVIF_PARAM;
    li.iItem = sel;
    if (!SendMessageW(h_lv, LVM_GETITEMW, 0, (LPARAM)&li)) return 0;
    return (int)li.lParam;
}

static void refresh_activity_lists(GuiState *g) {
    if (!g || !g->session) return;

    /* Refresh Subagents list */
    if (g->h_lv_subs && g->show_activity) {
        int prev_id = lv_get_selected_lparam(g->h_lv_subs);
        NtSubagentInfo *subs = NULL;
        size_t scount = 0;
        nt_sub_list(nt_session_sub_mgr(g->session), &subs, &scount);

        SendMessageW(g->h_lv_subs, WM_SETREDRAW, FALSE, 0);
        SendMessageW(g->h_lv_subs, LVM_DELETEALLITEMS, 0, 0);
        for (size_t i = 0; i < scount; ++i) {
            char idbuf[16], tm[32], stbuf[32];
            snprintf(idbuf, sizeof(idbuf), "#%d", subs[i].id);
            snprintf(stbuf, sizeof(stbuf), "%s", nt_sub_state_name(subs[i].state));
            snprintf(tm, sizeof(tm), "%lus", subs[i].elapsed_sec);
            wchar_t *wid = nt_utf8_to_utf16(idbuf);
            LVITEMW li;
            memset(&li, 0, sizeof(li));
            li.mask = LVIF_TEXT | LVIF_PARAM | LVIF_STATE;
            li.iItem = (int)i;
            li.pszText = wid ? wid : L"";
            li.lParam = (LPARAM)subs[i].id;
            if (subs[i].id == prev_id) {
                li.state = LVIS_SELECTED | LVIS_FOCUSED;
                li.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
            }
            int row = (int)SendMessageW(g->h_lv_subs, LVM_INSERTITEMW, 0, (LPARAM)&li);
            free(wid);
            if (row >= 0) {
                lv_set_subitem_utf8(g->h_lv_subs, row, 1, subs[i].role);
                lv_set_subitem_utf8(g->h_lv_subs, row, 2, stbuf);
                lv_set_subitem_utf8(g->h_lv_subs, row, 3, subs[i].label);
                lv_set_subitem_utf8(g->h_lv_subs, row, 4, tm);
            }
        }
        SendMessageW(g->h_lv_subs, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(g->h_lv_subs, NULL, FALSE);
        free(subs);
    }

    /* Refresh Background Tasks list */
    if (g->h_lv_tasks && g->show_activity) {
        int prev_id = lv_get_selected_lparam(g->h_lv_tasks);
        NtBgTaskInfo *tasks = NULL;
        size_t tcount = 0;
        nt_bg_task_list(nt_session_bg_mgr(g->session), &tasks, &tcount);

        SendMessageW(g->h_lv_tasks, WM_SETREDRAW, FALSE, 0);
        SendMessageW(g->h_lv_tasks, LVM_DELETEALLITEMS, 0, 0);
        for (size_t i = 0; i < tcount; ++i) {
            char idbuf[16], tm[32], stbuf[32];
            snprintf(idbuf, sizeof(idbuf), "#%d", tasks[i].id);
            snprintf(stbuf, sizeof(stbuf), "%s%s",
                     nt_bg_state_name(tasks[i].state),
                     tasks[i].is_daemon ? "*" : "");
            snprintf(tm, sizeof(tm), "%lus", tasks[i].elapsed_sec);
            wchar_t *wid = nt_utf8_to_utf16(idbuf);
            LVITEMW li;
            memset(&li, 0, sizeof(li));
            li.mask = LVIF_TEXT | LVIF_PARAM | LVIF_STATE;
            li.iItem = (int)i;
            li.pszText = wid ? wid : L"";
            li.lParam = (LPARAM)tasks[i].id;
            if (tasks[i].id == prev_id) {
                li.state = LVIS_SELECTED | LVIS_FOCUSED;
                li.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
            }
            int row = (int)SendMessageW(g->h_lv_tasks, LVM_INSERTITEMW, 0, (LPARAM)&li);
            free(wid);
            if (row >= 0) {
                lv_set_subitem_utf8(g->h_lv_tasks, row, 1, stbuf);
                lv_set_subitem_utf8(g->h_lv_tasks, row, 2, tasks[i].label);
                lv_set_subitem_utf8(g->h_lv_tasks, row, 3, tm);
            }
        }
        SendMessageW(g->h_lv_tasks, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(g->h_lv_tasks, NULL, FALSE);
        free(tasks);
    }
}

static void toggle_activity_panel(GuiState *g) {
    if (!g || !g->hwnd) return;
    g->show_activity = !g->show_activity;
    int sw = g->show_activity ? SW_SHOW : SW_HIDE;
    HWND ctrls[8] = {
        g->h_rsplit, g->h_lbl_subs, g->h_btn_clear_subs, g->h_lv_subs,
        g->h_rhsplit, g->h_lbl_tasks, g->h_btn_clear_tasks, g->h_lv_tasks
    };
    for (int i = 0; i < 8; ++i) {
        if (ctrls[i]) ShowWindow(ctrls[i], sw);
    }
    RECT cr;
    GetClientRect(g->hwnd, &cr);
    g->last_cw = 0; /* force full relayout */
    layout_controls(g, cr.right, cr.bottom);
    if (g->show_activity) refresh_activity_lists(g);
    sync_mode_ui(g);
    InvalidateRect(g->hwnd, NULL, TRUE);
    UpdateWindow(g->hwnd);
}

static void on_activity_rclick(GuiState *g, int is_subagent) {
    if (!g || !g->session) return;
    HWND h_lv = is_subagent ? g->h_lv_subs : g->h_lv_tasks;
    int item_id = lv_get_selected_lparam(h_lv);
    int is_running = 0;
    char log_path[580] = {0};

    if (item_id > 0) {
        if (is_subagent) {
            NtSubagentInfo info;
            if (nt_sub_get_info(nt_session_sub_mgr(g->session), item_id, &info) == 0) {
                is_running = (info.state == NT_SUB_RUNNING);
            }
        } else {
            NtBgTaskInfo info;
            if (nt_bg_task_get_info(nt_session_bg_mgr(g->session), item_id, &info) == 0) {
                is_running = (info.state == NT_BG_RUNNING);
                snprintf(log_path, sizeof(log_path), "%s", info.log_path);
            }
        }
    }

    HMENU pm = CreatePopupMenu();
    if (item_id > 0) {
        AppendMenuW(pm, MF_STRING, IDM_ACT_VIEW,
                    is_subagent ? L"&View Live Transcript..." : L"&View Live Log...");
        AppendMenuW(pm, MF_STRING | (is_running ? MF_ENABLED : MF_GRAYED), IDM_ACT_STOP, L"&Stop");
        if (!is_subagent && log_path[0]) {
            AppendMenuW(pm, MF_STRING, IDM_ACT_NOTEPAD, L"Open Log in &Notepad");
        }
        AppendMenuW(pm, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(pm, MF_STRING, IDM_ACT_CLEAR_DONE, L"&Clear Finished");

    POINT pt;
    GetCursorPos(&pt);
    UINT cmd = TrackPopupMenu(pm, TPM_RIGHTBUTTON | TPM_RETURNCMD, pt.x, pt.y, 0, g->hwnd, NULL);
    DestroyMenu(pm);

    if (cmd == IDM_ACT_VIEW && item_id > 0) {
        open_log_viewer(g, is_subagent, item_id);
    } else if (cmd == IDM_ACT_STOP && item_id > 0) {
        if (is_subagent) nt_sub_stop(nt_session_sub_mgr(g->session), item_id);
        else nt_bg_task_stop(nt_session_bg_mgr(g->session), item_id);
        refresh_activity_lists(g);
        update_status_bar(g);
    } else if (cmd == IDM_ACT_NOTEPAD && !is_subagent && log_path[0]) {
        wchar_t *wp = nt_utf8_to_utf16(log_path);
        if (wp) {
            wchar_t np_exe[MAX_PATH];
            const wchar_t *np = (nt_sec_resolve_system_exe(L"notepad.exe", 0, np_exe, MAX_PATH) == 0)
                                    ? np_exe : L"notepad.exe";
            size_t qlen = wcslen(wp) + 4;
            wchar_t *wq = (wchar_t *)malloc(qlen * sizeof(wchar_t));
            if (wq) {
                _snwprintf(wq, qlen - 1, L"\"%s\"", wp);
                wq[qlen - 1] = L'\0';
                ShellExecuteW(g->hwnd, L"open", np, wq, NULL, SW_SHOWNORMAL);
                free(wq);
            }
            free(wp);
        }
    } else if (cmd == IDM_ACT_CLEAR_DONE) {
        if (is_subagent) nt_sub_clear_finished(nt_session_sub_mgr(g->session));
        else nt_bg_task_clear_finished(nt_session_bg_mgr(g->session));
        refresh_activity_lists(g);
    }
}

/* --- Subclassed input box (Ctrl+Enter sends, drag-and-drop forwards to main window) --- */

static LRESULT CALLBACK input_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    GuiState *g = g_state;
    if (!g) return DefWindowProcW(hwnd, msg, wp, lp);

    if (msg == WM_DROPFILES) {
        handle_drop_files(g, (HDROP)wp);
        return 0;
    }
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
    AppendMenuW(m_mode, MF_STRING, IDM_MODE_TRUST_CWD, L"Always &Trust Workspace");
    AppendMenuW(m_mode, MF_STRING, IDM_MODE_JUDGE, L"Stage-2 LLM Approval &Judge (Confirm)");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_mode, L"&Mode");

    HMENU m_view = CreatePopupMenu();
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_FIND, L"&Find in Transcript...\tCtrl+F");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_FIND_NEXT, L"Find &Next\tF3");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_RESET_ZOOM, L"&Reset Transcript Zoom\tCtrl+0");
    AppendMenuW(m_view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_THEME_PAPER, L"Theme: Classic &Paper");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_THEME_GREEN, L"Theme: CRT &Green");
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_THEME_AMBER, L"Theme: CRT &Amber");
    AppendMenuW(m_view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_INLINE_IMG, L"Show &Inline Image Thumbnails");
    AppendMenuW(m_view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_view, MF_STRING, IDM_VIEW_ACTIVITY, L"&Activity Panel (Tasks && Subagents)\tCtrl+Shift+T");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_view, L"&View");

    HMENU m_tools = CreatePopupMenu();
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_UNDO, L"&Undo Last Turn");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_INSPECTOR, L"Undo / &Mutations Inspector...");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_ACTIVITY, L"Tasks && Su&bagents Panel");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_TLS_PROXY, L"TLS 1.3 &Proxy Bridge (127.0.0.1)");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_MEM_REINDEX, L"Reindex Workspace &Memory (/memory reindex)");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_COMPACT, L"C&ompact Conversation (/compact)");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_CLEAR, L"&Clear Conversation");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_THINKING, L"Show &Thinking Tokens");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_TOKENS, L"Show Token &Lines");
    AppendMenuW(m_tools, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_CAPS, L"&System Capabilities (/caps)");
    AppendMenuW(m_tools, MF_STRING, IDM_TOOLS_REFRESH, L"&Refresh Workspace Tree");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_tools, L"&Tools");

    HMENU m_help = CreatePopupMenu();
    AppendMenuW(m_help, MF_STRING, IDM_HELP_TOPICS, L"&Help Topics...\tF1");
    AppendMenuW(m_help, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m_help, MF_STRING, IDM_HELP_COMMANDS, L"&Slash Commands (/help)");
    AppendMenuW(m_help, MF_STRING, IDM_HELP_ABOUT, L"&About NTcode...");
    AppendMenuW(mbar, MF_POPUP, (UINT_PTR)m_help, L"&Help");

    return mbar;
}

/* --- Layout --- */

static void defer_move(HDWP *hdwp, HWND h, int x, int y, int w, int ht) {
    if (!h) return;
    if (*hdwp) {
        *hdwp = DeferWindowPos(*hdwp, h, NULL, x, y, w, ht, SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        MoveWindow(h, x, y, w, ht, TRUE);
    }
}

static void layout_controls(GuiState *g, int cw, int ch) {
    if (!g || !g->h_status) return;
    int size_changed = (cw != g->last_cw || ch != g->last_ch);
    if (size_changed) {
        SendMessageW(g->h_status, WM_SIZE, 0, 0);
    }

    RECT sr;
    GetWindowRect(g->h_status, &sr);
    int sh = sr.bottom - sr.top;

    if (size_changed) {
        /* Status bar 4 parts */
        int w0 = (cw * 24) / 100; if (w0 < 140) w0 = 140;
        int w1 = (cw * 28) / 100; if (w1 < 140) w1 = 140;
        int w2 = 104;
        int parts[4] = { w0, w0 + w1, w0 + w1 + w2, -1 };
        SendMessageW(g->h_status, SB_SETPARTS, 4, (LPARAM)parts);
    }
    g->last_cw = cw;
    g->last_ch = ch;

    int pad = 8;
    int split_gap = 10;
    int side_w = g->side_w;
    if (side_w < 140) side_w = 140;
    if (cw > 420 && side_w > cw - 260) side_w = cw - 260;
    int usable_h = ch - sh;
    if (usable_h < 200) usable_h = 200;

    /* Move all child controls above h_status atomically to avoid Win2K GDI overlap artifacts. */
    HDWP hdwp = BeginDeferWindowPos(30);

    /* Left sidebar */
    defer_move(&hdwp, g->h_lbl_ws, pad, pad + 1, (side_w > 60) ? (side_w - 58) : side_w, 16);
    defer_move(&hdwp, g->h_btn_open_ws, pad + side_w - 54, pad - 2, 54, 20);

    int btn_h = 24;
    int btn_w = (side_w - 6) / 2;
    int bottom_row2_y = usable_h - pad - btn_h;
    int bottom_row1_y = bottom_row2_y - 6 - btn_h;
    int mode_y = bottom_row1_y - 8 - 22;
    int tree_y = pad + 21;
    int avail_side_h = mode_y - 8 - tree_y;
    if (avail_side_h < 140) avail_side_h = 140;

    /* Split left sidebar: Workspace tree (top) + draggable horizontal splitter + Capabilities tree (bottom) */
    int hsplit_gap = 6;
    int cap_hdr_h = 18;
    int ws_h = g->ws_pane_h;
    if (ws_h <= 0) ws_h = (avail_side_h * 45) / 100;
    int max_ws_h = avail_side_h - hsplit_gap - cap_hdr_h - 68;
    if (max_ws_h < 64) max_ws_h = 64;
    if (ws_h < 64) ws_h = 64;
    if (ws_h > max_ws_h) ws_h = max_ws_h;

    int hsplit_y = tree_y + ws_h + 2;
    int cap_lbl_y = tree_y + ws_h + hsplit_gap;
    int cap_tree_y = cap_lbl_y + cap_hdr_h;
    int cap_tree_h = (tree_y + avail_side_h) - cap_tree_y;
    if (cap_tree_h < 56) cap_tree_h = 56;

    defer_move(&hdwp, g->h_tree, pad, tree_y, side_w, ws_h);
    defer_move(&hdwp, g->h_hsplit, pad, hsplit_y, side_w, 2);
    defer_move(&hdwp, g->h_lbl_caps, pad, cap_lbl_y + 1, side_w, 16);
    defer_move(&hdwp, g->h_cap_tree, pad, cap_tree_y, side_w, cap_tree_h);

    defer_move(&hdwp, g->h_lbl_mode, pad, mode_y + 4, 40, 16);
    /* Drop height 80 fits audit/confirm/yolo while staying strictly above h_status (zero overlap/flicker). */
    defer_move(&hdwp, g->h_mode_combo, pad + 42, mode_y, side_w - 42, 80);

    defer_move(&hdwp, g->h_btn_undo, pad, bottom_row1_y, btn_w, btn_h);
    defer_move(&hdwp, g->h_btn_clear, pad + btn_w + 6, bottom_row1_y, btn_w, btn_h);
    defer_move(&hdwp, g->h_btn_refresh, pad, bottom_row2_y, btn_w, btn_h);
    defer_move(&hdwp, g->h_btn_caps, pad + btn_w + 6, bottom_row2_y, btn_w, btn_h);

    /* Vertical etched splitter grip */
    int split_x = pad + side_w + (split_gap / 2) - 1;
    defer_move(&hdwp, g->h_splitter, split_x, pad, 2, usable_h - (pad * 2));

    /* Center transcript + prompt pane (shrinks when right Activity Panel is visible) */
    int rx = pad + side_w + split_gap;
    int act_w = 0;
    if (g->show_activity) {
        act_w = g->right_w > 0 ? g->right_w : 220;
        if (act_w < 160) act_w = 160;
        int max_act = cw - rx - pad - split_gap - 220;
        if (max_act < 160) max_act = 160;
        if (act_w > max_act) act_w = max_act;
    }
    int rw = cw - rx - pad - (g->show_activity ? (act_w + split_gap) : 0);
    if (rw < 180) rw = 180;

    int input_h = 74;
    int send_w = 78;
    int input_y = usable_h - pad - input_h;
    int prompt_lbl_y = input_y - 18;
    int trans_y = pad + 18;
    int trans_h = prompt_lbl_y - 6 - trans_y;
    if (trans_h < 80) trans_h = 80;

    defer_move(&hdwp, g->h_lbl_transcript, rx, pad, rw, 16);
    defer_move(&hdwp, g->h_transcript, rx, trans_y, rw, trans_h);
    defer_move(&hdwp, g->h_lbl_prompt, rx, prompt_lbl_y, rw - send_w - 6, 16);
    defer_move(&hdwp, g->h_input, rx, input_y, rw - send_w - 6, input_h);

    int bx = rx + rw - send_w;
    defer_move(&hdwp, g->h_btn_send, bx, input_y, send_w, 34);
    defer_move(&hdwp, g->h_btn_stop, bx, input_y + 40, send_w, 34);

    if (g->show_activity) {
        int rsplit_x = rx + rw + (split_gap / 2) - 1;
        int ax = rx + rw + split_gap;
        int avail_act_h = usable_h - (pad * 2);
        if (avail_act_h < 160) avail_act_h = 160;

        int rh_gap = 6;
        int hdr_h = 20;
        int sub_lv_y = pad + hdr_h + 1;
        int sub_h = g->right_sub_h;
        if (sub_h <= 0) sub_h = ((avail_act_h - hdr_h * 2 - rh_gap) * 45) / 100;
        int max_sub_h = avail_act_h - hdr_h * 2 - rh_gap - 64;
        if (max_sub_h < 60) max_sub_h = 60;
        if (sub_h < 60) sub_h = 60;
        if (sub_h > max_sub_h) sub_h = max_sub_h;

        int rhsplit_y = sub_lv_y + sub_h + 2;
        int task_hdr_y = sub_lv_y + sub_h + rh_gap;
        int task_lv_y = task_hdr_y + hdr_h + 1;
        int task_lv_h = (usable_h - pad) - task_lv_y;
        if (task_lv_h < 60) task_lv_h = 60;

        defer_move(&hdwp, g->h_rsplit, rsplit_x, pad, 2, usable_h - (pad * 2));
        defer_move(&hdwp, g->h_lbl_subs, ax, pad + 2, (act_w > 54) ? (act_w - 50) : act_w, 16);
        defer_move(&hdwp, g->h_btn_clear_subs, ax + act_w - 46, pad - 1, 46, 20);
        defer_move(&hdwp, g->h_lv_subs, ax, sub_lv_y, act_w, sub_h);

        defer_move(&hdwp, g->h_rhsplit, ax, rhsplit_y, act_w, 2);
        defer_move(&hdwp, g->h_lbl_tasks, ax, task_hdr_y + 2, (act_w > 54) ? (act_w - 50) : act_w, 16);
        defer_move(&hdwp, g->h_btn_clear_tasks, ax + act_w - 46, task_hdr_y - 1, 46, 20);
        defer_move(&hdwp, g->h_lv_tasks, ax, task_lv_y, act_w, task_lv_h);
    }

    if (hdwp) {
        EndDeferWindowPos(hdwp);
    }

    if (g->h_splitter) InvalidateRect(g->h_splitter, NULL, TRUE);
    if (g->h_hsplit) InvalidateRect(g->h_hsplit, NULL, TRUE);
    if (g->h_lbl_ws) InvalidateRect(g->h_lbl_ws, NULL, TRUE);
    if (g->h_lbl_caps) InvalidateRect(g->h_lbl_caps, NULL, TRUE);
    if (g->h_lbl_mode) InvalidateRect(g->h_lbl_mode, NULL, TRUE);
    if (g->h_lbl_transcript) InvalidateRect(g->h_lbl_transcript, NULL, TRUE);
    if (g->h_lbl_prompt) InvalidateRect(g->h_lbl_prompt, NULL, TRUE);
    if (g->show_activity) {
        if (g->h_rsplit) InvalidateRect(g->h_rsplit, NULL, TRUE);
        if (g->h_rhsplit) InvalidateRect(g->h_rhsplit, NULL, TRUE);
        if (g->h_lbl_subs) InvalidateRect(g->h_lbl_subs, NULL, TRUE);
        if (g->h_lbl_tasks) InvalidateRect(g->h_lbl_tasks, NULL, TRUE);
    }
    if (size_changed) {
        if (g->h_mode_combo) InvalidateRect(g->h_mode_combo, NULL, TRUE);
        update_status_bar(g);
    }
}

static int point_in_rsplitter(GuiState *g, int x, int y) {
    if (!g || !g->show_activity || !g->h_rsplit) return 0;
    RECT rr;
    GetWindowRect(g->h_rsplit, &rr);
    POINT p1 = { rr.left, rr.top }, p2 = { rr.right, rr.bottom };
    ScreenToClient(g->hwnd, &p1);
    ScreenToClient(g->hwnd, &p2);
    return (x >= p1.x - 4 && x <= p2.x + 4 && y >= p1.y && y <= p2.y);
}

static int point_in_rhsplitter(GuiState *g, int x, int y) {
    if (!g || !g->show_activity || !g->h_rhsplit) return 0;
    RECT rr;
    GetWindowRect(g->h_rhsplit, &rr);
    POINT p1 = { rr.left, rr.top }, p2 = { rr.right, rr.bottom };
    ScreenToClient(g->hwnd, &p1);
    ScreenToClient(g->hwnd, &p2);
    return (x >= p1.x && x <= p2.x && y >= p1.y - 4 && y <= p2.y + 4);
}

static int point_in_hsplitter(GuiState *g, int x, int y) {
    if (!g || !g->h_hsplit) return 0;
    RECT hr;
    GetWindowRect(g->h_hsplit, &hr);
    POINT p1 = { hr.left, hr.top };
    POINT p2 = { hr.right, hr.bottom };
    ScreenToClient(g->hwnd, &p1);
    ScreenToClient(g->hwnd, &p2);
    return (x >= p1.x && x <= p2.x && y >= p1.y - 4 && y <= p2.y + 4);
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
                                  WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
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

    g->h_hsplit = CreateWindowExW(0, L"STATIC", L"",
                                  WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ,
                                  0, 0, 100, 2, g->hwnd, (HMENU)(intptr_t)ID_HSPLITTER, g->hinst, NULL);

    g->h_lbl_caps = CreateWindowExW(0, L"STATIC", L"Capabilities",
                                    WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                    0, 0, 100, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_CAPS, g->hinst, NULL);
    SendMessageW(g->h_lbl_caps, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    g->h_cap_tree = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                    TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS |
                                    TVS_SHOWSELALWAYS | TVS_CHECKBOXES,
                                    0, 0, 100, 100, g->hwnd, (HMENU)(intptr_t)ID_CAP_TREE, g->hinst, NULL);
    SendMessageW(g->h_cap_tree, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    if (g->h_cap_iml) {
        SendMessageW(g->h_cap_tree, TVM_SETIMAGELIST, (WPARAM)TVSIL_NORMAL, (LPARAM)g->h_cap_iml);
    }

    g->h_lbl_mode = CreateWindowExW(0, L"STATIC", L"Mode:",
                                    WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                    0, 0, 40, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_MODE, g->hinst, NULL);
    SendMessageW(g->h_lbl_mode, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_mode_combo = CreateWindowExW(0, L"COMBOBOX", L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | CBS_DROPDOWNLIST | WS_VSCROLL,
                                      0, 0, 120, 80, g->hwnd, (HMENU)(intptr_t)ID_MODE_COMBO, g->hinst, NULL);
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
                                          WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                          0, 0, 100, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_TRANSCRIPT, g->hinst, NULL);
    SendMessageW(g->h_lbl_transcript, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    /* Transcript pane: RichEdit20W if available, fallback to multiline EDIT */
    const wchar_t *tcls = g->use_riched ? RICHEDIT_CLASSW : L"EDIT";
    g->h_transcript = CreateWindowExW(
        WS_EX_CLIENTEDGE, tcls, L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
        0, 0, 200, 200, g->hwnd, (HMENU)(intptr_t)ID_TRANSCRIPT, g->hinst, NULL);
    if (g->use_riched) {
        SendMessageW(g->h_transcript, EM_SETBKGNDCOLOR, 0, (LPARAM)get_theme_palette(g)->bg);
        SendMessageW(g->h_transcript, EM_EXLIMITTEXT, 0, (LPARAM)(4 * 1024 * 1024));
        g->orig_transcript_proc = (WNDPROC)(intptr_t)SetWindowLongW(
            g->h_transcript, GWL_WNDPROC, (LONG)(intptr_t)transcript_subclass_proc);
    } else {
        SendMessageW(g->h_transcript, WM_SETFONT, (WPARAM)g->font_mono, TRUE);
        SendMessageW(g->h_transcript, EM_LIMITTEXT, (WPARAM)(4 * 1024 * 1024), 0);
    }

    /* Prompt label (directly precedes h_input for Win2K MSAA association) */
    g->h_lbl_prompt = CreateWindowExW(0, L"STATIC", L"Prompt (Ctrl+Enter to send)",
                                      WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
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
    DragAcceptFiles(g->h_input, TRUE);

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

    /* Collapsible right-side Activity Panel (hidden by default; Ctrl+Shift+T to toggle) */
    g->h_rsplit = CreateWindowExW(0, L"STATIC", L"",
                                  WS_CHILD | SS_ETCHEDVERT,
                                  0, 0, 2, 100, g->hwnd, (HMENU)(intptr_t)ID_RSPLITTER, g->hinst, NULL);

    g->h_lbl_subs = CreateWindowExW(0, L"STATIC", L"Subagents",
                                    WS_CHILD | WS_CLIPSIBLINGS,
                                    0, 0, 100, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_SUBS, g->hinst, NULL);
    SendMessageW(g->h_lbl_subs, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    g->h_btn_clear_subs = CreateWindowExW(0, L"BUTTON", L"Clear",
                                          WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                                          0, 0, 46, 20, g->hwnd, (HMENU)(intptr_t)ID_BTN_CLEAR_SUBS, g->hinst, NULL);
    SendMessageW(g->h_btn_clear_subs, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_lv_subs = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                   WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                   0, 0, 100, 100, g->hwnd, (HMENU)(intptr_t)ID_LV_SUBS, g->hinst, NULL);
    SendMessageW(g->h_lv_subs, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(g->h_lv_subs, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);
    lv_add_column(g->h_lv_subs, 0, L"ID", 28);
    lv_add_column(g->h_lv_subs, 1, L"Role", 52);
    lv_add_column(g->h_lv_subs, 2, L"State", 50);
    lv_add_column(g->h_lv_subs, 3, L"Label", 86);
    lv_add_column(g->h_lv_subs, 4, L"Time", 36);

    g->h_rhsplit = CreateWindowExW(0, L"STATIC", L"",
                                   WS_CHILD | SS_ETCHEDHORZ,
                                   0, 0, 100, 2, g->hwnd, (HMENU)(intptr_t)ID_RHSPLITTER, g->hinst, NULL);

    g->h_lbl_tasks = CreateWindowExW(0, L"STATIC", L"Background Tasks",
                                     WS_CHILD | WS_CLIPSIBLINGS,
                                     0, 0, 100, 16, g->hwnd, (HMENU)(intptr_t)ID_LBL_TASKS, g->hinst, NULL);
    SendMessageW(g->h_lbl_tasks, WM_SETFONT, (WPARAM)g->font_bold, TRUE);

    g->h_btn_clear_tasks = CreateWindowExW(0, L"BUTTON", L"Clear",
                                           WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                                           0, 0, 46, 20, g->hwnd, (HMENU)(intptr_t)ID_BTN_CLEAR_TASKS, g->hinst, NULL);
    SendMessageW(g->h_btn_clear_tasks, WM_SETFONT, (WPARAM)g->font_ui, TRUE);

    g->h_lv_tasks = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                    WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                    0, 0, 100, 100, g->hwnd, (HMENU)(intptr_t)ID_LV_TASKS, g->hinst, NULL);
    SendMessageW(g->h_lv_tasks, WM_SETFONT, (WPARAM)g->font_ui, TRUE);
    SendMessageW(g->h_lv_tasks, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT);
    lv_add_column(g->h_lv_tasks, 0, L"ID", 28);
    lv_add_column(g->h_lv_tasks, 1, L"State", 64);
    lv_add_column(g->h_lv_tasks, 2, L"Label", 96);
    lv_add_column(g->h_lv_tasks, 3, L"Time", 36);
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
            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, IDT_ACTIVITY_TIMER, 1000, NULL);
            return 0;

        case WM_TIMER:
            if (g && wp == IDT_ACTIVITY_TIMER && g->session) {
                int nt = 0, ns = 0;
                nt_session_bg_running_counts(g->session, &nt, &ns);
                if (g->show_activity && (nt > 0 || ns > 0 || g->last_bg_tasks > 0 || g->last_bg_subs > 0)) {
                    refresh_activity_lists(g);
                }
                if (nt != g->last_bg_tasks || ns != g->last_bg_subs) {
                    update_status_bar(g);
                }
            }
            return 0;

        case WM_DROPFILES:
            if (g) handle_drop_files(g, (HDROP)wp);
            return 0;

        case WM_SIZE:
            if (g && wp != SIZE_MINIMIZED) {
                layout_controls(g, LOWORD(lp), HIWORD(lp));
                if (g->h_lbl_mode) {
                    InvalidateRect(g->h_lbl_mode, NULL, TRUE);
                    UpdateWindow(g->h_lbl_mode);
                }
            }
            return 0;

        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lp;
            mmi->ptMinTrackSize.x = 620;
            mmi->ptMinTrackSize.y = 440;
            return 0;
        }

        case WM_SETCURSOR:
            if (g && LOWORD(lp) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (g->cur_split && (g->dragging_split || g->dragging_rsplit ||
                                     point_in_splitter(g, pt.x, pt.y) || point_in_rsplitter(g, pt.x, pt.y))) {
                    SetCursor(g->cur_split);
                    return TRUE;
                }
                if (g->cur_hsplit && (g->dragging_hsplit || g->dragging_rhsplit ||
                                      point_in_hsplitter(g, pt.x, pt.y) || point_in_rhsplitter(g, pt.x, pt.y))) {
                    SetCursor(g->cur_hsplit);
                    return TRUE;
                }
            }
            break;

        case WM_LBUTTONDOWN: {
            int mx = (int)(short)LOWORD(lp);
            int my = (int)(short)HIWORD(lp);
            if (g && point_in_splitter(g, mx, my)) {
                g->dragging_split = 1;
                SetCapture(hwnd);
                if (g->cur_split) SetCursor(g->cur_split);
                return 0;
            }
            if (g && point_in_hsplitter(g, mx, my)) {
                g->dragging_hsplit = 1;
                SetCapture(hwnd);
                if (g->cur_hsplit) SetCursor(g->cur_hsplit);
                return 0;
            }
            if (g && point_in_rsplitter(g, mx, my)) {
                g->dragging_rsplit = 1;
                SetCapture(hwnd);
                if (g->cur_split) SetCursor(g->cur_split);
                return 0;
            }
            if (g && point_in_rhsplitter(g, mx, my)) {
                g->dragging_rhsplit = 1;
                SetCapture(hwnd);
                if (g->cur_hsplit) SetCursor(g->cur_hsplit);
                return 0;
            }
            break;
        }

        case WM_MOUSEMOVE:
            if (g && g->dragging_split) {
                RECT cr, sr;
                GetClientRect(hwnd, &cr);
                GetWindowRect(g->h_status, &sr);
                int sh = sr.bottom - sr.top;
                int y_bottom = (cr.bottom > sh) ? (cr.bottom - sh) : cr.bottom;
                int nx = (int)(short)LOWORD(lp);
                int new_w = nx - 8 - 5;
                if (new_w < 140) new_w = 140;
                if (cr.right > 420 && new_w > cr.right - 260) new_w = cr.right - 260;
                if (new_w != g->side_w) {
                    int old_w = g->side_w;
                    int old_split_x = 8 + old_w + 4;
                    int new_split_x = 8 + new_w + 4;
                    int lo_x = (old_split_x < new_split_x) ? old_split_x : new_split_x;
                    int hi_x = (old_split_x > new_split_x) ? old_split_x : new_split_x;
                    g->side_w = new_w;
                    layout_controls(g, cr.right, cr.bottom);
                    RECT gutter = { lo_x - 6, 0, hi_x + 8, y_bottom };
                    InvalidateRect(hwnd, &gutter, TRUE);
                    if (g->h_splitter) InvalidateRect(g->h_splitter, NULL, TRUE);
                    if (g->h_lbl_transcript) InvalidateRect(g->h_lbl_transcript, NULL, TRUE);
                    if (g->h_lbl_prompt) InvalidateRect(g->h_lbl_prompt, NULL, TRUE);
                    UpdateWindow(hwnd);
                }
                return 0;
            }
            if (g && g->dragging_hsplit) {
                RECT cr, sr;
                GetClientRect(hwnd, &cr);
                GetWindowRect(g->h_status, &sr);
                int sh = sr.bottom - sr.top;
                int y_bottom = (cr.bottom > sh) ? (cr.bottom - sh) : cr.bottom;
                int ny = (int)(short)HIWORD(lp);
                int new_ws_h = ny - 29;
                if (new_ws_h < 64) new_ws_h = 64;
                if (new_ws_h != g->ws_pane_h) {
                    int old_h = (g->ws_pane_h > 0) ? g->ws_pane_h : new_ws_h;
                    int lo = (old_h < new_ws_h) ? old_h : new_ws_h;
                    int hi = (old_h > new_ws_h) ? old_h : new_ws_h;
                    g->ws_pane_h = new_ws_h;
                    layout_controls(g, cr.right, cr.bottom);
                    int strip_top = 29 + lo - 4;
                    int strip_bot = 29 + hi + 28;
                    if (strip_top < 0) strip_top = 0;
                    if (strip_bot > y_bottom) strip_bot = y_bottom;
                    RECT strip = { 8, strip_top, 8 + g->side_w, strip_bot };
                    InvalidateRect(hwnd, &strip, TRUE);
                    if (g->h_hsplit) InvalidateRect(g->h_hsplit, NULL, TRUE);
                    if (g->h_lbl_caps) InvalidateRect(g->h_lbl_caps, NULL, TRUE);
                    UpdateWindow(hwnd);
                }
                return 0;
            }
            if (g && g->dragging_rsplit) {
                RECT cr, sr;
                GetClientRect(hwnd, &cr);
                GetWindowRect(g->h_status, &sr);
                int sh = sr.bottom - sr.top;
                int y_bottom = (cr.bottom > sh) ? (cr.bottom - sh) : cr.bottom;
                int nx = (int)(short)LOWORD(lp);
                int new_rw = cr.right - nx - 13;
                if (new_rw < 160) new_rw = 160;
                int max_rw = cr.right - (8 + g->side_w + 10) - 8 - 10 - 220;
                if (max_rw < 160) max_rw = 160;
                if (new_rw > max_rw) new_rw = max_rw;
                if (new_rw != g->right_w) {
                    g->right_w = new_rw;
                    layout_controls(g, cr.right, cr.bottom);
                    RECT body = { 8 + g->side_w + 10, 0, cr.right, y_bottom };
                    InvalidateRect(hwnd, &body, FALSE);
                    UpdateWindow(hwnd);
                }
                return 0;
            }
            if (g && g->dragging_rhsplit) {
                RECT cr, sr;
                GetClientRect(hwnd, &cr);
                GetWindowRect(g->h_status, &sr);
                int sh = sr.bottom - sr.top;
                int y_bottom = (cr.bottom > sh) ? (cr.bottom - sh) : cr.bottom;
                int ny = (int)(short)HIWORD(lp);
                int new_sh = ny - 31;
                if (new_sh < 60) new_sh = 60;
                if (new_sh != g->right_sub_h) {
                    g->right_sub_h = new_sh;
                    layout_controls(g, cr.right, cr.bottom);
                    RECT body = { cr.right - g->right_w - 16, 0, cr.right, y_bottom };
                    InvalidateRect(hwnd, &body, TRUE);
                    UpdateWindow(hwnd);
                }
                return 0;
            }
            break;

        case WM_LBUTTONUP:
            if (g && (g->dragging_split || g->dragging_hsplit || g->dragging_rsplit || g->dragging_rhsplit)) {
                RECT cr, sr;
                GetClientRect(hwnd, &cr);
                GetWindowRect(g->h_status, &sr);
                int sh = sr.bottom - sr.top;
                int y_bottom = (cr.bottom > sh) ? (cr.bottom - sh) : cr.bottom;
                g->dragging_split = 0;
                g->dragging_hsplit = 0;
                g->dragging_rsplit = 0;
                g->dragging_rhsplit = 0;
                ReleaseCapture();
                RECT body = { 0, 0, cr.right, y_bottom };
                InvalidateRect(hwnd, &body, FALSE);
                if (g->h_lbl_ws) InvalidateRect(g->h_lbl_ws, NULL, TRUE);
                if (g->h_lbl_caps) InvalidateRect(g->h_lbl_caps, NULL, TRUE);
                if (g->h_lbl_mode) InvalidateRect(g->h_lbl_mode, NULL, TRUE);
                if (g->h_lbl_transcript) InvalidateRect(g->h_lbl_transcript, NULL, TRUE);
                if (g->h_lbl_prompt) InvalidateRect(g->h_lbl_prompt, NULL, TRUE);
                if (g->show_activity) {
                    if (g->h_lbl_subs) InvalidateRect(g->h_lbl_subs, NULL, TRUE);
                    if (g->h_lbl_tasks) InvalidateRect(g->h_lbl_tasks, NULL, TRUE);
                }
                UpdateWindow(hwnd);
                return 0;
            }
            break;

        case WM_CAPTURECHANGED:
            if (g) {
                g->dragging_split = 0;
                g->dragging_hsplit = 0;
                g->dragging_rsplit = 0;
                g->dragging_rhsplit = 0;
            }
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
                if (nh->code == NM_RCLICK) {
                    on_ws_tree_rclick(g);
                    return 0;
                }
            } else if (nh && nh->idFrom == ID_CAP_TREE) {
                if (nh->code == TVN_DELETEITEMW) {
                    NMTREEVIEWW *tv = (NMTREEVIEWW *)lp;
                    if (tv->itemOld.lParam != 0) {
                        free((void *)(intptr_t)tv->itemOld.lParam);
                    }
                    return 0;
                }
                if (nh->code == NM_RCLICK) {
                    on_cap_tree_rclick(g);
                    return 0;
                }
                if (nh->code == NM_CLICK) {
                    DWORD mp = GetMessagePos();
                    POINT cpt = { (int)(short)LOWORD(mp), (int)(short)HIWORD(mp) };
                    ScreenToClient(g->h_cap_tree, &cpt);
                    TVHITTESTINFO ht;
                    memset(&ht, 0, sizeof(ht));
                    ht.pt = cpt;
                    HTREEITEM h_hit = (HTREEITEM)SendMessageW(g->h_cap_tree, TVM_HITTEST, 0, (LPARAM)&ht);
                    if (h_hit && (ht.flags & TVHT_ONITEMSTATEICON)) {
                        PostMessageW(hwnd, WM_APP_CAP_CHECK, 0, (LPARAM)h_hit);
                    }
                    return 0;
                }
                if (nh->code == TVN_KEYDOWN) {
                    NMTVKEYDOWN *kd = (NMTVKEYDOWN *)lp;
                    if (kd && kd->wVKey == VK_SPACE) {
                        HTREEITEM h_sel = (HTREEITEM)SendMessageW(g->h_cap_tree, TVM_GETNEXTITEM, TVGN_CARET, 0);
                        if (h_sel) PostMessageW(hwnd, WM_APP_CAP_CHECK, 0, (LPARAM)h_sel);
                    }
                    return 0;
                }
                if (nh->code == NM_DBLCLK) {
                    HTREEITEM h_sel = (HTREEITEM)SendMessageW(g->h_cap_tree, TVM_GETNEXTITEM, TVGN_CARET, 0);
                    if (h_sel && !g->is_busy) {
                        TVITEMW ti;
                        memset(&ti, 0, sizeof(ti));
                        ti.mask = TVIF_PARAM;
                        ti.hItem = h_sel;
                        if (SendMessageW(g->h_cap_tree, TVM_GETITEMW, 0, (LPARAM)&ti) && ti.lParam) {
                            CapNodeData *nd = (CapNodeData *)(intptr_t)ti.lParam;
                            if (nd->kind == CAP_MODEL) {
                                cap_apply_model_for_agent(g, nd->parent, nd->name);
                            }
                        }
                    }
                    return 0;
                }
            } else if (nh && nh->idFrom == ID_LV_SUBS) {
                if (nh->code == NM_DBLCLK) {
                    int sid = lv_get_selected_lparam(g->h_lv_subs);
                    if (sid > 0) open_log_viewer(g, 1, sid);
                    return 0;
                }
                if (nh->code == NM_RCLICK) {
                    on_activity_rclick(g, 1);
                    return 0;
                }
            } else if (nh && nh->idFrom == ID_LV_TASKS) {
                if (nh->code == NM_DBLCLK) {
                    int tid = lv_get_selected_lparam(g->h_lv_tasks);
                    if (tid > 0) open_log_viewer(g, 0, tid);
                    return 0;
                }
                if (nh->code == NM_RCLICK) {
                    on_activity_rclick(g, 0);
                    return 0;
                }
            } else if (nh && nh->idFrom == ID_STATUSBAR && nh->code == NM_DBLCLK) {
                toggle_activity_panel(g);
                return 0;
            }
            break;
        }

        case WM_APP_CAP_CHECK:
            cap_handle_check(g, (HTREEITEM)lp);
            return 0;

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
                    clear_pending_wakeups(g);
                    if (g->is_busy) {
                        InterlockedExchange(&g->cancel_flag, 1);
                        if (g->cancel_event) SetEvent(g->cancel_event);
                        set_status_text(g, "Stopping...");
                    }
                    return 0;
                case ID_BTN_CLEAR_SUBS:
                    if (g->session) nt_sub_clear_finished(nt_session_sub_mgr(g->session));
                    refresh_activity_lists(g);
                    return 0;
                case ID_BTN_CLEAR_TASKS:
                    if (g->session) nt_bg_task_clear_finished(nt_session_bg_mgr(g->session));
                    refresh_activity_lists(g);
                    return 0;
                case IDM_VIEW_ACTIVITY:
                case IDM_TOOLS_ACTIVITY:
                    toggle_activity_panel(g);
                    return 0;
                case IDM_TOOLS_TLS_PROXY:
                    if (g->session) {
                        int prun = 0;
                        nt_session_proxy_status(g->session, &prun, NULL, NULL, NULL);
                        if (prun) {
                            nt_session_proxy_stop(g->session);
                            append_transcript_line(g, NT_COL_CYAN, "[proxy] Stopped TLS 1.3 Proxy Bridge.");
                        } else {
                            uint16_t port = g->cfg->tls_proxy_port >= 1024u ? g->cfg->tls_proxy_port : (uint16_t)NT_PROXY_DEFAULT_PORT;
                            char perr[256] = {0};
                            if (nt_session_proxy_start(g->session, port, perr, sizeof(perr)) == 0) {
                                char pmsg[220];
                                snprintf(pmsg, sizeof(pmsg),
                                         "[proxy] TLS 1.3 Proxy Bridge listening on http://127.0.0.1:%u/ "
                                         "(usage: http://127.0.0.1:%u/https://example.com/)",
                                         (unsigned)port, (unsigned)port);
                                append_transcript_line(g, NT_COL_GREEN, pmsg);
                            } else {
                                char pmsg[320];
                                snprintf(pmsg, sizeof(pmsg), "[proxy] Failed: %s", perr[0] ? perr : "port in use");
                                append_transcript_line(g, NT_COL_RED, pmsg);
                            }
                        }
                        sync_mode_ui(g);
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
                    refresh_capabilities_tree(g);
                    return 0;
                case ID_BTN_CAPS:
                case IDM_TOOLS_CAPS:
                    if (!g->is_busy) {
                        append_transcript_line(g, NT_COL_CYAN, "\n> /caps");
                        start_worker(g, "/caps", 1);
                    }
                    return 0;
                case IDM_TOOLS_MEM_REINDEX:
                    if (!g->is_busy) {
                        append_transcript_line(g, NT_COL_CYAN, "\n> /memory reindex");
                        start_worker(g, "/memory reindex", 1);
                    }
                    return 0;
                case IDM_HELP_TOPICS:
                    nt_help_open_topic(g->hwnd, g->hinst, "index.htm");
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
                    refresh_capabilities_tree(g);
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
                case IDM_MODE_JUDGE:
                    if (!g->is_busy) {
                        g->cfg->approval_judge = !g->cfg->approval_judge;
                        save_global_config_quiet(g);
                        if (g->session) nt_session_sync_base_cfg(g->session);
                        sync_mode_ui(g);
                        append_transcript_line(g, g->cfg->approval_judge ? NT_COL_GREEN : NT_COL_DIM,
                            g->cfg->approval_judge
                                ? "[judge] Stage-2 LLM Approval Judge enabled (confirm mode; hard-danger calls always ask)."
                                : "[judge] Stage-2 LLM Approval Judge disabled.");
                    }
                    return 0;
                case IDM_VIEW_FIND:
                    show_find_dialog(g);
                    return 0;
                case IDM_VIEW_FIND_NEXT:
                    if (g->find_query[0]) find_next_in_transcript(g);
                    else show_find_dialog(g);
                    return 0;
                case IDM_VIEW_RESET_ZOOM:
                    if (g->h_transcript) SendMessageW(g->h_transcript, EM_SETZOOM, 0, 0);
                    return 0;
                case IDM_VIEW_THEME_PAPER:
                    g->cfg->ui_theme = NT_THEME_PAPER;
                    save_global_config_quiet(g);
                    if (g->session) nt_session_sync_base_cfg(g->session);
                    apply_transcript_theme(g);
                    sync_mode_ui(g);
                    return 0;
                case IDM_VIEW_THEME_GREEN:
                    g->cfg->ui_theme = NT_THEME_CRT_GREEN;
                    save_global_config_quiet(g);
                    if (g->session) nt_session_sync_base_cfg(g->session);
                    apply_transcript_theme(g);
                    sync_mode_ui(g);
                    return 0;
                case IDM_VIEW_THEME_AMBER:
                    g->cfg->ui_theme = NT_THEME_CRT_AMBER;
                    save_global_config_quiet(g);
                    if (g->session) nt_session_sync_base_cfg(g->session);
                    apply_transcript_theme(g);
                    sync_mode_ui(g);
                    return 0;
                case IDM_VIEW_INLINE_IMG:
                    g->cfg->show_inline_images = !g->cfg->show_inline_images;
                    save_global_config_quiet(g);
                    if (g->session) nt_session_sync_base_cfg(g->session);
                    apply_transcript_theme(g);
                    sync_mode_ui(g);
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
                if (um->last.has_usage) {
                    g->last_turn_usage = um->last;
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
                if (g->cfg && g->cfg->notify_balloon_control &&
                    (strncmp(st, "Running win32_ui", 16) == 0 ||
                     strncmp(st, "Running input_send", 18) == 0)) {
                    DWORD now = GetTickCount();
                    if (g->last_ctrl_notify_tick == 0 || (now - g->last_ctrl_notify_tick) >= 15000u) {
                        g->last_ctrl_notify_tick = now;
                        show_tray_balloon(g, "NTcode Controlling Desktop",
                                          "Automating Windows UI / input — click Stop or press Esc in NTcode to cancel.",
                                          NIIF_INFO, 1);
                    }
                }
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
            refresh_capabilities_tree(g);
            update_title(g);
            return 0;

        case WM_APP_APPROVAL: {
            ApprovalReq *req = (ApprovalReq *)lp;
            NtApprovalReply rep = NT_REPLY_NO;
            if (req) {
                if (InterlockedCompareExchange(&g->closing, 0, 0) == 0 &&
                    InterlockedCompareExchange(&g->cancel_flag, 0, 0) == 0) {
                    if (g->cfg && g->cfg->notify_balloon_approval) {
                        char bmsg[256];
                        snprintf(bmsg, sizeof(bmsg), "Tool: %s — %s",
                                 req->tool_name ? req->tool_name : "?",
                                 (req->reason && req->reason[0]) ? req->reason : "requires confirmation");
                        show_tray_balloon(g, "NTcode — Approval Needed", bmsg, NIIF_WARNING, 0);
                    }
                    if (g->cfg && g->cfg->notify_sound_approval) {
                        MessageBeep(MB_ICONEXCLAMATION);
                    }
                    flash_if_unfocused(g);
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

        case WM_APP_BG_EVENT: {
            GuiBgEventMsg *ev = (GuiBgEventMsg *)lp;
            if (ev) {
                char line[256];
                NtColor col = (strcmp(ev->state_name, "failed") == 0 || strcmp(ev->state_name, "timed_out") == 0)
                    ? NT_COL_RED : NT_COL_CYAN;
                if (ev->is_subagent) {
                    snprintf(line, sizeof(line), "[subagent #%d %s (%s)] %.100s",
                             ev->item_id, ev->state_name, ev->role[0] ? ev->role : "research", ev->label);
                } else {
                    snprintf(line, sizeof(line), "[task #%d %s (exit=%lu)] %.100s",
                             ev->item_id, ev->state_name, ev->exit_code, ev->label);
                }
                append_transcript_line(g, col, line);
                refresh_activity_lists(g);
                update_status_bar(g);

                if (g->cfg && g->cfg->notify_balloon_bg) {
                    int is_err = (strcmp(ev->state_name, "failed") == 0 || strcmp(ev->state_name, "timed_out") == 0);
                    show_tray_balloon(g,
                                      ev->is_subagent ? "NTcode Subagent Finished" : "NTcode Background Task Finished",
                                      line, is_err ? NIIF_ERROR : NIIF_INFO, 0);
                }
                flash_if_unfocused(g);

                if (ev->want_wakeup && InterlockedCompareExchange(&g->closing, 0, 0) == 0) {
                    NtStrBuf wp_buf;
                    nt_sb_init(&wp_buf);
                    if (ev->is_subagent) {
                        nt_sb_appendf(&wp_buf,
                            "[Subagent #%d '%s' (%s) finished: state=%s]\nSummary:\n%s\n\n"
                            "Use subagent_output(subagent_id=%d) if you need the full response, then continue.",
                            ev->item_id, ev->label, ev->role[0] ? ev->role : "research",
                            ev->state_name, ev->summary[0] ? ev->summary : "(empty)", ev->item_id);
                    } else {
                        nt_sb_appendf(&wp_buf,
                            "[Background task #%d '%s' finished: state=%s, exit_code=%lu]\nOutput tail:\n%s\n\n"
                            "Use task_output(task_id=%d) if you need more output, then continue.",
                            ev->item_id, ev->label, ev->state_name, ev->exit_code,
                            ev->summary[0] ? ev->summary : "(no output)", ev->item_id);
                    }
                    if (!g->is_busy) {
                        append_transcript_line(g, NT_COL_DIM, "[auto-wakeup] Resuming agent with background result...");
                        start_worker(g, wp_buf.data ? wp_buf.data : "", 0);
                    } else {
                        enqueue_wakeup(g, ev->is_subagent, ev->item_id, wp_buf.data ? wp_buf.data : "");
                    }
                    nt_sb_free(&wp_buf);
                }
                free(ev);
            }
            return 0;
        }

        case WM_APP_TURN_DONE: {
            if (g->h_worker) {
                WaitForSingleObject(g->h_worker, 2000);
                CloseHandle(g->h_worker);
                g->h_worker = NULL;
            }
            set_busy_ui(g, 0);
            flush_md_pending_line(g, 1);
            refresh_workspace_tree(g);
            refresh_capabilities_tree(g);
            refresh_activity_lists(g);
            sync_mode_ui(g);
            set_status_text(g, "Ready");
            if (InterlockedCompareExchange(&g->closing, 0, 0) != 0 || wp != 0) {
                DestroyWindow(hwnd);
                return 0;
            }
            while (g->pending_wakeup_count > 0 && InterlockedCompareExchange(&g->cancel_flag, 0, 0) == 0) {
                PendingWakeup next_wake;
                if (!pop_wakeup(g, &next_wake)) break;
                if (next_wake.is_subagent && g->session) {
                    NtSubagentInfo si;
                    if (nt_sub_get_info(nt_session_sub_mgr(g->session), next_wake.item_id, &si) == 0 && si.waited) {
                        free(next_wake.prompt);
                        continue;
                    }
                }
                if (next_wake.prompt) {
                    append_transcript_line(g, NT_COL_DIM, "[auto-wakeup] Delivering queued background result...");
                    start_worker(g, next_wake.prompt, 0);
                    free(next_wake.prompt);
                    return 0;
                }
            }
            if (InterlockedCompareExchange(&g->cancel_flag, 0, 0) == 0 && g->cfg) {
                if (g->cfg->notify_balloon_turn) {
                    show_tray_balloon(g, "NTcode — Turn Complete",
                                      "Ready for your next prompt.", NIIF_INFO, 0);
                }
                if (g->cfg->notify_sound_turn) {
                    play_notify_sound(g->cfg->notify_sound_style);
                }
                flash_if_unfocused(g);
            }
            SetFocus(g->h_input);
            return 0;
        }

        case WM_APP_TRAY:
            if (lp == WM_LBUTTONDBLCLK || lp == WM_LBUTTONUP || lp == NIN_BALLOONUSERCLICK) {
                restore_from_tray(g);
            } else if (lp == WM_RBUTTONUP) {
                show_tray_menu(g);
            }
            return 0;

        case WM_CLOSE:
            request_exit(g);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, IDT_ACTIVITY_TIMER);
            nt_imgview_close_all();
            nt_help_close_all();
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

    HRESULT hr_ole = OleInitialize(NULL);

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES;
    InitCommonControlsEx(&icc);

    GuiState g;
    memset(&g, 0, sizeof(g));
    g.hinst = GetModuleHandleW(NULL);
    HRSRC hres_f = FindResourceW(g.hinst, MAKEINTRESOURCEW(201), MAKEINTRESOURCEW(10)); /* RT_RCDATA */
    if (hres_f) {
        HGLOBAL hglob_f = LoadResource(g.hinst, hres_f);
        DWORD sz_f = SizeofResource(g.hinst, hres_f);
        void *ptr_f = hglob_f ? LockResource(hglob_f) : NULL;
        if (ptr_f && sz_f > 0) {
            DWORD nfonts = 0;
            g.h_sym_font = AddFontMemResourceEx(ptr_f, sz_f, 0, &nfonts);
        }
    }
    g.cfg = cfg;
    g.caps = caps;
    g.side_w = 210;
    g.last_cw = -1;
    g.last_ch = -1;
    g.show_token_lines = 0;
    g.cur_split = LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE);
    g.cur_hsplit = LoadCursorW(NULL, (LPCWSTR)IDC_SIZENS);
    g.cur_hand = LoadCursorW(NULL, (LPCWSTR)IDC_HAND);
    if (!g.cur_hand) g.cur_hand = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    strcpy(g.status_text, "Ready");
    nt_sb_init(&g.transcript_log);
    nt_sb_init(&g.md_line_buf);
    nt_sb_init(&g.dim_line_buf);
    nt_md_state_init(&g.md_state);

    /* Load 16x16 custom Win2K pixel-art icons for the Capabilities TreeView. */
    g.h_cap_iml = ImageList_Create(16, 16, ILC_COLOR8 | ILC_MASK, 8, 2);
    if (g.h_cap_iml) {
        static const UINT CAP_ICO_IDS[8] = {
            IDI_CAP_PROVIDERS, IDI_CAP_MODEL, IDI_CAP_MODEL_AGT, IDI_CAP_MODEL_SUB,
            IDI_CAP_TOOLS, IDI_CAP_MCP, IDI_CAP_SKILLS, IDI_CAP_ITEM
        };
        for (int i = 0; i < 8; ++i) {
            HICON hi = (HICON)LoadImageW(g.hinst, MAKEINTRESOURCEW(CAP_ICO_IDS[i]),
                                         IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
            if (hi) {
                ImageList_AddIcon(g.h_cap_iml, hi);
                DestroyIcon(hi);
            }
        }
    }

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
    InitializeCriticalSection(&g.appr_cs);
    g.appr_cs_init = 1;
    g.appr_reply = NT_REPLY_NO;
    g.right_w = 220;

    g.h_riched = nt_sec_load_system_dll(L"riched20.dll");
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
    wcs.hIcon = g.icon_sm;
    wcs.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wcs.lpszClassName = NTCODE_SETTINGS_CLASS;
    RegisterClassW(&wcs);

    WNDCLASSW wctp;
    memset(&wctp, 0, sizeof(wctp));
    wctp.lpfnWndProc = settings_tabpage_proc;
    wctp.hInstance = g.hinst;
    wctp.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wctp.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wctp.lpszClassName = NTCODE_TABPAGE_CLASS;
    RegisterClassW(&wctp);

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

    WNDCLASSW wcp;
    memset(&wcp, 0, sizeof(wcp));
    wcp.lpfnWndProc = provider_wnd_proc;
    wcp.hInstance = g.hinst;
    wcp.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wcp.hIcon = g.icon_sm;
    wcp.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wcp.lpszClassName = NTCODE_PROVIDER_CLASS;
    RegisterClassW(&wcp);

    WNDCLASSW wcm;
    memset(&wcm, 0, sizeof(wcm));
    wcm.lpfnWndProc = mcp_wnd_proc;
    wcm.hInstance = g.hinst;
    wcm.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wcm.hIcon = g.icon_sm;
    wcm.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wcm.lpszClassName = NTCODE_MCP_CLASS;
    RegisterClassW(&wcm);

    WNDCLASSW wcpm;
    memset(&wcpm, 0, sizeof(wcpm));
    wcpm.lpfnWndProc = prompt_wnd_proc;
    wcpm.hInstance = g.hinst;
    wcpm.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wcpm.hIcon = g.icon_sm;
    wcpm.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wcpm.lpszClassName = NTCODE_PROMPT_CLASS;
    RegisterClassW(&wcpm);

    WNDCLASSW wcf;
    memset(&wcf, 0, sizeof(wcf));
    wcf.lpfnWndProc = find_wnd_proc;
    wcf.hInstance = g.hinst;
    wcf.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wcf.hIcon = g.icon_sm;
    wcf.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wcf.lpszClassName = NTCODE_FIND_CLASS;
    RegisterClassW(&wcf);

    WNDCLASSW wclv;
    memset(&wclv, 0, sizeof(wclv));
    wclv.lpfnWndProc = logview_wnd_proc;
    wclv.hInstance = g.hinst;
    wclv.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wclv.hIcon = g.icon_sm;
    wclv.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wclv.lpszClassName = NTCODE_LOGVIEW_CLASS;
    RegisterClassW(&wclv);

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
    cbs.on_bg_event = gui_cb_bg_event;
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
    refresh_capabilities_tree(&g);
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
        if (msg.message == WM_KEYDOWN && msg.wParam == 'F' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            show_find_dialog(&g);
            continue;
        }
        if (msg.message == WM_KEYDOWN && (msg.wParam == '0' || msg.wParam == VK_NUMPAD0) &&
            (GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_SHIFT) & 0x8000) &&
            !(GetKeyState(VK_MENU) & 0x8000)) {
            if (g.h_transcript) SendMessageW(g.h_transcript, EM_SETZOOM, 0, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == 'T' &&
            (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000)) {
            toggle_activity_panel(&g);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_F1) {
            nt_help_open_topic(g.hwnd, g.hinst, "index.htm");
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_F3) {
            if (g.find_query[0]) find_next_in_transcript(&g);
            else show_find_dialog(&g);
            continue;
        }
        if (g.h_find_dlg && IsDialogMessageW(g.h_find_dlg, &msg)) {
            continue;
        }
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
    if (g.h_find_dlg && IsWindow(g.h_find_dlg)) {
        DestroyWindow(g.h_find_dlg);
        g.h_find_dlg = NULL;
    }
    clear_pending_wakeups(&g);
    if (g.appr_cs_init) { DeleteCriticalSection(&g.appr_cs); g.appr_cs_init = 0; }
    free_transcript_chunks(&g);
    free_transcript_links(&g);
    free_md_table(&g);
    nt_sb_free(&g.md_line_buf);
    nt_sb_free(&g.dim_line_buf);
    nt_sb_free(&g.transcript_log);
    if (g.font_ui) DeleteObject(g.font_ui);
    if (g.font_bold) DeleteObject(g.font_bold);
    if (g.font_mono) DeleteObject(g.font_mono);
    if (g.icon_sm_owned && g.icon_sm) DestroyIcon(g.icon_sm);
    if (g.icon_big_owned && g.icon_big) DestroyIcon(g.icon_big);
    if (g.h_cap_iml) ImageList_Destroy(g.h_cap_iml);
    UnregisterClassW(NTCODE_LOGVIEW_CLASS, g.hinst);
    UnregisterClassW(NTCODE_FIND_CLASS, g.hinst);
    UnregisterClassW(NTCODE_PROMPT_CLASS, g.hinst);
    UnregisterClassW(NTCODE_MCP_CLASS, g.hinst);
    UnregisterClassW(NTCODE_PROVIDER_CLASS, g.hinst);
    UnregisterClassW(NTCODE_INSPECTOR_CLASS, g.hinst);
    UnregisterClassW(NTCODE_SESSIONS_CLASS, g.hinst);
    if (g.h_sym_font) {
        RemoveFontMemResourceEx(g.h_sym_font);
        g.h_sym_font = NULL;
    }
    if (g.h_riched) FreeLibrary(g.h_riched);
    if (SUCCEEDED(hr_ole)) OleUninitialize();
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
        if (ws->cfg->api_key_from_env) {
            if (ak[0] != '\0') {
                ws->cfg->api_key_from_env = 0;
                snprintf(ws->cfg->api_key, sizeof(ws->cfg->api_key), "%s", ak);
            }
        } else {
            snprintf(ws->cfg->api_key, sizeof(ws->cfg->api_key), "%s", ak);
        }
        nt_sec_zero(ak, strlen(ak));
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
    set_window_utf8(ws.h_api_key, cfg->api_key_from_env ? "" : cfg->api_key);
    ws.h_show_key = ws.p1[4] = CreateWindowExW(0, L"BUTTON", L"Show",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 424, y + 2, 56, 18, hwnd, (HMENU)(intptr_t)ID_WIZ_SHOW_KEY, hinst, NULL);
    y += 24;

    ws.p1[5] = CreateWindowExW(0, L"STATIC",
        cfg->api_key_from_env
            ? L"API key loaded from environment (leave blank to keep env var)."
            : L"Leave blank for local endpoints (e.g. Ollama / llama.cpp).",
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

    ws.h_trust = CreateWindowExW(0, L"BUTTON", L"Always trust workspace (auto-allow edits inside CWD)",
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
