#include "tools/win32_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "core/strbuf.h"
#include "platform/utf.h"
#include "yyjson.h"

#define UI_MSG_TIMEOUT_MS 3000u

static int is_self_window(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return (pid == GetCurrentProcessId()) ? 1 : 0;
}

static char *make_ui_error(const char *msg) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    yyjson_mut_obj_add_str(doc, root, "error", msg ? msg : "win32_ui error");
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

static int parse_hwnd_val(yyjson_val *v, HWND *out) {
    if (!v || !out) return -1;
    uintptr_t raw = 0;
    if (yyjson_is_uint(v)) {
        raw = (uintptr_t)yyjson_get_uint(v);
    } else if (yyjson_is_str(v)) {
        const char *s = yyjson_get_str(v);
        if (!s || !*s) return -1;
        char *endp = NULL;
        unsigned long long parsed = strtoull(s, &endp, 0);
        if (endp == s) return -1;
        raw = (uintptr_t)parsed;
    } else {
        return -1;
    }
    HWND h = (HWND)raw;
    if (!h || !IsWindow(h)) return -1;
    *out = h;
    return 0;
}

static void fmt_hwnd(HWND h, char out[24]) {
    snprintf(out, 24, "0x%lx", (unsigned long)(uintptr_t)h);
}

static void get_win_class_u8(HWND h, char *out, size_t out_sz) {
    wchar_t wb[128];
    wb[0] = L'\0';
    GetClassNameW(h, wb, 128);
    char *u = nt_utf16_to_utf8(wb);
    snprintf(out, out_sz, "%s", u ? u : "");
    free(u);
}

/* Safe text read using SendMessageTimeoutW(WM_GETTEXT) so hung windows never stall NTcode. */
static void get_win_text_safe_u8(HWND h, char *out, size_t out_sz) {
    wchar_t wb[512];
    wb[0] = L'\0';
    DWORD_PTR res = 0;
    if (!SendMessageTimeoutW(h, WM_GETTEXT, (WPARAM)511, (LPARAM)wb,
                             SMTO_ABORTIFHUNG, UI_MSG_TIMEOUT_MS, &res)) {
        GetWindowTextW(h, wb, 511);
    }
    wb[511] = L'\0';
    char *u = nt_utf16_to_utf8(wb);
    snprintf(out, out_sz, "%s", u ? u : "");
    free(u);
}

static int ci_contains(const char *hay, const char *needle) {
    if (!needle || !*needle) return 1;
    if (!hay) return 0;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        if (nt_strnicmp(p, needle, nl) == 0) return 1;
    }
    return 0;
}

static void add_rect_obj(yyjson_mut_doc *doc, yyjson_mut_val *parent, HWND h) {
    RECT rc;
    memset(&rc, 0, sizeof(rc));
    GetWindowRect(h, &rc);
    yyjson_mut_val *ro = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_int(doc, ro, "left", rc.left);
    yyjson_mut_obj_add_int(doc, ro, "top", rc.top);
    yyjson_mut_obj_add_int(doc, ro, "right", rc.right);
    yyjson_mut_obj_add_int(doc, ro, "bottom", rc.bottom);
    yyjson_mut_obj_add_val(doc, parent, "rect", ro);
}

/* --- Dialog detection & watchdog snapshot helpers --- */

static int is_modal_dialog_hwnd(HWND h) {
    if (!IsWindowVisible(h)) return 0;
    char cls[64];
    get_win_class_u8(h, cls, sizeof(cls));
    if (strcmp(cls, "#32770") == 0) return 1;
    LONG style = GetWindowLongW(h, GWL_STYLE);
    if ((style & WS_POPUP) && GetWindow(h, GW_OWNER) != NULL) {
        return 1;
    }
    return 0;
}

typedef struct SnapEnumCtx {
    uintptr_t *hwnds;
    size_t count;
    size_t cap;
} SnapEnumCtx;

static BOOL CALLBACK snap_enum_proc(HWND h, LPARAM lp) {
    SnapEnumCtx *c = (SnapEnumCtx *)lp;
    if (!is_modal_dialog_hwnd(h)) return TRUE;
    if (c->count >= c->cap) {
        size_t nc = c->cap ? c->cap * 2 : 16;
        uintptr_t *p = (uintptr_t *)realloc(c->hwnds, nc * sizeof(uintptr_t));
        if (!p) return FALSE;
        c->hwnds = p;
        c->cap = nc;
    }
    c->hwnds[c->count++] = (uintptr_t)h;
    return TRUE;
}

