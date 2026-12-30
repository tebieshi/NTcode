#include "tools/a11y_tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <oleacc.h>
#include <uiautomation.h>

#include "core/sec.h"
#include "core/strbuf.h"
#include "platform/utf.h"
#include "yyjson.h"

/* Local GUIDs so we never statically link oleacc.dll or uiautomationcore.dll. */
static const GUID NT_IID_IAccessible =
    { 0x618736e0u, 0x3c3du, 0x11cfu, { 0x81u, 0x0cu, 0x00u, 0xaau, 0x00u, 0x38u, 0x9bu, 0x71u } };
static const GUID NT_CLSID_CUIAutomation =
    { 0xff48dba4u, 0x60efu, 0x4201u, { 0xaau, 0x87u, 0x54u, 0x10u, 0x3eu, 0xefu, 0x59u, 0x4eu } };
static const GUID NT_IID_IUIAutomation =
    { 0x30cbe57du, 0xd9d0u, 0x452au, { 0xabu, 0x13u, 0x7au, 0xc5u, 0xacu, 0x48u, 0x25u, 0xeeu } };

typedef HRESULT (WINAPI *PFN_AccessibleObjectFromWindow)(HWND, DWORD, REFIID, void **);
typedef HRESULT (WINAPI *PFN_AccessibleChildren)(IAccessible *, LONG, LONG, VARIANT *, LONG *);

static char *make_a11y_error(const char *msg) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    yyjson_mut_obj_add_str(doc, root, "error", msg ? msg : "a11y_tree error");
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

static HWND resolve_target_hwnd(yyjson_val *root) {
    yyjson_val *hv = yyjson_obj_get(root, "hwnd");
    if (hv) {
        uintptr_t raw = 0;
        if (yyjson_is_uint(hv)) {
            raw = (uintptr_t)yyjson_get_uint(hv);
        } else if (yyjson_is_str(hv)) {
            const char *s = yyjson_get_str(hv);
            if (s && *s) {
                char *endp = NULL;
                unsigned long long p = strtoull(s, &endp, 0);
                if (endp != s) raw = (uintptr_t)p;
            }
        }
        HWND h = (HWND)raw;
        if (h && IsWindow(h)) return h;
        return NULL;
    }
    HWND fg = GetForegroundWindow();
    return (fg && IsWindow(fg)) ? fg : GetDesktopWindow();
}

/* --- MSAA (oleacc.dll, Win2K SP4+) --- */

static const char *msaa_role_name(LONG role) {
    switch (role) {
        case ROLE_SYSTEM_TITLEBAR:        return "titlebar";
        case ROLE_SYSTEM_MENUBAR:         return "menubar";
        case ROLE_SYSTEM_SCROLLBAR:       return "scrollbar";
        case ROLE_SYSTEM_MENUITEM:        return "menu_item";
        case ROLE_SYSTEM_WINDOW:          return "window";
        case ROLE_SYSTEM_CLIENT:          return "client";
        case ROLE_SYSTEM_MENUPOPUP:       return "menu_popup";
        case ROLE_SYSTEM_TOOLTIP:         return "tooltip";
        case ROLE_SYSTEM_APPLICATION:     return "application";
        case ROLE_SYSTEM_DOCUMENT:        return "document";
        case ROLE_SYSTEM_PANE:            return "pane";
        case ROLE_SYSTEM_DIALOG:          return "dialog";
        case ROLE_SYSTEM_TOOLBAR:         return "toolbar";
        case ROLE_SYSTEM_STATUSBAR:       return "statusbar";
        case ROLE_SYSTEM_TABLE:           return "table";
        case ROLE_SYSTEM_LIST:            return "list";
        case ROLE_SYSTEM_LISTITEM:        return "list_item";
        case ROLE_SYSTEM_OUTLINE:         return "tree";
        case ROLE_SYSTEM_OUTLINEITEM:     return "tree_item";
        case ROLE_SYSTEM_PAGETAB:         return "tab";
        case ROLE_SYSTEM_PAGETABLIST:     return "tab_list";
        case ROLE_SYSTEM_STATICTEXT:      return "static_text";
        case ROLE_SYSTEM_TEXT:            return "text";
        case ROLE_SYSTEM_PUSHBUTTON:      return "push_button";
        case ROLE_SYSTEM_CHECKBUTTON:     return "check_button";
        case ROLE_SYSTEM_RADIOBUTTON:     return "radio_button";
        case ROLE_SYSTEM_COMBOBOX:        return "combo_box";
        case ROLE_SYSTEM_LINK:            return "link";
        case ROLE_SYSTEM_PROGRESSBAR:     return "progress_bar";
        case ROLE_SYSTEM_SLIDER:          return "slider";
        case ROLE_SYSTEM_SEPARATOR:       return "separator";
        case ROLE_SYSTEM_GRAPHIC:         return "graphic";
        default:                          return "object";
    }
}

