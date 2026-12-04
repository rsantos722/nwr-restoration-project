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
#include <windows.h>
#include <ole2.h>
#include <oleauto.h>
#include <ocidl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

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
    real_RegOpenKeyExA = (void *)GetProcAddress(advapi, "RegOpenKeyExA");
    real_RegCreateKeyExA = (void *)GetProcAddress(advapi, "RegCreateKeyExA");
    real_MessageBoxA = (void *)GetProcAddress(user, "MessageBoxA");
    hook_import(mod, "ADVAPI32.dll", "RegOpenKeyExA", hook_RegOpenKeyExA);
    hook_import(mod, "ADVAPI32.dll", "RegCreateKeyExA", hook_RegCreateKeyExA);
    hook_import(mod, "USER32.dll", "MessageBoxA", hook_MessageBoxA);
}

/* ------------------------------------------------------------------ */
/* Window and message loop                                             */
/* ------------------------------------------------------------------ */
static const char *kClassName = "NWR_Wine_Host_Class";

static LRESULT CALLBACK host_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLOSE:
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
    const char *title = "NASCAR Web Racing";
    int i;

    g_log = fopen("host.log", "w");
    LOG("host: original eanascrx.dll ActiveX container\n");
    LOG("host: command line:");
    for (i = 0; i < argc; i++) LOG(" %s", argv[i]);
    LOG("\n");

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dll") == 0 && i + 1 < argc) dll_path = argv[++i];
        else if (strcmp(argv[i], "--params") == 0 && i + 1 < argc) params_path = argv[++i];
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) width = atoi(argv[++i]);
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) height = atoi(argv[++i]);
        else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) title = argv[++i];
        else if (argv[i][0] != '-' && !dll_path) dll_path = argv[i];
        else if (argv[i][0] != '-' && !params_path) params_path = argv[i];
    }
    if (!dll_path) dll_path = "eanascrx.dll";
    if (params_path) load_params(params_path);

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
    if (g_log) fflush(g_log);
    /* The original control's Release path can wait for its multiplayer
       thread (especially after the peer exits).  This process is a
       diagnostic container, so terminate without that teardown wait. */
    ExitProcess(0);
    return 0;
}
