#include "tools/com_tools.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <oaidl.h>
#include <activscp.h>

#include "core/strbuf.h"
#include "platform/utf.h"
#include "tools/win32_ui.h"
#include "yyjson.h"

/* Some MinGW libuuid.a builds omit IID_IActiveScriptParse32; define it locally from activscp.h. */
static const GUID NT_IID_IActiveScriptParse32 =
    { 0xbb1a2ae2u, 0xa4f9u, 0x11cfu, { 0x8fu, 0x20u, 0x00u, 0x80u, 0x5fu, 0x2cu, 0xd0u, 0x64u } };

static char *make_com_error(const char *msg, HRESULT hr) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    char buf[320];
    if (hr != 0) {
        snprintf(buf, sizeof(buf), "%s (HRESULT 0x%08lx)", msg ? msg : "COM error", (unsigned long)hr);
    } else {
        snprintf(buf, sizeof(buf), "%s", msg ? msg : "COM error");
    }
    yyjson_mut_obj_add_str(doc, root, "error", buf);
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

/* --- VARTYPE formatting for ITypeInfo --- */

static const char *vt_base_name(VARTYPE vt) {
    switch (vt) {
        case VT_EMPTY:    return "empty";
        case VT_NULL:     return "null";
        case VT_I2:       return "short";
        case VT_I4:       return "long";
        case VT_R4:       return "float";
        case VT_R8:       return "double";
        case VT_CY:       return "currency";
        case VT_DATE:     return "date";
        case VT_BSTR:     return "string";
        case VT_DISPATCH: return "IDispatch";
        case VT_ERROR:    return "HRESULT";
        case VT_BOOL:     return "bool";
        case VT_VARIANT:  return "variant";
        case VT_UNKNOWN:  return "IUnknown";
        case VT_I1:       return "char";
        case VT_UI1:      return "byte";
        case VT_UI2:      return "ushort";
        case VT_UI4:      return "ulong";
        case VT_I8:       return "int64";
        case VT_UI8:      return "uint64";
        case VT_INT:      return "int";
        case VT_UINT:     return "uint";
        case VT_VOID:     return "void";
        case VT_HRESULT:  return "HRESULT";
        default:          return "any";
    }
}

static void format_typedesc(ITypeInfo *ti, const TYPEDESC *td, NtStrBuf *out, int depth) {
    if (!td || depth > 4) {
        nt_sb_append_str(out, "any");
        return;
    }
    if (td->vt == VT_PTR && td->lptdesc) {
        format_typedesc(ti, td->lptdesc, out, depth + 1);
        return;
    }
    if (td->vt == VT_SAFEARRAY && td->lptdesc) {
        nt_sb_append_str(out, "array<");
        format_typedesc(ti, td->lptdesc, out, depth + 1);
        nt_sb_append_char(out, '>');
        return;
    }
    if (td->vt == VT_USERDEFINED && ti) {
        ITypeInfo *ref = NULL;
        if (SUCCEEDED(ti->GetRefTypeInfo(td->hreftype, &ref)) && ref) {
            BSTR bname = NULL;
            if (SUCCEEDED(ref->GetDocumentation(MEMBERID_NIL, &bname, NULL, NULL, NULL)) && bname) {
                char *u = nt_utf16_to_utf8(bname);
                nt_sb_append_str(out, u ? u : "object");
                free(u);
                SysFreeString(bname);
                ref->Release();
                return;
            }
            ref->Release();
        }
        nt_sb_append_str(out, "object");
        return;
    }
    nt_sb_append_str(out, vt_base_name(td->vt));
}

static int ci_substr(const char *hay, const char *needle) {
    if (!needle || !*needle) return 1;
    if (!hay) return 0;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        if (nt_strnicmp(p, needle, nl) == 0) return 1;
    }
    return 0;
}

/* --- Non-invasive TypeLib lookup via HKCR\CLSID\{...}\TypeLib --- */