struct MsaaWalkCtx {
    PFN_AccessibleChildren pChildren;
    int max_depth;
    int max_nodes;
    int include_invisible;
    int count;
    int truncated;
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
};

static void msaa_walk(IAccessible *acc, VARIANT child_id, int depth, MsaaWalkCtx *ctx) {
    if (!acc || ctx->truncated) return;
    if (ctx->count >= ctx->max_nodes) {
        ctx->truncated = 1;
        return;
    }

    LONG state = 0;
    VARIANT vstate;
    VariantInit(&vstate);
    if (SUCCEEDED(acc->get_accState(child_id, &vstate)) && vstate.vt == VT_I4) {
        state = vstate.lVal;
    }
    VariantClear(&vstate);

    int is_invisible = ((state & STATE_SYSTEM_INVISIBLE) != 0);
    if (is_invisible && !ctx->include_invisible && depth > 0) {
        return;
    }

    BSTR bname = NULL, bval = NULL;
    acc->get_accName(child_id, &bname);
    acc->get_accValue(child_id, &bval);
    char *name_u = bname ? nt_utf16_to_utf8(bname) : NULL;
    char *val_u = bval ? nt_utf16_to_utf8(bval) : NULL;
    if (bname) SysFreeString(bname);
    if (bval) SysFreeString(bval);

    VARIANT vrole;
    VariantInit(&vrole);
    LONG role_id = 0;
    const char *role_str = "object";
    if (SUCCEEDED(acc->get_accRole(child_id, &vrole))) {
        if (vrole.vt == VT_I4) {
            role_id = vrole.lVal;
            role_str = msaa_role_name(role_id);
        }
    }
    VariantClear(&vrole);

    LONG lx = 0, ly = 0, lw = 0, lh = 0;
    acc->accLocation(&lx, &ly, &lw, &lh, child_id);

    yyjson_mut_val *node = yyjson_mut_obj(ctx->doc);
    yyjson_mut_obj_add_int(ctx->doc, node, "depth", depth);
    yyjson_mut_obj_add_str(ctx->doc, node, "role", role_str);
    yyjson_mut_obj_add_strcpy(ctx->doc, node, "name", name_u ? name_u : "");
    if (val_u && *val_u) {
        size_t vl = strlen(val_u);
        if (vl > 200) vl = 200;
        yyjson_mut_obj_add_strncpy(ctx->doc, node, "value", val_u, vl);
    }
    yyjson_mut_obj_add_bool(ctx->doc, node, "visible", !is_invisible);
    yyjson_mut_obj_add_bool(ctx->doc, node, "enabled", (state & STATE_SYSTEM_UNAVAILABLE) == 0);
    if (state & STATE_SYSTEM_FOCUSED) yyjson_mut_obj_add_bool(ctx->doc, node, "focused", true);
    if (state & STATE_SYSTEM_CHECKED) yyjson_mut_obj_add_bool(ctx->doc, node, "checked", true);
    if (state & STATE_SYSTEM_SELECTED) yyjson_mut_obj_add_bool(ctx->doc, node, "selected", true);

    yyjson_mut_val *rc = yyjson_mut_obj(ctx->doc);
    yyjson_mut_obj_add_int(ctx->doc, rc, "x", lx);
    yyjson_mut_obj_add_int(ctx->doc, rc, "y", ly);
    yyjson_mut_obj_add_int(ctx->doc, rc, "w", lw);
    yyjson_mut_obj_add_int(ctx->doc, rc, "h", lh);
    yyjson_mut_obj_add_val(ctx->doc, node, "rect", rc);

    yyjson_mut_arr_append(ctx->arr, node);
    ++ctx->count;
    free(name_u);
    free(val_u);

    /* Only recurse into full child IAccessible objects (not simple CHILDID leaves). */
    if (child_id.vt != VT_I4 || child_id.lVal != CHILDID_SELF || depth >= ctx->max_depth) {
        return;
    }

    LONG child_count = 0;
    if (FAILED(acc->get_accChildCount(&child_count)) || child_count <= 0) return;
    if (child_count > 100) child_count = 100;

    VARIANT *children = (VARIANT *)calloc((size_t)child_count, sizeof(VARIANT));
    if (!children) return;
    LONG obtained = 0;
    if (SUCCEEDED(ctx->pChildren(acc, 0, child_count, children, &obtained))) {
        for (LONG i = 0; i < obtained; ++i) {
            if (!ctx->truncated) {
                if (children[i].vt == VT_DISPATCH && children[i].pdispVal) {
                    IAccessible *cacc = NULL;
                    if (SUCCEEDED(children[i].pdispVal->QueryInterface(NT_IID_IAccessible, (void **)&cacc)) && cacc) {
                        VARIANT self;
                        VariantInit(&self);
                        self.vt = VT_I4;
                        self.lVal = CHILDID_SELF;
                        msaa_walk(cacc, self, depth + 1, ctx);
                        cacc->Release();
                    }
                } else if (children[i].vt == VT_I4) {
                    msaa_walk(acc, children[i], depth + 1, ctx);
                }
            }
            VariantClear(&children[i]);
        }
    }
    free(children);
}

