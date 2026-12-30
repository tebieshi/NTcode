#include "platform/win32_riched_img.h"

#ifdef _WIN32

#include <ole2.h>
#include <richedit.h>
#include <richole.h>
#include <stdlib.h>
#include <string.h>

#include "platform/utf.h"
#include "platform/win32_imgview.h"

#define THUMB_MAX_FILE_BYTES (32u * 1024u * 1024u)

static HBITMAP create_thumb_hbitmap(const unsigned char *rgba, int sw, int sh,
                                    int max_w, int max_h,
                                    int *out_w, int *out_h) {
    if (!rgba || sw <= 0 || sh <= 0 || max_w <= 0 || max_h <= 0) return NULL;

    double sx = (double)max_w / (double)sw;
    double sy = (double)max_h / (double)sh;
    double s = (sx < sy) ? sx : sy;
    if (s > 1.0) s = 1.0; /* never upscale small images */

    int dw = (int)((double)sw * s + 0.5);
    int dh = (int)((double)sh * s + 0.5);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;

    size_t stride = (((size_t)dw * 3u) + 3u) & ~3u;
    unsigned char *dib = (unsigned char *)calloc(1, stride * (size_t)dh);
    if (!dib) return NULL;

    /* Area-average downscale into a 24-bit bottom-up BGR DIB with 8x8 alpha checkerboard. */
    for (int y = 0; y < dh; ++y) {
        int y0 = (y * sh) / dh;
        int y1 = ((y + 1) * sh) / dh;
        if (y1 <= y0) y1 = y0 + 1;
        unsigned char *drow = dib + (size_t)(dh - 1 - y) * stride;
        int cy = (y >> 3) & 1;

        for (int x = 0; x < dw; ++x) {
            if (x == 0 || x == dw - 1 || y == 0 || y == dh - 1) {
                /* Crisp 1px mid-gray frame so light screenshots stand out on Paper theme. */
                drow[x * 3 + 0] = 128;
                drow[x * 3 + 1] = 128;
                drow[x * 3 + 2] = 128;
                continue;
            }
            int x0 = (x * sw) / dw;
            int x1 = ((x + 1) * sw) / dw;
            if (x1 <= x0) x1 = x0 + 1;

            unsigned long rsum = 0, gsum = 0, bsum = 0, asum = 0, n = 0;
            for (int sy_i = y0; sy_i < y1; ++sy_i) {
                const unsigned char *srow = rgba + (size_t)sy_i * (size_t)sw * 4u;
                for (int sx_i = x0; sx_i < x1; ++sx_i) {
                    const unsigned char *px = srow + (size_t)sx_i * 4u;
                    rsum += px[0];
                    gsum += px[1];
                    bsum += px[2];
                    asum += px[3];
                    ++n;
                }
            }
            unsigned r = (unsigned)(rsum / n);
            unsigned g = (unsigned)(gsum / n);
            unsigned b = (unsigned)(bsum / n);
            unsigned a = (unsigned)(asum / n);
            if (a < 255u) {
                int light = (((x >> 3) & 1) ^ cy) == 0;
                unsigned bg_r = light ? 236u : 216u;
                unsigned bg_g = light ? 236u : 216u;
                unsigned bg_b = light ? 232u : 212u;
                unsigned inv = 255u - a;
                r = (r * a + bg_r * inv + 127u) / 255u;
                g = (g * a + bg_g * inv + 127u) / 255u;
                b = (b * a + bg_b * inv + 127u) / 255u;
            }
            drow[x * 3 + 0] = (unsigned char)b;
            drow[x * 3 + 1] = (unsigned char)g;
            drow[x * 3 + 2] = (unsigned char)r;
        }
    }

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = dw;
    bi.bmiHeader.biHeight = dh; /* bottom-up */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC hdc = GetDC(NULL);
    HBITMAP hbmp = CreateDIBitmap(hdc, &bi.bmiHeader, CBM_INIT, dib, &bi, DIB_RGB_COLORS);
    ReleaseDC(NULL, hdc);
    free(dib);

    if (!hbmp) return NULL;
    if (out_w) *out_w = dw;
    if (out_h) *out_h = dh;
    return hbmp;
}