static HRESULT load_typeinfo_from_registry(const CLSID &clsid, ITypeInfo **ti_out) {
    *ti_out = NULL;
    wchar_t wclsid[64];
    if (StringFromGUID2(clsid, wclsid, 64) <= 0) return E_FAIL;

    wchar_t key_path[256];
    swprintf(key_path, 256, L"CLSID\\%ls\\TypeLib", wclsid);

    HKEY hk = NULL;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key_path, 0, KEY_READ, &hk) != ERROR_SUCCESS) {
        return E_FAIL;
    }
    wchar_t wlibid[64];
    memset(wlibid, 0, sizeof(wlibid));
    DWORD sz = (DWORD)((64 - 1) * sizeof(wchar_t));
    LONG rc = RegQueryValueExW(hk, NULL, NULL, NULL, (BYTE *)wlibid, &sz);
    RegCloseKey(hk);
    if (rc != ERROR_SUCCESS) return E_FAIL;

    GUID libid;
    if (FAILED(CLSIDFromString(wlibid, &libid))) return E_FAIL;

    swprintf(key_path, 256, L"CLSID\\%ls\\Version", wclsid);
    WORD maj = 1, min = 0;
    int got_ver = 0;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key_path, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        wchar_t wver[32];
        memset(wver, 0, sizeof(wver));
        DWORD vsz = (DWORD)((32 - 1) * sizeof(wchar_t));
        if (RegQueryValueExW(hk, NULL, NULL, NULL, (BYTE *)wver, &vsz) == ERROR_SUCCESS) {
            unsigned um = 0, un = 0;
            if (swscanf(wver, L"%u.%u", &um, &un) >= 1) {
                maj = (WORD)um;
                min = (WORD)un;
                got_ver = 1;
            }
        }
        RegCloseKey(hk);
    }

    ITypeLib *tl = NULL;
    HRESULT hr = E_FAIL;
    if (got_ver) {
        hr = LoadRegTypeLib(libid, maj, min, LOCALE_USER_DEFAULT, &tl);
    }
    if (FAILED(hr)) {
        /* Try latest registered version under HKCR\TypeLib\{libid}. */
        swprintf(key_path, 256, L"TypeLib\\%ls", wlibid);
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key_path, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
            wchar_t vname[32];
            for (DWORD i = 0; i < 16; ++i) {
                DWORD vn = 32;
                if (RegEnumKeyExW(hk, i, vname, &vn, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
                unsigned um = 0, un = 0;
                if (swscanf(vname, L"%x.%x", &um, &un) >= 1) {
                    if (SUCCEEDED(LoadRegTypeLib(libid, (WORD)um, (WORD)un, LOCALE_USER_DEFAULT, &tl))) {
                        hr = S_OK;
                        break;
                    }
                }
            }
            RegCloseKey(hk);
        }
    }
    if (FAILED(hr) || !tl) return E_FAIL;

    /* Prefer coclass's default dispatch interface if present. */
    ITypeInfo *coclass = NULL;
    if (SUCCEEDED(tl->GetTypeInfoOfGuid(clsid, &coclass)) && coclass) {
        TYPEATTR *ta = NULL;
        if (SUCCEEDED(coclass->GetTypeAttr(&ta)) && ta) {
            for (UINT i = 0; i < ta->cImplTypes; ++i) {
                INT flags = 0;
                if (SUCCEEDED(coclass->GetImplTypeFlags(i, &flags)) &&
                    (flags & IMPLTYPEFLAG_FDEFAULT) && !(flags & IMPLTYPEFLAG_FSOURCE)) {
                    HREFTYPE hrt = 0;
                    if (SUCCEEDED(coclass->GetRefTypeOfImplType(i, &hrt))) {
                        ITypeInfo *iface = NULL;
                        if (SUCCEEDED(coclass->GetRefTypeInfo(hrt, &iface)) && iface) {
                            *ti_out = iface;
                            break;
                        }
                    }
                }
            }
            coclass->ReleaseTypeAttr(ta);
        }
        coclass->Release();
    }

    tl->Release();
    return (*ti_out != NULL) ? S_OK : E_FAIL;
}

/* --- ROT listing --- */