static char *run_msaa(HWND hwnd, int max_depth, int max_nodes, int include_invisible) {
    HMODULE oleacc = nt_sec_load_system_dll(L"oleacc.dll");
    if (!oleacc) return make_a11y_error("failed to load oleacc.dll");

    PFN_AccessibleObjectFromWindow pFromWin =
        (PFN_AccessibleObjectFromWindow)(void *)GetProcAddress(oleacc, "AccessibleObjectFromWindow");
    PFN_AccessibleChildren pChildren =
        (PFN_AccessibleChildren)(void *)GetProcAddress(oleacc, "AccessibleChildren");
    if (!pFromWin || !pChildren) {
        FreeLibrary(oleacc);
        return make_a11y_error("oleacc.dll missing AccessibleObjectFromWindow/AccessibleChildren");
    }

    IAccessible *root_acc = NULL;
    HRESULT hr = pFromWin(hwnd, (DWORD)OBJID_WINDOW, NT_IID_IAccessible, (void **)&root_acc);
    if (FAILED(hr) || !root_acc) {
        FreeLibrary(oleacc);
        return make_a11y_error("AccessibleObjectFromWindow failed");
    }

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);

    MsaaWalkCtx ctx;
    ctx.pChildren = pChildren;
    ctx.max_depth = max_depth;
    ctx.max_nodes = max_nodes;
    ctx.include_invisible = include_invisible;
    ctx.count = 0;
    ctx.truncated = 0;
    ctx.doc = doc;
    ctx.arr = arr;

    VARIANT self;
    VariantInit(&self);
    self.vt = VT_I4;
    self.lVal = CHILDID_SELF;
    msaa_walk(root_acc, self, 0, &ctx);

    root_acc->Release();
    FreeLibrary(oleacc);

    char hbuf[24];
    snprintf(hbuf, sizeof(hbuf), "0x%lx", (unsigned long)(uintptr_t)hwnd);
    yyjson_mut_obj_add_bool(doc, root, "ok", true);
    yyjson_mut_obj_add_str(doc, root, "backend", "msaa");
    yyjson_mut_obj_add_strcpy(doc, root, "hwnd", hbuf);
    yyjson_mut_obj_add_int(doc, root, "count", ctx.count);
    yyjson_mut_obj_add_bool(doc, root, "truncated", ctx.truncated != 0);
    yyjson_mut_obj_add_val(doc, root, "nodes", arr);

    char *res = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return res;
}

/* --- UIA (Win7+) --- */

