/*
 * host.c -- minimal ActiveX container for the original eanascrx.dll.
 *
 * Stands in for the 2001 ea.com web page: it creates the unmodified control,
 * feeds it <PARAM> values from a KEY=VALUE file through IPersistPropertyBag,
 * and activates it in place in a window. No game code is patched.
 *
 *   host.exe --dll eanascrx.dll --params params.txt [--title T] [--width W --height H]
 *
 * OLE calls and property reads are logged to host.log in the working directory.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define DIRECTINPUT_VERSION 0x0500
#include <windows.h>
#include <dinput.h>
#include <ole2.h>
#include <oleauto.h>
#include <ocidl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "joymap.h"

/* IIDs missing from the mingw headers. */
static const IID IID_IPersistStreamInit_ = {0x7FD52380, 0x4E07, 0x101B,
    {0xAE, 0x2D, 0x08, 0x00, 0x2B, 0x2E, 0xC7, 0x13}};
static const IID IID_IPersistPropertyBag_ = {0x37D84F60, 0x42CB, 0x11CE,
    {0x81, 0x35, 0x00, 0xAA, 0x00, 0x4B, 0xB8, 0x51}};

static const CLSID CLSID_wwwctl = {0x3656A61F, 0x54AD, 0x11D3,
    {0xB6, 0x72, 0x00, 0x50, 0x04, 0xAE, 0x8A, 0x4A}};

#define MAX_PARAMS 64
#define MAX_NAME 128
#define MAX_VALUE 512

typedef struct Host Host;

typedef struct Param {
    WCHAR name[MAX_NAME];
    WCHAR value[MAX_VALUE];
} Param;

/* ------------------------------------------------------------------ */
/* logging                                                             */
/* ------------------------------------------------------------------ */
static FILE *g_log;
static void logf_(const char *fmt, ...)
{
    va_list ap;
    if (!g_log) return;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fflush(g_log);
}

#define LOG(...) logf_(__VA_ARGS__)

/* ------------------------------------------------------------------ */
/* parameters                                                          */
/* ------------------------------------------------------------------ */
static Param g_params[MAX_PARAMS];
static int g_param_count;

static WCHAR *trim(WCHAR *s)
{
    WCHAR *e;
    while (*s == L' ' || *s == L'\t') s++;
    e = s + wcslen(s);
    while (e > s && (e[-1] == L'\r' || e[-1] == L'\n' || e[-1] == L' ' || e[-1] == L'\t')) *--e = 0;
    return s;
}

static void load_params(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[1024];
    if (!f) { LOG("params: cannot open %s (err %lu)\n", path, (unsigned long)GetLastError()); return; }
    while (fgets(line, sizeof(line), f)) {
        WCHAR wline[1024];
        WCHAR *eq, *name, *value;
        if (!line[0] || line[0] == '#' || line[0] == ';') continue;
        MultiByteToWideChar(CP_ACP, 0, line, -1, wline, 1024);
        eq = wcschr(wline, L'=');
        if (!eq) continue;
        *eq = 0;
        name = trim(wline);
        value = trim(eq + 1);
        if (!*name) continue;
        if (g_param_count >= MAX_PARAMS) break;
        wcsncpy(g_params[g_param_count].name, name, MAX_NAME - 1);
        g_params[g_param_count].name[MAX_NAME - 1] = 0;
        wcsncpy(g_params[g_param_count].value, value, MAX_VALUE - 1);
        g_params[g_param_count].value[MAX_VALUE - 1] = 0;
        LOG("params: [%s] = [%ls]\n", path, g_params[g_param_count].name);
        g_param_count++;
    }
    fclose(f);
    LOG("params: loaded %d entries from %s\n", g_param_count, path);
}