static char *inspect_rot(const char *filter) {
    IRunningObjectTable *rot = NULL;
    HRESULT hr = GetRunningObjectTable(0, &rot);
    if (FAILED(hr) || !rot) return make_com_error("GetRunningObjectTable failed", hr);

    IEnumMoniker *enm = NULL;
    hr = rot->EnumRunning(&enm);
    if (FAILED(hr) || !enm) {
        rot->Release();
        return make_com_error("ROT EnumRunning failed", hr);
    }

    IBindCtx *bc = NULL;
    CreateBindCtx(0, &bc);

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);

    int count = 0;
    IMoniker *mk = NULL;
    ULONG fetched = 0;
    while (count < 100 && enm->Next(1, &mk, &fetched) == S_OK && fetched == 1) {
        LPOLESTR wname = NULL;
        if (bc && SUCCEEDED(mk->GetDisplayName(bc, NULL, &wname)) && wname) {
            char *u = nt_utf16_to_utf8(wname);
            if (u && (!filter || !*filter || ci_substr(u, filter))) {
                yyjson_mut_arr_append(arr, yyjson_mut_strcpy(doc, u));
                ++count;
            }
            free(u);
            CoTaskMemFree(wname);
        }
        mk->Release();
    }

    if (bc) bc->Release();
    enm->Release();
    rot->Release();

    yyjson_mut_obj_add_bool(doc, root, "ok", true);
    yyjson_mut_obj_add_str(doc, root, "target", "ROT");
    yyjson_mut_obj_add_int(doc, root, "count", count);
    yyjson_mut_obj_add_val(doc, root, "monikers", arr);
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

/* --- com_inspect --- */

static const char *invkind_str(INVOKEKIND k) {
    switch (k) {
        case INVOKE_FUNC:           return "method";
        case INVOKE_PROPERTYGET:    return "prop_get";
        case INVOKE_PROPERTYPUT:    return "prop_put";
        case INVOKE_PROPERTYPUTREF: return "prop_putref";
        default:                    return "member";
    }
}