static const char *uia_control_type_name(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId:      return "button";
        case UIA_CheckBoxControlTypeId:    return "checkbox";
        case UIA_ComboBoxControlTypeId:    return "combobox";
        case UIA_EditControlTypeId:        return "edit";
        case UIA_HyperlinkControlTypeId:   return "hyperlink";
        case UIA_ImageControlTypeId:       return "image";
        case UIA_ListItemControlTypeId:    return "list_item";
        case UIA_ListControlTypeId:        return "list";
        case UIA_MenuControlTypeId:        return "menu";
        case UIA_MenuBarControlTypeId:     return "menubar";
        case UIA_MenuItemControlTypeId:    return "menu_item";
        case UIA_PaneControlTypeId:        return "pane";
        case UIA_ProgressBarControlTypeId: return "progress_bar";
        case UIA_RadioButtonControlTypeId: return "radio_button";
        case UIA_ScrollBarControlTypeId:   return "scrollbar";
        case UIA_StatusBarControlTypeId:   return "statusbar";
        case UIA_TabControlTypeId:         return "tab";
        case UIA_TabItemControlTypeId:     return "tab_item";
        case UIA_TableControlTypeId:       return "table";
        case UIA_TextControlTypeId:        return "text";
        case UIA_ToolBarControlTypeId:     return "toolbar";
        case UIA_TreeControlTypeId:        return "tree";
        case UIA_TreeItemControlTypeId:    return "tree_item";
        case UIA_WindowControlTypeId:      return "window";
        case UIA_DocumentControlTypeId:    return "document";
        default:                           return "control";
    }
}

struct UiaWalkCtx {
    IUIAutomationTreeWalker *walker;
    int max_depth;
    int max_nodes;
    int include_invisible;
    int count;
    int truncated;
    yyjson_mut_doc *doc;
    yyjson_mut_val *arr;
};

static void uia_walk(IUIAutomationElement *el, int depth, UiaWalkCtx *ctx) {
    if (!el || ctx->truncated) return;
    if (ctx->count >= ctx->max_nodes) {
        ctx->truncated = 1;
        return;
    }

    BOOL offscreen = FALSE;
    el->get_CurrentIsOffscreen(&offscreen);
    if (offscreen && !ctx->include_invisible && depth > 0) return;

    BSTR bname = NULL, baid = NULL, bcls = NULL;
    el->get_CurrentName(&bname);
    el->get_CurrentAutomationId(&baid);
    el->get_CurrentClassName(&bcls);
    char *name_u = bname ? nt_utf16_to_utf8(bname) : NULL;
    char *aid_u = baid ? nt_utf16_to_utf8(baid) : NULL;
    char *cls_u = bcls ? nt_utf16_to_utf8(bcls) : NULL;
    if (bname) SysFreeString(bname);
    if (baid) SysFreeString(baid);
    if (bcls) SysFreeString(bcls);

    CONTROLTYPEID ct = 0;
    el->get_CurrentControlType(&ct);
    BOOL enabled = TRUE;
    el->get_CurrentIsEnabled(&enabled);
    RECT r;
    memset(&r, 0, sizeof(r));
    el->get_CurrentBoundingRectangle(&r);

    yyjson_mut_val *node = yyjson_mut_obj(ctx->doc);
    yyjson_mut_obj_add_int(ctx->doc, node, "depth", depth);
    yyjson_mut_obj_add_str(ctx->doc, node, "role", uia_control_type_name(ct));
    yyjson_mut_obj_add_strcpy(ctx->doc, node, "name", name_u ? name_u : "");
    if (aid_u && *aid_u) yyjson_mut_obj_add_strcpy(ctx->doc, node, "automation_id", aid_u);
    if (cls_u && *cls_u) yyjson_mut_obj_add_strcpy(ctx->doc, node, "class", cls_u);
    yyjson_mut_obj_add_bool(ctx->doc, node, "enabled", enabled != FALSE);
    yyjson_mut_obj_add_bool(ctx->doc, node, "offscreen", offscreen != FALSE);

    yyjson_mut_val *rc = yyjson_mut_obj(ctx->doc);
    yyjson_mut_obj_add_int(ctx->doc, rc, "x", r.left);
    yyjson_mut_obj_add_int(ctx->doc, rc, "y", r.top);
    yyjson_mut_obj_add_int(ctx->doc, rc, "w", r.right - r.left);
    yyjson_mut_obj_add_int(ctx->doc, rc, "h", r.bottom - r.top);
    yyjson_mut_obj_add_val(ctx->doc, node, "rect", rc);

    yyjson_mut_arr_append(ctx->arr, node);
    ++ctx->count;
    free(name_u);
    free(aid_u);
    free(cls_u);

    if (depth >= ctx->max_depth) return;

    IUIAutomationElement *child = NULL;
    if (SUCCEEDED(ctx->walker->GetFirstChildElement(el, &child)) && child) {
        while (child && !ctx->truncated) {
            uia_walk(child, depth + 1, ctx);
            IUIAutomationElement *next = NULL;
            ctx->walker->GetNextSiblingElement(child, &next);
            child->Release();
            child = next;
        }
        if (child) child->Release();
    }
}