void nt_win32_snap_dialogs(NtDialogSnap *snap) {
    if (!snap) return;
    memset(snap, 0, sizeof(*snap));
    SnapEnumCtx c;
    memset(&c, 0, sizeof(c));
    EnumWindows(snap_enum_proc, (LPARAM)&c);
    snap->hwnds = c.hwnds;
    snap->count = c.count;
}

void nt_win32_snap_free(NtDialogSnap *snap) {
    if (!snap) return;
    free(snap->hwnds);
    snap->hwnds = NULL;
    snap->count = 0;
}

static int snap_contains(const NtDialogSnap *snap, HWND h) {
    if (!snap) return 0;
    uintptr_t target = (uintptr_t)h;
    for (size_t i = 0; i < snap->count; ++i) {
        if (snap->hwnds[i] == target) return 1;
    }
    return 0;
}

typedef struct DlgChildCtx {
    yyjson_mut_doc *doc;
    yyjson_mut_val *texts;
    yyjson_mut_val *buttons;
} DlgChildCtx;

static BOOL CALLBACK dlg_child_proc(HWND ch, LPARAM lp) {
    DlgChildCtx *dc = (DlgChildCtx *)lp;
    if (!IsWindowVisible(ch)) return TRUE;
    char cls[64];
    char text[512];
    get_win_class_u8(ch, cls, sizeof(cls));
    get_win_text_safe_u8(ch, text, sizeof(text));
    if (!text[0]) return TRUE;

    if (nt_stricmp(cls, "Button") == 0) {
        char hbuf[24];
        fmt_hwnd(ch, hbuf);
        yyjson_mut_val *bo = yyjson_mut_obj(dc->doc);
        yyjson_mut_obj_add_strcpy(dc->doc, bo, "hwnd", hbuf);
        yyjson_mut_obj_add_int(dc->doc, bo, "ctrl_id", GetDlgCtrlID(ch));
        yyjson_mut_obj_add_strcpy(dc->doc, bo, "text", text);
        yyjson_mut_arr_append(dc->buttons, bo);
    } else if (nt_stricmp(cls, "Static") == 0) {
        yyjson_mut_arr_append(dc->texts, yyjson_mut_strcpy(dc->doc, text));
    }
    return TRUE;
}

static void append_dialog_obj(yyjson_mut_doc *doc, yyjson_mut_val *arr, HWND h) {
    char hbuf[24], cls[64], title[512];
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    fmt_hwnd(h, hbuf);
    get_win_class_u8(h, cls, sizeof(cls));
    get_win_text_safe_u8(h, title, sizeof(title));

    yyjson_mut_val *obj = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_strcpy(doc, obj, "hwnd", hbuf);
    yyjson_mut_obj_add_uint(doc, obj, "pid", pid);
    yyjson_mut_obj_add_strcpy(doc, obj, "class", cls);
    yyjson_mut_obj_add_strcpy(doc, obj, "title", title);

    DlgChildCtx dc;
    dc.doc = doc;
    dc.texts = yyjson_mut_arr(doc);
    dc.buttons = yyjson_mut_arr(doc);
    EnumChildWindows(h, dlg_child_proc, (LPARAM)&dc);
    yyjson_mut_obj_add_val(doc, obj, "texts", dc.texts);
    yyjson_mut_obj_add_val(doc, obj, "buttons", dc.buttons);
    yyjson_mut_arr_append(arr, obj);
}

typedef struct NewDlgCtx {
    const NtDialogSnap *baseline;
    DWORD filter_pid;
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
    int count;
} NewDlgCtx;

static BOOL CALLBACK find_dlgs_proc(HWND h, LPARAM lp) {
    NewDlgCtx *nc = (NewDlgCtx *)lp;
    if (!is_modal_dialog_hwnd(h)) return TRUE;
    if (nc->filter_pid != 0) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != nc->filter_pid) return TRUE;
    }
    if (nc->baseline && snap_contains(nc->baseline, h)) return TRUE;
    if (nc->count >= 16) return FALSE;
    append_dialog_obj(nc->doc, nc->arr, h);
    ++nc->count;
    return TRUE;
}

char *nt_win32_find_new_dialogs_json(const NtDialogSnap *baseline) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, arr);

    NewDlgCtx nc;
    nc.baseline = baseline;
    nc.filter_pid = 0;
    nc.doc = doc;
    nc.arr = arr;
    nc.count = 0;
    EnumWindows(find_dlgs_proc, (LPARAM)&nc);

    char *out = NULL;
    if (nc.count > 0) {
        out = yyjson_mut_write(doc, 0, NULL);
    }
    yyjson_mut_doc_free(doc);
    return out;
}

