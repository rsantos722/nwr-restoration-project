/*
 * joymap.h -- shared DirectInput 5.0 controller mapping config & evaluation.
 *
 * Included by both tools/shell/shell.c (UI + live preview) and
 * tools/wine-host/host.c (DirectInput wrapper for unmodified eanascrx.dll).
 *
 * The original engine reads DIJOYSTATE with:
 *   lX            : steering in [-1000, +1000] (-1000 = full left, +1000 = full right)
 *   lY            : combined throttle/brake in [-1000, +1000] (-1000 = full gas, +1000 = full brake)
 *   rgbButtons[0] : Camera view (C)
 *   rgbButtons[1] : Shift to forward gear (S)
 *   rgbButtons[2] : Look behind (B)
 *   rgbButtons[3] : Shift to reverse gear (X)
 */
#ifndef NWR_JOYMAP_H
#define NWR_JOYMAP_H

#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0500
#endif
#include <windows.h>
#include <dinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    JOY_AXIS_NONE = -1,
    JOY_AXIS_X = 0,
    JOY_AXIS_Y = 1,
    JOY_AXIS_Z = 2,
    JOY_AXIS_RX = 3,
    JOY_AXIS_RY = 4,
    JOY_AXIS_RZ = 5,
    JOY_AXIS_SLIDER0 = 6,
    JOY_AXIS_SLIDER1 = 7,
    JOY_AXIS_COUNT = 8
};

/* Source types for analog-capable actions (Throttle, Brake). */
enum {
    JOY_SRC_NONE = 0,
    JOY_SRC_AXIS_FULL = 1,      /* -1000 (0%) .. +1000 (100%) */
    JOY_SRC_AXIS_FULL_INV = 2,  /* +1000 (0%) .. -1000 (100%) (common for wheel pedals) */
    JOY_SRC_AXIS_NEG = 3,       /*     0 (0%) .. -1000 (100%) (stick up / Xbox RT / combined gas) */
    JOY_SRC_AXIS_POS = 4,       /*     0 (0%) .. +1000 (100%) (stick down / Xbox LT / combined brake) */
    JOY_SRC_BUTTON = 5          /* rgbButtons[index] & 0x80 */
};

/* Source types for digital actions (Camera, Shift Fwd, Look Behind, Shift Rev). */
enum {
    JOY_BTN_NONE = 0,
    JOY_BTN_BUTTON = 1,   /* rgbButtons[index] & 0x80 */
    JOY_BTN_POV_UP = 2,
    JOY_BTN_POV_RIGHT = 3,
    JOY_BTN_POV_DOWN = 4,
    JOY_BTN_POV_LEFT = 5
};

enum {
    JOY_ACT_CAMERA = 0,
    JOY_ACT_SHIFT_FWD = 1,
    JOY_ACT_LOOK_BACK = 2,
    JOY_ACT_SHIFT_REV = 3,
    JOY_ACT_BTN_COUNT = 4
};

typedef struct JoyAnalogBind {
    int type;   /* JOY_SRC_* */
    int index;  /* axis 0..7 or button 0..31 */
} JoyAnalogBind;

typedef struct JoyButtonBind {
    int type;   /* JOY_BTN_* */
    int index;  /* button 0..31 (for JOY_BTN_BUTTON) or POV index 0..3 */
} JoyButtonBind;

typedef struct JoyConfig {
    int has_device;           /* 0 = Auto (first attached), 1 = specific device */
    GUID device_guid;         /* DirectInput guidInstance */
    char device_name[128];    /* Fallback product name if USB port changed */

    int steer_axis;           /* JOY_AXIS_* (-1 = none) */
    int steer_invert;         /* 0 or 1 */
    int steer_deadzone;       /* 0..30 (percent) */

    JoyAnalogBind throttle;
    JoyAnalogBind brake;
    JoyButtonBind buttons[JOY_ACT_BTN_COUNT];

    int ffb_enabled;          /* 0 or 1 */
    int ffb_invert;           /* 0 or 1 */
} JoyConfig;