static char *run_uia(HWND hwnd, int max_depth, int max_nodes, int include_invisible) {
    IUIAutomation *uia = NULL;
    HRESULT hr = CoCreateInstance(NT_CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
                                  NT_IID_IUIAutomation, (void **)&uia);
    if (FAILED(hr) || !uia) return NULL;

    IUIAutomationElement *el = NULL;
    hr = uia->ElementFromHandle(hwnd, &el);
    if (FAILED(hr) || !el) {
        uia->Release();
        return NULL;
    }

    IUIAutomationTreeWalker *walker = NULL;
    hr = uia->get_ControlViewWalker(&walker);
    if (FAILED(hr) || !walker) {
        el->Release();
        uia->Release();
        return NULL;
    }

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);

    UiaWalkCtx ctx;
    ctx.walker = walker;
    ctx.max_depth = max_depth;
    ctx.max_nodes = max_nodes;
    ctx.include_invisible = include_invisible;
    ctx.count = 0;
    ctx.truncated = 0;
    ctx.doc = doc;
    ctx.arr = arr;

    uia_walk(el, 0, &ctx);

    walker->Release();
    el->Release();
    uia->Release();

    char hbuf[24];
    snprintf(hbuf, sizeof(hbuf), "0x%lx", (unsigned long)(uintptr_t)hwnd);
    yyjson_mut_obj_add_bool(doc, root, "ok", true);
    yyjson_mut_obj_add_str(doc, root, "backend", "uia");
    yyjson_mut_obj_add_strcpy(doc, root, "hwnd", hbuf);
    yyjson_mut_obj_add_int(doc, root, "count", ctx.count);
    yyjson_mut_obj_add_bool(doc, root, "truncated", ctx.truncated != 0);
    yyjson_mut_obj_add_val(doc, root, "nodes", arr);

    char *res = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return res;
}

extern "C" char *nt_tool_a11y_tree(const char *args_json, const NtOsCaps *caps) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_a11y_error("invalid arguments JSON");
    yyjson_val *root = yyjson_doc_get_root(doc);

    HWND hwnd = resolve_target_hwnd(root);
    if (!hwnd) {
        yyjson_doc_free(doc);
        return make_a11y_error("invalid or missing target window");
    }

    yyjson_val *bv = yyjson_obj_get(root, "backend");
    char backend_buf[32];
    snprintf(backend_buf, sizeof(backend_buf), "%s", yyjson_is_str(bv) ? yyjson_get_str(bv) : "auto");
    yyjson_val *dv = yyjson_obj_get(root, "max_depth");
    int max_depth = (yyjson_is_int(dv) && yyjson_get_int(dv) >= 0) ? (int)yyjson_get_int(dv) : 5;
    if (max_depth > 12) max_depth = 12;
    yyjson_val *nv = yyjson_obj_get(root, "max_nodes");
    int max_nodes = (yyjson_is_int(nv) && yyjson_get_int(nv) > 0) ? (int)yyjson_get_int(nv) : 120;
    if (max_nodes > 400) max_nodes = 400;
    yyjson_val *iv = yyjson_obj_get(root, "include_invisible");
    int include_inv = yyjson_is_bool(iv) ? (yyjson_get_bool(iv) ? 1 : 0) : 0;

    yyjson_doc_free(doc);

    HRESULT hr_com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_coinit = (hr_com == S_OK || hr_com == S_FALSE) ? 1 : 0;

    char *res = NULL;
    if (nt_stricmp(backend_buf, "uia") == 0) {
        res = run_uia(hwnd, max_depth, max_nodes, include_inv);
        if (!res) res = make_a11y_error("UIA is unavailable on this OS (try backend='msaa')");
    } else if (nt_stricmp(backend_buf, "msaa") == 0) {
        res = run_msaa(hwnd, max_depth, max_nodes, include_inv);
    } else {
        if (caps && caps->has_uia) {
            res = run_uia(hwnd, max_depth, max_nodes, include_inv);
        }
        if (!res) {
            res = run_msaa(hwnd, max_depth, max_nodes, include_inv);
        }
    }

    if (did_coinit) CoUninitialize();
    return res;
}