class StaticBmpDataObject final : public IDataObject {
public:
    static void *operator new(size_t sz) { return malloc(sz); }
    static void operator delete(void *p) { free(p); }

    explicit StaticBmpDataObject(HBITMAP hbmp) : m_ref(1), m_hbmp(hbmp) {}

    ~StaticBmpDataObject() {
        if (m_hbmp) {
            DeleteObject(m_hbmp);
            m_hbmp = NULL;
        }
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) {
        if (!ppv) return E_POINTER;
        *ppv = NULL;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDataObject)) {
            *ppv = static_cast<IDataObject *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() {
        return (ULONG)InterlockedIncrement(&m_ref);
    }

    STDMETHODIMP_(ULONG) Release() {
        LONG r = InterlockedDecrement(&m_ref);
        if (r == 0) {
            this->~StaticBmpDataObject();
            free(this);
        }
        return (ULONG)r;
    }

    STDMETHODIMP GetData(FORMATETC *pFormatEtc, STGMEDIUM *pMedium) {
        if (!pFormatEtc || !pMedium) return E_POINTER;
        memset(pMedium, 0, sizeof(*pMedium));
        if (pFormatEtc->cfFormat != CF_BITMAP) return DV_E_FORMATETC;
        if (!(pFormatEtc->tymed & TYMED_GDI)) return DV_E_TYMED;
        if (!m_hbmp) return E_FAIL;
        HBITMAP hdup = (HBITMAP)CopyImage(m_hbmp, IMAGE_BITMAP, 0, 0, 0);
        if (!hdup) return E_OUTOFMEMORY;
        pMedium->tymed = TYMED_GDI;
        pMedium->hBitmap = hdup;
        pMedium->pUnkForRelease = NULL;
        return S_OK;
    }

    STDMETHODIMP GetDataHere(FORMATETC *, STGMEDIUM *) { return E_NOTIMPL; }

    STDMETHODIMP QueryGetData(FORMATETC *pFormatEtc) {
        if (!pFormatEtc) return E_POINTER;
        if (pFormatEtc->cfFormat != CF_BITMAP) return DV_E_FORMATETC;
        if (!(pFormatEtc->tymed & TYMED_GDI)) return DV_E_TYMED;
        return S_OK;
    }

    STDMETHODIMP GetCanonicalFormatEtc(FORMATETC *, FORMATETC *pOut) {
        if (pOut) pOut->ptd = NULL;
        return DATA_S_SAMEFORMATETC;
    }

    STDMETHODIMP SetData(FORMATETC *, STGMEDIUM *, BOOL) { return E_NOTIMPL; }
    STDMETHODIMP EnumFormatEtc(DWORD, IEnumFORMATETC **) { return E_NOTIMPL; }
    STDMETHODIMP DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP DUnadvise(DWORD) { return OLE_E_ADVISENOTSUPPORTED; }
    STDMETHODIMP EnumDAdvise(IEnumSTATDATA **) { return OLE_E_ADVISENOTSUPPORTED; }

private:
    LONG m_ref;
    HBITMAP m_hbmp;
};

static unsigned char *read_file_capped(const char *utf8_path, size_t *len_out) {
    if (!utf8_path || !utf8_path[0] || !len_out) return NULL;
    wchar_t *wpath = nt_utf8_to_utf16(utf8_path);
    if (!wpath) return NULL;
    HANDLE hFile = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);
    if (hFile == INVALID_HANDLE_VALUE) return NULL;

    DWORD hi = 0;
    DWORD sz = GetFileSize(hFile, &hi);
    if ((sz == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) ||
        hi != 0 || sz == 0 || sz > THUMB_MAX_FILE_BYTES) {
        CloseHandle(hFile);
        return NULL;
    }

    unsigned char *buf = (unsigned char *)malloc(sz);
    if (!buf) {
        CloseHandle(hFile);
        return NULL;
    }
    DWORD total = 0;
    while (total < sz) {
        DWORD got = 0;
        if (!ReadFile(hFile, buf + total, sz - total, &got, NULL) || got == 0) {
            free(buf);
            CloseHandle(hFile);
            return NULL;
        }
        total += got;
    }
    CloseHandle(hFile);
    *len_out = (size_t)total;
    return buf;
}

