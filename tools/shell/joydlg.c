/*
 * joydlg.c -- Win32 modal Controller Setup dialog with live DirectInput 5.0
 *             preview, click-to-bind auto-detection, and Force Feedback test.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define _WIN32_IE 0x0600
#define _WIN32_WINNT 0x0501
#define DIRECTINPUT_VERSION 0x0500
#include <windows.h>
#include <commctrl.h>
#include <dinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "joymap.h"
#include "joydlg.h"

#define MAX_JOY_DEVS 16
#define TIMER_POLL     10
#define TIMER_FFB_STOP 11

enum {
    ID_J_DEV = 300,
    ID_J_REFRESH,
    ID_J_DEVINFO,
    ID_J_FFB,
    ID_J_FFB_INV,
    ID_J_TESTFFB,
    ID_J_FFBSTATUS,
    ID_J_PREVIEW,
    ID_J_HINT,
    ID_J_DEADZONE,
    ID_J_DEADZONE_SPIN,
    ID_J_RESET,
    ID_J_VAL0 = 400,   /* + row: current binding text */
    ID_J_BIND0 = 420   /* + row: Bind button */
};

enum {
    CAP_NONE = 0,
    CAP_STEER,
    CAP_THROTTLE,
    CAP_BRAKE,
    CAP_BTN0,
    CAP_BTN1,
    CAP_BTN2,
    CAP_BTN3
};

/* One row per game control; row i is captured as CAP_STEER + i. */
#define JOY_ROWS 7
static const WCHAR *kRowNames[JOY_ROWS] = {
    L"Steering", L"Throttle", L"Brake",
    L"Change Camera", L"Shift Forward", L"Look Behind", L"Shift Reverse"
};

typedef struct JoyDevEntry {
    GUID guid;
    char name[128];
    BOOL has_ffb;
    int axes;
    int buttons;
} JoyDevEntry;

typedef struct JoyDlg {
    HWND hwnd;
    HWND preview_hwnd;
    HINSTANCE inst;
    HFONT font;
    const WCHAR *ini_path;
    BOOL running;
    BOOL accepted;
    BOOL syncing;

    LPDIRECTINPUTA di;
    JoyDevEntry devs[MAX_JOY_DEVS];
    int dev_count;

    LPDIRECTINPUTDEVICE2A dev2;
    LPDIRECTINPUTEFFECT ffb_eff;
    BOOL ffb_testing;
    BOOL dev_has_ffb;
    unsigned int axis_mask;

    JoyConfig cfg;
    DIJOYSTATE raw;
    BOOL raw_valid;
    JoyPreview preview;

    int capture;
    LONG cap_rest_axes[JOY_AXIS_COUNT];
    BYTE cap_rest_btns[32];
    DWORD cap_rest_pov;
} JoyDlg;

/* ------------------------------------------------------------------ */
/* Human-readable binding descriptions                                 */
/* ------------------------------------------------------------------ */
static void describe_analog(const JoyAnalogBind *b, WCHAR *out, int n)
{
    if (b->type >= JOY_SRC_AXIS_FULL && b->type <= JOY_SRC_AXIS_POS &&
        b->index >= 0 && b->index < JOY_AXIS_COUNT) {
        static const WCHAR *suffix[] = { L"", L" (reversed)", L" (- half)", L" (+ half)" };
        _snwprintf(out, n, L"%ls Axis%ls", joy_axis_name_w(b->index), suffix[b->type - JOY_SRC_AXIS_FULL]);
    } else if (b->type == JOY_SRC_BUTTON && b->index >= 0 && b->index < 32) {
        _snwprintf(out, n, L"Button %d", b->index + 1);
    } else {
        lstrcpynW(out, L"Not bound", n);
    }
    out[n - 1] = 0;
}

static void describe_button(const JoyButtonBind *b, WCHAR *out, int n)
{
    static const WCHAR *pov[] = { L"D-pad Up", L"D-pad Right", L"D-pad Down", L"D-pad Left" };
    if (b->type == JOY_BTN_BUTTON && b->index >= 0 && b->index < 32)
        _snwprintf(out, n, L"Button %d", b->index + 1);
    else if (b->type >= JOY_BTN_POV_UP && b->type <= JOY_BTN_POV_LEFT)
        lstrcpynW(out, pov[b->type - JOY_BTN_POV_UP], n);
    else
        lstrcpynW(out, L"Not bound", n);
    out[n - 1] = 0;
}

static void describe_row(const JoyConfig *c, int row, WCHAR *out, int n)
{
    switch (row) {
    case 0:
        if (c->steer_axis >= 0 && c->steer_axis < JOY_AXIS_COUNT)
            _snwprintf(out, n, L"%ls Axis%ls", joy_axis_name_w(c->steer_axis),
                       c->steer_invert ? L" (reversed)" : L"");
        else
            lstrcpynW(out, L"Not bound", n);
        out[n - 1] = 0;
        break;
    case 1: describe_analog(&c->throttle, out, n); break;
    case 2: describe_analog(&c->brake, out, n); break;
    default: describe_button(&c->buttons[row - 3], out, n); break;
    }
}

static void clear_row(JoyConfig *c, int row)
{
    switch (row) {
    case 0: c->steer_axis = JOY_AXIS_NONE; c->steer_invert = 0; break;
    case 1: c->throttle.type = JOY_SRC_NONE; c->throttle.index = 0; break;
    case 2: c->brake.type = JOY_SRC_NONE; c->brake.index = 0; break;
    default: c->buttons[row - 3].type = JOY_BTN_NONE; c->buttons[row - 3].index = 0; break;
    }
}