/* --- list_windows --- */

typedef struct ListWinCtx {
    int only_visible;
    const char *filter;
    int max_results;
    int count;
    int truncated;
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
} ListWinCtx;

static BOOL CALLBACK list_win_proc(HWND h, LPARAM lp) {
    ListWinCtx *c = (ListWinCtx *)lp;
    int vis = IsWindowVisible(h) ? 1 : 0;
    if (c->only_visible && !vis) return TRUE;

    char cls[128], title[512];
    get_win_class_u8(h, cls, sizeof(cls));
    get_win_text_safe_u8(h, title, sizeof(title));
    if (c->filter && *c->filter) {
        if (!ci_contains(title, c->filter) && !ci_contains(cls, c->filter)) return TRUE;
    }
    if (c->count >= c->max_results) {
        c->truncated = 1;
        return FALSE;
    }

    char hbuf[24];
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    fmt_hwnd(h, hbuf);

    yyjson_mut_val *o = yyjson_mut_obj(c->doc);
    yyjson_mut_obj_add_strcpy(c->doc, o, "hwnd", hbuf);
    yyjson_mut_obj_add_uint(c->doc, o, "pid", pid);
    yyjson_mut_obj_add_strcpy(c->doc, o, "class", cls);
    yyjson_mut_obj_add_strcpy(c->doc, o, "title", title);
    yyjson_mut_obj_add_bool(c->doc, o, "visible", vis != 0);
    yyjson_mut_obj_add_bool(c->doc, o, "enabled", IsWindowEnabled(h) != FALSE);
    yyjson_mut_obj_add_bool(c->doc, o, "has_menu", GetMenu(h) != NULL);
    add_rect_obj(c->doc, o, h);
    yyjson_mut_arr_append(c->arr, o);
    ++c->count;
    return TRUE;
}

static char *action_list_windows(yyjson_val *root) {
    yyjson_val *vv = yyjson_obj_get(root, "only_visible");
    yyjson_val *fv = yyjson_obj_get(root, "filter");
    yyjson_val *mv = yyjson_obj_get(root, "max_results");

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    ListWinCtx c;
    c.only_visible = yyjson_is_bool(vv) ? (yyjson_get_bool(vv) ? 1 : 0) : 1;
    c.filter = yyjson_is_str(fv) ? yyjson_get_str(fv) : NULL;
    c.max_results = (yyjson_is_int(mv) && yyjson_get_int(mv) > 0) ? (int)yyjson_get_int(mv) : 80;
    if (c.max_results > 300) c.max_results = 300;
    c.count = 0;
    c.truncated = 0;
    c.doc = mdoc;
    c.arr = arr;

    EnumWindows(list_win_proc, (LPARAM)&c);

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "action", "list_windows");
    yyjson_mut_obj_add_int(mdoc, mroot, "count", c.count);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", c.truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "windows", arr);
    char *s = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return s;
}

/* --- tree --- */

typedef struct TreeCtx {
    int max_nodes;
    int count;
    int truncated;
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
} TreeCtx;

static BOOL CALLBACK tree_enum_proc(HWND h, LPARAM lp) {
    TreeCtx *tc = (TreeCtx *)lp;
    if (tc->count >= tc->max_nodes) {
        tc->truncated = 1;
        return FALSE;
    }
    char hbuf[24], pbuf[24], cls[128], text[512];
    fmt_hwnd(h, hbuf);
    fmt_hwnd(GetParent(h), pbuf);
    get_win_class_u8(h, cls, sizeof(cls));
    get_win_text_safe_u8(h, text, sizeof(text));

    yyjson_mut_val *o = yyjson_mut_obj(tc->doc);
    yyjson_mut_obj_add_strcpy(tc->doc, o, "hwnd", hbuf);
    yyjson_mut_obj_add_strcpy(tc->doc, o, "parent_hwnd", pbuf);
    yyjson_mut_obj_add_int(tc->doc, o, "ctrl_id", GetDlgCtrlID(h));
    yyjson_mut_obj_add_strcpy(tc->doc, o, "class", cls);
    yyjson_mut_obj_add_strcpy(tc->doc, o, "text", text);
    yyjson_mut_obj_add_bool(tc->doc, o, "visible", IsWindowVisible(h) != FALSE);
    yyjson_mut_obj_add_bool(tc->doc, o, "enabled", IsWindowEnabled(h) != FALSE);
    add_rect_obj(tc->doc, o, h);
    yyjson_mut_arr_append(tc->arr, o);
    ++tc->count;
    return TRUE;
}