extern "C" char *nt_tool_com_inspect(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_com_error("invalid arguments JSON", 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *tv = yyjson_obj_get(root, "target");
    if (!yyjson_is_str(tv)) {
        yyjson_doc_free(doc);
        return make_com_error("missing required string parameter: target (ProgID or 'ROT')", 0);
    }
    const char *target = yyjson_get_str(tv);
    yyjson_val *fv = yyjson_obj_get(root, "member");
    const char *member_filter = yyjson_is_str(fv) ? yyjson_get_str(fv) : NULL;
    yyjson_val *mv = yyjson_obj_get(root, "max_members");
    int max_members = (yyjson_is_int(mv) && yyjson_get_int(mv) > 0) ? (int)yyjson_get_int(mv) : 80;
    if (max_members > 250) max_members = 250;

    HRESULT hr_com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_coinit = (hr_com == S_OK || hr_com == S_FALSE) ? 1 : 0;

    if (nt_stricmp(target, "ROT") == 0) {
        char *res = inspect_rot(member_filter);
        if (did_coinit) CoUninitialize();
        yyjson_doc_free(doc);
        return res;
    }

    wchar_t *wprog = nt_utf8_to_utf16(target);
    CLSID clsid;
    HRESULT hr = wprog ? CLSIDFromProgID(wprog, &clsid) : E_INVALIDARG;
    free(wprog);
    if (FAILED(hr)) {
        if (did_coinit) CoUninitialize();
        yyjson_doc_free(doc);
        return make_com_error("CLSIDFromProgID failed (unknown ProgID)", hr);
    }

    const char *source = "typelib";
    ITypeInfo *ti = NULL;
    hr = load_typeinfo_from_registry(clsid, &ti);

    if (FAILED(hr) || !ti) {
        /* Fallback: try running instance first, then CoCreateInstance. */
        IUnknown *unk = NULL;
        if (SUCCEEDED(GetActiveObject(clsid, NULL, &unk)) && unk) {
            IDispatch *disp = NULL;
            if (SUCCEEDED(unk->QueryInterface(IID_IDispatch, (void **)&disp)) && disp) {
                if (SUCCEEDED(disp->GetTypeInfo(0, LOCALE_USER_DEFAULT, &ti))) {
                    source = "active_object";
                }
                disp->Release();
            }
            unk->Release();
        }
    }
    if (!ti) {
        IDispatch *disp = NULL;
        if (SUCCEEDED(CoCreateInstance(clsid, NULL, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                       IID_IDispatch, (void **)&disp)) && disp) {
            if (SUCCEEDED(disp->GetTypeInfo(0, LOCALE_USER_DEFAULT, &ti))) {
                source = "cocreateinstance";
            }
            disp->Release();
        }
    }

    if (!ti) {
        if (did_coinit) CoUninitialize();
        yyjson_doc_free(doc);
        return make_com_error("could not obtain ITypeInfo for ProgID", E_NOINTERFACE);
    }

    TYPEATTR *ta = NULL;
    hr = ti->GetTypeAttr(&ta);
    if (FAILED(hr) || !ta) {
        ti->Release();
        if (did_coinit) CoUninitialize();
        yyjson_doc_free(doc);
        return make_com_error("GetTypeAttr failed", hr);
    }

    BSTR if_name = NULL, if_doc = NULL;
    ti->GetDocumentation(MEMBERID_NIL, &if_name, &if_doc, NULL, NULL);
    char *if_name_u = if_name ? nt_utf16_to_utf8(if_name) : NULL;
    char *if_doc_u = if_doc ? nt_utf16_to_utf8(if_doc) : NULL;
    if (if_name) SysFreeString(if_name);
    if (if_doc) SysFreeString(if_doc);

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);
    yyjson_mut_val *members = yyjson_mut_arr(mdoc);

    int emitted = 0;
    int truncated = 0;

    for (UINT i = 0; i < ta->cFuncs; ++i) {
        FUNCDESC *fd = NULL;
        if (FAILED(ti->GetFuncDesc(i, &fd)) || !fd) continue;

        BSTR names[16];
        memset(names, 0, sizeof(names));
        UINT nc = 0;
        ti->GetNames(fd->memid, names, 16, &nc);

        char *mname = (nc > 0 && names[0]) ? nt_utf16_to_utf8(names[0]) : NULL;
        if (mname && (!member_filter || !*member_filter || ci_substr(mname, member_filter))) {
            if (emitted >= max_members) {
                truncated = 1;
            } else {
                NtStrBuf sig;
                nt_sb_init(&sig);
                format_typedesc(ti, &fd->elemdescFunc.tdesc, &sig, 0);
                nt_sb_appendf(&sig, " %s(", mname);
                for (SHORT p = 0; p < fd->cParams; ++p) {
                    if (p > 0) nt_sb_append_str(&sig, ", ");
                    format_typedesc(ti, &fd->lprgelemdescParam[p].tdesc, &sig, 0);
                    if ((UINT)(p + 1) < nc && names[p + 1]) {
                        char *pn = nt_utf16_to_utf8(names[p + 1]);
                        if (pn) {
                            nt_sb_appendf(&sig, " %s", pn);
                            free(pn);
                        }
                    }
                }
                nt_sb_append_char(&sig, ')');

                BSTR bdoc = NULL;
                ti->GetDocumentation(fd->memid, NULL, &bdoc, NULL, NULL);
                char *udoc = bdoc ? nt_utf16_to_utf8(bdoc) : NULL;
                if (bdoc) SysFreeString(bdoc);

                yyjson_mut_val *mo = yyjson_mut_obj(mdoc);
                yyjson_mut_obj_add_strcpy(mdoc, mo, "name", mname);
                yyjson_mut_obj_add_str(mdoc, mo, "kind", invkind_str(fd->invkind));
                yyjson_mut_obj_add_strcpy(mdoc, mo, "sig", sig.data ? sig.data : "");
                if (udoc && *udoc) yyjson_mut_obj_add_strcpy(mdoc, mo, "doc", udoc);
                yyjson_mut_arr_append(members, mo);

                free(udoc);
                nt_sb_free(&sig);
                ++emitted;
            }
        }

        free(mname);
        for (UINT k = 0; k < nc; ++k) {
            if (names[k]) SysFreeString(names[k]);
        }
        ti->ReleaseFuncDesc(fd);
        if (truncated) break;
    }

    ti->ReleaseTypeAttr(ta);
    ti->Release();
    if (did_coinit) CoUninitialize();

    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", true);
    yyjson_mut_obj_add_str(mdoc, mroot, "target", target);
    yyjson_mut_obj_add_str(mdoc, mroot, "source", source);
    yyjson_mut_obj_add_strcpy(mdoc, mroot, "interface", if_name_u ? if_name_u : "");
    if (if_doc_u && *if_doc_u) yyjson_mut_obj_add_strcpy(mdoc, mroot, "doc", if_doc_u);
    yyjson_mut_obj_add_int(mdoc, mroot, "count", emitted);
    yyjson_mut_obj_add_bool(mdoc, mroot, "truncated", truncated != 0);
    yyjson_mut_obj_add_val(mdoc, mroot, "members", members);

    free(if_name_u);
    free(if_doc_u);
    char *out = yyjson_mut_write(mdoc, 0, NULL);
    yyjson_mut_doc_free(mdoc);
    yyjson_doc_free(doc);
    return out;
}