/* ------------------------------------------------------------------ */
/* DirectInput device lifecycle & FFB test                             */
/* ------------------------------------------------------------------ */
static void stop_ffb_test(JoyDlg *d, const WCHAR *status)
{
    KillTimer(d->hwnd, TIMER_FFB_STOP);
    if (d->ffb_eff) {
        IDirectInputEffect_Stop(d->ffb_eff);
        IDirectInputEffect_Release(d->ffb_eff);
        d->ffb_eff = NULL;
    }
    if (d->ffb_testing && d->dev2) {
        DIPROPDWORD dipdw;
        IDirectInputDevice2_Unacquire(d->dev2);
        memset(&dipdw, 0, sizeof(dipdw));
        dipdw.diph.dwSize = sizeof(DIPROPDWORD);
        dipdw.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        dipdw.diph.dwHow = DIPH_DEVICE;
        dipdw.dwData = DIPROPAUTOCENTER_ON;
        IDirectInputDevice2_SetProperty(d->dev2, DIPROP_AUTOCENTER, &dipdw.diph);
        IDirectInputDevice2_SetCooperativeLevel(d->dev2, d->hwnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
        IDirectInputDevice2_Acquire(d->dev2);
    }
    d->ffb_testing = FALSE;
    if (status && d->hwnd) SetDlgItemTextW(d->hwnd, ID_J_FFBSTATUS, status);
}

static void close_active_device(JoyDlg *d)
{
    stop_ffb_test(d, L"");
    if (d->dev2) {
        IDirectInputDevice2_Unacquire(d->dev2);
        IDirectInputDevice2_Release(d->dev2);
        d->dev2 = NULL;
    }
    d->dev_has_ffb = FALSE;
    d->axis_mask = 0;
    d->raw_valid = FALSE;
    memset(&d->raw, 0, sizeof(d->raw));
    memset(&d->preview, 0, sizeof(d->preview));
}

static void update_ffb_controls(JoyDlg *d)
{
    BOOL ffb_checked = IsDlgButtonChecked(d->hwnd, ID_J_FFB) == BST_CHECKED;
    EnableWindow(GetDlgItem(d->hwnd, ID_J_FFB_INV), ffb_checked);
    EnableWindow(GetDlgItem(d->hwnd, ID_J_TESTFFB), d->dev2 && d->dev_has_ffb && ffb_checked);
}

static void open_selected_device(JoyDlg *d)
{
    int sel = (int)SendDlgItemMessageW(d->hwnd, ID_J_DEV, CB_GETCURSEL, 0, 0);
    int dev_idx = -1;
    LPDIRECTINPUTDEVICEA dev1 = NULL;
    DIDEVCAPS caps;
    WCHAR info[160];
    HRESULT hr;

    close_active_device(d);

    if (sel <= 0) {
        /* Auto: pick first enumerated device if any */
        if (d->dev_count > 0) dev_idx = 0;
    } else if (sel - 1 < d->dev_count) {
        dev_idx = sel - 1;
    }

    if (dev_idx < 0 || !d->di) {
        SetDlgItemTextW(d->hwnd, ID_J_DEVINFO,
            L"No DirectInput controller detected. Plug in a wheel or gamepad and click Refresh.");
        update_ffb_controls(d);
        if (d->preview_hwnd) InvalidateRect(d->preview_hwnd, NULL, FALSE);
        return;
    }

    hr = IDirectInput_CreateDevice(d->di, &d->devs[dev_idx].guid, &dev1, NULL);
    if (FAILED(hr) || !dev1) {
        SetDlgItemTextW(d->hwnd, ID_J_DEVINFO, L"Could not open selected controller.");
        update_ffb_controls(d);
        return;
    }

    hr = IDirectInputDevice_QueryInterface(dev1, &IID_IDirectInputDevice2A, (void **)&d->dev2);
    IDirectInputDevice_Release(dev1);
    if (FAILED(hr) || !d->dev2) {
        SetDlgItemTextW(d->hwnd, ID_J_DEVINFO, L"Controller does not support DirectInput 5.0.");
        update_ffb_controls(d);
        return;
    }

    IDirectInputDevice2_SetDataFormat(d->dev2, &c_dfDIJoystick);
    IDirectInputDevice2_SetCooperativeLevel(d->dev2, d->hwnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
    d->axis_mask = joy_normalize_axes((LPDIRECTINPUTDEVICEA)d->dev2);

    memset(&caps, 0, sizeof(caps));
    caps.dwSize = sizeof(caps);
    if (SUCCEEDED(IDirectInputDevice2_GetCapabilities(d->dev2, &caps))) {
        d->dev_has_ffb = (caps.dwFlags & DIDC_FORCEFEEDBACK) != 0;
        _snwprintf(info, 160, L"%hs — %lu axes, %lu buttons, %ls",
                   d->devs[dev_idx].name,
                   (unsigned long)caps.dwAxes,
                   (unsigned long)caps.dwButtons,
                   d->dev_has_ffb ? L"Force Feedback supported" : L"no Force Feedback");
    } else {
        d->dev_has_ffb = d->devs[dev_idx].has_ffb;
        _snwprintf(info, 160, L"Connected: %hs", d->devs[dev_idx].name);
    }
    info[159] = 0;
    SetDlgItemTextW(d->hwnd, ID_J_DEVINFO, info);

    IDirectInputDevice2_Acquire(d->dev2);
    update_ffb_controls(d);
    if (d->preview_hwnd) InvalidateRect(d->preview_hwnd, NULL, FALSE);
}

static BOOL CALLBACK enum_devs_cb(LPCDIDEVICEINSTANCEA ddi, LPVOID pvRef)
{
    JoyDlg *d = (JoyDlg *)pvRef;
    LPDIRECTINPUTDEVICEA dev = NULL;
    JoyDevEntry *e;
    if (d->dev_count >= MAX_JOY_DEVS) return DIENUM_STOP;
    e = &d->devs[d->dev_count];
    memset(e, 0, sizeof(*e));
    e->guid = ddi->guidInstance;
    lstrcpynA(e->name, ddi->tszProductName, sizeof(e->name));
    if (SUCCEEDED(IDirectInput_CreateDevice(d->di, &ddi->guidInstance, &dev, NULL)) && dev) {
        DIDEVCAPS caps;
        memset(&caps, 0, sizeof(caps));
        caps.dwSize = sizeof(caps);
        if (SUCCEEDED(IDirectInputDevice_GetCapabilities(dev, &caps))) {
            e->has_ffb = (caps.dwFlags & DIDC_FORCEFEEDBACK) != 0;
            e->axes = (int)caps.dwAxes;
            e->buttons = (int)caps.dwButtons;
        }
        IDirectInputDevice_Release(dev);
    }
    d->dev_count++;
    return DIENUM_CONTINUE;
}

static void refresh_devices(JoyDlg *d)
{
    HWND cb = GetDlgItem(d->hwnd, ID_J_DEV);
    int i, sel = 0;
    WCHAR label[160];

    close_active_device(d);
    d->dev_count = 0;
    if (d->di)
        IDirectInput_EnumDevices(d->di, DIDEVTYPE_JOYSTICK, enum_devs_cb, d, DIEDFL_ATTACHEDONLY);

    d->syncing = TRUE;
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"Auto (first connected controller)");
    for (i = 0; i < d->dev_count; i++) {
        _snwprintf(label, 160, L"%hs%ls", d->devs[i].name, d->devs[i].has_ffb ? L"  [FFB]" : L"");
        label[159] = 0;
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)label);
        if (d->cfg.has_device) {
            if (joy_guid_equal(&d->devs[i].guid, &d->cfg.device_guid)) sel = i + 1;
            else if (sel == 0 && d->cfg.device_name[0] &&
                     _stricmp(d->devs[i].name, d->cfg.device_name) == 0) sel = i + 1;
        }
    }
    SendMessageW(cb, CB_SETCURSEL, sel, 0);
    d->syncing = FALSE;

    open_selected_device(d);
}

