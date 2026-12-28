#include "tools/wmi_query.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <wbemidl.h>

#include "platform/utf.h"
#include "yyjson.h"

static char *wmi_error_json(const char *msg, HRESULT hr) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_bool(doc, root, "ok", false);
    char buf[256];
    if (hr != 0) {
        snprintf(buf, sizeof(buf), "%s (HRESULT 0x%08lx)", msg ? msg : "WMI error", (unsigned long)hr);
    } else {
        snprintf(buf, sizeof(buf), "%s", msg ? msg : "WMI error");
    }
    yyjson_mut_obj_add_str(doc, root, "error", buf);
    char *s = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

static void add_variant_to_obj(yyjson_mut_doc *doc, yyjson_mut_val *obj,
                               const char *key, const VARIANT *vt) {
    if (!vt || vt->vt == VT_NULL || vt->vt == VT_EMPTY) {
        yyjson_mut_obj_add_null(doc, obj, key);
        return;
    }

    switch (vt->vt) {
        case VT_BSTR:
            if (vt->bstrVal) {
                char *u = nt_utf16_to_utf8(vt->bstrVal);
                if (u) {
                    yyjson_mut_obj_add_strcpy(doc, obj, key, u);
                    free(u);
                } else {
                    yyjson_mut_obj_add_null(doc, obj, key);
                }
            } else {
                yyjson_mut_obj_add_null(doc, obj, key);
            }
            break;
        case VT_BOOL:
            yyjson_mut_obj_add_bool(doc, obj, key, vt->boolVal != VARIANT_FALSE);
            break;
        case VT_I1:
            yyjson_mut_obj_add_int(doc, obj, key, (int64_t)vt->cVal);
            break;
        case VT_I2:
            yyjson_mut_obj_add_int(doc, obj, key, (int64_t)vt->iVal);
            break;
        case VT_I4:
            yyjson_mut_obj_add_int(doc, obj, key, (int64_t)vt->lVal);
            break;
        case VT_UI1:
            yyjson_mut_obj_add_uint(doc, obj, key, (uint64_t)vt->bVal);
            break;
        case VT_UI2:
            yyjson_mut_obj_add_uint(doc, obj, key, (uint64_t)vt->uiVal);
            break;
        case VT_UI4:
            yyjson_mut_obj_add_uint(doc, obj, key, (uint64_t)vt->ulVal);
            break;
        case VT_R4:
            yyjson_mut_obj_add_real(doc, obj, key, (double)vt->fltVal);
            break;
        case VT_R8:
            yyjson_mut_obj_add_real(doc, obj, key, vt->dblVal);
            break;
        case (VT_ARRAY | VT_BSTR):
            if (vt->parray) {
                LONG lb = 0, ub = -1;
                if (SUCCEEDED(SafeArrayGetLBound(vt->parray, 1, &lb)) &&
                    SUCCEEDED(SafeArrayGetUBound(vt->parray, 1, &ub))) {
                    yyjson_mut_val *arr = yyjson_mut_arr(doc);
                    for (LONG i = lb; i <= ub && (i - lb) < 64; ++i) {
                        BSTR b = NULL;
                        if (SUCCEEDED(SafeArrayGetElement(vt->parray, &i, &b)) && b) {
                            char *u = nt_utf16_to_utf8(b);
                            if (u) {
                                yyjson_mut_arr_append(arr, yyjson_mut_strcpy(doc, u));
                                free(u);
                            }
                            SysFreeString(b);
                        }
                    }
                    yyjson_mut_obj_add_val(doc, obj, key, arr);
                } else {
                    yyjson_mut_obj_add_null(doc, obj, key);
                }
            } else {
                yyjson_mut_obj_add_null(doc, obj, key);
            }
            break;
        case (VT_ARRAY | VT_I4):
            if (vt->parray) {
                LONG lb = 0, ub = -1;
                if (SUCCEEDED(SafeArrayGetLBound(vt->parray, 1, &lb)) &&
                    SUCCEEDED(SafeArrayGetUBound(vt->parray, 1, &ub))) {
                    yyjson_mut_val *arr = yyjson_mut_arr(doc);
                    for (LONG i = lb; i <= ub && (i - lb) < 64; ++i) {
                        LONG v = 0;
                        if (SUCCEEDED(SafeArrayGetElement(vt->parray, &i, &v))) {
                            yyjson_mut_arr_append(arr, yyjson_mut_int(doc, (int64_t)v));
                        }
                    }
                    yyjson_mut_obj_add_val(doc, obj, key, arr);
                } else {
                    yyjson_mut_obj_add_null(doc, obj, key);
                }
            } else {
                yyjson_mut_obj_add_null(doc, obj, key);
            }
            break;
        default: {
            char tag[32];
            snprintf(tag, sizeof(tag), "<vt:%u>", (unsigned)vt->vt);
            yyjson_mut_obj_add_strcpy(doc, obj, key, tag);
            break;
        }
    }
}