typedef struct JoyPreview {
    float steer;      /* -1.0 (left) .. +1.0 (right) */
    float throttle;   /* 0.0 .. 1.0 */
    float brake;      /* 0.0 .. 1.0 */
    int buttons[JOY_ACT_BTN_COUNT]; /* 0 or 1 */
} JoyPreview;

static inline void joy_config_defaults(JoyConfig *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->has_device = 0;
    cfg->steer_axis = JOY_AXIS_X;
    cfg->steer_invert = 0;
    cfg->steer_deadzone = 0;
    /* Original eanascrx.dll behavior: Y- is gas, Y+ is brake, Buttons 1-4. */
    cfg->throttle.type = JOY_SRC_AXIS_NEG;
    cfg->throttle.index = JOY_AXIS_Y;
    cfg->brake.type = JOY_SRC_AXIS_POS;
    cfg->brake.index = JOY_AXIS_Y;
    cfg->buttons[JOY_ACT_CAMERA].type = JOY_BTN_BUTTON;
    cfg->buttons[JOY_ACT_CAMERA].index = 0;
    cfg->buttons[JOY_ACT_SHIFT_FWD].type = JOY_BTN_BUTTON;
    cfg->buttons[JOY_ACT_SHIFT_FWD].index = 1;
    cfg->buttons[JOY_ACT_LOOK_BACK].type = JOY_BTN_BUTTON;
    cfg->buttons[JOY_ACT_LOOK_BACK].index = 2;
    cfg->buttons[JOY_ACT_SHIFT_REV].type = JOY_BTN_BUTTON;
    cfg->buttons[JOY_ACT_SHIFT_REV].index = 3;
    cfg->ffb_enabled = 1;
    cfg->ffb_invert = 0;
}

static inline const char *joy_axis_name_a(int axis)
{
    static const char *names[JOY_AXIS_COUNT] = {
        "X", "Y", "Z", "Rx", "Ry", "Rz", "Slider 0", "Slider 1"
    };
    if (axis < 0 || axis >= JOY_AXIS_COUNT) return "None";
    return names[axis];
}

static inline const WCHAR *joy_axis_name_w(int axis)
{
    static const WCHAR *names[JOY_AXIS_COUNT] = {
        L"X", L"Y", L"Z", L"Rx", L"Ry", L"Rz", L"Slider 0", L"Slider 1"
    };
    if (axis < 0 || axis >= JOY_AXIS_COUNT) return L"None";
    return names[axis];
}

static inline int joy_axis_from_ofs(DWORD ofs)
{
    if (ofs == DIJOFS_X) return JOY_AXIS_X;
    if (ofs == DIJOFS_Y) return JOY_AXIS_Y;
    if (ofs == DIJOFS_Z) return JOY_AXIS_Z;
    if (ofs == DIJOFS_RX) return JOY_AXIS_RX;
    if (ofs == DIJOFS_RY) return JOY_AXIS_RY;
    if (ofs == DIJOFS_RZ) return JOY_AXIS_RZ;
    if (ofs == DIJOFS_SLIDER(0)) return JOY_AXIS_SLIDER0;
    if (ofs == DIJOFS_SLIDER(1)) return JOY_AXIS_SLIDER1;
    return JOY_AXIS_NONE;
}

static inline LONG joy_read_axis(const DIJOYSTATE *st, int axis)
{
    switch (axis) {
    case JOY_AXIS_X: return st->lX;
    case JOY_AXIS_Y: return st->lY;
    case JOY_AXIS_Z: return st->lZ;
    case JOY_AXIS_RX: return st->lRx;
    case JOY_AXIS_RY: return st->lRy;
    case JOY_AXIS_RZ: return st->lRz;
    case JOY_AXIS_SLIDER0: return st->rglSlider[0];
    case JOY_AXIS_SLIDER1: return st->rglSlider[1];
    default: return 0;
    }
}