/* --- Tier 1 ActiveScript host (IActiveScriptSite + NT host IDispatch) --- */

struct ComEvalState {
    volatile LONG refs;
    const char *script;
    const char *language;
    CRITICAL_SECTION lock;
    NtStrBuf output;
    int has_error;
    char error_msg[512];
    ULONG err_line;
    LONG err_col;
    HRESULT hr_final;
    volatile LONG running;
    IActiveScript *volatile active_script;
    HANDLE done_event;
};

static void com_eval_state_release(ComEvalState *st) {
    if (!st) return;
    if (InterlockedDecrement(&st->refs) == 0) {
        if (st->done_event) CloseHandle(st->done_event);
        nt_sb_free(&st->output);
        DeleteCriticalSection(&st->lock);
        free((void *)st->script);
        free((void *)st->language);
        free(st);
    }
}

static void eval_append_output(ComEvalState *st, const char *s) {
    if (!st || !s) return;
    EnterCriticalSection(&st->lock);
    if (st->output.len < 32768u) {
        size_t sl = strlen(s);
        if (st->output.len + sl > 32768u) sl = 32768u - st->output.len;
        nt_sb_append(&st->output, s, sl);
        nt_sb_append_char(&st->output, '\n');
    }
    LeaveCriticalSection(&st->lock);
}

/* Minimal IDispatch exposing NT.print(msg) and NT.sleep(ms) to scripts. */
class NtHostDispatch : public IDispatch {
public:
    LONG refs;
    ComEvalState *state;

    void init(ComEvalState *st) {
        refs = 1;
        state = st;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDispatch)) {
            *ppv = static_cast<IDispatch *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() { return (ULONG)InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() { return (ULONG)InterlockedDecrement(&refs); }

    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT *pct) { if (pct) *pct = 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo **) { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR *rgszNames, UINT cNames, LCID, DISPID *rgDispId) {
        if (!rgszNames || !rgDispId || cNames == 0) return E_INVALIDARG;
        if (_wcsicmp(rgszNames[0], L"print") == 0) { rgDispId[0] = 1; return S_OK; }
        if (_wcsicmp(rgszNames[0], L"sleep") == 0) { rgDispId[0] = 2; return S_OK; }
        return DISP_E_UNKNOWNNAME;
    }

    HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD, DISPPARAMS *params,
                                     VARIANT *result, EXCEPINFO *, UINT *) {
        if (result) VariantInit(result);
        if (id == 1) {
            if (params && params->cArgs > 0) {
                VARIANT tmp;
                VariantInit(&tmp);
                if (SUCCEEDED(VariantChangeType(&tmp, &params->rgvarg[params->cArgs - 1], 0, VT_BSTR)) && tmp.bstrVal) {
                    char *u = nt_utf16_to_utf8(tmp.bstrVal);
                    if (u) {
                        eval_append_output(state, u);
                        free(u);
                    }
                }
                VariantClear(&tmp);
            } else {
                eval_append_output(state, "");
            }
            return S_OK;
        }
        if (id == 2) {
            if (params && params->cArgs > 0) {
                VARIANT tmp;
                VariantInit(&tmp);
                if (SUCCEEDED(VariantChangeType(&tmp, &params->rgvarg[params->cArgs - 1], 0, VT_UI4))) {
                    DWORD ms = tmp.ulVal;
                    if (ms > 10000u) ms = 10000u;
                    Sleep(ms);
                }
                VariantClear(&tmp);
            }
            return S_OK;
        }
        return DISP_E_MEMBERNOTFOUND;
    }
};

class NtScriptSite : public IActiveScriptSite {
public:
    LONG refs;
    ComEvalState *state;
    NtHostDispatch *host;