static void start_ffb_test(JoyDlg *d)
{
    DIPROPDWORD dipdw;
    DIEFFECT eff;
    DIPERIODIC per;
    DWORD axes[1] = { DIJOFS_X };
    LONG dirs[1] = { 0 };
    HRESULT hr;

    stop_ffb_test(d, L"");
    if (!d->dev2 || !d->dev_has_ffb) return;

    IDirectInputDevice2_Unacquire(d->dev2);
    hr = IDirectInputDevice2_SetCooperativeLevel(d->dev2, d->hwnd, DISCL_EXCLUSIVE | DISCL_FOREGROUND);
    if (FAILED(hr)) {
        SetDlgItemTextW(d->hwnd, ID_J_FFBSTATUS, L"Exclusive access denied.");
        IDirectInputDevice2_SetCooperativeLevel(d->dev2, d->hwnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
        IDirectInputDevice2_Acquire(d->dev2);
        return;
    }

    memset(&dipdw, 0, sizeof(dipdw));
    dipdw.diph.dwSize = sizeof(DIPROPDWORD);
    dipdw.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    dipdw.diph.dwHow = DIPH_DEVICE;
    dipdw.dwData = DIPROPAUTOCENTER_OFF;
    IDirectInputDevice2_SetProperty(d->dev2, DIPROP_AUTOCENTER, &dipdw.diph);

    hr = IDirectInputDevice2_Acquire(d->dev2);
    if (FAILED(hr)) {
        SetDlgItemTextW(d->hwnd, ID_J_FFBSTATUS, L"Could not acquire device.");
        IDirectInputDevice2_SetCooperativeLevel(d->dev2, d->hwnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
        IDirectInputDevice2_Acquire(d->dev2);
        return;
    }

    memset(&per, 0, sizeof(per));
    per.dwMagnitude = 6000;
    per.lOffset = 0;
    per.dwPhase = 0;
    per.dwPeriod = 70000;

    memset(&eff, 0, sizeof(eff));
    eff.dwSize = sizeof(eff);
    eff.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    eff.dwDuration = 600000;
    eff.dwGain = DI_FFNOMINALMAX;
    eff.dwTriggerButton = DIEB_NOTRIGGER;
    eff.cAxes = 1;
    eff.rgdwAxes = axes;
    eff.rglDirection = dirs;
    eff.cbTypeSpecificParams = sizeof(per);
    eff.lpvTypeSpecificParams = &per;

    d->ffb_testing = TRUE;
    hr = IDirectInputDevice2_CreateEffect(d->dev2, &GUID_Sine, &eff, &d->ffb_eff, NULL);
    if (FAILED(hr) || !d->ffb_eff) {
        DICONSTANTFORCE cf;
        cf.lMagnitude = 5000;
        eff.cbTypeSpecificParams = sizeof(cf);
        eff.lpvTypeSpecificParams = &cf;
        hr = IDirectInputDevice2_CreateEffect(d->dev2, &GUID_ConstantForce, &eff, &d->ffb_eff, NULL);
    }

    if (SUCCEEDED(hr) && d->ffb_eff && SUCCEEDED(IDirectInputEffect_Start(d->ffb_eff, 1, 0))) {
        SetDlgItemTextW(d->hwnd, ID_J_FFBSTATUS, L"Testing Force Feedback...");
        SetTimer(d->hwnd, TIMER_FFB_STOP, 700, NULL);
        return;
    }

    stop_ffb_test(d, L"FFB effect not supported.");
}

/* ------------------------------------------------------------------ */
/* Sync config <-> controls                                            */
/* ------------------------------------------------------------------ */
static void update_binding_texts(JoyDlg *d)
{
    int i;
    WCHAR txt[64];
    for (i = 0; i < JOY_ROWS; i++) {
        if (d->capture == CAP_STEER + i)
            lstrcpynW(txt, i == 0 ? L"Turn right..." : i < 3 ? L"Press it..." : L"Press a button...", 64);
        else
            describe_row(&d->cfg, i, txt, 64);
        SetDlgItemTextW(d->hwnd, ID_J_VAL0 + i, txt);
        SetDlgItemTextW(d->hwnd, ID_J_BIND0 + i, d->capture == CAP_STEER + i ? L"Cancel" : L"Bind");
    }
}

static void sync_controls_from_cfg(JoyDlg *d)
{
    d->syncing = TRUE;
    update_binding_texts(d);
    SendDlgItemMessageW(d->hwnd, ID_J_DEADZONE_SPIN, UDM_SETPOS32, 0, d->cfg.steer_deadzone);
    CheckDlgButton(d->hwnd, ID_J_FFB, d->cfg.ffb_enabled ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(d->hwnd, ID_J_FFB_INV, d->cfg.ffb_invert ? BST_CHECKED : BST_UNCHECKED);
    d->syncing = FALSE;
    update_ffb_controls(d);
}

static void read_cfg_from_controls(JoyDlg *d)
{
    int sel, dz;
    if (d->syncing) return;

    sel = (int)SendDlgItemMessageW(d->hwnd, ID_J_DEV, CB_GETCURSEL, 0, 0);
    if (sel > 0 && sel - 1 < d->dev_count) {
        d->cfg.has_device = 1;
        d->cfg.device_guid = d->devs[sel - 1].guid;
        lstrcpynA(d->cfg.device_name, d->devs[sel - 1].name, sizeof(d->cfg.device_name));
    } else {
        d->cfg.has_device = 0;
        memset(&d->cfg.device_guid, 0, sizeof(d->cfg.device_guid));
        d->cfg.device_name[0] = 0;
    }

    dz = (int)GetDlgItemInt(d->hwnd, ID_J_DEADZONE, NULL, FALSE);
    if (dz < 0) dz = 0;
    if (dz > 30) dz = 30;
    d->cfg.steer_deadzone = dz;

    d->cfg.ffb_enabled = (IsDlgButtonChecked(d->hwnd, ID_J_FFB) == BST_CHECKED) ? 1 : 0;
    d->cfg.ffb_invert = (IsDlgButtonChecked(d->hwnd, ID_J_FFB_INV) == BST_CHECKED) ? 1 : 0;
    update_ffb_controls(d);
}

/* ------------------------------------------------------------------ */
/* Click-to-bind auto-detection                                        */
/* ------------------------------------------------------------------ */
#define HINT_IDLE L"Click Bind, then move the control you want to use."

static void cancel_capture(JoyDlg *d)
{
    d->capture = CAP_NONE;
    update_binding_texts(d);
    SetDlgItemTextW(d->hwnd, ID_J_HINT, HINT_IDLE);
}

static void start_capture(JoyDlg *d, int cap)
{
    int i;
    if (d->capture == cap) { cancel_capture(d); return; }
    if (!d->dev2) {
        SetDlgItemTextW(d->hwnd, ID_J_HINT, L"Connect a controller and click Refresh first.");
        return;
    }
    d->capture = cap;
    for (i = 0; i < JOY_AXIS_COUNT; i++)
        d->cap_rest_axes[i] = d->raw_valid ? joy_read_axis(&d->raw, i) : 0;
    memcpy(d->cap_rest_btns, d->raw.rgbButtons, sizeof(d->cap_rest_btns));
    d->cap_rest_pov = d->raw_valid ? d->raw.rgdwPOV[0] : 0xFFFFFFFFu;
    update_binding_texts(d);
    SetDlgItemTextW(d->hwnd, ID_J_HINT, L"Esc cancels, Delete clears the binding.");
}

static void clear_capture_row(JoyDlg *d)
{
    if (d->capture == CAP_NONE) return;
    clear_row(&d->cfg, d->capture - CAP_STEER);
    cancel_capture(d);
}

static void check_capture(JoyDlg *d)
{
    int a, b;
    if (d->capture == CAP_NONE || !d->raw_valid) return;

    if (d->capture == CAP_STEER) {
        int best_a = -1;
        LONG best_delta = 0;
        for (a = 0; a < JOY_AXIS_COUNT; a++) {
            LONG delta, ad;
            if (d->axis_mask && !(d->axis_mask & (1u << a))) continue;
            delta = joy_read_axis(&d->raw, a) - d->cap_rest_axes[a];
            ad = delta < 0 ? -delta : delta;
            if (ad > 450 && ad > (best_delta < 0 ? -best_delta : best_delta)) {
                best_a = a;
                best_delta = delta;
            }
        }
        if (best_a >= 0) {
            d->cfg.steer_axis = best_a;
            d->cfg.steer_invert = (best_delta < 0) ? 1 : 0;
            sync_controls_from_cfg(d);
            cancel_capture(d);
        }
        return;
    }

    if (d->capture == CAP_THROTTLE || d->capture == CAP_BRAKE) {
        JoyAnalogBind *target = (d->capture == CAP_THROTTLE) ? &d->cfg.throttle : &d->cfg.brake;
        int best_a = -1;
        LONG best_delta = 0;
        for (a = 0; a < JOY_AXIS_COUNT; a++) {
            LONG delta, ad;
            if (d->axis_mask && !(d->axis_mask & (1u << a))) continue;
            delta = joy_read_axis(&d->raw, a) - d->cap_rest_axes[a];
            ad = delta < 0 ? -delta : delta;
            if (ad > 450 && ad > (best_delta < 0 ? -best_delta : best_delta)) {
                best_a = a;
                best_delta = delta;
            }
        }
        if (best_a >= 0) {
            LONG rest = d->cap_rest_axes[best_a];
            target->index = best_a;
            if (rest > 450 && best_delta < 0)
                target->type = JOY_SRC_AXIS_FULL_INV;
            else if (rest < -450 && best_delta > 0)
                target->type = JOY_SRC_AXIS_FULL;
            else if (best_delta < 0)
                target->type = JOY_SRC_AXIS_NEG;
            else
                target->type = JOY_SRC_AXIS_POS;
            sync_controls_from_cfg(d);
            cancel_capture(d);
            return;
        }
        for (b = 0; b < 32; b++) {
            if ((d->raw.rgbButtons[b] & 0x80) && !(d->cap_rest_btns[b] & 0x80)) {
                target->type = JOY_SRC_BUTTON;
                target->index = b;
                sync_controls_from_cfg(d);
                cancel_capture(d);
                return;
            }
        }
        return;
    }

    if (d->capture >= CAP_BTN0 && d->capture <= CAP_BTN3) {
        JoyButtonBind *target = &d->cfg.buttons[d->capture - CAP_BTN0];
        DWORD pov = d->raw.rgdwPOV[0];
        for (b = 0; b < 32; b++) {
            if ((d->raw.rgbButtons[b] & 0x80) && !(d->cap_rest_btns[b] & 0x80)) {
                target->type = JOY_BTN_BUTTON;
                target->index = b;
                sync_controls_from_cfg(d);
                cancel_capture(d);
                return;
            }
        }
        if (pov != d->cap_rest_pov && (pov & 0xFFFFu) != 0xFFFFu && pov <= 36000u) {
            if (joy_eval_pov_dir(pov, JOY_BTN_POV_UP)) target->type = JOY_BTN_POV_UP;
            else if (joy_eval_pov_dir(pov, JOY_BTN_POV_RIGHT)) target->type = JOY_BTN_POV_RIGHT;
            else if (joy_eval_pov_dir(pov, JOY_BTN_POV_DOWN)) target->type = JOY_BTN_POV_DOWN;
            else if (joy_eval_pov_dir(pov, JOY_BTN_POV_LEFT)) target->type = JOY_BTN_POV_LEFT;
            target->index = 0;
            sync_controls_from_cfg(d);
            cancel_capture(d);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Live preview custom-drawn panel                                     */
/* ------------------------------------------------------------------ */
static void draw_bar_frame(HDC dc, const RECT *r)
{
    HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(150, 150, 150));
    HGDIOBJ old_p = SelectObject(dc, pen);
    HGDIOBJ old_b = SelectObject(dc, bg);
    Rectangle(dc, r->left, r->top, r->right, r->bottom);
    SelectObject(dc, old_p);
    SelectObject(dc, old_b);
    DeleteObject(pen);
    DeleteObject(bg);
}

static void paint_preview(JoyDlg *d, HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    HDC mem;
    HBITMAP bmp;
    HGDIOBJ old_bmp, old_font;
    HBRUSH face;
    int i;
    WCHAR txt[32];
    static const WCHAR *btn_names[JOY_ACT_BTN_COUNT] = {
        L"Camera", L"Shift Fwd", L"Look Behind", L"Shift Rev"
    };

    GetClientRect(hwnd, &rc);
    mem = CreateCompatibleDC(hdc);
    bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    old_bmp = SelectObject(mem, bmp);

    face = GetSysColorBrush(COLOR_BTNFACE);
    FillRect(mem, &rc, face);
    old_font = SelectObject(mem, d->font);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, GetSysColor(COLOR_WINDOWTEXT));

    /* ---- Steering bar ---- */
    {
        RECT lbl = {0, 4, 66, 22};
        RECT bar = {70, 4, 414, 22};
        RECT val = {420, 4, rc.right, 22};
        int mid = (bar.left + bar.right) / 2;
        int half = (bar.right - bar.left - 2) / 2;
        int px = (int)(d->preview.steer * (float)half);
        HPEN mid_pen;
        HGDIOBJ op;

        DrawTextW(mem, L"Steering:", -1, &lbl, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        draw_bar_frame(mem, &bar);
        if (d->raw_valid && px != 0) {
            RECT fill = { px < 0 ? mid + px : mid, bar.top + 1, px < 0 ? mid : mid + px, bar.bottom - 1 };
            HBRUSH br = CreateSolidBrush(RGB(42, 120, 212));
            FillRect(mem, &fill, br);
            DeleteObject(br);
        }
        mid_pen = CreatePen(PS_SOLID, 1, RGB(110, 110, 110));
        op = SelectObject(mem, mid_pen);
        MoveToEx(mem, mid, bar.top + 1, NULL);
        LineTo(mem, mid, bar.bottom - 1);
        SelectObject(mem, op);
        DeleteObject(mid_pen);

        if (!d->raw_valid) lstrcpynW(txt, L"--", 32);
        else {
            int pct = (int)(d->preview.steer * 100.0f + (d->preview.steer >= 0 ? 0.5f : -0.5f));
            if (pct == 0) lstrcpynW(txt, L"Center", 32);
            else if (pct < 0) _snwprintf(txt, 32, L"L %d%%", -pct);
            else _snwprintf(txt, 32, L"R %d%%", pct);
        }
        DrawTextW(mem, txt, -1, &val, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    /* ---- Throttle bar ---- */
    {
        RECT lbl = {0, 28, 66, 46};
        RECT bar = {70, 28, 414, 46};
        RECT val = {420, 28, rc.right, 46};
        int w = (int)(d->preview.throttle * (float)(bar.right - bar.left - 2));
        DrawTextW(mem, L"Throttle:", -1, &lbl, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        draw_bar_frame(mem, &bar);
        if (d->raw_valid && w > 0) {
            RECT fill = { bar.left + 1, bar.top + 1, bar.left + 1 + w, bar.bottom - 1 };
            HBRUSH br = CreateSolidBrush(RGB(46, 160, 67));
            FillRect(mem, &fill, br);
            DeleteObject(br);
        }
        if (!d->raw_valid) lstrcpynW(txt, L"--", 32);
        else _snwprintf(txt, 32, L"%d%%", (int)(d->preview.throttle * 100.0f + 0.5f));
        DrawTextW(mem, txt, -1, &val, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    /* ---- Brake bar ---- */
    {
        RECT lbl = {0, 52, 66, 70};
        RECT bar = {70, 52, 414, 70};
        RECT val = {420, 52, rc.right, 70};
        int w = (int)(d->preview.brake * (float)(bar.right - bar.left - 2));
        DrawTextW(mem, L"Brake:", -1, &lbl, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        draw_bar_frame(mem, &bar);
        if (d->raw_valid && w > 0) {
            RECT fill = { bar.left + 1, bar.top + 1, bar.left + 1 + w, bar.bottom - 1 };
            HBRUSH br = CreateSolidBrush(RGB(210, 56, 56));
            FillRect(mem, &fill, br);
            DeleteObject(br);
        }
        if (!d->raw_valid) lstrcpynW(txt, L"--", 32);
        else _snwprintf(txt, 32, L"%d%%", (int)(d->preview.brake * 100.0f + 0.5f));
        DrawTextW(mem, txt, -1, &val, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    /* ---- 4 mapped buttons ---- */
    {
        RECT lbl = {0, 78, 66, 98};
        DrawTextW(mem, L"Buttons:", -1, &lbl, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        for (i = 0; i < JOY_ACT_BTN_COUNT; i++) {
            int bx = 70 + i * 106;
            RECT r = { bx, 78, bx + 100, 98 };
            BOOL on = d->raw_valid && d->preview.buttons[i];
            HBRUSH br = CreateSolidBrush(on ? RGB(42, 120, 212) : RGB(225, 225, 225));
            HPEN pen = CreatePen(PS_SOLID, 1, on ? RGB(28, 90, 168) : RGB(165, 165, 165));
            HGDIOBJ op = SelectObject(mem, pen);
            HGDIOBJ ob = SelectObject(mem, br);
            Rectangle(mem, r.left, r.top, r.right, r.bottom);
            SelectObject(mem, op);
            SelectObject(mem, ob);
            DeleteObject(pen);
            DeleteObject(br);
            SetTextColor(mem, on ? RGB(255, 255, 255) : RGB(70, 70, 70));
            DrawTextW(mem, btn_names[i], -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SetTextColor(mem, GetSysColor(COLOR_WINDOWTEXT));
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_font);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    JoyDlg *d = (JoyDlg *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_PAINT && d) {
        paint_preview(d, hwnd);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ */
/* Polling tick                                                        */
/* ------------------------------------------------------------------ */
static void poll_device(JoyDlg *d)
{
    HRESULT hr;
    if (!d->dev2) {
        d->raw_valid = FALSE;
        return;
    }
    IDirectInputDevice2_Poll(d->dev2);
    memset(&d->raw, 0, sizeof(d->raw));
    hr = IDirectInputDevice2_GetDeviceState(d->dev2, sizeof(d->raw), &d->raw);
    if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED) {
        if (SUCCEEDED(IDirectInputDevice2_Acquire(d->dev2))) {
            IDirectInputDevice2_Poll(d->dev2);
            hr = IDirectInputDevice2_GetDeviceState(d->dev2, sizeof(d->raw), &d->raw);
        }
    }
    if (SUCCEEDED(hr)) {
        d->raw_valid = TRUE;
        check_capture(d);
        joy_map_state(&d->cfg, &d->raw, NULL, &d->preview);
    } else {
        d->raw_valid = FALSE;
    }
    if (d->preview_hwnd) InvalidateRect(d->preview_hwnd, NULL, FALSE);
}

/* ------------------------------------------------------------------ */
/* Dialog controls & window proc                                       */
/* ------------------------------------------------------------------ */
static HWND add_ctrl(JoyDlg *d, const WCHAR *cls, const WCHAR *text, DWORD style,
                     int x, int y, int w, int h, int id)
{
    DWORD ex = (wcscmp(cls, WC_EDITW) == 0) ? WS_EX_CLIENTEDGE : 0;
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, d->hwnd, (HMENU)(INT_PTR)id, d->inst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)d->font, TRUE);
    return c;
}

static void create_joy_controls(JoyDlg *d)
{
    HWND spin;
    int i, y;

    /* Device + force feedback */
    add_ctrl(d, WC_STATICW, L"Controller:", SS_RIGHT, 14, 15, 72, 20, -1);
    add_ctrl(d, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 92, 12, 346, 240, ID_J_DEV);
    add_ctrl(d, WC_BUTTONW, L"Refresh", BS_PUSHBUTTON | WS_TABSTOP, 446, 11, 80, 24, ID_J_REFRESH);
    add_ctrl(d, WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, 92, 42, 434, 18, ID_J_DEVINFO);
    add_ctrl(d, WC_BUTTONW, L"Force Feedback", BS_AUTOCHECKBOX | WS_TABSTOP, 92, 64, 110, 20, ID_J_FFB);
    add_ctrl(d, WC_BUTTONW, L"Invert", BS_AUTOCHECKBOX | WS_TABSTOP, 206, 64, 60, 20, ID_J_FFB_INV);
    add_ctrl(d, WC_BUTTONW, L"Test", BS_PUSHBUTTON | WS_TABSTOP, 270, 62, 60, 23, ID_J_TESTFFB);
    add_ctrl(d, WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, 338, 66, 188, 18, ID_J_FFBSTATUS);

    /* Live preview */
    add_ctrl(d, WC_BUTTONW, L"Input", BS_GROUPBOX, 12, 92, 516, 124, -1);
    d->preview_hwnd = CreateWindowExW(0, L"NWRJoyPreview", L"", WS_CHILD | WS_VISIBLE,
                                      22, 110, 496, 100, d->hwnd, (HMENU)(INT_PTR)ID_J_PREVIEW, d->inst, NULL);
    SetWindowLongPtrW(d->preview_hwnd, GWLP_USERDATA, (LONG_PTR)d);

    /* Bindings: name | current binding | Bind */
    add_ctrl(d, WC_BUTTONW, L"Controls", BS_GROUPBOX, 12, 224, 516, 268, -1);
    add_ctrl(d, WC_STATICW, HINT_IDLE, SS_LEFT | SS_ENDELLIPSIS, 24, 242, 492, 18, ID_J_HINT);
    for (i = 0; i < JOY_ROWS; i++) {
        y = 266 + i * 28;
        add_ctrl(d, WC_STATICW, kRowNames[i], SS_RIGHT, 22, y + 3, 98, 20, -1);
        CreateWindowExW(WS_EX_STATICEDGE, WC_STATICW, L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
                        128, y + 1, 300, 21, d->hwnd, (HMENU)(INT_PTR)(ID_J_VAL0 + i), d->inst, NULL);
        SendDlgItemMessageW(d->hwnd, ID_J_VAL0 + i, WM_SETFONT, (WPARAM)d->font, TRUE);
        add_ctrl(d, WC_BUTTONW, L"Bind", BS_PUSHBUTTON | WS_TABSTOP, 436, y, 80, 23, ID_J_BIND0 + i);
    }
    y = 266 + JOY_ROWS * 28 + 4;
    add_ctrl(d, WC_STATICW, L"Steering deadzone:", SS_RIGHT, 12, y + 3, 108, 20, -1);
    add_ctrl(d, WC_EDITW, L"0", ES_NUMBER | WS_TABSTOP, 128, y, 44, 22, ID_J_DEADZONE);
    spin = add_ctrl(d, UPDOWN_CLASSW, L"", UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS,
                    0, 0, 0, 0, ID_J_DEADZONE_SPIN);
    SendMessageW(spin, UDM_SETBUDDY, (WPARAM)GetDlgItem(d->hwnd, ID_J_DEADZONE), 0);
    SendMessageW(spin, UDM_SETRANGE32, 0, 30);
    add_ctrl(d, WC_STATICW, L"%", SS_LEFT, 176, y + 3, 18, 20, -1);

    /* Bottom buttons */
    add_ctrl(d, WC_BUTTONW, L"Reset Defaults", BS_PUSHBUTTON | WS_TABSTOP, 12, 502, 116, 26, ID_J_RESET);
    add_ctrl(d, WC_BUTTONW, L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, 358, 502, 80, 26, IDOK);
    add_ctrl(d, WC_BUTTONW, L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 448, 502, 80, 26, IDCANCEL);
}

static LRESULT CALLBACK joy_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    JoyDlg *d = (JoyDlg *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_TIMER:
        if (!d) break;
        if (wp == TIMER_POLL) poll_device(d);
        else if (wp == TIMER_FFB_STOP) stop_ffb_test(d, L"FFB test complete.");
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (!d) break;
        switch (id) {
        case ID_J_DEV:
            if (code == CBN_SELCHANGE && !d->syncing) {
                cancel_capture(d);
                read_cfg_from_controls(d);
                open_selected_device(d);
            }
            break;
        case ID_J_REFRESH:
            cancel_capture(d);
            refresh_devices(d);
            break;
        case ID_J_FFB:
            if (code == BN_CLICKED) {
                read_cfg_from_controls(d);
                if (!d->cfg.ffb_enabled) stop_ffb_test(d, L"");
            }
            break;
        case ID_J_FFB_INV:
            if (code == BN_CLICKED) read_cfg_from_controls(d);
            break;
        case ID_J_TESTFFB:
            start_ffb_test(d);
            break;
        case ID_J_DEADZONE:
            if (code == EN_CHANGE) read_cfg_from_controls(d);
            break;
        case ID_J_RESET: {
            int keep_dev = d->cfg.has_device;
            GUID keep_guid = d->cfg.device_guid;
            char keep_name[128];
            lstrcpynA(keep_name, d->cfg.device_name, sizeof(keep_name));
            cancel_capture(d);
            joy_config_defaults(&d->cfg);
            d->cfg.has_device = keep_dev;
            d->cfg.device_guid = keep_guid;
            lstrcpynA(d->cfg.device_name, keep_name, sizeof(d->cfg.device_name));
            sync_controls_from_cfg(d);
            break;
        }
        case IDOK:
            cancel_capture(d);
            read_cfg_from_controls(d);
            joy_save_ini_w(d->ini_path, &d->cfg);
            d->accepted = TRUE;
            d->running = FALSE;
            break;
        case IDCANCEL:
            cancel_capture(d);
            d->accepted = FALSE;
            d->running = FALSE;
            break;
        default:
            if (id >= ID_J_BIND0 && id < ID_J_BIND0 + JOY_ROWS && code == BN_CLICKED)
                start_capture(d, CAP_STEER + (id - ID_J_BIND0));
            break;
        }
        return 0;
    }

    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        if (d && d->capture != CAP_NONE &&
            ((HWND)lp == GetDlgItem(hwnd, ID_J_HINT) ||
             (HWND)lp == GetDlgItem(hwnd, ID_J_VAL0 + d->capture - CAP_STEER)))
            SetTextColor((HDC)wp, RGB(180, 40, 20));
        {
            int cid = GetDlgCtrlID((HWND)lp);
            if (cid >= ID_J_VAL0 && cid < ID_J_VAL0 + JOY_ROWS)
                return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);

    case WM_CLOSE:
        if (d) {
            d->accepted = FALSE;
            d->running = FALSE;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

BOOL show_joy_dialog(HWND parent, HINSTANCE inst, HFONT font, const WCHAR *ini_path)
{
    static BOOL classes_registered = FALSE;
    JoyDlg d;
    RECT pr, wr = {0, 0, 540, 540};
    int w, h, x, y;
    MSG msg;

    if (!classes_registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = joy_dlg_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"NWRJoyDlg";
        RegisterClassW(&wc);

        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = preview_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"NWRJoyPreview";
        RegisterClassW(&wc);
        classes_registered = TRUE;
    }

    memset(&d, 0, sizeof(d));
    d.inst = inst;
    d.font = font;
    d.ini_path = ini_path;
    d.running = TRUE;
    joy_load_ini_w(ini_path, &d.cfg);

    DirectInputCreateA(inst, DIRECTINPUT_VERSION, &d.di, NULL);

    AdjustWindowRect(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
    w = wr.right - wr.left;
    h = wr.bottom - wr.top;
    GetWindowRect(parent, &pr);
    x = pr.left + ((pr.right - pr.left) - w) / 2;
    y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    d.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"NWRJoyDlg", L"Controller / Wheel Setup",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                             x, y, w, h, parent, NULL, inst, NULL);
    if (!d.hwnd) {
        if (d.di) IDirectInput_Release(d.di);
        return FALSE;
    }
    SetWindowLongPtrW(d.hwnd, GWLP_USERDATA, (LONG_PTR)&d);

    create_joy_controls(&d);
    sync_controls_from_cfg(&d);
    refresh_devices(&d);
    SetTimer(d.hwnd, TIMER_POLL, 16, NULL);

    EnableWindow(parent, FALSE);
    ShowWindow(d.hwnd, SW_SHOW);
    UpdateWindow(d.hwnd);

    while (d.running) {
        BOOL r = GetMessageW(&msg, NULL, 0, 0);
        if (r <= 0) {
            if (r == 0) PostQuitMessage((int)msg.wParam);
            break;
        }
        if (msg.message == WM_KEYDOWN && d.capture != CAP_NONE &&
            (msg.wParam == VK_DELETE || msg.wParam == VK_BACK)) {
            clear_capture_row(&d);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            if (d.capture != CAP_NONE) {
                cancel_capture(&d);
                continue;
            }
            d.accepted = FALSE;
            d.running = FALSE;
            break;
        }
        if (IsDialogMessageW(d.hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(d.hwnd, TIMER_POLL);
    close_active_device(&d);
    if (d.di) IDirectInput_Release(d.di);
    EnableWindow(parent, TRUE);
    DestroyWindow(d.hwnd);
    SetForegroundWindow(parent);
    return d.accepted;
}