static inline int joy_guid_to_str(const GUID *g, char *out, int cap)
{
    return snprintf(out, (size_t)cap,
        "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        (unsigned long)g->Data1, (unsigned)g->Data2, (unsigned)g->Data3,
        (unsigned)g->Data4[0], (unsigned)g->Data4[1],
        (unsigned)g->Data4[2], (unsigned)g->Data4[3],
        (unsigned)g->Data4[4], (unsigned)g->Data4[5],
        (unsigned)g->Data4[6], (unsigned)g->Data4[7]);
}

static inline int joy_str_to_guid(const char *s, GUID *g)
{
    unsigned long d1;
    unsigned int d2, d3, b[8];
    int i;
    if (!s || !*s) return 0;
    if (*s == '{') s++;
    if (sscanf(s, "%8lx-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x",
               &d1, &d2, &d3, &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7]) != 11)
        return 0;
    g->Data1 = (DWORD)d1;
    g->Data2 = (WORD)d2;
    g->Data3 = (WORD)d3;
    for (i = 0; i < 8; i++) g->Data4[i] = (BYTE)b[i];
    return 1;
}

static inline int joy_guid_equal(const GUID *a, const GUID *b)
{
    return memcmp(a, b, sizeof(GUID)) == 0;
}

static inline int joy_clamp_long(long v, long lo, long hi)
{
    return (int)(v < lo ? lo : v > hi ? hi : v);
}

static inline float joy_eval_analog(const JoyAnalogBind *b, const DIJOYSTATE *raw)
{
    LONG v;
    float f = 0.0f;
    switch (b->type) {
    case JOY_SRC_AXIS_FULL:
        v = joy_read_axis(raw, b->index);
        f = (float)(v + 1000) / 2000.0f;
        break;
    case JOY_SRC_AXIS_FULL_INV:
        v = joy_read_axis(raw, b->index);
        f = (float)(1000 - v) / 2000.0f;
        break;
    case JOY_SRC_AXIS_NEG:
        v = joy_read_axis(raw, b->index);
        f = v < 0 ? (float)(-v) / 1000.0f : 0.0f;
        break;
    case JOY_SRC_AXIS_POS:
        v = joy_read_axis(raw, b->index);
        f = v > 0 ? (float)v / 1000.0f : 0.0f;
        break;
    case JOY_SRC_BUTTON:
        if (b->index >= 0 && b->index < 32 && (raw->rgbButtons[b->index] & 0x80))
            return 1.0f;
        return 0.0f;
    default:
        return 0.0f;
    }
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    /* Small 2% noise floor on analog pedals/triggers so resting jitter won't drag. */
    if (f < 0.02f) return 0.0f;
    return (f - 0.02f) / 0.98f;
}

static inline int joy_eval_pov_dir(DWORD pov, int type)
{
    if ((pov & 0xFFFFu) == 0xFFFFu || pov > 36000u) return 0;
    switch (type) {
    case JOY_BTN_POV_UP:    return (pov <= 4500u || pov >= 31500u);
    case JOY_BTN_POV_RIGHT: return (pov >= 4500u && pov <= 13500u);
    case JOY_BTN_POV_DOWN:  return (pov >= 13500u && pov <= 22500u);
    case JOY_BTN_POV_LEFT:  return (pov >= 22500u && pov <= 31500u);
    default: return 0;
    }
}

static inline int joy_eval_button(const JoyButtonBind *b, const DIJOYSTATE *raw)
{
    switch (b->type) {
    case JOY_BTN_BUTTON:
        return (b->index >= 0 && b->index < 32 && (raw->rgbButtons[b->index] & 0x80)) ? 1 : 0;
    case JOY_BTN_POV_UP:
    case JOY_BTN_POV_RIGHT:
    case JOY_BTN_POV_DOWN:
    case JOY_BTN_POV_LEFT:
        return joy_eval_pov_dir(raw->rgdwPOV[0], b->type);
    default:
        return 0;
    }
}