static char *action_tree(yyjson_val *root) {
    HWND target = NULL;
    if (parse_hwnd_val(yyjson_obj_get(root, "hwnd"), &target) != 0) {
        return make_ui_error("tree requires a valid hwnd");
    }
    yyjson_val *mv = yyjson_obj_get(root, "max_nodes");
    int max_nodes = (yyjson_is_int(mv) && yyjson_get_int(mv) > 0) ? (int)yyjson_get_int(mv) : 150;
    if (max_nodes > 500) max_nodes = 500;

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    TreeCtx tc = { max_nodes, 0, 0, mdoc, arr };
    EnumChildWindows(target, tree_enum_proc, (LPARAM)&tc);

    char hbuf[24];
    fmt_hwnd(target, hbuf);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "action", "tree");
    yyjson_mut_obj_add_strcpy(mdoc, mroot, "hwnd", hbuf);
    yyjson_mut_obj_add_int(mdoc, mroot, "count", tc.count);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", tc.truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "controls", arr);
    char *s = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return s;
}

/* --- menus --- */

typedef struct MenuCtx {
    int count;
    int max_items;
    int truncated;
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
} MenuCtx;

static void walk_menu_rec(HMENU menu, const char *prefix, int depth, MenuCtx *mc) {
    if (!menu || depth > 5 || mc->truncated) return;
    int n = GetMenuItemCount(menu);
    if (n <= 0) return;

    for (int i = 0; i < n; ++i) {
        if (mc->count >= mc->max_items) {
            mc->truncated = 1;
            return;
        }
        wchar_t wbuf[256];
        memset(wbuf, 0, sizeof(wbuf));
        MENUITEMINFOW mii;
        memset(&mii, 0, sizeof(mii));
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_STATE | MIIM_SUBMENU | MIIM_TYPE;
        mii.dwTypeData = wbuf;
        mii.cch = 255;
        if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &mii)) continue;
        if (mii.fType & MFT_SEPARATOR) continue;

        char *text = nt_utf16_to_utf8(wbuf);
        const char *label = (text && *text) ? text : "(untitled)";
        char path[512];
        if (prefix && *prefix) snprintf(path, sizeof(path), "%s > %s", prefix, label);
        else snprintf(path, sizeof(path), "%s", label);

        if (mii.hSubMenu) {
            walk_menu_rec(mii.hSubMenu, path, depth + 1, mc);
        } else {
            yyjson_mut_val *o = yyjson_mut_obj(mc->doc);
            yyjson_mut_obj_add_strcpy(mc->doc, o, "path", path);
            yyjson_mut_obj_add_strcpy(mc->doc, o, "text", label);
            yyjson_mut_obj_add_uint(mc->doc, o, "cmd_id", mii.wID);
            yyjson_mut_obj_add_bool(mc->doc, o, "enabled", (mii.fState & MFS_DISABLED) == 0);
            yyjson_mut_obj_add_bool(mc->doc, o, "checked", (mii.fState & MFS_CHECKED) != 0);
            yyjson_mut_arr_append(mc->arr, o);
            ++mc->count;
        }
        free(text);
    }
}

static char *action_menus(yyjson_val *root) {
    HWND target = NULL;
    if (parse_hwnd_val(yyjson_obj_get(root, "hwnd"), &target) != 0) {
        return make_ui_error("menus requires a valid hwnd");
    }
    HMENU hmenu = GetMenu(target);
    if (!hmenu) {
        return make_ui_error("window has no classic Win32 menu bar");
    }

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *arr = yyjson_mut_arr(mdoc);

    MenuCtx mc = { 0, 250, 0, mdoc, arr };
    walk_menu_rec(hmenu, "", 0, &mc);

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "action", "menus");
    yyjson_mut_obj_add_int(mdoc, mroot, "count", mc.count);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", mc.truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "items", arr);
    char *s = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return s;
}

static char *ok_action_json(const char *action, HWND target) {
    char hbuf[24];
    fmt_hwnd(target, hbuf);
    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "action", action);
    yyjson_mut_obj_add_strcpy(mdoc, mroot, "hwnd", hbuf);
    char *s = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    return s;
}