    void init(ComEvalState *st, NtHostDispatch *h) {
        refs = 1;
        state = st;
        host = h;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IActiveScriptSite)) {
            *ppv = static_cast<IActiveScriptSite *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() { return (ULONG)InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() { return (ULONG)InterlockedDecrement(&refs); }

    HRESULT STDMETHODCALLTYPE GetLCID(LCID *plcid) { if (plcid) *plcid = LOCALE_USER_DEFAULT; return S_OK; }

    HRESULT STDMETHODCALLTYPE GetItemInfo(LPCOLESTR pstrName, DWORD mask, IUnknown **ppiunkItem, ITypeInfo **ppti) {
        if (ppti) *ppti = NULL;
        if (ppiunkItem) *ppiunkItem = NULL;
        if (pstrName && _wcsicmp(pstrName, L"NT") == 0 && (mask & SCRIPTINFO_IUNKNOWN) && ppiunkItem) {
            *ppiunkItem = static_cast<IDispatch *>(host);
            host->AddRef();
            return S_OK;
        }
        return TYPE_E_ELEMENTNOTFOUND;
    }

    HRESULT STDMETHODCALLTYPE GetDocVersionString(BSTR *pbstr) {
        if (pbstr) *pbstr = SysAllocString(L"1.0");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnScriptTerminate(const VARIANT *, const EXCEPINFO *) { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnStateChange(SCRIPTSTATE) { return S_OK; }

    HRESULT STDMETHODCALLTYPE OnScriptError(IActiveScriptError *err) {
        if (!err || !state) return S_OK;
        EnterCriticalSection(&state->lock);
        state->has_error = 1;
        EXCEPINFO ei;
        memset(&ei, 0, sizeof(ei));
        if (SUCCEEDED(err->GetExceptionInfo(&ei))) {
            char *u = ei.bstrDescription ? nt_utf16_to_utf8(ei.bstrDescription) : NULL;
            snprintf(state->error_msg, sizeof(state->error_msg), "%s",
                     (u && *u) ? u : "script runtime error");
            free(u);
            if (ei.bstrSource) SysFreeString(ei.bstrSource);
            if (ei.bstrDescription) SysFreeString(ei.bstrDescription);
            if (ei.bstrHelpFile) SysFreeString(ei.bstrHelpFile);
        }
        DWORD ctx = 0;
        ULONG line = 0;
        LONG col = 0;
        if (SUCCEEDED(err->GetSourcePosition(&ctx, &line, &col))) {
            state->err_line = line + 1;
            state->err_col = col + 1;
        }
        LeaveCriticalSection(&state->lock);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnEnterScript() { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnLeaveScript() { return S_OK; }
};

static DWORD WINAPI com_eval_thread(LPVOID param) {
    ComEvalState *st = (ComEvalState *)param;
    InterlockedExchange(&st->running, 1);

    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_coinit = (hr == S_OK || hr == S_FALSE) ? 1 : 0;

    const wchar_t *progid = (nt_stricmp(st->language, "vbscript") == 0) ? L"VBScript" : L"JScript";
    CLSID clsid;
    IActiveScript *as = NULL;
    IActiveScriptParse32 *parser = NULL;
    NtHostDispatch host;
    NtScriptSite site;
    wchar_t *wscript = NULL;

    hr = CLSIDFromProgID(progid, &clsid);
    if (FAILED(hr)) {
        st->hr_final = hr;
        st->has_error = 1;
        snprintf(st->error_msg, sizeof(st->error_msg), "script engine not found");
        goto done;
    }

    hr = CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER, IID_IActiveScript, (void **)&as);
    if (FAILED(hr) || !as) {
        st->hr_final = hr;
        st->has_error = 1;
        snprintf(st->error_msg, sizeof(st->error_msg), "CoCreateInstance(IActiveScript) failed");
        goto done;
    }

    hr = as->QueryInterface(NT_IID_IActiveScriptParse32, (void **)&parser);
    if (FAILED(hr) || !parser) {
        as->Release();
        st->hr_final = hr;
        st->has_error = 1;
        snprintf(st->error_msg, sizeof(st->error_msg), "QueryInterface(IActiveScriptParse32) failed");
        goto done;
    }

    host.init(st);
    site.init(st, &host);

    EnterCriticalSection(&st->lock);
    st->active_script = as;
    LeaveCriticalSection(&st->lock);
    as->SetScriptSite(&site);
    parser->InitNew();
    as->AddNamedItem(L"NT", SCRIPTITEM_ISVISIBLE | SCRIPTITEM_GLOBALMEMBERS);

    wscript = nt_utf8_to_utf16(st->script);
    if (wscript) {
        EXCEPINFO ei;
        memset(&ei, 0, sizeof(ei));
        hr = parser->ParseScriptText(wscript, NULL, NULL, NULL, 0, 0, 0, NULL, &ei);
        if (ei.bstrSource) SysFreeString(ei.bstrSource);
        if (ei.bstrDescription) SysFreeString(ei.bstrDescription);
        if (ei.bstrHelpFile) SysFreeString(ei.bstrHelpFile);
        free(wscript);
        if (SUCCEEDED(hr)) {
            hr = as->SetScriptState(SCRIPTSTATE_CONNECTED);
        }
        st->hr_final = hr;
    } else {
        st->hr_final = E_OUTOFMEMORY;
        st->has_error = 1;
        snprintf(st->error_msg, sizeof(st->error_msg), "out of memory converting script");
    }

    EnterCriticalSection(&st->lock);
    st->active_script = NULL;
    LeaveCriticalSection(&st->lock);
    parser->Release();
    as->Close();
    as->Release();

done:
    if (did_coinit) CoUninitialize();
    InterlockedExchange(&st->running, 0);
    if (st->done_event) SetEvent(st->done_event);
    com_eval_state_release(st);
    return 0;
}

extern "C" char *nt_tool_com_eval(const char *args_json) {
    yyjson_doc *doc = yyjson_read(args_json ? args_json : "", args_json ? strlen(args_json) : 0, 0);
    if (!doc) return make_com_error("invalid arguments JSON", 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *sv = yyjson_obj_get(root, "script");
    if (!yyjson_is_str(sv)) {
        yyjson_doc_free(doc);
        return make_com_error("missing required string parameter: script", 0);
    }
    yyjson_val *lv = yyjson_obj_get(root, "language");
    const char *lang = yyjson_is_str(lv) ? yyjson_get_str(lv) : "jscript";
    yyjson_val *tv = yyjson_obj_get(root, "timeout_ms");
    uint64_t raw_timeout = (yyjson_is_uint(tv) && yyjson_get_uint(tv) > 0)
        ? yyjson_get_uint(tv) : 15000u;
    if (raw_timeout > 60000u) raw_timeout = 60000u;
    DWORD timeout_ms = (DWORD)raw_timeout;

    /* Snapshot visible modal dialogs before starting the COM script. */
    NtDialogSnap baseline;
    nt_win32_snap_dialogs(&baseline);

    /* Allocate state on heap so if a modal dialog wedges the worker we never dangle stack memory. */
    ComEvalState *st = (ComEvalState *)calloc(1, sizeof(ComEvalState));
    if (!st) {
        nt_win32_snap_free(&baseline);
        yyjson_doc_free(doc);
        return make_com_error("out of memory", E_OUTOFMEMORY);
    }
    st->refs = 2;
    st->script = nt_strdup(yyjson_get_str(sv));
    st->language = nt_strdup(lang);
    InitializeCriticalSection(&st->lock);
    nt_sb_init(&st->output);
    st->done_event = CreateEventW(NULL, TRUE, FALSE, NULL);

    HANDLE hThread = CreateThread(NULL, 0, com_eval_thread, st, 0, NULL);
    if (!hThread) {
        com_eval_state_release(st);
        com_eval_state_release(st);
        nt_win32_snap_free(&baseline);
        yyjson_doc_free(doc);
        return make_com_error("CreateThread failed", 0);
    }

    int timed_out = 0;
    int dialog_detected = 0;
    char *dialogs_json = NULL;
    DWORD start = GetTickCount();

    for (;;) {
        DWORD wr = WaitForSingleObject(st->done_event, 100);
        if (wr == WAIT_OBJECT_0) break;

        DWORD elapsed = (DWORD)(GetTickCount() - start);
        /* Modal-dialog watchdog: check for newly spawned blocking dialogs after 1.5s. */
        if (elapsed >= 1500u && (elapsed % 300u) < 120u) {
            char *nd = nt_win32_find_new_dialogs_json(&baseline);
            if (nd) {
                dialog_detected = 1;
                dialogs_json = nd;
                EnterCriticalSection(&st->lock);
                IActiveScript *as = st->active_script;
                if (as) {
                    EXCEPINFO dummy;
                    memset(&dummy, 0, sizeof(dummy));
                    as->InterruptScriptThread(SCRIPTTHREADID_ALL, &dummy, 0);
                }
                LeaveCriticalSection(&st->lock);
                WaitForSingleObject(st->done_event, 500);
                break;
            }
        }
        if (elapsed >= timeout_ms) {
            timed_out = 1;
            EnterCriticalSection(&st->lock);
            IActiveScript *as = st->active_script;
            if (as) {
                EXCEPINFO dummy;
                memset(&dummy, 0, sizeof(dummy));
                as->InterruptScriptThread(SCRIPTTHREADID_ALL, &dummy, 0);
            }
            LeaveCriticalSection(&st->lock);
            WaitForSingleObject(st->done_event, 500);
            dialogs_json = nt_win32_find_new_dialogs_json(&baseline);
            if (dialogs_json) dialog_detected = 1;
            break;
        }
    }

    nt_win32_snap_free(&baseline);

    EnterCriticalSection(&st->lock);
    char *output_copy = nt_strdup(st->output.data ? st->output.data : "");
    int has_err = st->has_error;
    char err_copy[512];
    memcpy(err_copy, st->error_msg, sizeof(err_copy));
    ULONG err_line = st->err_line;
    LONG err_col = st->err_col;
    HRESULT hr_final = st->hr_final;
    LONG still_running = st->running;
    LeaveCriticalSection(&st->lock);

    /* Never TerminateThread; refcount frees state once both caller and worker exit. */
    if (!still_running) {
        WaitForSingleObject(hThread, 500);
    }
    com_eval_state_release(st);
    CloseHandle(hThread);

    yyjson_mut_doc *mdoc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *mroot = yyjson_mut_obj(mdoc);
    yyjson_mut_doc_set_root(mdoc, mroot);

    int ok = (!timed_out && !dialog_detected && !has_err && SUCCEEDED(hr_final));
    yyjson_mut_obj_add_bool(mdoc, mroot, "ok", ok != 0);
    yyjson_mut_obj_add_str(mdoc, mroot, "language", lang);
    yyjson_mut_obj_add_strcpy(mdoc, mroot, "output", output_copy ? output_copy : "");
    yyjson_mut_obj_add_bool(mdoc, mroot, "timed_out", timed_out != 0);
    yyjson_mut_obj_add_bool(mdoc, mroot, "dialog_detected", dialog_detected != 0);

    if (has_err) {
        char ebuf[600];
        if (err_line > 0) {
            snprintf(ebuf, sizeof(ebuf), "line %lu col %ld: %s",
                     (unsigned long)err_line, (long)err_col, err_copy);
        } else {
            snprintf(ebuf, sizeof(ebuf), "%s", err_copy);
        }
        yyjson_mut_obj_add_strcpy(mdoc, mroot, "error", ebuf);
    } else if (dialog_detected) {
        yyjson_mut_obj_add_str(mdoc, mroot, "error", "blocked by modal dialog — inspect dialogs[] and dismiss via win32_ui");
    } else if (timed_out) {
        yyjson_mut_obj_add_str(mdoc, mroot, "error", "script timed out");
    } else if (FAILED(hr_final)) {
        char ebuf[128];
        snprintf(ebuf, sizeof(ebuf), "HRESULT 0x%08lx", (unsigned long)hr_final);
        yyjson_mut_obj_add_strcpy(mdoc, mroot, "error", ebuf);
    }

    yyjson_doc *ddoc = NULL;
    if (dialogs_json) {
        ddoc = yyjson_read(dialogs_json, strlen(dialogs_json), 0);
        if (ddoc) {
            yyjson_mut_obj_add_val(mdoc, mroot, "dialogs",
                                   yyjson_val_mut_copy(mdoc, yyjson_doc_get_root(ddoc)));
        }
        free(dialogs_json);
    }

    free(output_copy);
    char *res = yyjson_mut_write(mdoc, 0, NULL);
    if (ddoc) yyjson_doc_free(ddoc);
    yyjson_mut_doc_free(mdoc);
    yyjson_doc_free(doc);
    return res;
}