extern "C" char *nt_wmi_query_json(const char *wql, const char *ns, int max_rows) {
    if (!wql || !*wql) {
        return wmi_error_json("missing WQL query", 0);
    }
    if (max_rows <= 0) max_rows = 50;
    if (max_rows > 200) max_rows = 200;

    HRESULT hr_com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    int did_coinit = (hr_com == S_OK || hr_com == S_FALSE) ? 1 : 0;
    if (FAILED(hr_com) && hr_com != RPC_E_CHANGED_MODE) {
        return wmi_error_json("CoInitializeEx failed", hr_com);
    }

    CoInitializeSecurity(NULL, -1, NULL, NULL,
                         RPC_C_AUTHN_LEVEL_DEFAULT,
                         RPC_C_IMP_LEVEL_IMPERSONATE,
                         NULL, EOAC_NONE, NULL);

    IWbemLocator *loc = NULL;
    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER,
                                  IID_IWbemLocator, (void **)&loc);
    if (FAILED(hr) || !loc) {
        if (did_coinit) CoUninitialize();
        return wmi_error_json("CoCreateInstance(CLSID_WbemLocator) failed", hr);
    }

    const char *use_ns = (ns && *ns) ? ns : "ROOT\\CIMV2";
    wchar_t *wns = nt_utf8_to_utf16(use_ns);
    wchar_t *wwql = nt_utf8_to_utf16(wql);
    BSTR bns = wns ? SysAllocString(wns) : NULL;
    BSTR bql_lang = SysAllocString(L"WQL");
    BSTR bql = wwql ? SysAllocString(wwql) : NULL;
    free(wns);
    free(wwql);

    if (!bns || !bql_lang || !bql) {
        if (bns) SysFreeString(bns);
        if (bql_lang) SysFreeString(bql_lang);
        if (bql) SysFreeString(bql);
        loc->Release();
        if (did_coinit) CoUninitialize();
        return wmi_error_json("out of memory allocating BSTR", 0);
    }

    IWbemServices *svc = NULL;
    hr = loc->ConnectServer(bns, NULL, NULL, NULL, 0, NULL, NULL, &svc);
    SysFreeString(bns);
    if (FAILED(hr) || !svc) {
        SysFreeString(bql_lang);
        SysFreeString(bql);
        loc->Release();
        if (did_coinit) CoUninitialize();
        return wmi_error_json("WMI ConnectServer failed", hr);
    }

    hr = CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL,
                           RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                           NULL, EOAC_NONE);
    if (FAILED(hr)) {
        svc->Release();
        SysFreeString(bql_lang);
        SysFreeString(bql);
        loc->Release();
        if (did_coinit) CoUninitialize();
        return wmi_error_json("CoSetProxyBlanket failed", hr);
    }

    IEnumWbemClassObject *enm = NULL;
    hr = svc->ExecQuery(bql_lang, bql,
                        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                        NULL, &enm);
    SysFreeString(bql_lang);
    SysFreeString(bql);
    if (FAILED(hr) || !enm) {
        svc->Release();
        loc->Release();
        if (did_coinit) CoUninitialize();
        return wmi_error_json("WMI ExecQuery failed", hr);
    }

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_val *rows = yyjson_mut_arr(doc);

    int count = 0;
    int truncated = 0;
    for (;;) {
        IWbemClassObject *obj = NULL;
        ULONG returned = 0;
        /* Allow 15s on first row so Win2K's lazy-started WinMgmt service can warm up. */
        LONG timeout_ms = (count == 0) ? 15000 : 5000;
        hr = enm->Next(timeout_ms, 1, &obj, &returned);
        if (FAILED(hr) || returned == 0 || !obj) break;

        if (count >= max_rows) {
            truncated = 1;
            obj->Release();
            break;
        }

        yyjson_mut_val *row = yyjson_mut_obj(doc);
        SAFEARRAY *names = NULL;
        if (SUCCEEDED(obj->GetNames(NULL, WBEM_FLAG_NONSYSTEM_ONLY, NULL, &names)) && names) {
            LONG lb = 0, ub = -1;
            if (SUCCEEDED(SafeArrayGetLBound(names, 1, &lb)) &&
                SUCCEEDED(SafeArrayGetUBound(names, 1, &ub))) {
                for (LONG i = lb; i <= ub; ++i) {
                    BSTR pname = NULL;
                    if (SUCCEEDED(SafeArrayGetElement(names, &i, &pname)) && pname) {
                        char *pname_u = nt_utf16_to_utf8(pname);
                        VARIANT vt;
                        VariantInit(&vt);
                        if (pname_u && SUCCEEDED(obj->Get(pname, 0, &vt, NULL, NULL))) {
                            yyjson_mut_val *jk = yyjson_mut_strcpy(doc, pname_u);
                            /* Add via low-level helper using copied key string. */
                            if (vt.vt == VT_NULL || vt.vt == VT_EMPTY) {
                                yyjson_mut_obj_add(row, jk, yyjson_mut_null(doc));
                            } else {
                                yyjson_mut_val *tmp = yyjson_mut_obj(doc);
                                add_variant_to_obj(doc, tmp, "v", &vt);
                                yyjson_mut_val *vv = yyjson_mut_obj_get(tmp, "v");
                                yyjson_mut_obj_add(row, jk, vv ? vv : yyjson_mut_null(doc));
                            }
                        }
                        VariantClear(&vt);
                        free(pname_u);
                        SysFreeString(pname);
                    }
                }
            }
            SafeArrayDestroy(names);
        }

        yyjson_mut_arr_append(rows, row);
        ++count;
        obj->Release();
    }

    enm->Release();
    svc->Release();
    loc->Release();
    if (did_coinit) CoUninitialize();

    yyjson_mut_obj_add_bool(doc, root, "ok", true);
    yyjson_mut_obj_add_str(doc, root, "kind", "wmi");
    yyjson_mut_obj_add_str(doc, root, "namespace", use_ns);
    yyjson_mut_obj_add_int(doc, root, "count", count);
    yyjson_mut_obj_add_bool(doc, root, "truncated", truncated != 0);
    yyjson_mut_obj_add_val(doc, root, "rows", rows);

    char *out = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    return out;
}