char *nt_tool_win32_ui(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_ui_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *av = yyjson_obj_get(root, "action");
    if (!yyjson_is_str(av)) {
        yyjson_doc_free(doc);
        return make_ui_error("missing required string parameter: action");
    }
    const char *action = yyjson_get_str(av);
    char *res = NULL;

    if (strcmp(action, "list_windows") == 0) {
        res = action_list_windows(root);
    } else if (strcmp(action, "tree") == 0) {
        res = action_tree(root);
    } else if (strcmp(action, "menus") == 0) {
        res = action_menus(root);
    } else if (strcmp(action, "find_dialogs") == 0) {
        yyjson_val *pv = yyjson_obj_get(root, "pid");
        DWORD filter_pid = yyjson_is_uint(pv) ? (DWORD)yyjson_get_uint(pv) : 0;
        yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
        yyjson_mut_doc_set_root(mdoc, mroot);
        yyjson_mut_val *arr = yyjson_mut_arr(mdoc);
        NewDlgCtx nc = { NULL, filter_pid, mdoc, arr, 0 };
        EnumWindows(find_dlgs_proc, (LPARAM)&nc);
        yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
        yyjson_mut_obj_add_str(mdoc, mroot, "action", "find_dialogs");
        yyjson_mut_obj_add_int(mdoc, mroot, "count", nc.count);
        yyjson_mut_obj_add_val(mdoc, mroot, "dialogs", arr);
        res = yyjson_mut_write(mdoc, 0, NULL);
        yyjson_mut_doc_free(mdoc);
    } else if (strcmp(action, "menu_cmd") == 0) {
        HWND h = NULL;
        yyjson_val *cv = yyjson_obj_get(root, "cmd_id");
        if (parse_hwnd_val(yyjson_obj_get(root, "hwnd"), &h) != 0 || !yyjson_is_uint(cv)) {
            res = make_ui_error("menu_cmd requires valid hwnd and integer cmd_id");
        } else if (is_self_window(h)) {
            res = make_ui_error("win32_ui cannot target NTcode's own windows");
        } else {
            PostMessageW(h, WM_COMMAND, MAKEWPARAM((WORD)yyjson_get_uint(cv), 0), 0);
            res = ok_action_json("menu_cmd", h);
        }
    } else if (strcmp(action, "click") == 0) {
        HWND h = NULL;
        if (parse_hwnd_val(yyjson_obj_get(root, "hwnd"), &h) != 0) {
            res = make_ui_error("click requires valid hwnd");
        } else if (is_self_window(h)) {
            res = make_ui_error("win32_ui cannot target NTcode's own windows");
        } else {
            char cls[64];
            get_win_class_u8(h, cls, sizeof(cls));
            if (nt_stricmp(cls, "Button") == 0) {
                PostMessageW(h, BM_CLICK, 0, 0);
            } else {
                RECT rc;
                GetClientRect(h, &rc);
                LPARAM lp = MAKELPARAM((rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2);
                PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, lp);
                PostMessageW(h, WM_LBUTTONUP, 0, lp);
            }
            res = ok_action_json("click", h);
        }
    } else if (strcmp(action, "set_text") == 0) {
        HWND h = NULL;
        yyjson_val *tv = yyjson_obj_get(root, "text");
        if (parse_hwnd_val(yyjson_obj_get(root, "hwnd"), &h) != 0 || !yyjson_is_str(tv)) {
            res = make_ui_error("set_text requires valid hwnd and string text");
        } else if (is_self_window(h)) {
            res = make_ui_error("win32_ui cannot target NTcode's own windows");
        } else {
            wchar_t *wt = nt_utf8_to_utf16(yyjson_get_str(tv));
            DWORD_PTR out_res = 0;
            BOOL ok = wt && SendMessageTimeoutW(h, WM_SETTEXT, 0, (LPARAM)wt,
                                                SMTO_ABORTIFHUNG, UI_MSG_TIMEOUT_MS, &out_res);
            free(wt);
            res = ok ? ok_action_json("set_text", h) : make_ui_error("WM_SETTEXT failed or window hung");
        }
    } else if (strcmp(action, "focus") == 0) {
        HWND h = NULL;
        if (parse_hwnd_val(yyjson_obj_get(root, "hwnd"), &h) != 0) {
            res = make_ui_error("focus requires valid hwnd");
        } else if (is_self_window(h)) {
            res = make_ui_error("win32_ui cannot target NTcode's own windows");
        } else {
            if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
            res = ok_action_json("focus", h);
        }
    } else if (strcmp(action, "close") == 0) {
        HWND h = NULL;
        if (parse_hwnd_val(yyjson_obj_get(root, "hwnd"), &h) != 0) {
            res = make_ui_error("close requires valid hwnd");
        } else if (is_self_window(h)) {
            res = make_ui_error("win32_ui cannot target NTcode's own windows");
        } else {
            PostMessageW(h, WM_CLOSE, 0, 0);
            res = ok_action_json("close", h);
        }
    } else {
        res = make_ui_error("unknown win32_ui action");
    }

    yyjson_doc_free(doc);
    return res;
}