static inline void joy_map_state(const JoyConfig *cfg, const DIJOYSTATE *raw,
                                 DIJOYSTATE *out, JoyPreview *preview)
{
    float steer = 0.0f, throttle, brake, combined;
    int i;

    if (cfg->steer_axis >= 0 && cfg->steer_axis < JOY_AXIS_COUNT) {
        LONG sv = joy_read_axis(raw, cfg->steer_axis);
        float dz = (float)(cfg->steer_deadzone < 0 ? 0 : cfg->steer_deadzone > 30 ? 30 : cfg->steer_deadzone) / 100.0f;
        float f = (float)sv / 1000.0f;
        if (cfg->steer_invert) f = -f;
        if (f < -1.0f) f = -1.0f;
        if (f > 1.0f) f = 1.0f;
        if (dz > 0.0f) {
            float af = f < 0.0f ? -f : f;
            if (af <= dz) f = 0.0f;
            else f = (f < 0.0f ? -1.0f : 1.0f) * ((af - dz) / (1.0f - dz));
        }
        steer = f;
    }

    throttle = joy_eval_analog(&cfg->throttle, raw);
    brake = joy_eval_analog(&cfg->brake, raw);
    combined = brake - throttle; /* negative = gas, positive = brake */
    if (combined < -1.0f) combined = -1.0f;
    if (combined > 1.0f) combined = 1.0f;

    if (out) {
        memset(out, 0, sizeof(*out));
        out->lX = joy_clamp_long((long)(steer * 1000.0f + (steer >= 0.0f ? 0.5f : -0.5f)), -1000, 1000);
        out->lY = joy_clamp_long((long)(combined * 1000.0f + (combined >= 0.0f ? 0.5f : -0.5f)), -1000, 1000);
        for (i = 0; i < 4; i++) out->rgdwPOV[i] = 0xFFFFFFFFu;
        for (i = 0; i < JOY_ACT_BTN_COUNT; i++) {
            out->rgbButtons[i] = joy_eval_button(&cfg->buttons[i], raw) ? 0x80 : 0x00;
        }
    }

    if (preview) {
        preview->steer = steer;
        preview->throttle = throttle;
        preview->brake = brake;
        for (i = 0; i < JOY_ACT_BTN_COUNT; i++) {
            preview->buttons[i] = joy_eval_button(&cfg->buttons[i], raw);
        }
    }
}

/* ------------------------------------------------------------------ */
/* DirectInput axis normalization helper (used by shell & host)        */
/* ------------------------------------------------------------------ */
typedef struct JoyAxisSetupCtx {
    LPDIRECTINPUTDEVICEA dev;
    unsigned int axis_mask;
} JoyAxisSetupCtx;

static BOOL CALLBACK joy_enum_axes_cb_(LPCDIDEVICEOBJECTINSTANCEA ddoi, LPVOID pvRef)
{
    JoyAxisSetupCtx *ctx = (JoyAxisSetupCtx *)pvRef;
    DIPROPRANGE diprg;
    DIPROPDWORD dipdw;
    int axis = joy_axis_from_ofs(ddoi->dwOfs);

    if (axis >= 0 && axis < JOY_AXIS_COUNT)
        ctx->axis_mask |= (1u << axis);

    memset(&diprg, 0, sizeof(diprg));
    diprg.diph.dwSize = sizeof(DIPROPRANGE);
    diprg.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    diprg.diph.dwHow = DIPH_BYID;
    diprg.diph.dwObj = ddoi->dwType;
    diprg.lMin = -1000;
    diprg.lMax = 1000;
    IDirectInputDevice_SetProperty(ctx->dev, DIPROP_RANGE, &diprg.diph);

    memset(&dipdw, 0, sizeof(dipdw));
    dipdw.diph.dwSize = sizeof(DIPROPDWORD);
    dipdw.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    dipdw.diph.dwHow = DIPH_BYID;
    dipdw.diph.dwObj = ddoi->dwType;
    dipdw.dwData = 0;
    IDirectInputDevice_SetProperty(ctx->dev, DIPROP_DEADZONE, &dipdw.diph);

    return DIENUM_CONTINUE;
}