static const WCHAR *param_lookup(const WCHAR *name)
{
    int i;
    for (i = g_param_count - 1; i >= 0; i--) {  /* last occurrence wins */
        if (_wcsicmp(g_params[i].name, name) == 0) return g_params[i].value;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* IPropertyBag                                                        */
/* ------------------------------------------------------------------ */
typedef struct PropBag {
    IPropertyBagVtbl *lpVtbl;
    Host *host;
} PropBag;

static HRESULT STDMETHODCALLTYPE pb_QueryInterface(IPropertyBag *iface, REFIID riid, void **ppv);
static ULONG STDMETHODCALLTYPE pb_AddRef(IPropertyBag *iface);
static ULONG STDMETHODCALLTYPE pb_Release(IPropertyBag *iface);
static HRESULT STDMETHODCALLTYPE pb_Read(IPropertyBag *iface, LPCOLESTR pszPropName, VARIANT *pVar, IErrorLog *pErrorLog);
static HRESULT STDMETHODCALLTYPE pb_Write(IPropertyBag *iface, LPCOLESTR pszPropName, VARIANT *pVar);

static IPropertyBagVtbl propbag_vtbl = {
    pb_QueryInterface, pb_AddRef, pb_Release, pb_Read, pb_Write
};

/* ------------------------------------------------------------------ */
/* OLE site interfaces                                                 */
/* ------------------------------------------------------------------ */
typedef struct ClientSite { IOleClientSiteVtbl *lpVtbl; Host *host; } ClientSite;
typedef struct InPlaceSite { IOleInPlaceSiteVtbl *lpVtbl; Host *host; } InPlaceSite;
typedef struct InPlaceFrame { IOleInPlaceFrameVtbl *lpVtbl; Host *host; } InPlaceFrame;
typedef struct InPlaceUIWindow { IOleInPlaceUIWindowVtbl *lpVtbl; Host *host; } InPlaceUIWindow;
typedef struct ControlSite { IOleControlSiteVtbl *lpVtbl; Host *host; } ControlSite;
typedef struct Ambient { IDispatchVtbl *lpVtbl; Host *host; } Ambient;

struct Host {
    LONG ref;
    HWND hwnd;
    IOleObject *ole;
    IOleInPlaceObject *inplace;
    IOleInPlaceActiveObject *inplace_active;
    IPersistStreamInit *persist_stream;
    IPersistPropertyBag *persist_bag;
    HINSTANCE hinst;
    ClientSite client_site;
    InPlaceSite inplace_site;
    InPlaceFrame inplace_frame;
    InPlaceUIWindow inplace_uiwindow;
    ControlSite control_site;
    Ambient ambient;
    PropBag propbag;
};

static HRESULT host_query_interface(Host *h, REFIID riid, void **ppv);
static ULONG host_add_ref(Host *h);
static ULONG host_release(Host *h);

static Host *host_from_iface(void *iface)
{
    /* The interface pointer is a member inside Host; find the Host by
       subtracting the member offset.  Each wrapper stores host explicitly,
       so use that instead. */
    struct Generic { void *vtbl; Host *host; };
    return ((struct Generic *)iface)->host;
}

/* ----- IOleClientSite ----- */
static HRESULT STDMETHODCALLTYPE cs_QueryInterface(IOleClientSite *i, REFIID riid, void **ppv) { return host_query_interface(host_from_iface(i), riid, ppv); }
static ULONG STDMETHODCALLTYPE cs_AddRef(IOleClientSite *i) { return host_add_ref(host_from_iface(i)); }
static ULONG STDMETHODCALLTYPE cs_Release(IOleClientSite *i) { return host_release(host_from_iface(i)); }
static HRESULT STDMETHODCALLTYPE cs_SaveObject(IOleClientSite *i) { (void)i; LOG("IOleClientSite::SaveObject -> E_NOTIMPL\n"); return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE cs_GetMoniker(IOleClientSite *i, DWORD a, DWORD b, IMoniker **m) { (void)i; (void)a; (void)b; if (m) *m = NULL; LOG("IOleClientSite::GetMoniker -> E_NOTIMPL\n"); return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE cs_GetContainer(IOleClientSite *i, IOleContainer **c) { (void)i; if (c) *c = NULL; LOG("IOleClientSite::GetContainer -> E_NOINTERFACE\n"); return E_NOINTERFACE; }
static HRESULT STDMETHODCALLTYPE cs_ShowObject(IOleClientSite *i) { (void)i; LOG("IOleClientSite::ShowObject\n"); return S_OK; }
static HRESULT STDMETHODCALLTYPE cs_OnShowWindow(IOleClientSite *i, BOOL b) { (void)i; LOG("IOleClientSite::OnShowWindow(%d)\n", b); return S_OK; }
static HRESULT STDMETHODCALLTYPE cs_RequestNewObjectLayout(IOleClientSite *i) { (void)i; LOG("IOleClientSite::RequestNewObjectLayout -> E_NOTIMPL\n"); return E_NOTIMPL; }

static IOleClientSiteVtbl client_site_vtbl = {
    cs_QueryInterface, cs_AddRef, cs_Release, cs_SaveObject, cs_GetMoniker,
    cs_GetContainer, cs_ShowObject, cs_OnShowWindow, cs_RequestNewObjectLayout
};

/* ----- IOleInPlaceSite ----- */
static HRESULT STDMETHODCALLTYPE ips_QueryInterface(IOleInPlaceSite *i, REFIID riid, void **ppv) { return host_query_interface(host_from_iface(i), riid, ppv); }
static ULONG STDMETHODCALLTYPE ips_AddRef(IOleInPlaceSite *i) { return host_add_ref(host_from_iface(i)); }
static ULONG STDMETHODCALLTYPE ips_Release(IOleInPlaceSite *i) { return host_release(host_from_iface(i)); }
static HRESULT STDMETHODCALLTYPE ips_GetWindow(IOleInPlaceSite *i, HWND *w) { Host *h = host_from_iface(i); if (w) *w = h->hwnd; LOG("IOleInPlaceSite::GetWindow -> %p\n", (void *)h->hwnd); return S_OK; }
static HRESULT STDMETHODCALLTYPE ips_ContextSensitiveHelp(IOleInPlaceSite *i, BOOL b) { (void)i; (void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ips_CanInPlaceActivate(IOleInPlaceSite *i) { (void)i; LOG("IOleInPlaceSite::CanInPlaceActivate -> S_OK\n"); return S_OK; }
static HRESULT STDMETHODCALLTYPE ips_OnInPlaceActivate(IOleInPlaceSite *i) { (void)i; LOG("IOleInPlaceSite::OnInPlaceActivate\n"); return S_OK; }
static HRESULT STDMETHODCALLTYPE ips_OnUIActivate(IOleInPlaceSite *i) { (void)i; LOG("IOleInPlaceSite::OnUIActivate\n"); return S_OK; }
static HRESULT STDMETHODCALLTYPE ips_GetWindowContext(IOleInPlaceSite *i, IOleInPlaceFrame **frame, IOleInPlaceUIWindow **doc, LPRECT rc, LPRECT clip, LPOLEINPLACEFRAMEINFO info)
{
    Host *h = host_from_iface(i);
    RECT cr;
    GetClientRect(h->hwnd, &cr);
    if (frame) { *frame = (IOleInPlaceFrame *)&h->inplace_frame; host_add_ref(h); }
    if (doc) { *doc = (IOleInPlaceUIWindow *)&h->inplace_uiwindow; host_add_ref(h); }
    if (rc) *rc = cr;
    if (clip) *clip = cr;
    if (info) { info->cb = sizeof(*info); info->fMDIApp = FALSE; info->hwndFrame = h->hwnd; info->haccel = NULL; info->cAccelEntries = 0; }
    LOG("IOleInPlaceSite::GetWindowContext -> %ldx%ld\n", cr.right, cr.bottom);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE ips_Scroll(IOleInPlaceSite *i, SIZE s) { (void)i; (void)s; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ips_OnUIDeactivate(IOleInPlaceSite *i, BOOL b) { (void)i; LOG("IOleInPlaceSite::OnUIDeactivate(%d)\n", b); return S_OK; }
static HRESULT STDMETHODCALLTYPE ips_OnInPlaceDeactivate(IOleInPlaceSite *i) { (void)i; LOG("IOleInPlaceSite::OnInPlaceDeactivate\n"); return S_OK; }
static HRESULT STDMETHODCALLTYPE ips_DiscardUndoState(IOleInPlaceSite *i) { (void)i; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ips_DeactivateAndUndo(IOleInPlaceSite *i) { (void)i; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ips_OnPosRectChange(IOleInPlaceSite *i, LPCRECT r) { (void)i; (void)r; LOG("IOleInPlaceSite::OnPosRectChange\n"); return S_OK; }

static IOleInPlaceSiteVtbl inplace_site_vtbl = {
    ips_QueryInterface, ips_AddRef, ips_Release, ips_GetWindow,
    ips_ContextSensitiveHelp, ips_CanInPlaceActivate, ips_OnInPlaceActivate,
    ips_OnUIActivate, ips_GetWindowContext, ips_Scroll, ips_OnUIDeactivate,
    ips_OnInPlaceDeactivate, ips_DiscardUndoState, ips_DeactivateAndUndo,
    ips_OnPosRectChange
};

/* ----- IOleInPlaceFrame ----- */
static HRESULT STDMETHODCALLTYPE ipf_QueryInterface(IOleInPlaceFrame *i, REFIID riid, void **ppv) { return host_query_interface(host_from_iface(i), riid, ppv); }
static ULONG STDMETHODCALLTYPE ipf_AddRef(IOleInPlaceFrame *i) { return host_add_ref(host_from_iface(i)); }
static ULONG STDMETHODCALLTYPE ipf_Release(IOleInPlaceFrame *i) { return host_release(host_from_iface(i)); }
static HRESULT STDMETHODCALLTYPE ipf_GetWindow(IOleInPlaceFrame *i, HWND *w) { Host *h = host_from_iface(i); if (w) *w = h->hwnd; return S_OK; }
static HRESULT STDMETHODCALLTYPE ipf_ContextSensitiveHelp(IOleInPlaceFrame *i, BOOL b) { (void)i; (void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipf_GetBorder(IOleInPlaceFrame *i, LPRECT r) { (void)i; (void)r; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipf_RequestBorderSpace(IOleInPlaceFrame *i, LPCBORDERWIDTHS b) { (void)i; (void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipf_SetBorderSpace(IOleInPlaceFrame *i, LPCBORDERWIDTHS b) { (void)i; (void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipf_SetActiveObject(IOleInPlaceFrame *i, IOleInPlaceActiveObject *o, LPCOLESTR n) { (void)i; (void)o; (void)n; LOG("IOleInPlaceFrame::SetActiveObject\n"); return S_OK; }
static HRESULT STDMETHODCALLTYPE ipf_InsertMenus(IOleInPlaceFrame *i, HMENU m, LPOLEMENUGROUPWIDTHS w) { (void)i; (void)m; (void)w; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipf_SetMenu(IOleInPlaceFrame *i, HMENU m, HOLEMENU h, HWND w) { (void)i; (void)m; (void)h; (void)w; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipf_RemoveMenus(IOleInPlaceFrame *i, HMENU m) { (void)i; (void)m; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipf_SetStatusText(IOleInPlaceFrame *i, LPCOLESTR t) { (void)i; (void)t; return S_OK; }
static HRESULT STDMETHODCALLTYPE ipf_EnableModeless(IOleInPlaceFrame *i, BOOL b) { (void)i; (void)b; return S_OK; }
static HRESULT STDMETHODCALLTYPE ipf_TranslateAccelerator(IOleInPlaceFrame *i, LPMSG m, WORD w) { (void)i; (void)m; (void)w; return S_FALSE; }

static IOleInPlaceFrameVtbl inplace_frame_vtbl = {
    ipf_QueryInterface, ipf_AddRef, ipf_Release, ipf_GetWindow,
    ipf_ContextSensitiveHelp, ipf_GetBorder, ipf_RequestBorderSpace,
    ipf_SetBorderSpace, ipf_SetActiveObject, ipf_InsertMenus, ipf_SetMenu,
    ipf_RemoveMenus, ipf_SetStatusText, ipf_EnableModeless,
    ipf_TranslateAccelerator
};

/* ----- IOleInPlaceUIWindow ----- */
static HRESULT STDMETHODCALLTYPE ipu_QueryInterface(IOleInPlaceUIWindow *i, REFIID riid, void **ppv) { return host_query_interface(host_from_iface(i), riid, ppv); }
static ULONG STDMETHODCALLTYPE ipu_AddRef(IOleInPlaceUIWindow *i) { return host_add_ref(host_from_iface(i)); }
static ULONG STDMETHODCALLTYPE ipu_Release(IOleInPlaceUIWindow *i) { return host_release(host_from_iface(i)); }
static HRESULT STDMETHODCALLTYPE ipu_GetWindow(IOleInPlaceUIWindow *i, HWND *w) { Host *h = host_from_iface(i); if (w) *w = h->hwnd; return S_OK; }
static HRESULT STDMETHODCALLTYPE ipu_ContextSensitiveHelp(IOleInPlaceUIWindow *i, BOOL b) { (void)i; (void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipu_GetBorder(IOleInPlaceUIWindow *i, LPRECT r) { (void)i; (void)r; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipu_RequestBorderSpace(IOleInPlaceUIWindow *i, LPCBORDERWIDTHS b) { (void)i; (void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipu_SetBorderSpace(IOleInPlaceUIWindow *i, LPCBORDERWIDTHS b) { (void)i; (void)b; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ipu_SetActiveObject(IOleInPlaceUIWindow *i, IOleInPlaceActiveObject *o, LPCOLESTR n) { (void)i; (void)o; (void)n; return S_OK; }

static IOleInPlaceUIWindowVtbl inplace_uiwindow_vtbl = {
    ipu_QueryInterface, ipu_AddRef, ipu_Release, ipu_GetWindow,
    ipu_ContextSensitiveHelp, ipu_GetBorder, ipu_RequestBorderSpace,
    ipu_SetBorderSpace, ipu_SetActiveObject
};

/* ----- IOleControlSite ----- */
static HRESULT STDMETHODCALLTYPE ocs_QueryInterface(IOleControlSite *i, REFIID riid, void **ppv) { return host_query_interface(host_from_iface(i), riid, ppv); }
static ULONG STDMETHODCALLTYPE ocs_AddRef(IOleControlSite *i) { return host_add_ref(host_from_iface(i)); }
static ULONG STDMETHODCALLTYPE ocs_Release(IOleControlSite *i) { return host_release(host_from_iface(i)); }
static HRESULT STDMETHODCALLTYPE ocs_OnControlInfoChanged(IOleControlSite *i) { (void)i; return S_OK; }
static HRESULT STDMETHODCALLTYPE ocs_LockInPlaceActive(IOleControlSite *i, BOOL b) { (void)i; (void)b; return S_OK; }
static HRESULT STDMETHODCALLTYPE ocs_GetExtendedControl(IOleControlSite *i, IDispatch **d) { (void)i; if (d) *d = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ocs_TransformCoords(IOleControlSite *i, POINTL *p, POINTF *f, DWORD flags) { (void)i; (void)p; (void)f; (void)flags; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ocs_TranslateAccelerator(IOleControlSite *i, MSG *m, DWORD flags) { (void)i; (void)m; (void)flags; return S_FALSE; }
static HRESULT STDMETHODCALLTYPE ocs_OnFocus(IOleControlSite *i, BOOL b) { (void)i; (void)b; return S_OK; }
static HRESULT STDMETHODCALLTYPE ocs_ShowPropertyFrame(IOleControlSite *i) { (void)i; return E_NOTIMPL; }

static IOleControlSiteVtbl control_site_vtbl = {
    ocs_QueryInterface, ocs_AddRef, ocs_Release, ocs_OnControlInfoChanged,
    ocs_LockInPlaceActive, ocs_GetExtendedControl, ocs_TransformCoords,
    ocs_TranslateAccelerator, ocs_OnFocus, ocs_ShowPropertyFrame
};

/* ----- ambient IDispatch ----- */
static HRESULT STDMETHODCALLTYPE amb_QueryInterface(IDispatch *i, REFIID riid, void **ppv) { return host_query_interface(host_from_iface(i), riid, ppv); }
static ULONG STDMETHODCALLTYPE amb_AddRef(IDispatch *i) { return host_add_ref(host_from_iface(i)); }
static ULONG STDMETHODCALLTYPE amb_Release(IDispatch *i) { return host_release(host_from_iface(i)); }
static HRESULT STDMETHODCALLTYPE amb_GetTypeInfoCount(IDispatch *i, UINT *n) { (void)i; if (n) *n = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE amb_GetTypeInfo(IDispatch *i, UINT a, LCID b, ITypeInfo **t) { (void)i; (void)a; (void)b; if (t) *t = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE amb_GetIDsOfNames(IDispatch *i, REFIID riid, LPOLESTR *names, UINT n, LCID lcid, DISPID *ids)
{
    (void)i; (void)riid; (void)lcid;
    if (names && n) LOG("ambient GetIDsOfNames(%ls)\n", names[0]);
    if (ids) for (UINT k = 0; k < n; k++) ids[k] = DISPID_UNKNOWN;
    return DISP_E_UNKNOWNNAME;
}
static HRESULT STDMETHODCALLTYPE amb_Invoke(IDispatch *i, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *p, VARIANT *res, EXCEPINFO *e, UINT *arg)
{
    (void)i; (void)riid; (void)lcid; (void)flags; (void)p; (void)e; (void)arg;
    LOG("ambient Invoke(dispid=%ld) -> DISP_E_MEMBERNOTFOUND\n", (long)id);
    if (res) VariantInit(res);
    return DISP_E_MEMBERNOTFOUND;
}

static IDispatchVtbl ambient_vtbl = {
    amb_QueryInterface, amb_AddRef, amb_Release, amb_GetTypeInfoCount,
    amb_GetTypeInfo, amb_GetIDsOfNames, amb_Invoke
};

/* ------------------------------------------------------------------ */
/* Host identity / reference counting                                  */
/* ------------------------------------------------------------------ */
static ULONG host_add_ref(Host *h) { return (ULONG)InterlockedIncrement(&h->ref); }
static ULONG host_release(Host *h)
{
    LONG r = InterlockedDecrement(&h->ref);
    if (r == 0) { LOG("host: final release\n"); }
    return (ULONG)r;
}

static HRESULT host_query_interface(Host *h, REFIID riid, void **ppv)
{
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IOleClientSite))
        *ppv = &h->client_site;
    else if (IsEqualIID(riid, &IID_IOleInPlaceSite))
        *ppv = &h->inplace_site;
    else if (IsEqualIID(riid, &IID_IOleInPlaceFrame))
        *ppv = &h->inplace_frame;
    else if (IsEqualIID(riid, &IID_IOleInPlaceUIWindow))
        *ppv = &h->inplace_uiwindow;
    else if (IsEqualIID(riid, &IID_IOleControlSite))
        *ppv = &h->control_site;
    else if (IsEqualIID(riid, &IID_IDispatch))
        *ppv = &h->ambient;
    else if (IsEqualIID(riid, &IID_IPropertyBag))
        *ppv = &h->propbag;
    else
        return E_NOINTERFACE;
    host_add_ref(h);
    LOG("site QI(%08lX-%04X...) -> ok\n", (unsigned long)riid->Data1, riid->Data2);
    return S_OK;
}

/* ------------------------------------------------------------------ */
/* Property bag implementation                                         */
/* ------------------------------------------------------------------ */
static HRESULT STDMETHODCALLTYPE pb_QueryInterface(IPropertyBag *iface, REFIID riid, void **ppv) { return host_query_interface(host_from_iface(iface), riid, ppv); }
static ULONG STDMETHODCALLTYPE pb_AddRef(IPropertyBag *iface) { return host_add_ref(host_from_iface(iface)); }
static ULONG STDMETHODCALLTYPE pb_Release(IPropertyBag *iface) { return host_release(host_from_iface(iface)); }

static HRESULT STDMETHODCALLTYPE pb_Read(IPropertyBag *iface, LPCOLESTR name, VARIANT *var, IErrorLog *err)
{
    const WCHAR *value;
    VARTYPE requested;
    (void)iface; (void)err;
    if (!var) return E_POINTER;
    requested = var->vt; /* MFC PX_ helpers pre-set the expected type */
    VariantInit(var);
    value = name ? param_lookup(name) : NULL;
    LOG("IPropertyBag::Read(%ls) requested vt=%u -> %ls\n",
        name ? name : L"(null)", (unsigned)requested, value ? value : L"(missing)");
    if (!value) {
        var->vt = VT_EMPTY;
        return E_FAIL;
    }
    var->vt = requested;
    switch (requested) {
    case VT_I2: var->iVal = (SHORT)_wtoi(value); break;
    case VT_I4: var->lVal = (LONG)_wtoi(value); break;
    case VT_UI2: var->uiVal = (USHORT)_wtoi(value); break;
    case VT_UI4: var->ulVal = (ULONG)_wtoi(value); break;
    case VT_INT: var->intVal = (INT)_wtoi(value); break;
    case VT_UINT: var->uintVal = (UINT)_wtoi(value); break;
    case VT_R4: var->fltVal = (float)_wtof(value); break;
    case VT_R8: var->dblVal = _wtof(value); break;
    case VT_BOOL: var->boolVal = (_wtoi(value) != 0) ? VARIANT_TRUE : VARIANT_FALSE; break;
    case VT_DATE: var->date = (DATE)_wtof(value); break;
    case VT_EMPTY:
    case VT_NULL:
    case VT_BSTR: {
        BSTR b = SysAllocString(value);
        if (!b) return E_OUTOFMEMORY;
        var->vt = VT_BSTR;
        var->bstrVal = b;
        break;
    }
    default: {
        /* Unknown requested type: hand back a BSTR and let OLE coerce it. */
        BSTR b = SysAllocString(value);
        if (!b) return E_OUTOFMEMORY;
        var->vt = VT_BSTR;
        var->bstrVal = b;
        break;
    }
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE pb_Write(IPropertyBag *iface, LPCOLESTR name, VARIANT *var)
{
    (void)iface;
    LOG("IPropertyBag::Write(%ls) vt=%u ignored\n", name ? name : L"(null)", var ? (unsigned)var->vt : 0);
    return S_OK;
}

/* ------------------------------------------------------------------ */
/* Import hooks                                                        */
/* ------------------------------------------------------------------ */
/* After loading the control we point a few of its import-table slots at the
   functions below. The DLL file and its code are untouched.

   The engine hard-codes HKLM\Software\EACom\... (install paths, lap records),
   which needs admin to write. Those keys are opened under HKCU instead, falling
   back to HKLM when the HKCU key does not exist (older setups, Wine prefixes). */
static LONG (WINAPI *real_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LONG (WINAPI *real_RegCreateKeyExA)(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM,
                                           LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
static int (WINAPI *real_MessageBoxA)(HWND, LPCSTR, LPCSTR, UINT);
static HRESULT (WINAPI *real_DirectInputCreateA)(HINSTANCE, DWORD, LPDIRECTINPUTA *, LPUNKNOWN);

static JoyConfig g_joy_cfg;

/* ------------------------------------------------------------------ */
/* DirectInput 5.0 joystick wrapper (mapping + device filter + FFB)    */
/* ------------------------------------------------------------------ */
typedef struct WrapJoyDevice {
    IDirectInputDevice2AVtbl *lpVtbl;
    LONG ref;
    LPDIRECTINPUTDEVICEA real1;
    LPDIRECTINPUTDEVICE2A real2;
} WrapJoyDevice;

static HRESULT STDMETHODCALLTYPE wjd_QueryInterface(IDirectInputDevice2A *iface, REFIID riid, void **ppv)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) ||
        IsEqualIID(riid, &IID_IDirectInputDeviceA) ||
        IsEqualIID(riid, &IID_IDirectInputDevice2A)) {
        InterlockedIncrement(&self->ref);
        *ppv = self;
        return S_OK;
    }
    return IDirectInputDevice_QueryInterface(self->real1, riid, ppv);
}

static ULONG STDMETHODCALLTYPE wjd_AddRef(IDirectInputDevice2A *iface)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return (ULONG)InterlockedIncrement(&self->ref);
}

static ULONG STDMETHODCALLTYPE wjd_Release(IDirectInputDevice2A *iface)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    LONG r = InterlockedDecrement(&self->ref);
    if (r == 0) {
        if (self->real2) IDirectInputDevice2_Release(self->real2);
        if (self->real1) IDirectInputDevice_Release(self->real1);
        free(self);
    }
    return (ULONG)r;
}

static HRESULT STDMETHODCALLTYPE wjd_GetCapabilities(IDirectInputDevice2A *iface, LPDIDEVCAPS caps)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    HRESULT hr = IDirectInputDevice_GetCapabilities(self->real1, caps);
    if (SUCCEEDED(hr) && caps) {
        LOG("dinput: GetCapabilities flags=0x%08lX axes=%lu btns=%lu (ffb_enabled=%d)\n",
            (unsigned long)caps->dwFlags, (unsigned long)caps->dwAxes,
            (unsigned long)caps->dwButtons, g_joy_cfg.ffb_enabled);
        if (!g_joy_cfg.ffb_enabled) {
            caps->dwFlags &= ~DIDC_FORCEFEEDBACK;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE wjd_EnumObjects(IDirectInputDevice2A *iface, LPDIENUMDEVICEOBJECTSCALLBACKA cb, LPVOID ref, DWORD flags)
{
    return IDirectInputDevice_EnumObjects(((WrapJoyDevice *)iface)->real1, cb, ref, flags);
}

static HRESULT STDMETHODCALLTYPE wjd_GetProperty(IDirectInputDevice2A *iface, REFGUID prop, LPDIPROPHEADER hdr)
{
    return IDirectInputDevice_GetProperty(((WrapJoyDevice *)iface)->real1, prop, hdr);
}

static HRESULT STDMETHODCALLTYPE wjd_SetProperty(IDirectInputDevice2A *iface, REFGUID prop, LPCDIPROPHEADER hdr)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    /* We normalize all real axes to [-1000,+1000] with 0 hardware deadzone so
       separate pedals never get a midpoint deadzone. */
    if (prop == DIPROP_RANGE || prop == DIPROP_DEADZONE)
        return DI_OK;
    if (prop == DIPROP_AUTOCENTER && !g_joy_cfg.ffb_enabled)
        return DI_OK;
    return IDirectInputDevice_SetProperty(self->real1, prop, hdr);
}

static HRESULT STDMETHODCALLTYPE wjd_Acquire(IDirectInputDevice2A *iface)
{
    return IDirectInputDevice_Acquire(((WrapJoyDevice *)iface)->real1);
}

static HRESULT STDMETHODCALLTYPE wjd_Unacquire(IDirectInputDevice2A *iface)
{
    return IDirectInputDevice_Unacquire(((WrapJoyDevice *)iface)->real1);
}

static HRESULT STDMETHODCALLTYPE wjd_GetDeviceState(IDirectInputDevice2A *iface, DWORD cb, LPVOID data)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    DIJOYSTATE raw;
    HRESULT hr;
    if (cb != sizeof(DIJOYSTATE) || !data)
        return IDirectInputDevice_GetDeviceState(self->real1, cb, data);

    memset(&raw, 0, sizeof(raw));
    hr = IDirectInputDevice_GetDeviceState(self->real1, sizeof(raw), &raw);
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) {
        if (SUCCEEDED(IDirectInputDevice_Acquire(self->real1))) {
            if (self->real2) IDirectInputDevice2_Poll(self->real2);
            hr = IDirectInputDevice_GetDeviceState(self->real1, sizeof(raw), &raw);
        }
    }
    if (FAILED(hr)) return hr;

    joy_map_state(&g_joy_cfg, &raw, (DIJOYSTATE *)data, NULL);
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE wjd_GetDeviceData(IDirectInputDevice2A *iface, DWORD cb, LPDIDEVICEOBJECTDATA dod, LPDWORD inout, DWORD flags)
{
    return IDirectInputDevice_GetDeviceData(((WrapJoyDevice *)iface)->real1, cb, dod, inout, flags);
}

static HRESULT STDMETHODCALLTYPE wjd_SetDataFormat(IDirectInputDevice2A *iface, LPCDIDATAFORMAT df)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    HRESULT hr = IDirectInputDevice_SetDataFormat(self->real1, df);
    if (SUCCEEDED(hr)) {
        unsigned int mask = joy_normalize_axes(self->real1);
        LOG("dinput: SetDataFormat ok, normalized axis_mask=0x%02X\n", mask);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE wjd_SetEventNotification(IDirectInputDevice2A *iface, HANDLE ev)
{
    return IDirectInputDevice_SetEventNotification(((WrapJoyDevice *)iface)->real1, ev);
}

static HRESULT STDMETHODCALLTYPE wjd_SetCooperativeLevel(IDirectInputDevice2A *iface, HWND hwnd, DWORD flags)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    HRESULT hr = IDirectInputDevice_SetCooperativeLevel(self->real1, hwnd, flags);
    if (FAILED(hr) && !g_joy_cfg.ffb_enabled && (flags & DISCL_EXCLUSIVE)) {
        DWORD fallback = (flags & ~DISCL_EXCLUSIVE) | DISCL_NONEXCLUSIVE;
        LOG("dinput: SetCooperativeLevel(exclusive) failed %08lX, retrying non-exclusive\n", (unsigned long)hr);
        hr = IDirectInputDevice_SetCooperativeLevel(self->real1, hwnd, fallback);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE wjd_GetObjectInfo(IDirectInputDevice2A *iface, LPDIDEVICEOBJECTINSTANCEA oi, DWORD obj, DWORD how)
{
    return IDirectInputDevice_GetObjectInfo(((WrapJoyDevice *)iface)->real1, oi, obj, how);
}

static HRESULT STDMETHODCALLTYPE wjd_GetDeviceInfo(IDirectInputDevice2A *iface, LPDIDEVICEINSTANCEA di)
{
    return IDirectInputDevice_GetDeviceInfo(((WrapJoyDevice *)iface)->real1, di);
}

static HRESULT STDMETHODCALLTYPE wjd_RunControlPanel(IDirectInputDevice2A *iface, HWND owner, DWORD flags)
{
    return IDirectInputDevice_RunControlPanel(((WrapJoyDevice *)iface)->real1, owner, flags);
}

static HRESULT STDMETHODCALLTYPE wjd_Initialize(IDirectInputDevice2A *iface, HINSTANCE inst, DWORD ver, REFGUID guid)
{
    return IDirectInputDevice_Initialize(((WrapJoyDevice *)iface)->real1, inst, ver, guid);
}

/* ------------------------------------------------------------------ */
/* DirectInput 5.0 effect wrapper (optional FFB direction inversion)   */
/* ------------------------------------------------------------------ */
typedef struct WrapJoyEffect {
    IDirectInputEffectVtbl *lpVtbl;
    LONG ref;
    LPDIRECTINPUTEFFECT real;
    DWORD coord_flags;
    BOOL is_const_force;
} WrapJoyEffect;

static void invert_dieffect(const DIEFFECT *src, DWORD params_flags, DWORD fallback_coord,
                            BOOL is_const_force, DIEFFECT *dst, LONG dirs[8], DICONSTANTFORCE *cf)
{
    DWORD coord;
    *dst = *src;
    coord = src->dwFlags & (DIEFF_POLAR | DIEFF_CARTESIAN | DIEFF_SPHERICAL);
    if (!coord) coord = fallback_coord;

    if (src->rglDirection && src->cAxes > 0 && (params_flags == 0 || (params_flags & DIEP_DIRECTION))) {
        DWORD i, n = src->cAxes < 8 ? src->cAxes : 8;
        for (i = 0; i < n; i++) dirs[i] = src->rglDirection[i];
        if (coord & (DIEFF_POLAR | DIEFF_SPHERICAL)) {
            LONG ang = dirs[0] % 36000;
            if (ang < 0) ang += 36000;
            dirs[0] = (ang + 18000) % 36000;
        } else if (coord & DIEFF_CARTESIAN) {
            for (i = 0; i < n; i++) dirs[i] = -dirs[i];
        }
        dst->rglDirection = dirs;
    }

    if (is_const_force && (coord & DIEFF_CARTESIAN) &&
        src->lpvTypeSpecificParams && src->cbTypeSpecificParams == sizeof(DICONSTANTFORCE) &&
        (params_flags == 0 || (params_flags & DIEP_TYPESPECIFICPARAMS))) {
        BOOL all_zero = TRUE;
        if (src->rglDirection && src->cAxes > 0) {
            DWORD i;
            for (i = 0; i < src->cAxes && i < 8; i++)
                if (src->rglDirection[i] != 0) all_zero = FALSE;
        }
        if (all_zero) {
            *cf = *(const DICONSTANTFORCE *)src->lpvTypeSpecificParams;
            cf->lMagnitude = -cf->lMagnitude;
            dst->lpvTypeSpecificParams = cf;
        }
    }
}

static HRESULT STDMETHODCALLTYPE wje_QueryInterface(IDirectInputEffect *iface, REFIID riid, void **ppv)
{
    WrapJoyEffect *self = (WrapJoyEffect *)iface;
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDirectInputEffect)) {
        InterlockedIncrement(&self->ref);
        *ppv = self;
        return S_OK;
    }
    return IDirectInputEffect_QueryInterface(self->real, riid, ppv);
}

static ULONG STDMETHODCALLTYPE wje_AddRef(IDirectInputEffect *iface)
{
    return (ULONG)InterlockedIncrement(&((WrapJoyEffect *)iface)->ref);
}

static ULONG STDMETHODCALLTYPE wje_Release(IDirectInputEffect *iface)
{
    WrapJoyEffect *self = (WrapJoyEffect *)iface;
    LONG r = InterlockedDecrement(&self->ref);
    if (r == 0) {
        if (self->real) IDirectInputEffect_Release(self->real);
        free(self);
    }
    return (ULONG)r;
}

static HRESULT STDMETHODCALLTYPE wje_Initialize(IDirectInputEffect *iface, HINSTANCE inst, DWORD ver, REFGUID guid)
{
    return IDirectInputEffect_Initialize(((WrapJoyEffect *)iface)->real, inst, ver, guid);
}

static HRESULT STDMETHODCALLTYPE wje_GetEffectGuid(IDirectInputEffect *iface, LPGUID guid)
{
    return IDirectInputEffect_GetEffectGuid(((WrapJoyEffect *)iface)->real, guid);
}

static HRESULT STDMETHODCALLTYPE wje_GetParameters(IDirectInputEffect *iface, LPDIEFFECT eff, DWORD flags)
{
    return IDirectInputEffect_GetParameters(((WrapJoyEffect *)iface)->real, eff, flags);
}

static HRESULT STDMETHODCALLTYPE wje_SetParameters(IDirectInputEffect *iface, LPCDIEFFECT eff, DWORD flags)
{
    WrapJoyEffect *self = (WrapJoyEffect *)iface;
    if (eff && g_joy_cfg.ffb_invert) {
        DIEFFECT copy;
        LONG dirs[8];
        DICONSTANTFORCE cf;
        DWORD coord = eff->dwFlags & (DIEFF_POLAR | DIEFF_CARTESIAN | DIEFF_SPHERICAL);
        if (coord) self->coord_flags = coord;
        invert_dieffect(eff, flags, self->coord_flags, self->is_const_force, &copy, dirs, &cf);
        return IDirectInputEffect_SetParameters(self->real, &copy, flags);
    }
    return IDirectInputEffect_SetParameters(self->real, eff, flags);
}

static HRESULT STDMETHODCALLTYPE wje_Start(IDirectInputEffect *iface, DWORD iter, DWORD flags)
{
    return IDirectInputEffect_Start(((WrapJoyEffect *)iface)->real, iter, flags);
}

static HRESULT STDMETHODCALLTYPE wje_Stop(IDirectInputEffect *iface)
{
    return IDirectInputEffect_Stop(((WrapJoyEffect *)iface)->real);
}

static HRESULT STDMETHODCALLTYPE wje_GetEffectStatus(IDirectInputEffect *iface, LPDWORD status)
{
    return IDirectInputEffect_GetEffectStatus(((WrapJoyEffect *)iface)->real, status);
}

static HRESULT STDMETHODCALLTYPE wje_Download(IDirectInputEffect *iface)
{
    return IDirectInputEffect_Download(((WrapJoyEffect *)iface)->real);
}

static HRESULT STDMETHODCALLTYPE wje_Unload(IDirectInputEffect *iface)
{
    return IDirectInputEffect_Unload(((WrapJoyEffect *)iface)->real);
}

static HRESULT STDMETHODCALLTYPE wje_Escape(IDirectInputEffect *iface, LPDIEFFESCAPE esc)
{
    return IDirectInputEffect_Escape(((WrapJoyEffect *)iface)->real, esc);
}

static IDirectInputEffectVtbl wrap_joy_effect_vtbl = {
    wje_QueryInterface, wje_AddRef, wje_Release,
    wje_Initialize, wje_GetEffectGuid, wje_GetParameters, wje_SetParameters,
    wje_Start, wje_Stop, wje_GetEffectStatus, wje_Download, wje_Unload, wje_Escape
};

static HRESULT STDMETHODCALLTYPE wjd_CreateEffect(IDirectInputDevice2A *iface, REFGUID guid, LPCDIEFFECT eff, LPDIRECTINPUTEFFECT *out, LPUNKNOWN outer)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    LPDIRECTINPUTEFFECT real_eff = NULL;
    DIEFFECT copy;
    LONG dirs[8];
    DICONSTANTFORCE cf;
    LPCDIEFFECT use_eff = eff;
    BOOL is_cf = guid && IsEqualGUID(guid, &GUID_ConstantForce);
    HRESULT hr;
    if (!self->real2) return E_NOINTERFACE;
    if (eff && g_joy_cfg.ffb_invert) {
        invert_dieffect(eff, 0, eff->dwFlags & (DIEFF_POLAR | DIEFF_CARTESIAN | DIEFF_SPHERICAL),
                        is_cf, &copy, dirs, &cf);
        use_eff = &copy;
    }
    hr = IDirectInputDevice2_CreateEffect(self->real2, guid, use_eff, &real_eff, outer);
    LOG("dinput: CreateEffect(invert=%d) -> %08lX\n", g_joy_cfg.ffb_invert, (unsigned long)hr);
    if (FAILED(hr) || !real_eff || !out) {
        if (out) *out = real_eff;
        return hr;
    }
    if (g_joy_cfg.ffb_invert) {
        WrapJoyEffect *we = (WrapJoyEffect *)calloc(1, sizeof(*we));
        if (we) {
            we->lpVtbl = &wrap_joy_effect_vtbl;
            we->ref = 1;
            we->real = real_eff;
            we->coord_flags = eff ? (eff->dwFlags & (DIEFF_POLAR | DIEFF_CARTESIAN | DIEFF_SPHERICAL)) : 0;
            we->is_const_force = is_cf;
            *out = (LPDIRECTINPUTEFFECT)we;
            return hr;
        }
    }
    *out = real_eff;
    return hr;
}

static HRESULT STDMETHODCALLTYPE wjd_EnumEffects(IDirectInputDevice2A *iface, LPDIENUMEFFECTSCALLBACKA cb, LPVOID ref, DWORD type)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_EnumEffects(self->real2, cb, ref, type) : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE wjd_GetEffectInfo(IDirectInputDevice2A *iface, LPDIEFFECTINFOA ei, REFGUID guid)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_GetEffectInfo(self->real2, ei, guid) : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE wjd_GetForceFeedbackState(IDirectInputDevice2A *iface, LPDWORD out)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_GetForceFeedbackState(self->real2, out) : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE wjd_SendForceFeedbackCommand(IDirectInputDevice2A *iface, DWORD flags)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_SendForceFeedbackCommand(self->real2, flags) : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE wjd_EnumCreatedEffectObjects(IDirectInputDevice2A *iface, LPDIENUMCREATEDEFFECTOBJECTSCALLBACK cb, LPVOID ref, DWORD fl)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_EnumCreatedEffectObjects(self->real2, cb, ref, fl) : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE wjd_Escape(IDirectInputDevice2A *iface, LPDIEFFESCAPE esc)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_Escape(self->real2, esc) : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE wjd_Poll(IDirectInputDevice2A *iface)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_Poll(self->real2) : DI_NOEFFECT;
}

static HRESULT STDMETHODCALLTYPE wjd_SendDeviceData(IDirectInputDevice2A *iface, DWORD cb, LPCDIDEVICEOBJECTDATA dod, LPDWORD inout, DWORD fl)
{
    WrapJoyDevice *self = (WrapJoyDevice *)iface;
    return self->real2 ? IDirectInputDevice2_SendDeviceData(self->real2, cb, dod, inout, fl) : E_NOINTERFACE;
}

static IDirectInputDevice2AVtbl wrap_joy_device_vtbl = {
    wjd_QueryInterface, wjd_AddRef, wjd_Release,
    wjd_GetCapabilities, wjd_EnumObjects, wjd_GetProperty, wjd_SetProperty,
    wjd_Acquire, wjd_Unacquire, wjd_GetDeviceState, wjd_GetDeviceData,
    wjd_SetDataFormat, wjd_SetEventNotification, wjd_SetCooperativeLevel,
    wjd_GetObjectInfo, wjd_GetDeviceInfo, wjd_RunControlPanel, wjd_Initialize,
    wjd_CreateEffect, wjd_EnumEffects, wjd_GetEffectInfo,
    wjd_GetForceFeedbackState, wjd_SendForceFeedbackCommand,
    wjd_EnumCreatedEffectObjects, wjd_Escape, wjd_Poll, wjd_SendDeviceData
};

typedef struct WrapDI {
    IDirectInputAVtbl *lpVtbl;
    LONG ref;
    LPDIRECTINPUTA real;
} WrapDI;

static HRESULT STDMETHODCALLTYPE wdi_QueryInterface(IDirectInputA *iface, REFIID riid, void **ppv)
{
    WrapDI *self = (WrapDI *)iface;
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDirectInputA)) {
        InterlockedIncrement(&self->ref);
        *ppv = self;
        return S_OK;
    }
    return IDirectInput_QueryInterface(self->real, riid, ppv);
}

static ULONG STDMETHODCALLTYPE wdi_AddRef(IDirectInputA *iface)
{
    return (ULONG)InterlockedIncrement(&((WrapDI *)iface)->ref);
}

static ULONG STDMETHODCALLTYPE wdi_Release(IDirectInputA *iface)
{
    WrapDI *self = (WrapDI *)iface;
    LONG r = InterlockedDecrement(&self->ref);
    if (r == 0) {
        if (self->real) IDirectInput_Release(self->real);
        free(self);
    }
    return (ULONG)r;
}

static HRESULT STDMETHODCALLTYPE wdi_CreateDevice(IDirectInputA *iface, REFGUID guid, LPDIRECTINPUTDEVICEA *out, LPUNKNOWN outer)
{
    WrapDI *self = (WrapDI *)iface;
    LPDIRECTINPUTDEVICEA real_dev = NULL;
    WrapJoyDevice *wrap;
    HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    hr = IDirectInput_CreateDevice(self->real, guid, &real_dev, outer);
    if (FAILED(hr) || !real_dev) return hr;
    if (IsEqualGUID(guid, &GUID_SysKeyboard) || IsEqualGUID(guid, &GUID_SysMouse)) {
        *out = real_dev;
        return hr;
    }
    wrap = (WrapJoyDevice *)calloc(1, sizeof(*wrap));
    if (!wrap) {
        IDirectInputDevice_Release(real_dev);
        return E_OUTOFMEMORY;
    }
    wrap->lpVtbl = &wrap_joy_device_vtbl;
    wrap->ref = 1;
    wrap->real1 = real_dev;
    IDirectInputDevice_QueryInterface(real_dev, &IID_IDirectInputDevice2A, (void **)&wrap->real2);
    *out = (LPDIRECTINPUTDEVICEA)wrap;
    return DI_OK;
}

typedef struct JoyPickCtx {
    DIDEVICEINSTANCEA best;
    int best_rank; /* 0=none, 1=first(auto), 2=product name match, 3=instance GUID match */
} JoyPickCtx;

static BOOL CALLBACK pick_joy_cb(LPCDIDEVICEINSTANCEA ddi, LPVOID pvRef)
{
    JoyPickCtx *ctx = (JoyPickCtx *)pvRef;
    char gs[64];
    joy_guid_to_str(&ddi->guidInstance, gs, sizeof(gs));
    LOG("dinput: found device '%s' {%s}\n", ddi->tszProductName, gs);

    if (g_joy_cfg.has_device) {
        if (joy_guid_equal(&ddi->guidInstance, &g_joy_cfg.device_guid)) {
            ctx->best = *ddi;
            ctx->best_rank = 3;
            return DIENUM_STOP;
        }
        if (ctx->best_rank < 2 && g_joy_cfg.device_name[0] &&
            _stricmp(ddi->tszProductName, g_joy_cfg.device_name) == 0) {
            ctx->best = *ddi;
            ctx->best_rank = 2;
        }
    } else {
        if (ctx->best_rank < 1) {
            ctx->best = *ddi;
            ctx->best_rank = 1;
            return DIENUM_STOP;
        }
    }
    return DIENUM_CONTINUE;
}

static HRESULT STDMETHODCALLTYPE wdi_EnumDevices(IDirectInputA *iface, DWORD dev_type, LPDIENUMDEVICESCALLBACKA cb, LPVOID ref, DWORD flags)
{
    WrapDI *self = (WrapDI *)iface;
    JoyPickCtx ctx;
    HRESULT hr;
    if ((dev_type & 0xFF) != DIDEVTYPE_JOYSTICK || !cb)
        return IDirectInput_EnumDevices(self->real, dev_type, cb, ref, flags);

    memset(&ctx, 0, sizeof(ctx));
    hr = IDirectInput_EnumDevices(self->real, dev_type, pick_joy_cb, &ctx, flags);
    if (FAILED(hr)) return hr;
    if (ctx.best_rank > 0) {
        LOG("dinput: selected '%s' (rank=%d, steer=%s inv=%d dz=%d, thr=%d/%d, brk=%d/%d, ffb=%d)\n",
            ctx.best.tszProductName, ctx.best_rank,
            joy_axis_name_a(g_joy_cfg.steer_axis), g_joy_cfg.steer_invert, g_joy_cfg.steer_deadzone,
            g_joy_cfg.throttle.type, g_joy_cfg.throttle.index,
            g_joy_cfg.brake.type, g_joy_cfg.brake.index,
            g_joy_cfg.ffb_enabled);
        cb(&ctx.best, ref);
    } else {
        LOG("dinput: no matching joystick connected\n");
    }
    return DI_OK;
}

static HRESULT STDMETHODCALLTYPE wdi_GetDeviceStatus(IDirectInputA *iface, REFGUID guid)
{
    return IDirectInput_GetDeviceStatus(((WrapDI *)iface)->real, guid);
}

static HRESULT STDMETHODCALLTYPE wdi_RunControlPanel(IDirectInputA *iface, HWND owner, DWORD flags)
{
    return IDirectInput_RunControlPanel(((WrapDI *)iface)->real, owner, flags);
}

static HRESULT STDMETHODCALLTYPE wdi_Initialize(IDirectInputA *iface, HINSTANCE inst, DWORD ver)
{
    return IDirectInput_Initialize(((WrapDI *)iface)->real, inst, ver);
}

static IDirectInputAVtbl wrap_di_vtbl = {
    wdi_QueryInterface, wdi_AddRef, wdi_Release,
    wdi_CreateDevice, wdi_EnumDevices, wdi_GetDeviceStatus,
    wdi_RunControlPanel, wdi_Initialize
};

static HRESULT WINAPI hook_DirectInputCreateA(HINSTANCE inst, DWORD ver, LPDIRECTINPUTA *out, LPUNKNOWN outer)
{
    LPDIRECTINPUTA real_di = NULL;
    WrapDI *wrap;
    HRESULT hr;
    if (!real_DirectInputCreateA) return E_FAIL;
    hr = real_DirectInputCreateA(inst, ver, &real_di, outer);
    LOG("dinput: DirectInputCreateA(ver=0x%04lX) -> %08lX\n", (unsigned long)ver, (unsigned long)hr);
    if (FAILED(hr) || !real_di || !out) {
        if (out) *out = real_di;
        return hr;
    }
    if (ver < 0x0500) {
        *out = real_di;
        return hr;
    }
    wrap = (WrapDI *)calloc(1, sizeof(*wrap));
    if (!wrap) {
        *out = real_di;
        return hr;
    }
    wrap->lpVtbl = &wrap_di_vtbl;
    wrap->ref = 1;
    wrap->real = real_di;
    *out = (LPDIRECTINPUTA)wrap;
    return DI_OK;
}

static BOOL is_eacom_key(HKEY root, LPCSTR sub)
{
    return root == HKEY_LOCAL_MACHINE && sub && _strnicmp(sub, "Software\\EACom", 14) == 0
        && (sub[14] == 0 || sub[14] == '\\');
}

static LONG WINAPI hook_RegOpenKeyExA(HKEY root, LPCSTR sub, DWORD opts, REGSAM sam, PHKEY out)
{
    LONG r;
    if (!is_eacom_key(root, sub)) return real_RegOpenKeyExA(root, sub, opts, sam, out);
    r = real_RegOpenKeyExA(HKEY_CURRENT_USER, sub, opts, sam, out);
    LOG("registry: open HKCU\\%s -> %ld\n", sub, r);
    if (r == ERROR_FILE_NOT_FOUND) {
        r = real_RegOpenKeyExA(HKEY_LOCAL_MACHINE, sub, opts, sam, out);
        LOG("registry: open HKLM\\%s -> %ld\n", sub, r);
    }
    return r;
}

static LONG WINAPI hook_RegCreateKeyExA(HKEY root, LPCSTR sub, DWORD res, LPSTR cls, DWORD opts,
                                        REGSAM sam, LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    LONG r;
    if (!is_eacom_key(root, sub)) return real_RegCreateKeyExA(root, sub, res, cls, opts, sam, sa, out, disp);
    r = real_RegCreateKeyExA(HKEY_CURRENT_USER, sub, res, cls, opts, sam, sa, out, disp);
    LOG("registry: create HKCU\\%s -> %ld\n", sub, r);
    return r;
}

/* With the EA auth service gone, the engine shows an "Authorization Error ...
   but program will proceed." box before every race. Answer it without
   showing it; every other message box reaches the player. */
static int WINAPI hook_MessageBoxA(HWND hwnd, LPCSTR text, LPCSTR caption, UINT type)
{
    if (caption && strcmp(caption, "Authorization Error") == 0) {
        LOG("suppressed message box: %s\n", caption);
        return IDOK;
    }
    return real_MessageBoxA(hwnd, text, caption, type);
}

static void hook_import(HMODULE mod, const char *dll, const char *func, void *hook)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *imp;
    int hooked = 0;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress);
         dir->VirtualAddress && imp->Name; imp++) {
        IMAGE_THUNK_DATA *names, *iat;
        if (_stricmp((const char *)(base + imp->Name), dll) != 0 || !imp->OriginalFirstThunk) continue;
        names = (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
        iat = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++) {
            DWORD old;
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            if (strcmp((const char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name, func) != 0)
                continue;
            if (!VirtualProtect(&iat->u1.Function, sizeof(iat->u1.Function), PAGE_READWRITE, &old)) continue;
            iat->u1.Function = (ULONG_PTR)hook;
            VirtualProtect(&iat->u1.Function, sizeof(iat->u1.Function), old, &old);
            hooked++;
        }
    }
    LOG("hook %s!%s: %d slot(s)\n", dll, func, hooked);
}

static void install_hooks(HMODULE mod)
{
    HMODULE advapi = GetModuleHandleA("advapi32.dll"), user = GetModuleHandleA("user32.dll");
    HMODULE dinput = GetModuleHandleA("dinput.dll");
    real_RegOpenKeyExA = (void *)GetProcAddress(advapi, "RegOpenKeyExA");
    real_RegCreateKeyExA = (void *)GetProcAddress(advapi, "RegCreateKeyExA");
    real_MessageBoxA = (void *)GetProcAddress(user, "MessageBoxA");
    real_DirectInputCreateA = dinput ? (void *)GetProcAddress(dinput, "DirectInputCreateA") : NULL;
    hook_import(mod, "ADVAPI32.dll", "RegOpenKeyExA", hook_RegOpenKeyExA);
    hook_import(mod, "ADVAPI32.dll", "RegCreateKeyExA", hook_RegCreateKeyExA);
    hook_import(mod, "USER32.dll", "MessageBoxA", hook_MessageBoxA);
    if (real_DirectInputCreateA)
        hook_import(mod, "DINPUT.dll", "DirectInputCreateA", hook_DirectInputCreateA);
}

/* ------------------------------------------------------------------ */
/* Window and message loop                                             */
/* ------------------------------------------------------------------ */
static const char *kClassName = "NWR_Wine_Host_Class";
static DWORD g_launcher_pid;

static void return_foreground_permission(void)
{
    /* The launcher waits for this process before activating its window.
       Grant permission while the game still owns the foreground; otherwise
       Windows can reject the launcher's SetForegroundWindow on return. */
    if (g_launcher_pid) AllowSetForegroundWindow(g_launcher_pid);
}

static LRESULT CALLBACK host_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLOSE:
        return_foreground_permission();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcA(hwnd, msg, wp, lp);
    }
}


/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    HRESULT hr;
    HMODULE mod;
    HRESULT (WINAPI *get_class_object)(REFCLSID, REFIID, void **) = NULL;
    IClassFactory *factory = NULL;
    Host host;
    WNDCLASSEXA wc;
    RECT cr;
    SIZEL extent;
    int width = 640, height = 480;
    const char *dll_path = NULL;
    const char *params_path = NULL;
    const char *joy_config_path = NULL;
    const char *title = "NASCAR Web Racing";
    const char *icon_path = NULL;
    int i;

    g_log = fopen("host.log", "w");
    joy_config_defaults(&g_joy_cfg);
    LOG("host: original eanascrx.dll ActiveX container\n");
    LOG("host: command line:");
    for (i = 0; i < argc; i++) LOG(" %s", argv[i]);
    LOG("\n");

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dll") == 0 && i + 1 < argc) dll_path = argv[++i];
        else if (strcmp(argv[i], "--params") == 0 && i + 1 < argc) params_path = argv[++i];
        else if (strcmp(argv[i], "--joy-config") == 0 && i + 1 < argc) joy_config_path = argv[++i];
        else if (strcmp(argv[i], "--launcher-pid") == 0 && i + 1 < argc) g_launcher_pid = (DWORD)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) width = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) height = atoi(argv[++i]);
        else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) title = argv[++i];
        else if (strcmp(argv[i], "--icon") == 0 && i + 1 < argc) icon_path = argv[++i];
        else if (argv[i][0] != '-' && !dll_path) dll_path = argv[i];
        else if (argv[i][0] != '-' && !params_path) params_path = argv[i];
    }
    if (!dll_path) dll_path = "eanascrx.dll";
    if (params_path) load_params(params_path);
    if (joy_config_path) {
        WCHAR wini[MAX_PATH];
        if (MultiByteToWideChar(CP_ACP, 0, joy_config_path, -1, wini, MAX_PATH)) {
            joy_load_ini_w(wini, &g_joy_cfg);
            LOG("host: loaded joy config from %s (has_device=%d name='%s' steer=%s ffb=%d)\n",
                joy_config_path, g_joy_cfg.has_device, g_joy_cfg.device_name,
                joy_axis_name_a(g_joy_cfg.steer_axis), g_joy_cfg.ffb_enabled);
        }
    }

    {
        const WCHAR *w = param_lookup(L"WIDTH");
        if (w) width = _wtoi(w);
        w = param_lookup(L"HEIGHT");
        if (w) height = _wtoi(w);
    }
    LOG("host: window %dx%d\n", width, height);

    memset(&host, 0, sizeof(host));
    host.ref = 1;
    host.hinst = GetModuleHandleA(NULL);
    host.client_site.lpVtbl = &client_site_vtbl; host.client_site.host = &host;
    host.inplace_site.lpVtbl = &inplace_site_vtbl; host.inplace_site.host = &host;
    host.inplace_frame.lpVtbl = &inplace_frame_vtbl; host.inplace_frame.host = &host;
    host.inplace_uiwindow.lpVtbl = &inplace_uiwindow_vtbl; host.inplace_uiwindow.host = &host;
    host.control_site.lpVtbl = &control_site_vtbl; host.control_site.host = &host;
    host.ambient.lpVtbl = &ambient_vtbl; host.ambient.host = &host;
    host.propbag.lpVtbl = &propbag_vtbl; host.propbag.host = &host;

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = host_wndproc;
    wc.hInstance = host.hinst;
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = kClassName;
    if (icon_path) {
        /* Optional; the launcher extracts it from the disc during setup. */
        wc.hIcon = LoadImageA(NULL, icon_path, IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                              GetSystemMetrics(SM_CYICON), LR_LOADFROMFILE);
        wc.hIconSm = LoadImageA(NULL, icon_path, IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                GetSystemMetrics(SM_CYSMICON), LR_LOADFROMFILE);
        LOG("host: icon %s %s\n", icon_path, wc.hIcon ? "loaded" : "not found");
    }
    if (!RegisterClassExA(&wc)) {
        LOG("host: RegisterClassExA failed %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    {
        /* WIDTH/HEIGHT are the engine's render size: make that the client area. */
        RECT wr = {0, 0, width, height};
        AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
        host.hwnd = CreateWindowExA(0, kClassName, title,
                                    WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    CW_USEDEFAULT, CW_USEDEFAULT,
                                    wr.right - wr.left, wr.bottom - wr.top,
                                    NULL, NULL, host.hinst, NULL);
    }
    if (!host.hwnd) { LOG("host: CreateWindowExA failed %lu\n", (unsigned long)GetLastError()); return 1; }
    ShowWindow(host.hwnd, SW_SHOW);
    UpdateWindow(host.hwnd);

    hr = OleInitialize(NULL);
    LOG("OleInitialize: %08lX\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;

    mod = LoadLibraryA(dll_path);
    LOG("LoadLibraryA(%s): %p (err %lu)\n", dll_path, (void *)mod, (unsigned long)GetLastError());
    if (!mod) return 1;
    install_hooks(mod);
    get_class_object = (void *)GetProcAddress(mod, "DllGetClassObject");
    if (!get_class_object) { LOG("host: no DllGetClassObject\n"); return 1; }

    hr = get_class_object(&CLSID_wwwctl, &IID_IClassFactory, (void **)&factory);
    LOG("DllGetClassObject(factory): %08lX\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;

    hr = IClassFactory_CreateInstance(factory, NULL, &IID_IOleObject, (void **)&host.ole);
    LOG("CreateInstance(IOleObject): %08lX\n", (unsigned long)hr);
    IClassFactory_Release(factory);
    if (FAILED(hr)) return 1;

    hr = IOleObject_QueryInterface(host.ole, &IID_IPersistStreamInit_, (void **)&host.persist_stream);
    LOG("QI(IPersistStreamInit): %08lX\n", (unsigned long)hr);
    hr = IOleObject_QueryInterface(host.ole, &IID_IPersistPropertyBag_, (void **)&host.persist_bag);
    LOG("QI(IPersistPropertyBag): %08lX\n", (unsigned long)hr);

    hr = IOleObject_SetClientSite(host.ole, (IOleClientSite *)&host.client_site);
    LOG("SetClientSite: %08lX\n", (unsigned long)hr);
    if (host.persist_stream) {
        hr = IPersistStreamInit_InitNew(host.persist_stream);
        LOG("IPersistStreamInit::InitNew: %08lX\n", (unsigned long)hr);
    }
    if (host.persist_bag) {
        hr = IPersistPropertyBag_Load(host.persist_bag, (IPropertyBag *)&host.propbag, NULL);
        LOG("IPersistPropertyBag::Load: %08lX\n", (unsigned long)hr);
    }

    GetClientRect(host.hwnd, &cr);
    extent.cx = MulDiv(cr.right - cr.left, 2540, 96);
    extent.cy = MulDiv(cr.bottom - cr.top, 2540, 96);
    hr = IOleObject_SetExtent(host.ole, DVASPECT_CONTENT, &extent);
    LOG("SetExtent(%ldx%ld himetric): %08lX\n",
        (long)extent.cx, (long)extent.cy, (unsigned long)hr);
    hr = IOleObject_SetHostNames(host.ole, L"NWR Wine Host", L"nwr");
    LOG("SetHostNames: %08lX\n", (unsigned long)hr);

    hr = IOleObject_DoVerb(host.ole, OLEIVERB_INPLACEACTIVATE, NULL,
                           (IOleClientSite *)&host.client_site, 0, host.hwnd, &cr);
    LOG("DoVerb(INPLACEACTIVATE): %08lX\n", (unsigned long)hr);
    if (SUCCEEDED(hr)) {
        IOleObject_QueryInterface(host.ole, &IID_IOleInPlaceObject, (void **)&host.inplace);
        IOleObject_QueryInterface(host.ole, &IID_IOleInPlaceActiveObject, (void **)&host.inplace_active);
        if (host.inplace) {
            RECT rc; GetClientRect(host.hwnd, &rc);
            hr = IOleInPlaceObject_SetObjectRects(host.inplace, &rc, &rc);
            LOG("SetObjectRects: %08lX\n", (unsigned long)hr);
        }
        if (host.inplace_active) {
            hr = IOleInPlaceActiveObject_OnFrameWindowActivate(host.inplace_active, TRUE);
            LOG("OnFrameWindowActivate: %08lX\n", (unsigned long)hr);
        }
        SetFocus(host.hwnd);
    }

    LOG("host: entering message loop\n");
    for (;;) {
        MSG msg;
        BOOL r = GetMessageA(&msg, NULL, 0, 0);
        if (r <= 0) break;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    LOG("host: message loop ended\n");
    return_foreground_permission();
    if (g_log) fflush(g_log);
    /* The original control's Release path can wait for its multiplayer
       thread (especially after the peer exits).  This process is a
       diagnostic container, so terminate without that teardown wait. */
    ExitProcess(0);
    return 0;
}