extern "C" int nt_riched_insert_image_thumb(HWND h_riched, const char *utf8_path,
                                            int max_w, int max_h,
                                            int *out_w, int *out_h) {
    if (!h_riched || !utf8_path || !utf8_path[0]) return -1;

    size_t raw_len = 0;
    unsigned char *raw = read_file_capped(utf8_path, &raw_len);
    if (!raw) return -1;

    int src_w = 0, src_h = 0;
    unsigned char *rgba = nt_img_decode_rgba(raw, raw_len, &src_w, &src_h, NULL, 0, NULL, 0);
    free(raw);
    if (!rgba) return -1;

    int dw = 0, dh = 0;
    HBITMAP hbmp = create_thumb_hbitmap(rgba, src_w, src_h, max_w, max_h, &dw, &dh);
    nt_img_free_rgba(rgba);
    if (!hbmp) return -1;

    IRichEditOle *pRichEditOle = NULL;
    SendMessageW(h_riched, EM_GETOLEINTERFACE, 0, (LPARAM)&pRichEditOle);
    if (!pRichEditOle) {
        DeleteObject(hbmp);
        return -1;
    }

    ILockBytes *pLockBytes = NULL;
    IStorage *pStorage = NULL;
    IOleClientSite *pClientSite = NULL;
    IOleObject *pOleObj = NULL;
    StaticBmpDataObject *pDataObj = new StaticBmpDataObject(hbmp);
    if (!pDataObj) {
        DeleteObject(hbmp);
        pRichEditOle->Release();
        return -1;
    }

    int rc = -1;
    HRESULT hr = CreateILockBytesOnHGlobal(NULL, TRUE, &pLockBytes);
    if (SUCCEEDED(hr) && pLockBytes) {
        hr = StgCreateDocfileOnILockBytes(pLockBytes,
                                          STGM_SHARE_EXCLUSIVE | STGM_CREATE | STGM_READWRITE,
                                          0, &pStorage);
    }
    if (SUCCEEDED(hr) && pStorage) {
        hr = pRichEditOle->GetClientSite(&pClientSite);
    }
    if (SUCCEEDED(hr) && pClientSite) {
        FORMATETC fmtec;
        memset(&fmtec, 0, sizeof(fmtec));
        fmtec.cfFormat = CF_BITMAP;
        fmtec.ptd = NULL;
        fmtec.dwAspect = DVASPECT_CONTENT;
        fmtec.lindex = -1;
        fmtec.tymed = TYMED_GDI;

        hr = OleCreateStaticFromData(pDataObj, IID_IOleObject, OLERENDER_FORMAT,
                                     &fmtec, pClientSite, pStorage, (void **)&pOleObj);
    }
    if (SUCCEEDED(hr) && pOleObj) {
        OleSetContainedObject(pOleObj, TRUE);

        CLSID clsid;
        memset(&clsid, 0, sizeof(clsid));
        pOleObj->GetUserClassID(&clsid);

        REOBJECT reo;
        memset(&reo, 0, sizeof(reo));
        reo.cbStruct = sizeof(REOBJECT);
        reo.cp = REO_CP_SELECTION;
        reo.clsid = clsid;
        reo.poleobj = pOleObj;
        reo.pstg = pStorage;
        reo.polesite = pClientSite;
        reo.dvaspect = DVASPECT_CONTENT;
        reo.dwFlags = REO_BELOWBASELINE;

        hr = pRichEditOle->InsertObject(&reo);
        if (SUCCEEDED(hr)) {
            if (out_w) *out_w = dw;
            if (out_h) *out_h = dh;
            rc = 0;
        }
    }

    if (pOleObj) pOleObj->Release();
    if (pClientSite) pClientSite->Release();
    if (pStorage) pStorage->Release();
    if (pLockBytes) pLockBytes->Release();
    pDataObj->Release();
    pRichEditOle->Release();
    return rc;
}

#endif /* _WIN32 */