/* Call after SetDataFormat(&c_dfDIJoystick). Normalizes all axes to [-1000,+1000]
   with 0 hardware deadzone and returns a bitmask of present axes (bits 0..7). */
static inline unsigned int joy_normalize_axes(LPDIRECTINPUTDEVICEA dev)
{
    JoyAxisSetupCtx ctx;
    ctx.dev = dev;
    ctx.axis_mask = 0;
    IDirectInputDevice_EnumObjects(dev, joy_enum_axes_cb_, &ctx, DIDFT_AXIS);
    return ctx.axis_mask;
}

/* ------------------------------------------------------------------ */
/* INI persistence ([joystick] section in shell.ini)                   */
/* ------------------------------------------------------------------ */
static inline void joy_load_ini_w(const WCHAR *ini_path, JoyConfig *cfg)
{
    WCHAR wbuf[160];
    char buf[160];
    int i;
    static const WCHAR *btn_type_keys[JOY_ACT_BTN_COUNT] = {
        L"btn_camera_type", L"btn_shift_fwd_type", L"btn_look_back_type", L"btn_shift_rev_type"
    };
    static const WCHAR *btn_idx_keys[JOY_ACT_BTN_COUNT] = {
        L"btn_camera_index", L"btn_shift_fwd_index", L"btn_look_back_index", L"btn_shift_rev_index"
    };

    joy_config_defaults(cfg);
    if (!ini_path || !*ini_path) return;

    /* Check if [joystick] has been saved yet; if not, keep defaults. */
    if ((int)GetPrivateProfileIntW(L"joystick", L"configured", 0, ini_path) == 0)
        return;

    cfg->has_device = (int)GetPrivateProfileIntW(L"joystick", L"has_device", 0, ini_path) ? 1 : 0;
    GetPrivateProfileStringW(L"joystick", L"device_guid", L"", wbuf, 160, ini_path);
    WideCharToMultiByte(CP_ACP, 0, wbuf, -1, buf, sizeof(buf), NULL, NULL);
    if (!joy_str_to_guid(buf, &cfg->device_guid)) cfg->has_device = 0;

    GetPrivateProfileStringW(L"joystick", L"device_name", L"", wbuf, 128, ini_path);
    WideCharToMultiByte(CP_ACP, 0, wbuf, -1, cfg->device_name, sizeof(cfg->device_name), NULL, NULL);

    cfg->steer_axis = (int)GetPrivateProfileIntW(L"joystick", L"steer_axis", JOY_AXIS_X, ini_path);
    if (cfg->steer_axis < JOY_AXIS_NONE || cfg->steer_axis >= JOY_AXIS_COUNT) cfg->steer_axis = JOY_AXIS_X;
    cfg->steer_invert = (int)GetPrivateProfileIntW(L"joystick", L"steer_invert", 0, ini_path) ? 1 : 0;
    cfg->steer_deadzone = (int)GetPrivateProfileIntW(L"joystick", L"steer_deadzone", 0, ini_path);
    if (cfg->steer_deadzone < 0) cfg->steer_deadzone = 0;
    if (cfg->steer_deadzone > 30) cfg->steer_deadzone = 30;

    cfg->throttle.type = (int)GetPrivateProfileIntW(L"joystick", L"throttle_type", JOY_SRC_AXIS_NEG, ini_path);
    cfg->throttle.index = (int)GetPrivateProfileIntW(L"joystick", L"throttle_index", JOY_AXIS_Y, ini_path);
    cfg->brake.type = (int)GetPrivateProfileIntW(L"joystick", L"brake_type", JOY_SRC_AXIS_POS, ini_path);
    cfg->brake.index = (int)GetPrivateProfileIntW(L"joystick", L"brake_index", JOY_AXIS_Y, ini_path);

    for (i = 0; i < JOY_ACT_BTN_COUNT; i++) {
        cfg->buttons[i].type = (int)GetPrivateProfileIntW(L"joystick", btn_type_keys[i], JOY_BTN_BUTTON, ini_path);
        cfg->buttons[i].index = (int)GetPrivateProfileIntW(L"joystick", btn_idx_keys[i], i, ini_path);
    }

    cfg->ffb_enabled = (int)GetPrivateProfileIntW(L"joystick", L"ffb_enabled", 1, ini_path) ? 1 : 0;
    cfg->ffb_invert = (int)GetPrivateProfileIntW(L"joystick", L"ffb_invert", 0, ini_path) ? 1 : 0;
}

static inline void joy_put_int_w_(const WCHAR *ini_path, const WCHAR *key, int val)
{
    WCHAR buf[24];
    _snwprintf(buf, 24, L"%d", val);
    buf[23] = 0;
    WritePrivateProfileStringW(L"joystick", key, buf, ini_path);
}

static inline void joy_save_ini_w(const WCHAR *ini_path, const JoyConfig *cfg)
{
    char guid_s[64];
    WCHAR wbuf[160];
    int i;
    static const WCHAR *btn_type_keys[JOY_ACT_BTN_COUNT] = {
        L"btn_camera_type", L"btn_shift_fwd_type", L"btn_look_back_type", L"btn_shift_rev_type"
    };
    static const WCHAR *btn_idx_keys[JOY_ACT_BTN_COUNT] = {
        L"btn_camera_index", L"btn_shift_fwd_index", L"btn_look_back_index", L"btn_shift_rev_index"
    };

    if (!ini_path || !*ini_path) return;
    joy_put_int_w_(ini_path, L"configured", 1);
    joy_put_int_w_(ini_path, L"has_device", cfg->has_device ? 1 : 0);
    if (cfg->has_device) {
        joy_guid_to_str(&cfg->device_guid, guid_s, sizeof(guid_s));
        MultiByteToWideChar(CP_ACP, 0, guid_s, -1, wbuf, 160);
        WritePrivateProfileStringW(L"joystick", L"device_guid", wbuf, ini_path);
        MultiByteToWideChar(CP_ACP, 0, cfg->device_name, -1, wbuf, 160);
        WritePrivateProfileStringW(L"joystick", L"device_name", wbuf, ini_path);
    } else {
        WritePrivateProfileStringW(L"joystick", L"device_guid", L"", ini_path);
        WritePrivateProfileStringW(L"joystick", L"device_name", L"", ini_path);
    }

    joy_put_int_w_(ini_path, L"steer_axis", cfg->steer_axis);
    joy_put_int_w_(ini_path, L"steer_invert", cfg->steer_invert ? 1 : 0);
    joy_put_int_w_(ini_path, L"steer_deadzone", cfg->steer_deadzone);

    joy_put_int_w_(ini_path, L"throttle_type", cfg->throttle.type);
    joy_put_int_w_(ini_path, L"throttle_index", cfg->throttle.index);
    joy_put_int_w_(ini_path, L"brake_type", cfg->brake.type);
    joy_put_int_w_(ini_path, L"brake_index", cfg->brake.index);

    for (i = 0; i < JOY_ACT_BTN_COUNT; i++) {
        joy_put_int_w_(ini_path, btn_type_keys[i], cfg->buttons[i].type);
        joy_put_int_w_(ini_path, btn_idx_keys[i], cfg->buttons[i].index);
    }

    joy_put_int_w_(ini_path, L"ffb_enabled", cfg->ffb_enabled ? 1 : 0);
    joy_put_int_w_(ini_path, L"ffb_invert", cfg->ffb_invert ? 1 : 0);
}

#endif /* NWR_JOYMAP_H */
