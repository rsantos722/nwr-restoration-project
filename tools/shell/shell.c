/*
 * shell.c -- NWR 2000 Restoration launcher and multiplayer lobby.
 *
 * Runs races via host.exe (unmodified eanascrx.dll, 2 players max).
 * Auto-detects portable layout (host.exe next to shell.exe) vs repo layout.
 *
 *   shell.exe [--root <repo root>] [--debug]
 *
 * LAN protocol (ours, not the original's):
 *   UDP 28100  beacons (1/s): NWRLOBBY1 \t id \t tcpport \t room \t track \t laps \t players \t max \t racing
 *   TCP 28101+ tab-separated UTF-8 lines:
 *     client -> host: HELLO | PLAYER | READY | INGAME | CHAT
 *     host -> client: WELCOME | SETTINGS | PLAYERS | CHAT | START | FULL | BYE
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_IE 0x0600
#define _WIN32_WINNT 0x0501
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "extract.h"
#include "aboutdlg.h"
#include "joydlg.h"

#define WM_APP_RACE_DONE (WM_APP + 1)
#define WM_APP_UDP       (WM_APP + 2)
#define WM_APP_LISTEN    (WM_APP + 3)
#define WM_APP_PEER      (WM_APP + 4)
#define WM_APP_UPNP      (WM_APP + 5)
#define TIMER_TICK 1
#define TIMER_JOIN 2

#define MAX_DRIVERS 32
#define MAX_GAMES 32
#define LOBBY_PORT 28100
#define ROOM_PORT 28101
#define ROOM_PORT_TRIES 10
#define RACE_PORT 10000
#define BEACON "NWRLOBBY1"
#define PROTO "NWR2"
/* Set by build.sh (the release tag, or git describe). Joiners must match the host. */
#ifndef NWR_VERSION
#define NWR_VERSION "dev"
#endif
#define GAME_TTL_MS 4000
/* The joiner's engine must start after the host's is listening. */
#define JOIN_DELAY_MS 5000

enum {
    ID_NAME = 100,
    ID_TRACK, ID_LAPS, ID_LAPS_SPIN, ID_FIELD, ID_QUALIFY,
    ID_DRIVER, ID_DAMAGE, ID_DRAWDIST, ID_SCREEN, ID_INPUT, ID_INPUT_CFG,
    ID_STATUS,
    /* lobby view */
    ID_LOBBYLABEL, ID_GAMES, ID_HOSTGAME, ID_JOINGAME, ID_SINGLE, ID_IPLABEL, ID_HOSTIP, ID_JOINIP,
    /* room view */
    ID_ROOMTITLE, ID_PLAYERS, ID_CHATLOG, ID_CHATIN, ID_SEND, ID_READY, ID_START, ID_LEAVE
};
static const int kLobbyIds[] = {ID_LOBBYLABEL, ID_GAMES, ID_HOSTGAME, ID_JOINGAME, ID_SINGLE, ID_IPLABEL, ID_HOSTIP, ID_JOINIP};
static const int kRoomIds[] = {ID_ROOMTITLE, ID_PLAYERS, ID_CHATLOG, ID_CHATIN, ID_SEND, ID_READY, ID_START, ID_LEAVE};

typedef struct Choice { const WCHAR *label; const char *value; } Choice;

/* The five tracks the original setup offered, then the five whose data ships
   on the disc but were never exposed. */
static const Choice kTracks[] = {
    {L"Atlanta", "ATL"}, {L"Bristol", "BRI"}, {L"Las Vegas", "LAS"},
    {L"Pocono", "POC"}, {L"Sears Point", "SEA"},
    {L"Darlington", "DAR"}, {L"Martinsville", "MAR"}, {L"Phoenix", "PHO"},
    {L"Talladega", "TAL"}, {L"Watkins Glen", "WAT"},
};
static const Choice kDamage[] = {{L"Off", "0"}, {L"Limited", "1"}, {L"On", "2"}};
static const Choice kDrawDist[] = {{L"Near", "0"}, {L"Far", "1"}, {L"Farthest", "2"}};
static const Choice kScreen[] = {
    {L"Small (320x240)", "WIDTH=320\nHEIGHT=240"},
    {L"Medium (480x320)", "WIDTH=480\nHEIGHT=320"},
    {L"Large (640x480)", "WIDTH=640\nHEIGHT=480"},
};
static const WCHAR *kScreenShort[] = {L"320x240", L"480x320", L"640x480"};
static const Choice kInput[] = {{L"Keyboard", "0"}, {L"Joystick / Wheel", "1"}};
#define COUNT(a) (int)(sizeof(a) / sizeof((a)[0]))

/* Paint schemes that ship in data\ but were never on the roster. A player
   who picks one takes the roster slot of car number `borrows` for that race. */
typedef struct ExtraCar {
    const char *name, *number, *src, *skin, *model;
    int borrows;
    const WCHAR *label;
} ExtraCar;
static const ExtraCar kExtraCars[] = {
    {"Johnny Benson", "26", "test.jpg", "26_cheer.jpg", "TAURUS", 122, L"#26 Johnny Benson"},
    {"Mark Martin", "06", "valvolin.jpg", "06_valv2.jpg", "TAURUS", 6, L"#6 Mark Martin (1999)"},
};
/* Car ids: 0.. are roster lines (the engine's DRIVERID); EXTRA_CAR + i is kExtraCars[i]. */
#define EXTRA_CAR 100
#define MAX_CARS (MAX_DRIVERS + COUNT(kExtraCars))

/* Icons from the original MatchMaker skin, in image-list order. */
enum { IMG_STAGING, IMG_ACTIVE, IMG_SYSOP, IMG_READY, IMG_INGAME };
static const WCHAR *kIconFiles[] = {
    L"IconRoomStaging", L"IconRoomGameActive", L"IconPlayerSysop", L"IconPlayerReady", L"IconPlayerInGame",
};

enum { MODE_SINGLE, MODE_HOST, MODE_JOIN };
enum { ROLE_NONE, ROLE_HOST, ROLE_CLIENT };

#define PF_HOST 1
#define PF_READY 2
#define PF_INGAME 4
typedef struct Player { WCHAR name[32]; int driver, drawdist, screen, flags, present; } Player;

typedef struct Game {
    DWORD id, seen;
    char ip[64];
    int port, track, laps, players, max, racing;
    WCHAR room[64];
} Game;

static HINSTANCE g_inst;
static HWND g_main;
static HFONT g_font;
static WCHAR g_host_exe[MAX_PATH], g_unpacked[MAX_PATH], g_data_dir[MAX_PATH], g_ini[MAX_PATH];
static BOOL g_debug;
static WCHAR g_drivers[MAX_DRIVERS][64];
static int g_driver_nums[MAX_DRIVERS];
static int g_driver_count;
static int g_extra_slot[COUNT(kExtraCars)]; /* roster slot each borrows; -1 if unavailable */
static int g_car_order[MAX_CARS];           /* car ids in combo-box order */
static int g_car_count;
static BOOL g_ui_ready, g_racing;

/* File menu */
#define IDM_REINSTALL 40001
#define IDM_EXIT 40002
#define IDM_ABOUT 40003

static SOCKET g_udp = INVALID_SOCKET, g_tx = INVALID_SOCKET, g_listen = INVALID_SOCKET, g_peer = INVALID_SOCKET;
static int g_role, g_room_port, g_welcomed;
static DWORD g_my_id;
static char g_rx[8192];
static int g_rxlen;
static char g_host_ip[64];
static Player g_players[2]; /* [0] host, [1] joiner */
static Game g_games[MAX_GAMES];
static int g_game_count;

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */
static void join_path(WCHAR *out, const WCHAR *base, const WCHAR *rel)
{
    _snwprintf(out, MAX_PATH, L"%ls\\%ls", base, rel);
    out[MAX_PATH - 1] = 0;
}

static void to_utf8(const WCHAR *w, char *out, int n)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL)) out[0] = 0;
    out[n - 1] = 0;
}

static void from_utf8(const char *s, WCHAR *out, int n)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, out, n)) out[0] = 0;
    out[n - 1] = 0;
}

/* Tabs and newlines would break the line protocol. */
static void sanitize(WCHAR *s)
{
    for (; *s; s++) if (*s == L'\t' || *s == L'\r' || *s == L'\n') *s = L' ';
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static HWND item(int id) { return GetDlgItem(g_main, id); }
static int combo_sel(int id) { return (int)SendDlgItemMessageW(g_main, id, CB_GETCURSEL, 0, 0); }
static int checked(int id) { return IsDlgButtonChecked(g_main, id) == BST_CHECKED; }
static void set_status(const WCHAR *text) { SetDlgItemTextW(g_main, ID_STATUS, text); }

static void find_paths(void)
{
    int argc = 0, i, explicit_root = 0;
    WCHAR root[MAX_PATH], exe_dir[MAX_PATH], *slash;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    root[0] = 0;
    for (i = 1; argv && i < argc; i++) {
        if (wcscmp(argv[i], L"--root") == 0 && i + 1 < argc) {
            GetFullPathNameW(argv[++i], MAX_PATH, root, NULL);
            explicit_root = 1;
        } else if (wcscmp(argv[i], L"--debug") == 0) {
            g_debug = TRUE;
        }
    }
    if (argv) LocalFree(argv);

    GetModuleFileNameW(NULL, exe_dir, MAX_PATH);
    slash = wcsrchr(exe_dir, L'\\');
    if (slash) *slash = 0;

    if (!explicit_root) {
        WCHAR sibling_host[MAX_PATH];
        join_path(sibling_host, exe_dir, L"host.exe");
        if (GetFileAttributesW(sibling_host) != INVALID_FILE_ATTRIBUTES) {
            /* Portable layout: shell.exe and host.exe live in the same folder. */
            lstrcpynW(g_host_exe, sibling_host, MAX_PATH);
            join_path(g_unpacked, exe_dir, L"unpacked");
            lstrcpynW(g_data_dir, exe_dir, MAX_PATH);
            join_path(g_ini, g_data_dir, L"shell.ini");
            return;
        }
        /* Repo layout: <root>\build-shell\shell.exe. */
        lstrcpynW(root, exe_dir, MAX_PATH);
        slash = wcsrchr(root, L'\\');
        if (slash) *slash = 0;
    }

    join_path(g_host_exe, root, L"build-wine-host\\host.exe");
    join_path(g_unpacked, root, L"unpacked");
    join_path(g_data_dir, root, L"out\\shell");
    join_path(g_ini, g_data_dir, L"shell.ini");
}

static BOOL game_files_present(void)
{
    WCHAR dll[MAX_PATH], drv[MAX_PATH];
    join_path(dll, g_unpacked, L"Registered_NASCAR\\NASCARHiQ\\eanascrx.dll");
    join_path(drv, g_unpacked, L"NASCAR\\NASCARHiQ\\data\\drivers.txt");
    return GetFileAttributesW(dll) != INVALID_FILE_ATTRIBUTES &&
           GetFileAttributesW(drv) != INVALID_FILE_ATTRIBUTES;
}

/* Ask for the disc and extract it over g_unpacked. Returns 1 on success,
   0 if the user cancelled the file picker, -1 if extraction failed. */
static int extract_from_disc(HWND owner)
{
    OPENFILENAMEW ofn;
    WCHAR file[MAX_PATH] = L"", err[256] = L"";
    HCURSOR prev;
    int ok;

    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Disc Images & Cabinets (*.bin;*.cue;*.iso;*.cab)\0*.bin;*.cue;*.iso;*.cab\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Select EA Sports Online Demo Disc (.bin/.cue/.iso or data1.cab)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return 0;

    prev = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    ok = extract_nwr_disc(file, g_unpacked, err, 256);
    SetCursor(prev);
    if (ok) return 1;
    MessageBoxW(owner, err[0] ? err : L"Could not extract game files.",
                L"NWR 2000 Restoration - Extraction Failed", MB_OK | MB_ICONERROR);
    return -1;
}

static BOOL ensure_game_files(void)
{
    if (game_files_present()) return TRUE;
    for (;;) {
        if (MessageBoxW(NULL,
                L"Game files were not found.\n\n"
                L"Select your EA Sports Online Demo Disc image (.bin, .cue, or .iso) "
                L"or data1.cab from a mounted disc to extract NASCAR Web Racing.\n\n"
                L"This only needs to be done once.",
                L"NWR 2000 Restoration - First-Time Setup",
                MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return FALSE;
        switch (extract_from_disc(NULL)) {
        case 1: return TRUE;
        case 0: return FALSE;
        }
    }
}

/* Optional window icons that setup extracts from the disc (see extract.c). */
static void set_window_icon(HWND hwnd, const WCHAR *name)
{
    WCHAR path[MAX_PATH], rel[64];
    HICON big, small;
    _snwprintf(rel, 64, L"icons\\%ls", name);
    join_path(path, g_unpacked, rel);
    big = LoadImageW(NULL, path, IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_LOADFROMFILE);
    small = LoadImageW(NULL, path, IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_LOADFROMFILE);
    if (big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    if (small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
}

static int ini_int(const WCHAR *key, int def)
{
    return (int)GetPrivateProfileIntW(L"shell", key, def, g_ini);
}

static void ini_put_int(const WCHAR *key, int v)
{
    WCHAR buf[16];
    _snwprintf(buf, 16, L"%d", v);
    WritePrivateProfileStringW(L"shell", key, buf, g_ini);
}

static void data_path(WCHAR *out, const char *rel)
{
    WCHAR w[MAX_PATH];
    _snwprintf(w, MAX_PATH, L"NASCAR\\NASCARHiQ\\data\\%hs", rel);
    w[MAX_PATH - 1] = 0;
    join_path(out, g_unpacked, w);
}

/* Reads "Name" "Number" ... lines from data/drivers.txt; DRIVERID is the
   0-based line index. The combo box lists them by car number, each unused
   paint right after the stock car it shares a number with (or would sit by). */
static void load_drivers(void)
{
    WCHAR path[MAX_PATH];
    char line[512];
    int keys[MAX_CARS], i, j;
    FILE *f;
    data_path(path, "drivers.txt");
    f = _wfopen(path, L"r");
    if (!f) return;
    while (g_driver_count < MAX_DRIVERS && fgets(line, sizeof(line), f)) {
        char name[48] = "", number[8] = "";
        int num;
        if (line[0] == ';' || sscanf(line, " \"%47[^\"]\" \"%7[^\"]\"", name, number) < 1) continue;
        num = atoi(number);
        /* The roster's placeholder name; the game's results screen calls this car EA SPORTS. */
        if (!strcmp(name, "Racer X")) strcpy(name, "EA SPORTS");
        g_driver_nums[g_driver_count] = num;
        keys[g_car_count] = num * 2;
        g_car_order[g_car_count++] = g_driver_count;
        _snwprintf(g_drivers[g_driver_count], 64, L"#%d %hs", num, name);
        g_driver_count++;
    }
    fclose(f);
    for (i = 0; i < COUNT(kExtraCars); i++) {
        g_extra_slot[i] = -1;
        for (j = 0; j < g_driver_count; j++)
            if (g_driver_nums[j] == kExtraCars[i].borrows) g_extra_slot[i] = j;
        data_path(path, kExtraCars[i].src);
        if (g_extra_slot[i] < 0 || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
            g_extra_slot[i] = -1;
            continue;
        }
        keys[g_car_count] = atoi(kExtraCars[i].number) * 2 + 1;
        g_car_order[g_car_count++] = EXTRA_CAR + i;
    }
    for (i = 1; i < g_car_count; i++) {
        int id = g_car_order[i], key = keys[i];
        for (j = i - 1; j >= 0 && keys[j] > key; j--) {
            g_car_order[j + 1] = g_car_order[j];
            keys[j + 1] = keys[j];
        }
        g_car_order[j + 1] = id;
        keys[j + 1] = key;
    }
}

static const ExtraCar *extra_car(int car)
{
    int i = car - EXTRA_CAR;
    return i >= 0 && i < COUNT(kExtraCars) && g_extra_slot[i] >= 0 ? &kExtraCars[i] : NULL;
}

/* The roster slot (DRIVERID) a car races in. */
static int car_slot(int car)
{
    if (extra_car(car)) return g_extra_slot[car - EXTRA_CAR];
    return car >= 0 && car < g_driver_count ? car : 0;
}

static const WCHAR *car_label(int car)
{
    const ExtraCar *x = extra_car(car);
    if (x) return x->label;
    return car >= 0 && car < g_driver_count ? g_drivers[car] : L"?";
}

/* Two different cars that need the same roster slot can't race together. */
static BOOL cars_clash(int a, int b)
{
    return a != b && car_slot(a) == car_slot(b);
}

static int car_combo_index(int car)
{
    int i;
    for (i = 0; i < g_car_count; i++)
        if (g_car_order[i] == car) return i;
    return 0;
}

static int selected_car(void)
{
    int sel = combo_sel(ID_DRIVER);
    if (sel < 0 || sel >= g_car_count) return 0;
    return g_car_order[sel];
}

/* ------------------------------------------------------------------ */
/* roster: drivers.bin                                                 */
/* ------------------------------------------------------------------ */
/* drivers.bin is drivers.txt scrambled (see tools/decode_scrambled.py): an
   8-byte header {u32 words, u32 tail}, the tail bytes, the words, then the
   tail bytes again; each word/byte is rotated right by one bit. */
static DWORD rotl32(DWORD w) { return (w << 1) | (w >> 31); }
static DWORD rotr32(DWORD w) { return (w >> 1) | (w << 31); }
static BYTE rotl8(BYTE b) { return (BYTE)((b << 1) | (b >> 7)); }
static BYTE rotr8(BYTE b) { return (BYTE)((b >> 1) | (b << 7)); }

/* Rewrites roster entry `slot` of the decoded text as `car`, keeping the
   ratings. The text ends in NUL padding, which absorbs the length change so
   the file keeps its size. */
static BOOL patch_roster_line(char *text, int len, int slot, const ExtraCar *car)
{
    char *line = text, *end, *rest, model[16], repl[256];
    int n = -1, q, generic, off = 0, k, content = (int)strlen(text);
    for (;;) {
        if (*line == '"' && ++n == slot) break;
        line = strchr(line, '\n');
        if (!line) return FALSE;
        line++;
    }
    end = strchr(line, '\n');
    if (!end) end = text + content;
    if (end > line && end[-1] == '\r') end--;
    for (rest = line, q = 0; q < 6; q++) { /* past "name" "number" "skin" */
        rest = memchr(rest, '"', end - rest);
        if (!rest) return FALSE;
        rest++;
    }
    if (sscanf(rest, "%d %15s%n", &generic, model, &off) < 2 || rest + off > end) return FALSE;
    /* generic 0: the engine shows the roster name, not DRIVERNAME. */
    k = _snprintf(repl, sizeof(repl), "\"%s\"\t\"%s\"\t\"%s\"\t0\t%s%.*s", car->name, car->number,
                  car->skin, car->model, (int)(end - (rest + off)), rest + off);
    if (k < 0 || k >= (int)sizeof(repl)) return FALSE;
    if (content - (int)(end - line) + k >= len) return FALSE; /* keep at least one NUL */
    memmove(line + k, end, content - (int)(end - text));
    memcpy(line, repl, k);
    content = content - (int)(end - line) + k;
    memset(text + content, 0, len - content);
    return TRUE;
}

/* The engine reads drivers.bin at startup. Races with an unused paint get a
   copy of the original roster with those cars written over the slots they
   borrow; every other race gets the original back. */
static BOOL write_roster(const int *cars, int ncars)
{
    WCHAR bin[MAX_PATH], orig[MAX_PATH], src[MAX_PATH], dst[MAX_PATH];
    BYTE *raw = NULL;
    char *text = NULL;
    DWORD words, tail;
    long size;
    int i, len, extras = 0;
    BOOL ok = FALSE;
    FILE *f;

    data_path(bin, "drivers.bin");
    data_path(orig, "drivers.orig.bin");
    if (GetFileAttributesW(orig) == INVALID_FILE_ATTRIBUTES && !CopyFileW(bin, orig, TRUE)) return FALSE;
    for (i = 0; i < ncars; i++)
        if (extra_car(cars[i])) extras++;
    if (!extras) return CopyFileW(orig, bin, FALSE);

    f = _wfopen(orig, L"rb");
    if (!f) return FALSE;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size >= 8 && (raw = malloc(size)) && fread(raw, 1, size, f) != (size_t)size) size = 0;
    fclose(f);
    if (!raw || size < 8) goto done;
    memcpy(&words, raw, 4);
    memcpy(&tail, raw + 4, 4);
    if (words > 0x10000 || tail > 3 || 8 + tail + words * 4 > (DWORD)size) goto done;
    len = (int)(words * 4 + tail);
    if (!(text = malloc(len + 1))) goto done;
    for (i = 0; i < (int)words; i++) {
        DWORD w;
        memcpy(&w, raw + 8 + tail + i * 4, 4);
        w = rotl32(w);
        memcpy(text + i * 4, &w, 4);
    }
    for (i = 0; i < (int)tail; i++) text[words * 4 + i] = (char)rotl8(raw[8 + i]);
    text[len] = 0;

    for (i = 0; i < ncars; i++) {
        const ExtraCar *x = extra_car(cars[i]);
        char rel[64];
        if (!x) continue;
        if (!patch_roster_line(text, len, g_extra_slot[cars[i] - EXTRA_CAR], x)) goto done;
        data_path(src, x->src);
        _snprintf(rel, sizeof(rel), "carskins\\%s", x->skin);
        data_path(dst, rel);
        if (!CopyFileW(src, dst, FALSE)) goto done;
    }

    for (i = 0; i < (int)words; i++) {
        DWORD w;
        memcpy(&w, text + i * 4, 4);
        w = rotr32(w);
        memcpy(raw + 8 + tail + i * 4, &w, 4);
    }
    for (i = 0; i < (int)tail; i++) {
        BYTE b = rotr8((BYTE)text[words * 4 + i]);
        raw[8 + i] = b;
        if (8 + 2 * tail + words * 4 <= (DWORD)size) raw[8 + tail + words * 4 + i] = b;
    }
    f = _wfopen(bin, L"wb");
    if (!f) goto done;
    ok = fwrite(raw, 1, size, f) == (size_t)size;
    if (fclose(f) != 0) ok = FALSE;
done:
    free(text);
    free(raw);
    return ok;
}

/* Every car in this race: just ours solo, both players' online. Both
   launchers build the same roster, since each engine draws the other
   player's car from its own copy. */
static BOOL prepare_roster(int mode)
{
    int cars[2], n = 0, i;
    if (mode == MODE_SINGLE) {
        cars[n++] = selected_car();
    } else {
        for (i = 0; i < 2; i++)
            if (g_players[i].present) cars[n++] = g_players[i].driver;
    }
    return write_roster(cars, n);
}

/* ------------------------------------------------------------------ */
/* icons (the mmskin PNGs, decoded with GDI+'s flat API)               */
/* ------------------------------------------------------------------ */
typedef struct GdipInput { UINT32 version; void *callback; BOOL no_thread, no_codecs; } GdipInput;
int WINAPI GdiplusStartup(ULONG_PTR *token, const GdipInput *in, void *out);
int WINAPI GdipCreateBitmapFromFile(const WCHAR *file, void **bitmap);
int WINAPI GdipCreateHBITMAPFromBitmap(void *bitmap, HBITMAP *out, DWORD background);
int WINAPI GdipDisposeImage(void *image);

static HIMAGELIST load_icons(void)
{
    HIMAGELIST il = ImageList_Create(16, 16, ILC_COLOR24, COUNT(kIconFiles), 0);
    GdipInput in = {1, NULL, FALSE, FALSE};
    ULONG_PTR token;
    BOOL gdip = GdiplusStartup(&token, &in, NULL) == 0;
    int i;
    for (i = 0; i < COUNT(kIconFiles); i++) {
        WCHAR rel[MAX_PATH], path[MAX_PATH];
        HBITMAP hb = NULL;
        void *bmp;
        _snwprintf(rel, MAX_PATH, L"NASCAR\\NASCARHiQ\\mmskin\\%ls.png", kIconFiles[i]);
        join_path(path, g_unpacked, rel);
        if (gdip && GdipCreateBitmapFromFile(path, &bmp) == 0) {
            GdipCreateHBITMAPFromBitmap(bmp, &hb, 0xFFFFFFFF);
            GdipDisposeImage(bmp);
        }
        if (!hb) { /* keep the indexes lined up */
            HDC dc = GetDC(NULL);
            hb = CreateCompatibleBitmap(dc, 16, 16);
            ReleaseDC(NULL, dc);
        }
        ImageList_Add(il, hb, NULL);
        DeleteObject(hb);
    }
    return il;
}

/* ------------------------------------------------------------------ */
/* window layout                                                       */
/* ------------------------------------------------------------------ */
static HWND add(const WCHAR *cls, const WCHAR *text, DWORD style, int x, int y, int w, int h, int id)
{
    DWORD ex = (wcscmp(cls, WC_EDITW) == 0 || wcscmp(cls, WC_LISTVIEWW) == 0) ? WS_EX_CLIENTEDGE : 0;
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, g_main,
                             (HMENU)(INT_PTR)id, g_inst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}

static void add_label(const WCHAR *text, int y)
{
    add(WC_STATICW, text, SS_RIGHT, 16, y + 3, 120, 20, -1);
}

static HWND add_combo(const WCHAR *label, int y, int id, const Choice *items, int n, int sel)
{
    HWND c;
    int i;
    add_label(label, y);
    c = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 144, y, 240, 300, id);
    for (i = 0; i < n; i++) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)items[i].label);
    if (sel < 0 || sel >= n) sel = 0;
    SendMessageW(c, CB_SETCURSEL, sel, 0);
    return c;
}

static HWND add_list(int id, int x, int y, int w, int h, HIMAGELIST icons,
                     const WCHAR **cols, const int *widths, int ncols)
{
    HWND lv = add(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER | WS_TABSTOP,
                  x, y, w, h, id);
    int i;
    ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT);
    ListView_SetImageList(lv, icons, LVSIL_SMALL);
    for (i = 0; i < ncols; i++) {
        LVCOLUMNW c;
        memset(&c, 0, sizeof(c));
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = (WCHAR *)cols[i];
        c.cx = widths[i];
        SendMessageW(lv, LVM_INSERTCOLUMNW, i, (LPARAM)&c);
    }
    return lv;
}

static int lv_insert(HWND lv, int row, const WCHAR *text, int image, LPARAM param)
{
    LVITEMW it;
    memset(&it, 0, sizeof(it));
    it.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
    it.iItem = row;
    it.pszText = (WCHAR *)text;
    it.iImage = image;
    it.lParam = param;
    return (int)SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&it);
}

static void lv_set(HWND lv, int row, int col, const WCHAR *text)
{
    LVITEMW it;
    memset(&it, 0, sizeof(it));
    it.iSubItem = col;
    it.pszText = (WCHAR *)text;
    SendMessageW(lv, LVM_SETITEMTEXTW, row, (LPARAM)&it);
}

static void set_race_controls(int track, int laps, int field, int qualify)
{
    SendDlgItemMessageW(g_main, ID_TRACK, CB_SETCURSEL, clampi(track, 0, COUNT(kTracks) - 1), 0);
    SendDlgItemMessageW(g_main, ID_LAPS_SPIN, UDM_SETPOS32, 0, clampi(laps, 1, 200));
    SendDlgItemMessageW(g_main, ID_FIELD, CB_SETCURSEL, clampi(field, 1, 16) - 1, 0);
    CheckDlgButton(g_main, ID_QUALIFY, qualify ? BST_CHECKED : BST_UNCHECKED);
}

static void load_race_settings(void)
{
    set_race_controls(ini_int(L"track", 0), ini_int(L"laps", 3), ini_int(L"field", 4),
                      ini_int(L"qualify", 0));
}

static void create_controls(HIMAGELIST icons)
{
    static const WCHAR *game_cols[] = {L"Game", L"Track Name", L"Laps", L"Players", L"Address"};
    static const int game_widths[] = {124, 86, 40, 60, 126};
    static const WCHAR *player_cols[] = {L"Driver", L"Status", L"Car", L"Draw Dist.", L"Screen"};
    static const int player_widths[] = {90, 64, 150, 62, 64};
    WCHAR buf[64];
    Choice fields[16], cars[MAX_CARS];
    WCHAR field_labels[16][4];
    int i, y;
    const int rx = 416, rw = 440;

    /* ---- left: you and your settings ---- */
    add_label(L"Player name:", 14);
    GetPrivateProfileStringW(L"shell", L"name", L"Ace Moneymaker", buf, 32, g_ini);
    add(WC_EDITW, buf, ES_AUTOHSCROLL | WS_TABSTOP, 144, 14, 240, 22, ID_NAME);
    SendDlgItemMessageW(g_main, ID_NAME, EM_LIMITTEXT, 31, 0);

    y = 46;
    add(WC_BUTTONW, L"Race settings", BS_GROUPBOX, 8, y, 392, 144, -1);
    add_combo(L"Track:", y + 22, ID_TRACK, kTracks, COUNT(kTracks), 0);
    add_label(L"Number of laps:", y + 52);
    add(WC_EDITW, L"3", ES_NUMBER | WS_TABSTOP, 144, y + 52, 60, 22, ID_LAPS);
    {
        HWND spin = add(UPDOWN_CLASSW, L"", UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS,
                        0, 0, 0, 0, ID_LAPS_SPIN);
        SendMessageW(spin, UDM_SETBUDDY, (WPARAM)item(ID_LAPS), 0);
        SendMessageW(spin, UDM_SETRANGE32, 1, 200);
    }
    for (i = 0; i < 16; i++) {
        _snwprintf(field_labels[i], 4, L"%d", i + 1);
        fields[i].label = field_labels[i];
        fields[i].value = NULL;
    }
    add_combo(L"Field size:", y + 82, ID_FIELD, fields, 16, 0);
    add(WC_BUTTONW, L"Qualifying", BS_AUTOCHECKBOX | WS_TABSTOP, 144, y + 112, 240, 20, ID_QUALIFY);
    load_race_settings();

    y = 200;
    add(WC_BUTTONW, L"Player settings", BS_GROUPBOX, 8, y, 392, 172, -1);
    for (i = 0; i < g_car_count; i++) { cars[i].label = car_label(g_car_order[i]); cars[i].value = NULL; }
    add_combo(L"Driver:", y + 22, ID_DRIVER, cars, g_car_count, car_combo_index(ini_int(L"driver", 0)));
    add_combo(L"Damage:", y + 52, ID_DAMAGE, kDamage, COUNT(kDamage), ini_int(L"damage", 1));
    add_combo(L"Draw distance:", y + 82, ID_DRAWDIST, kDrawDist, COUNT(kDrawDist), ini_int(L"drawdist", 1));
    add_combo(L"Screen size:", y + 112, ID_SCREEN, kScreen, COUNT(kScreen), ini_int(L"screen", 2));
    {
        HWND c;
        int sel = clampi(ini_int(L"input", 0), 0, COUNT(kInput) - 1);
        add_label(L"Control:", y + 142);
        c = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 144, y + 142, 140, 300, ID_INPUT);
        for (i = 0; i < COUNT(kInput); i++) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)kInput[i].label);
        SendMessageW(c, CB_SETCURSEL, sel, 0);
        c = add(WC_BUTTONW, L"Configure...", BS_PUSHBUTTON | WS_TABSTOP, 290, y + 141, 94, 23, ID_INPUT_CFG);
        EnableWindow(c, sel == 1);
    }

    add(WC_STATICW, L"", SS_LEFT, 16, 388, 384, 112, ID_STATUS);

    /* ---- right: lobby ---- */
    add(WC_STATICW, L"Games on your network:", SS_LEFT, rx, 17, rw, 20, ID_LOBBYLABEL);
    add_list(ID_GAMES, rx, 38, rw, 378, icons, game_cols, game_widths, COUNT(game_cols));
    add(WC_BUTTONW, L"Host a game", BS_PUSHBUTTON | WS_TABSTOP, rx, 424, 140, 28, ID_HOSTGAME);
    add(WC_BUTTONW, L"Join selected", BS_PUSHBUTTON | WS_TABSTOP, rx + 150, 424, 140, 28, ID_JOINGAME);
    add(WC_BUTTONW, L"Single race (vs AI)", BS_PUSHBUTTON | WS_TABSTOP, rx + 300, 424, 140, 28, ID_SINGLE);
    add(WC_STATICW, L"IP or hostname:", SS_LEFT, rx, 467, 100, 20, ID_IPLABEL);
    GetPrivateProfileStringW(L"shell", L"hostip", L"", buf, 64, g_ini);
    add(WC_EDITW, buf, ES_AUTOHSCROLL | WS_TABSTOP, rx + 104, 464, 186, 24, ID_HOSTIP);
    SendDlgItemMessageW(g_main, ID_HOSTIP, EM_SETCUEBANNER, FALSE, (LPARAM)L"LAN, VPN, or public IP");
    add(WC_BUTTONW, L"Join", BS_PUSHBUTTON | WS_TABSTOP, rx + 300, 462, 140, 28, ID_JOINIP);

    /* ---- right: game room (hidden until you host or join) ---- */
    add(WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, rx, 17, rw, 20, ID_ROOMTITLE);
    add_list(ID_PLAYERS, rx, 38, rw, 80, icons, player_cols, player_widths, COUNT(player_cols));
    add(WC_EDITW, L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP,
        rx, 126, rw, 290, ID_CHATLOG);
    add(WC_EDITW, L"", ES_AUTOHSCROLL | WS_TABSTOP, rx, 426, rw - 100, 24, ID_CHATIN);
    SendDlgItemMessageW(g_main, ID_CHATIN, EM_LIMITTEXT, 200, 0);
    add(WC_BUTTONW, L"Send", BS_PUSHBUTTON | WS_TABSTOP, rx + rw - 90, 424, 90, 28, ID_SEND);
    add(WC_BUTTONW, L"Ready", BS_AUTOCHECKBOX | BS_PUSHLIKE | WS_TABSTOP, rx, 462, 140, 28, ID_READY);
    add(WC_BUTTONW, L"Start race", BS_PUSHBUTTON | WS_TABSTOP, rx + 150, 462, 140, 28, ID_START);
    add(WC_BUTTONW, L"Leave game", BS_PUSHBUTTON | WS_TABSTOP, rx + 300, 462, 140, 28, ID_LEAVE);
}

static void show_room(BOOL room)
{
    int i;
    for (i = 0; i < COUNT(kLobbyIds); i++) ShowWindow(item(kLobbyIds[i]), room ? SW_HIDE : SW_SHOW);
    for (i = 0; i < COUNT(kRoomIds); i++) ShowWindow(item(kRoomIds[i]), room ? SW_SHOW : SW_HIDE);
}

static void save_settings(void)
{
    WCHAR buf[64];
    GetDlgItemTextW(g_main, ID_NAME, buf, 32);
    WritePrivateProfileStringW(L"shell", L"name", buf, g_ini);
    GetDlgItemTextW(g_main, ID_HOSTIP, buf, 64);
    WritePrivateProfileStringW(L"shell", L"hostip", buf, g_ini);
    /* A joiner's race settings are the host's, so don't keep them. */
    if (g_role != ROLE_CLIENT) {
        ini_put_int(L"track", combo_sel(ID_TRACK));
        ini_put_int(L"laps", (int)GetDlgItemInt(g_main, ID_LAPS, NULL, FALSE));
        ini_put_int(L"field", combo_sel(ID_FIELD) + 1);
        ini_put_int(L"qualify", checked(ID_QUALIFY));
    }
    ini_put_int(L"driver", selected_car());
    ini_put_int(L"damage", combo_sel(ID_DAMAGE));
    ini_put_int(L"drawdist", combo_sel(ID_DRAWDIST));
    ini_put_int(L"screen", combo_sel(ID_SCREEN));
    ini_put_int(L"input", combo_sel(ID_INPUT));
}

/* ------------------------------------------------------------------ */
/* launching the race                                                  */
/* ------------------------------------------------------------------ */
static void update_ui(void);

static BOOL reg_set(HKEY root, const WCHAR *key, const WCHAR *name, const WCHAR *value)
{
    HKEY k;
    LONG r = RegCreateKeyExW(root, key, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL);
    if (r != ERROR_SUCCESS) return FALSE;
    r = RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)value, (DWORD)((wcslen(value) + 1) * sizeof(WCHAR)));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

/* The engine needs its install paths (host.exe redirects its HKLM reads to
   HKCU) and a 16-bit desktop, which the compat layer fakes. */
static BOOL prepare_registry(const WCHAR *host_exe)
{
    WCHAR path[MAX_PATH];
    BOOL ok = TRUE;
    join_path(path, g_unpacked, L"NASCAR\\NASCARHiQ");
    ok &= reg_set(HKEY_CURRENT_USER, L"Software\\EACom\\Update\\NascarHiQ", L"InstallDirectory", path);
    join_path(path, g_unpacked, L"GTShare\\GTShare");
    ok &= reg_set(HKEY_CURRENT_USER, L"Software\\EACom\\Update\\GTShare", L"InstallDirectory", path);
    ok &= reg_set(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers",
                  host_exe, L"~ 16BITCOLOR");
    return ok;
}

static BOOL write_params(const WCHAR *path, int mode, const char *hostip)
{
    WCHAR wname[32];
    char name[64];
    int laps = clampi((int)GetDlgItemInt(g_main, ID_LAPS, NULL, FALSE), 1, 200);
    FILE *f;

    GetDlgItemTextW(g_main, ID_NAME, wname, 32);
    WideCharToMultiByte(CP_ACP, 0, wname, -1, name, sizeof(name), NULL, NULL);
    f = _wfopen(path, L"w");
    if (!f) return FALSE;
    fprintf(f, "%s\n", kScreen[combo_sel(ID_SCREEN)].value);
    fprintf(f, "TRACKNAME=%s\n", kTracks[combo_sel(ID_TRACK)].value);
    fprintf(f, "DRIVERID=%d\nDRIVERNAME=%s\n", car_slot(selected_car()), name);
    fprintf(f, "NUMLAPS=%d\nFIELDSIZE=%d\n", laps, combo_sel(ID_FIELD) + 1);
    fprintf(f, "DAMAGE=%s\nDRAWDIST=%s\nINPUT=%s\n", kDamage[combo_sel(ID_DAMAGE)].value,
            kDrawDist[combo_sel(ID_DRAWDIST)].value, kInput[combo_sel(ID_INPUT)].value);
    fprintf(f, "QUALIFY=%d\nLEADERBOARD=0\nFLATSHADED=0\n", checked(ID_QUALIFY));
    /* The EA auth/score services are gone; point them at a closed local port
       so the engine fails fast and carries on. */
    fprintf(f, "EAAUTHURL=http://127.0.0.1:9/Authorize\nEACONTEXTID=0\n");
    fprintf(f, "EASCOREURL=http://127.0.0.1:9/Score\nEASCOREID=0\n");
    /* No MASTER/HOSTIP means a solo race against AI cars. */
    if (mode == MODE_HOST) fprintf(f, "MASTER=1\n");
    else if (mode == MODE_JOIN) fprintf(f, "HOSTIP=%s\n", hostip);
    if (g_debug) fprintf(f, "XYZZY=1\n");
    fclose(f);
    return TRUE;
}

static DWORD WINAPI wait_race(LPVOID p)
{
    HANDLE proc = (HANDLE)p;
    WaitForSingleObject(proc, INFINITE);
    CloseHandle(proc);
    PostMessageW(g_main, WM_APP_RACE_DONE, 0, 0);
    return 0;
}

static BOOL start_race(int mode, const char *hostip)
{
    static const WCHAR *sessions[] = {L"single", L"host", L"join"};
    WCHAR game_dll[MAX_PATH], session[MAX_PATH], params[MAX_PATH];
    WCHAR cmd[6 * MAX_PATH], icon[MAX_PATH];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE thread;

    if (g_racing) return FALSE;
    save_settings();
    join_path(game_dll, g_unpacked, L"Registered_NASCAR\\NASCARHiQ\\eanascrx.dll");
    /* One folder per mode, so a host and a joiner on the same PC don't collide. */
    join_path(session, g_data_dir, sessions[mode]);
    _snwprintf(params, MAX_PATH, L"%ls\\params.txt", session);
    if (GetFileAttributesW(g_host_exe) == INVALID_FILE_ATTRIBUTES) { set_status(L"Missing host.exe."); return FALSE; }
    if (GetFileAttributesW(game_dll) == INVALID_FILE_ATTRIBUTES) { set_status(L"Missing extracted game files."); return FALSE; }
    SHCreateDirectoryExW(NULL, session, NULL);
    if (!write_params(params, mode, hostip)) { set_status(L"Cannot write params.txt."); return FALSE; }
    if (!prepare_roster(mode)) { set_status(L"Could not write the driver roster (data\\drivers.bin)."); return FALSE; }
    if (!prepare_registry(g_host_exe)) { set_status(L"Could not write the registry settings."); return FALSE; }

    join_path(icon, g_unpacked, L"icons\\easports.ico");
    _snwprintf(cmd, 6 * MAX_PATH,
               L"\"%ls\" --dll \"%ls\" --params \"%ls\" --joy-config \"%ls\" --launcher-pid %lu --title \"NWR 2000 Restoration\" --icon \"%ls\"",
               g_host_exe, game_dll, params, g_ini, (unsigned long)GetCurrentProcessId(), icon);
    cmd[6 * MAX_PATH - 1] = 0;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(g_host_exe, cmd, NULL, NULL, FALSE, 0, NULL, session, &si, &pi)) {
        set_status(L"Could not start host.exe.");
        return FALSE;
    }
    CloseHandle(pi.hThread);
    thread = CreateThread(NULL, 0, wait_race, pi.hProcess, 0, NULL);
    if (thread) CloseHandle(thread);
    g_racing = TRUE;
    /* Keep the top-level window eligible for activation when the game closes.
       Only the controls need to be locked while the engine is running. */
    update_ui();
    set_status(L"Racing. Close the race window to come back here.");
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* room state and UI                                                   */
/* ------------------------------------------------------------------ */
static void local_player(Player *p, int flags)
{
    GetDlgItemTextW(g_main, ID_NAME, p->name, 32);
    sanitize(p->name);
    p->driver = selected_car();
    p->drawdist = combo_sel(ID_DRAWDIST);
    p->screen = combo_sel(ID_SCREEN);
    p->flags = flags;
    p->present = 1;
}

static BOOL name_ok(void)
{
    WCHAR name[32];
    GetDlgItemTextW(g_main, ID_NAME, name, 32);
    if (name[0]) return TRUE;
    set_status(L"Enter a player name first.");
    SetFocus(item(ID_NAME));
    return FALSE;
}

static void refresh_players(void)
{
    HWND lv = item(ID_PLAYERS);
    int i, row = 0;
    ListView_DeleteAllItems(lv);
    for (i = 0; i < 2; i++) {
        Player *p = &g_players[i];
        int img;
        const WCHAR *status;
        if (!p->present) continue;
        if (p->flags & PF_INGAME) { img = IMG_INGAME; status = L"Racing"; }
        else if (p->flags & PF_HOST) { img = IMG_SYSOP; status = L"Host"; }
        else if (p->flags & PF_READY) { img = IMG_READY; status = L"Ready"; }
        else { img = I_IMAGENONE; status = L"Not ready"; }
        lv_insert(lv, row, p->name, img, i);
        lv_set(lv, row, 1, status);
        lv_set(lv, row, 2, car_label(p->driver));
        lv_set(lv, row, 3, kDrawDist[clampi(p->drawdist, 0, COUNT(kDrawDist) - 1)].label);
        lv_set(lv, row, 4, kScreenShort[clampi(p->screen, 0, COUNT(kScreenShort) - 1)]);
        row++;
    }
}

static void update_ui(void)
{
    static const int race_ids[] = {ID_TRACK, ID_LAPS, ID_LAPS_SPIN, ID_FIELD, ID_QUALIFY};
    BOOL host = g_role == ROLE_HOST, client = g_role == ROLE_CLIENT;
    BOOL anyone_racing = (g_players[0].flags | g_players[1].flags) & PF_INGAME;
    int i;
    for (i = ID_NAME; i <= ID_LEAVE; i++) EnableWindow(item(i), !g_racing);
    EnableMenuItem(GetMenu(g_main), IDM_REINSTALL, MF_BYCOMMAND | (g_racing ? MF_GRAYED : MF_ENABLED));
    EnableWindow(item(ID_NAME), !g_racing && g_role == ROLE_NONE);
    EnableWindow(item(ID_INPUT_CFG), !g_racing && combo_sel(ID_INPUT) == 1);
    /* The host's race settings apply to everyone. */
    for (i = 0; i < COUNT(race_ids); i++) EnableWindow(item(race_ids[i]), !g_racing && !client);
    ShowWindow(item(ID_READY), client && g_room_port >= 0 ? SW_SHOW : SW_HIDE);
    EnableWindow(item(ID_READY), !g_racing && client && g_welcomed && !anyone_racing);
    CheckDlgButton(g_main, ID_READY, (g_players[1].flags & PF_READY) ? BST_CHECKED : BST_UNCHECKED);
    ShowWindow(item(ID_START), host ? SW_SHOW : SW_HIDE);
    EnableWindow(item(ID_START), !g_racing && host && g_players[1].present && (g_players[1].flags & PF_READY) && !anyone_racing);
    if (host || client) refresh_players();
}

static void append_chat(const WCHAR *from, const WCHAR *text)
{
    HWND log = item(ID_CHATLOG);
    WCHAR line[320];
    int len = GetWindowTextLengthW(log);
    if (from && wcscmp(from, L"*") != 0) _snwprintf(line, 320, L"%ls%ls: %ls", len ? L"\r\n" : L"", from, text);
    else _snwprintf(line, 320, L"%ls* %ls", len ? L"\r\n" : L"", text);
    line[319] = 0;
    SendMessageW(log, EM_SETSEL, len, len);
    SendMessageW(log, EM_REPLACESEL, FALSE, (LPARAM)line);
}

/* ------------------------------------------------------------------ */
/* networking                                                          */
/* ------------------------------------------------------------------ */
static void send_line(const char *fmt, ...)
{
    char buf[2048];
    int n, off = 0;
    va_list ap;
    if (g_peer == INVALID_SOCKET) return;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n < 0 || n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
    buf[n++] = '\n';
    while (off < n) {
        int r = send(g_peer, buf + off, n - off, 0);
        if (r > 0) off += r;
        else if (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) Sleep(5);
        else break;
    }
}

static void host_send_settings(void)
{
    send_line("SETTINGS\t%d\t%d\t%d\t%d", combo_sel(ID_TRACK),
              clampi((int)GetDlgItemInt(g_main, ID_LAPS, NULL, FALSE), 1, 200),
              combo_sel(ID_FIELD) + 1, checked(ID_QUALIFY));
}

static void host_send_players(void)
{
    char line[1024], name[96];
    int i, n = snprintf(line, sizeof(line), "PLAYERS");
    for (i = 0; i < 2; i++) {
        Player *p = &g_players[i];
        if (!p->present) continue;
        to_utf8(p->name, name, sizeof(name));
        n += snprintf(line + n, sizeof(line) - n, "\t%s\t%d\t%d\t%d\t%d", name, p->driver, p->drawdist, p->screen, p->flags);
    }
    send_line("%s", line);
    update_ui();
}

static void host_system(const WCHAR *text)
{
    char u[512];
    append_chat(NULL, text);
    to_utf8(text, u, sizeof(u));
    send_line("CHAT\t*\t%s", u);
}

typedef struct UpnpState {
    char host[64], path[256], service[128], lan_ip[32], ext_ip[32];
    int port, tcp_port, gen, ok;
} UpnpState;

static UpnpState g_upnp;
static BOOL g_upnp_active;
static int g_upnp_gen;

static void format_local_ips(WCHAR *out, int cap)
{
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    INTERFACE_INFO ifaces[32];
    DWORD bytes = 0;
    int i, n, pos = 0;
    out[0] = 0;
    if (s == INVALID_SOCKET) return;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, NULL, 0, ifaces, sizeof(ifaces), &bytes, NULL, NULL) == 0) {
        n = (int)(bytes / sizeof(INTERFACE_INFO));
        for (i = 0; i < n; i++) {
            unsigned long ip;
            char *str;
            if (!(ifaces[i].iiFlags & IFF_UP) || (ifaces[i].iiFlags & IFF_LOOPBACK)) continue;
            ip = ifaces[i].iiAddress.AddressIn.sin_addr.s_addr;
            if (ip == 0 || (ntohl(ip) >> 16) == 0xA9FE) continue;
            str = inet_ntoa(ifaces[i].iiAddress.AddressIn.sin_addr);
            if (!str) continue;
            pos += _snwprintf(out + pos, cap - pos, L"%ls%hs", pos ? L", " : L"", str);
            if (pos >= cap - 1) break;
        }
    }
    closesocket(s);
}

static int parse_http_url(const char *url, char *host, int host_cap, int *port, char *path, int path_cap)
{
    const char *p, *slash, *colon;
    int len;
    if (_strnicmp(url, "http://", 7) != 0) return 0;
    p = url + 7;
    slash = strchr(p, '/');
    colon = strchr(p, ':');
    if (colon && (!slash || colon < slash)) {
        len = (int)(colon - p);
        *port = atoi(colon + 1);
    } else {
        len = slash ? (int)(slash - p) : (int)strlen(p);
        *port = 80;
    }
    if (len <= 0 || len >= host_cap || *port <= 0) return 0;
    memcpy(host, p, len);
    host[len] = 0;
    lstrcpynA(path, slash ? slash : "/", path_cap);
    return 1;
}

static int xml_tag_value(const char *xml, const char *end, const char *tag, char *out, int cap)
{
    char open[64], close[64];
    const char *a, *b;
    int len;
    snprintf(open, sizeof(open), "<%s>", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    a = strstr(xml, open);
    if (!a || (end && a >= end)) return 0;
    a += strlen(open);
    b = strstr(a, close);
    if (!b || (end && b > end)) return 0;
    while (a < b && (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n')) a++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r' || b[-1] == '\n')) b--;
    len = (int)(b - a);
    if (len <= 0 || len >= cap) return 0;
    memcpy(out, a, len);
    out[len] = 0;
    return 1;
}

static int upnp_http(const char *host, int port, const char *req, char *resp, int resp_cap, char *lan_ip, int lan_cap)
{
    struct sockaddr_in a;
    SOCKET s;
    DWORD tv = 2000;
    int n, total = 0, len = (int)strlen(req), sent = 0;
    unsigned long ip = inet_addr(host);
    if (ip == INADDR_NONE) return 0;
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = ip;
    if (connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) { closesocket(s); return 0; }
    if (lan_ip && lan_cap > 0) {
        struct sockaddr_in loc;
        int lsz = sizeof(loc);
        if (getsockname(s, (struct sockaddr *)&loc, &lsz) == 0)
            lstrcpynA(lan_ip, inet_ntoa(loc.sin_addr), lan_cap);
    }
    while (sent < len) {
        n = send(s, req + sent, len - sent, 0);
        if (n <= 0) { closesocket(s); return 0; }
        sent += n;
    }
    while (total < resp_cap - 1) {
        n = recv(s, resp + total, resp_cap - 1 - total, 0);
        if (n <= 0) break;
        total += n;
    }
    resp[total] = 0;
    closesocket(s);
    return total > 0;
}

static int upnp_soap(const UpnpState *u, const char *action, const char *body, char *resp, int resp_cap)
{
    char xml[1024], req[2048];
    int xlen = snprintf(xml, sizeof(xml),
        "<?xml version=\"1.0\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
        "<s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>",
        action, u->service, body, action);
    if (xlen <= 0 || xlen >= (int)sizeof(xml)) return 0;
    snprintf(req, sizeof(req),
        "POST %s HTTP/1.0\r\n"
        "Host: %s:%d\r\n"
        "Content-Type: text/xml; charset=\"utf-8\"\r\n"
        "SOAPAction: \"%s#%s\"\r\n"
        "Content-Length: %d\r\n"
        "Connection: close\r\n\r\n%s",
        u->path, u->host, u->port, u->service, action, xlen, xml);
    if (!upnp_http(u->host, u->port, req, resp, resp_cap, NULL, 0)) return 0;
    return strstr(resp, " 200 ") != NULL;
}

static int upnp_discover(UpnpState *u)
{
    static const char *targets[] = {
        "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
        "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
    };
    static const char *services[] = {
        "urn:schemas-upnp-org:service:WANIPConnection:1",
        "urn:schemas-upnp-org:service:WANIPConnection:2",
        "urn:schemas-upnp-org:service:WANPPPConnection:1",
    };
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in dst;
    DWORD tv = 1500;
    char buf[2048], loc[256] = "";
    char *xml = NULL;
    int i, n;
    if (s == INVALID_SOCKET) return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(1900);
    dst.sin_addr.s_addr = inet_addr("239.255.255.250");
    for (i = 0; i < COUNT(targets); i++) {
        n = snprintf(buf, sizeof(buf),
            "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: %s\r\n\r\n",
            targets[i]);
        sendto(s, buf, n, 0, (struct sockaddr *)&dst, sizeof(dst));
    }
    for (i = 0; i < 8 && !loc[0]; i++) {
        const char *p;
        n = recvfrom(s, buf, sizeof(buf) - 1, 0, NULL, NULL);
        if (n <= 0) break;
        buf[n] = 0;
        for (p = buf; *p; p++) {
            if ((p == buf || p[-1] == '\n') && _strnicmp(p, "location:", 9) == 0) {
                const char *v = p + 9, *e;
                while (*v == ' ' || *v == '\t') v++;
                e = v;
                while (*e && *e != '\r' && *e != '\n') e++;
                if (e > v && (int)(e - v) < (int)sizeof(loc)) {
                    memcpy(loc, v, e - v);
                    loc[e - v] = 0;
                }
                break;
            }
        }
    }
    closesocket(s);
    if (!loc[0] || !parse_http_url(loc, u->host, sizeof(u->host), &u->port, u->path, sizeof(u->path))) return 0;

    xml = (char *)malloc(32768);
    if (!xml) return 0;
    snprintf(buf, sizeof(buf), "GET %s HTTP/1.0\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
             u->path, u->host, u->port);
    if (!upnp_http(u->host, u->port, buf, xml, 32768, u->lan_ip, sizeof(u->lan_ip))) { free(xml); return 0; }

    for (i = 0; i < COUNT(services); i++) {
        const char *st = strstr(xml, services[i]);
        const char *svc_end;
        char ctrl[255];
        if (!st) continue;
        svc_end = strstr(st, "</service>");
        if (!xml_tag_value(st, svc_end, "controlURL", ctrl, sizeof(ctrl))) continue;
        lstrcpynA(u->service, services[i], sizeof(u->service));
        if (_strnicmp(ctrl, "http://", 7) == 0) {
            if (!parse_http_url(ctrl, u->host, sizeof(u->host), &u->port, u->path, sizeof(u->path))) continue;
        } else if (ctrl[0] == '/') {
            lstrcpynA(u->path, ctrl, sizeof(u->path));
        } else {
            snprintf(u->path, sizeof(u->path), "/%s", ctrl);
        }
        free(xml);
        return u->lan_ip[0] != 0;
    }
    free(xml);
    return 0;
}

static int upnp_add_port(const UpnpState *u, int port, const char *proto)
{
    static const int leases[] = {3600, 0};
    char body[512], resp[2048];
    int i;
    for (i = 0; i < 2; i++) {
        snprintf(body, sizeof(body),
            "<NewRemoteHost></NewRemoteHost>"
            "<NewExternalPort>%d</NewExternalPort>"
            "<NewProtocol>%s</NewProtocol>"
            "<NewInternalPort>%d</NewInternalPort>"
            "<NewInternalClient>%s</NewInternalClient>"
            "<NewEnabled>1</NewEnabled>"
            "<NewPortMappingDescription>NWR 2000 Restoration</NewPortMappingDescription>"
            "<NewLeaseDuration>%d</NewLeaseDuration>",
            port, proto, port, u->lan_ip, leases[i]);
        if (upnp_soap(u, "AddPortMapping", body, resp, sizeof(resp))) return 1;
    }
    return 0;
}

static void upnp_del_port(const UpnpState *u, int port, const char *proto)
{
    char body[256], resp[1024];
    snprintf(body, sizeof(body),
        "<NewRemoteHost></NewRemoteHost>"
        "<NewExternalPort>%d</NewExternalPort>"
        "<NewProtocol>%s</NewProtocol>",
        port, proto);
    upnp_soap(u, "DeletePortMapping", body, resp, sizeof(resp));
}

static DWORD WINAPI upnp_open_thread(LPVOID p)
{
    UpnpState *u = (UpnpState *)p;
    char resp[2048];
    if (upnp_discover(u)) {
        if (upnp_add_port(u, u->tcp_port, "TCP") && upnp_add_port(u, RACE_PORT, "UDP")) {
            u->ok = 1;
            if (upnp_soap(u, "GetExternalIPAddress", "", resp, sizeof(resp)))
                xml_tag_value(resp, NULL, "NewExternalIPAddress", u->ext_ip, sizeof(u->ext_ip));
        }
    }
    PostMessageW(g_main, WM_APP_UPNP, (WPARAM)u->gen, (LPARAM)u);
    return 0;
}

static DWORD WINAPI upnp_close_thread(LPVOID p)
{
    UpnpState *u = (UpnpState *)p;
    upnp_del_port(u, u->tcp_port, "TCP");
    upnp_del_port(u, RACE_PORT, "UDP");
    free(u);
    return 0;
}

static void upnp_start(int tcp_port)
{
    UpnpState *u = (UpnpState *)calloc(1, sizeof(*u));
    HANDLE th;
    if (!u) return;
    u->tcp_port = tcp_port;
    u->gen = ++g_upnp_gen;
    th = CreateThread(NULL, 0, upnp_open_thread, u, 0, NULL);
    if (th) CloseHandle(th);
    else free(u);
}

static void upnp_stop(BOOL wait)
{
    UpnpState *u;
    HANDLE th;
    g_upnp_gen++;
    if (!g_upnp_active) return;
    g_upnp_active = FALSE;
    u = (UpnpState *)malloc(sizeof(*u));
    if (!u) return;
    *u = g_upnp;
    th = CreateThread(NULL, 0, upnp_close_thread, u, 0, NULL);
    if (th) {
        if (wait) WaitForSingleObject(th, 800);
        CloseHandle(th);
    } else {
        free(u);
    }
}

static void on_upnp_done(int gen, UpnpState *u)
{
    WCHAR msg[256];
    if (!u) return;
    if (g_role != ROLE_HOST || gen != g_upnp_gen) {
        if (u->ok) {
            HANDLE th = CreateThread(NULL, 0, upnp_close_thread, u, 0, NULL);
            if (th) CloseHandle(th);
            else free(u);
        } else {
            free(u);
        }
        return;
    }
    if (u->ok) {
        g_upnp = *u;
        g_upnp_active = TRUE;
        if (u->ext_ip[0] && u->tcp_port != ROOM_PORT)
            _snwprintf(msg, 256, L"UPnP opened TCP %d & UDP %d. Public address: %hs:%d",
                       u->tcp_port, RACE_PORT, u->ext_ip, u->tcp_port);
        else if (u->ext_ip[0])
            _snwprintf(msg, 256, L"UPnP opened TCP %d & UDP %d. Public IP: %hs",
                       u->tcp_port, RACE_PORT, u->ext_ip);
        else
            _snwprintf(msg, 256, L"UPnP opened TCP %d & UDP %d.", u->tcp_port, RACE_PORT);
        append_chat(NULL, msg);
    } else {
        _snwprintf(msg, 256, L"UPnP unavailable. For internet play, forward TCP %d & UDP %d or use a VPN (Tailscale/ZeroTier).",
                   u->tcp_port, RACE_PORT);
        append_chat(NULL, msg);
    }
    free(u);
}

static void open_lobby_socket(void);

static void close_socket(SOCKET *s)
{
    if (*s != INVALID_SOCKET) { closesocket(*s); *s = INVALID_SOCKET; }
}

static void leave_room(const WCHAR *why)
{
    int was_client = g_role == ROLE_CLIENT;
    upnp_stop(FALSE);
    KillTimer(g_main, TIMER_JOIN);
    close_socket(&g_peer);
    close_socket(&g_listen);
    g_role = ROLE_NONE;
    g_welcomed = 0;
    g_rxlen = 0;
    memset(g_players, 0, sizeof(g_players));
    if (was_client) load_race_settings();
    open_lobby_socket();
    SetDlgItemTextW(g_main, ID_CHATLOG, L"");
    show_room(FALSE);
    update_ui();
    set_status(why);
}

/* Listens for beacons while in the lobby. Only one socket on a PC gets each
   loopback beacon, so a host closes its own while it runs a game. */
static void open_lobby_socket(void)
{
    struct sockaddr_in a;
    BOOL on = TRUE;
    if (g_udp != INVALID_SOCKET) return;
    g_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_udp == INVALID_SOCKET) return;
    setsockopt(g_udp, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
    setsockopt(g_udp, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof(on));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(LOBBY_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g_udp, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close_socket(&g_udp);
        set_status(L"Could not open the LAN lobby port (UDP 28100); you can still join by address.");
        return;
    }
    WSAAsyncSelect(g_udp, g_main, WM_APP_UDP, FD_READ);
}

static void send_beacon(void)
{
    struct sockaddr_in a;
    WCHAR wroom[64];
    char room[192], msg[512];
    int n, players = 1 + g_players[1].present;
    if (g_tx == INVALID_SOCKET) {
        BOOL on = TRUE;
        g_tx = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (g_tx == INVALID_SOCKET) return;
        setsockopt(g_tx, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof(on));
    }
    _snwprintf(wroom, 64, L"%ls's game", g_players[0].name);
    wroom[63] = 0;
    to_utf8(wroom, room, sizeof(room));
    n = snprintf(msg, sizeof(msg), "%s\t%08lx\t%d\t%s\t%d\t%d\t%d\t%d\t%d", BEACON, (unsigned long)g_my_id,
                 g_room_port, room, combo_sel(ID_TRACK),
                 clampi((int)GetDlgItemInt(g_main, ID_LAPS, NULL, FALSE), 1, 200),
                 players, 2, ((g_players[0].flags | g_players[1].flags) & PF_INGAME) ? 1 : 0);
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(LOBBY_PORT);
    a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(g_tx, msg, n, 0, (struct sockaddr *)&a, sizeof(a));
    /* Broadcasts don't always loop back, so tell this PC too. */
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(g_tx, msg, n, 0, (struct sockaddr *)&a, sizeof(a));
}

static Game *find_game(DWORD id)
{
    int i;
    for (i = 0; i < g_game_count; i++) if (g_games[i].id == id) return &g_games[i];
    return NULL;
}

static void refresh_games(void)
{
    HWND lv = item(ID_GAMES);
    DWORD sel_id = 0;
    int sel = ListView_GetNextItem(lv, -1, LVNI_SELECTED), i;
    if (sel >= 0) {
        LVITEMW it;
        memset(&it, 0, sizeof(it));
        it.mask = LVIF_PARAM;
        it.iItem = sel;
        SendMessageW(lv, LVM_GETITEMW, 0, (LPARAM)&it);
        sel_id = (DWORD)it.lParam;
    }
    ListView_DeleteAllItems(lv);
    for (i = 0; i < g_game_count; i++) {
        Game *g = &g_games[i];
        WCHAR buf[80];
        int row = lv_insert(lv, i, g->room, g->racing || g->players >= g->max ? IMG_ACTIVE : IMG_STAGING, g->id);
        lv_set(lv, row, 1, kTracks[clampi(g->track, 0, COUNT(kTracks) - 1)].label);
        _snwprintf(buf, 80, L"%d", g->laps);
        lv_set(lv, row, 2, buf);
        _snwprintf(buf, 80, L"%d/%d%ls", g->players, g->max, g->racing ? L" racing" : L"");
        lv_set(lv, row, 3, buf);
        _snwprintf(buf, 80, L"%hs:%d", g->ip, g->port);
        lv_set(lv, row, 4, buf);
        if (g->id == sel_id) ListView_SetItemState(lv, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
}

static void read_beacons(void)
{
    char buf[1024];
    struct sockaddr_in from;
    int fromlen, n, changed = 0;
    for (;;) {
        char *f[10], *p;
        int nf = 0;
        Game g, *old;
        fromlen = sizeof(from);
        n = recvfrom(g_udp, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fromlen);
        if (n <= 0) break;
        buf[n] = 0;
        for (p = buf, f[nf++] = p; nf < 10 && (p = strchr(p, '\t')); ) { *p++ = 0; f[nf++] = p; }
        if (nf < 9 || strcmp(f[0], BEACON) != 0) continue;
        memset(&g, 0, sizeof(g));
        g.id = (DWORD)strtoul(f[1], NULL, 16);
        if (g.id == g_my_id) continue;
        lstrcpynA(g.ip, inet_ntoa(from.sin_addr), sizeof(g.ip));
        g.port = atoi(f[2]);
        from_utf8(f[3], g.room, 64);
        g.track = atoi(f[4]);
        g.laps = atoi(f[5]);
        g.players = atoi(f[6]);
        g.max = atoi(f[7]);
        g.racing = atoi(f[8]);
        g.seen = GetTickCount();
        old = find_game(g.id);
        if (old) {
            /* Keep the first address seen; a host is heard on several. */
            lstrcpynA(g.ip, old->ip, sizeof(g.ip));
            g.seen = old->seen;
            if (memcmp(old, &g, sizeof(g)) != 0) changed = 1;
            *old = g;
            old->seen = GetTickCount();
        } else if (g_game_count < MAX_GAMES) {
            g_games[g_game_count++] = g;
            changed = 1;
        }
    }
    if (changed) refresh_games();
}

static void expire_games(void)
{
    DWORD now = GetTickCount();
    int i, j, changed = 0;
    for (i = j = 0; i < g_game_count; i++) {
        if (now - g_games[i].seen <= GAME_TTL_MS) g_games[j++] = g_games[i];
        else changed = 1;
    }
    g_game_count = j;
    if (changed) refresh_games();
}

static void host_game(void)
{
    struct sockaddr_in a;
    int i;
    if (!name_ok()) return;
    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    for (i = 0; g_listen != INVALID_SOCKET && i < ROOM_PORT_TRIES; i++) {
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons(ROOM_PORT + i);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(g_listen, (struct sockaddr *)&a, sizeof(a)) == 0) break;
    }
    if (g_listen == INVALID_SOCKET || i == ROOM_PORT_TRIES || listen(g_listen, 4) != 0) {
        close_socket(&g_listen);
        set_status(L"Could not open a game port (TCP 28101-28110).");
        return;
    }
    WSAAsyncSelect(g_listen, g_main, WM_APP_LISTEN, FD_ACCEPT);
    g_room_port = ROOM_PORT + i;
    g_role = ROLE_HOST;
    close_socket(&g_udp);
    g_game_count = 0;
    refresh_games();
    memset(g_players, 0, sizeof(g_players));
    local_player(&g_players[0], PF_HOST);
    save_settings();
    {
        WCHAR title[96];
        _snwprintf(title, 96, L"%ls's game (you are the host)", g_players[0].name);
        title[95] = 0;
        SetDlgItemTextW(g_main, ID_ROOMTITLE, title);
    }
    show_room(TRUE);
    update_ui();
    append_chat(NULL, L"Game created. Waiting for a driver to join.");
    {
        WCHAR ips[256], msg[320];
        format_local_ips(ips, 256);
        if (ips[0] && g_room_port != ROOM_PORT)
            _snwprintf(msg, 320, L"Local/VPN IP(s): %ls (port %d; race uses UDP %d)", ips, g_room_port, RACE_PORT);
        else if (ips[0])
            _snwprintf(msg, 320, L"Local/VPN IP(s): %ls (TCP %d, UDP %d)", ips, g_room_port, RACE_PORT);
        else
            _snwprintf(msg, 320, L"Listening on TCP %d (room) and UDP %d (race).", g_room_port, RACE_PORT);
        append_chat(NULL, msg);
    }
    set_status(L"Hosting. Your race settings apply to everyone; Start race once the other driver is ready.");
    send_beacon();
    upnp_start(g_room_port);
}

static void accept_peer(void)
{
    SOCKET s = accept(g_listen, NULL, NULL);
    if (s == INVALID_SOCKET) return;
    if (g_peer != INVALID_SOCKET) {
        /* The engine races head to head: one joiner per game. */
        u_long blocking = 0;
        WSAAsyncSelect(s, g_main, 0, 0);
        ioctlsocket(s, FIONBIO, &blocking);
        send(s, "FULL\n", 5, 0);
        closesocket(s);
        return;
    }
    g_peer = s;
    g_rxlen = 0;
    WSAAsyncSelect(g_peer, g_main, WM_APP_PEER, FD_READ | FD_CLOSE);
}

static void join_game(const char *addr, int port)
{
    struct sockaddr_in a;
    unsigned long ip;
    if (!name_ok()) return;
    if (!addr[0]) { set_status(L"Enter the host's address."); return; }
    ip = inet_addr(addr);
    if (ip == INADDR_NONE) {
        struct hostent *h = gethostbyname(addr);
        if (!h) { set_status(L"Unknown host address."); return; }
        memcpy(&ip, h->h_addr_list[0], sizeof(ip));
    }
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = ip;
    g_peer = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_peer == INVALID_SOCKET) return;
    WSAAsyncSelect(g_peer, g_main, WM_APP_PEER, FD_CONNECT | FD_READ | FD_CLOSE);
    if (connect(g_peer, (struct sockaddr *)&a, sizeof(a)) != 0 && WSAGetLastError() != WSAEWOULDBLOCK) {
        close_socket(&g_peer);
        set_status(L"Could not connect to that host.");
        return;
    }
    g_role = ROLE_CLIENT;
    g_welcomed = 0;
    g_rxlen = 0;
    memset(g_players, 0, sizeof(g_players));
    save_settings();
    SetDlgItemTextW(g_main, ID_ROOMTITLE, L"Connecting...");
    show_room(TRUE);
    update_ui();
    set_status(L"Connecting to the host...");
}

static void join_selected(void)
{
    HWND lv = item(ID_GAMES);
    int sel = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
    LVITEMW it;
    Game *g;
    if (sel < 0) { set_status(L"Pick a game from the list first."); return; }
    memset(&it, 0, sizeof(it));
    it.mask = LVIF_PARAM;
    it.iItem = sel;
    SendMessageW(lv, LVM_GETITEMW, 0, (LPARAM)&it);
    g = find_game((DWORD)it.lParam);
    if (!g) return;
    if (g->players >= g->max) { set_status(L"That game is full."); return; }
    join_game(g->ip, g->port);
}

static void join_by_address(void)
{
    WCHAR w[64];
    char addr[64], *colon;
    int port = ROOM_PORT;
    GetDlgItemTextW(g_main, ID_HOSTIP, w, 64);
    WideCharToMultiByte(CP_ACP, 0, w, -1, addr, sizeof(addr), NULL, NULL);
    if ((colon = strchr(addr, ':'))) { *colon = 0; port = atoi(colon + 1); }
    join_game(addr, port);
}

static void host_line(char **f, int nf)
{
    Player *p = &g_players[1];
    WCHAR msg[160];
    if (strcmp(f[0], "HELLO") == 0 && nf >= 6) {
        WCHAR room[64];
        char u[192];
        if (strcmp(f[1], PROTO) != 0 || nf < 7 || strcmp(f[6], NWR_VERSION) != 0) {
            send_line("BYE\tversion\t%s", NWR_VERSION);
            close_socket(&g_peer);
            return;
        }
        from_utf8(f[2], p->name, 32);
        p->driver = atoi(f[3]);
        p->drawdist = atoi(f[4]);
        p->screen = atoi(f[5]);
        p->flags = 0;
        p->present = 1;
        _snwprintf(room, 64, L"%ls's game", g_players[0].name);
        room[63] = 0;
        to_utf8(room, u, sizeof(u));
        send_line("WELCOME\t%s", u);
        host_send_settings();
        host_send_players();
        _snwprintf(msg, 160, L"%ls joined the game.", p->name);
        host_system(msg);
    } else if (!p->present) {
        return;
    } else if (strcmp(f[0], "PLAYER") == 0 && nf >= 4) {
        p->driver = atoi(f[1]);
        p->drawdist = atoi(f[2]);
        p->screen = atoi(f[3]);
        host_send_players();
    } else if (strcmp(f[0], "READY") == 0 && nf >= 2) {
        if (atoi(f[1])) p->flags |= PF_READY; else p->flags &= ~PF_READY;
        host_send_players();
        _snwprintf(msg, 160, L"%ls is %ls.", p->name, atoi(f[1]) ? L"ready" : L"not ready");
        host_system(msg);
    } else if (strcmp(f[0], "INGAME") == 0 && nf >= 2) {
        if (atoi(f[1])) p->flags |= PF_INGAME; else p->flags &= ~PF_INGAME;
        host_send_players();
    } else if (strcmp(f[0], "CHAT") == 0 && nf >= 2) {
        WCHAR text[256];
        char u[96];
        from_utf8(f[1], text, 256);
        sanitize(text);
        append_chat(p->name, text);
        to_utf8(p->name, u, sizeof(u));
        send_line("CHAT\t%s\t%s", u, f[1]);
    }
}

static void client_line(char **f, int nf)
{
    if (strcmp(f[0], "WELCOME") == 0 && nf >= 2) {
        WCHAR room[64];
        from_utf8(f[1], room, 64);
        g_welcomed = 1;
        SetDlgItemTextW(g_main, ID_ROOMTITLE, room);
        append_chat(NULL, L"You joined the game. Press Ready when your settings are right.");
        set_status(L"In the game room. The host picks the race settings.");
        update_ui();
    } else if (strcmp(f[0], "SETTINGS") == 0 && nf >= 5) {
        set_race_controls(atoi(f[1]), atoi(f[2]), atoi(f[3]), atoi(f[4]));
    } else if (strcmp(f[0], "PLAYERS") == 0) {
        int i;
        memset(g_players, 0, sizeof(g_players));
        for (i = 0; i < 2 && 5 + 5 * i < nf; i++) {
            Player *p = &g_players[i];
            from_utf8(f[1 + 5 * i], p->name, 32);
            p->driver = atoi(f[2 + 5 * i]);
            p->drawdist = atoi(f[3 + 5 * i]);
            p->screen = atoi(f[4 + 5 * i]);
            p->flags = atoi(f[5 + 5 * i]);
            p->present = 1;
        }
        update_ui();
    } else if (strcmp(f[0], "CHAT") == 0 && nf >= 3) {
        WCHAR from[32], text[256];
        from_utf8(f[1], from, 32);
        from_utf8(f[2], text, 256);
        append_chat(from, text);
    } else if (strcmp(f[0], "START") == 0) {
        WCHAR msg[96];
        _snwprintf(msg, 96, L"The host started the race; your car joins in %d seconds.", JOIN_DELAY_MS / 1000);
        append_chat(NULL, msg);
        set_status(msg);
        SetTimer(g_main, TIMER_JOIN, JOIN_DELAY_MS, NULL);
    } else if (strcmp(f[0], "FULL") == 0) {
        leave_room(L"That game is full.");
    } else if (strcmp(f[0], "BYE") == 0) {
        WCHAR msg[160], theirs[48];
        if (nf >= 2 && strcmp(f[1], "version") == 0) {
            from_utf8(nf >= 3 ? f[2] : "an older version", theirs, 48);
            _snwprintf(msg, 160, L"Version mismatch: the host runs %ls, you run %hs. Both players need the same release.",
                       theirs, NWR_VERSION);
            msg[159] = 0;
            leave_room(msg);
        } else {
            leave_room(L"The host closed the game.");
        }
    }
}

static void read_peer(void)
{
    for (;;) {
        char *start, *nl;
        int n = recv(g_peer, g_rx + g_rxlen, (int)sizeof(g_rx) - 1 - g_rxlen, 0);
        if (n <= 0) break;
        g_rxlen += n;
        g_rx[g_rxlen] = 0;
        start = g_rx;
        while (g_peer != INVALID_SOCKET && (nl = strchr(start, '\n'))) {
            char *f[16], *p;
            int nf = 0;
            *nl = 0;
            if (nl > start && nl[-1] == '\r') nl[-1] = 0;
            for (p = start, f[nf++] = p; nf < 16 && (p = strchr(p, '\t')); ) { *p++ = 0; f[nf++] = p; }
            if (g_role == ROLE_HOST) host_line(f, nf); else client_line(f, nf);
            start = nl + 1;
        }
        if (g_peer == INVALID_SOCKET) { g_rxlen = 0; return; }
        g_rxlen -= (int)(start - g_rx);
        memmove(g_rx, start, g_rxlen);
        if (g_rxlen >= (int)sizeof(g_rx) - 1) g_rxlen = 0; /* runaway line */
    }
}

static void peer_event(SOCKET s, int event, int error)
{
    if (s != g_peer) return;
    if (event == FD_CONNECT) {
        WCHAR w[32];
        char name[96];
        struct sockaddr_in a;
        int alen = sizeof(a);
        Player me;
        if (error) { leave_room(L"Could not connect to that host."); return; }
        getpeername(g_peer, (struct sockaddr *)&a, &alen);
        lstrcpynA(g_host_ip, inet_ntoa(a.sin_addr), sizeof(g_host_ip));
        local_player(&me, 0);
        lstrcpynW(w, me.name, 32);
        to_utf8(w, name, sizeof(name));
        send_line("HELLO\t%s\t%s\t%d\t%d\t%d\t%s", PROTO, name, me.driver, me.drawdist, me.screen, NWR_VERSION);
    } else if (event == FD_READ) {
        read_peer();
    } else if (event == FD_CLOSE) {
        read_peer();
        if (g_role == ROLE_HOST) {
            WCHAR msg[96];
            close_socket(&g_peer);
            if (g_players[1].present) {
                _snwprintf(msg, 96, L"%ls left the game.", g_players[1].name);
                append_chat(NULL, msg);
            }
            memset(&g_players[1], 0, sizeof(g_players[1]));
            update_ui();
        } else if (g_role == ROLE_CLIENT) {
            leave_room(g_welcomed ? L"The host closed the game." : L"Could not join that game.");
        }
    }
}

/* ------------------------------------------------------------------ */
/* room actions                                                        */
/* ------------------------------------------------------------------ */
static void send_chat(void)
{
    WCHAR text[256];
    char u[768];
    GetDlgItemTextW(g_main, ID_CHATIN, text, 256);
    sanitize(text);
    if (!text[0]) return;
    SetDlgItemTextW(g_main, ID_CHATIN, L"");
    to_utf8(text, u, sizeof(u));
    if (g_role == ROLE_HOST) {
        char name[96];
        append_chat(g_players[0].name, text);
        to_utf8(g_players[0].name, name, sizeof(name));
        send_line("CHAT\t%s\t%s", name, u);
    } else if (g_role == ROLE_CLIENT && g_welcomed) {
        send_line("CHAT\t%s", u); /* the host echoes it back */
    }
}

static void host_start(void)
{
    if (!g_players[1].present || !(g_players[1].flags & PF_READY)) return;
    if (cars_clash(g_players[0].driver, g_players[1].driver)) {
        WCHAR msg[200];
        _snwprintf(msg, 200, L"%ls and %ls share a roster slot, so they can't race together. One driver needs to pick another car.",
                   car_label(g_players[0].driver), car_label(g_players[1].driver));
        msg[199] = 0;
        host_system(msg);
        return;
    }
    send_line("START");
    g_players[1].flags &= ~PF_READY;
    if (start_race(MODE_HOST, NULL)) g_players[0].flags |= PF_INGAME;
    host_send_players();
    append_chat(NULL, L"Race started.");
}

/* Race settings changed by the host: tell the joiner, who must ready up again. */
static void race_settings_changed(void)
{
    if (!g_ui_ready || g_role != ROLE_HOST) return;
    host_send_settings();
    if (g_players[1].flags & PF_READY) {
        g_players[1].flags &= ~PF_READY;
        host_send_players();
        host_system(L"Race settings changed; press Ready again.");
    }
}

static void player_settings_changed(void)
{
    if (!g_ui_ready) return;
    if (g_role == ROLE_HOST) {
        local_player(&g_players[0], g_players[0].flags);
        host_send_players();
    } else if (g_role == ROLE_CLIENT && g_welcomed) {
        send_line("PLAYER\t%d\t%d\t%d", selected_car(), combo_sel(ID_DRAWDIST), combo_sel(ID_SCREEN));
    }
}

static void race_done(void)
{
    g_racing = FALSE;
    update_ui();
    /* Foreground activation alone does not restore a minimized launcher. */
    if (IsIconic(g_main)) ShowWindow(g_main, SW_RESTORE);
    SetForegroundWindow(g_main);
    if (g_role == ROLE_HOST) {
        g_players[0].flags &= ~PF_INGAME;
        host_send_players();
        set_status(L"Race over. Change settings and start another when the other driver is ready.");
    } else if (g_role == ROLE_CLIENT) {
        send_line("INGAME\t0");
        set_status(L"Race over. Press Ready for the next one.");
    } else {
        set_status(L"Race over. Change settings and race again, or host or join a game.");
    }
}

/* ------------------------------------------------------------------ */
/* main window                                                         */
/* ------------------------------------------------------------------ */
/* File > Reinstall: re-extract over the existing files. Repairs a broken
   install and picks up anything newer builds extract (e.g. window icons). */
static void reinstall_game_files(void)
{
    if (MessageBoxW(g_main,
            L"Extract the game files from your EA Sports Online Demo Disc again?\n\n"
            L"This overwrites the files in the unpacked folder with fresh copies from the disc. "
            L"Your launcher settings are kept.",
            L"NWR 2000 Restoration - Reinstall Game Files",
            MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
        return;
    if (extract_from_disc(g_main) != 1) return;
    set_window_icon(g_main, L"eacom.ico");
    set_status(L"Game files reinstalled.");
    MessageBoxW(g_main, L"Game files were reinstalled from the disc.",
                L"NWR 2000 Restoration - Reinstall Game Files", MB_OK | MB_ICONINFORMATION);
}

static void on_command(int id, int code)
{
    if (id == IDM_ABOUT) { show_about_dialog(g_main, g_inst, g_font, L"" NWR_VERSION); return; }
    if (g_racing) return;
    switch (id) {
    case IDM_REINSTALL: reinstall_game_files(); break;
    case IDM_EXIT: PostMessageW(g_main, WM_CLOSE, 0, 0); break;
    case ID_TRACK: case ID_FIELD:
        if (code == CBN_SELCHANGE) race_settings_changed();
        break;
    case ID_LAPS:
        if (code == EN_CHANGE) race_settings_changed();
        break;
    case ID_QUALIFY:
        if (code == BN_CLICKED) race_settings_changed();
        break;
    case ID_DRIVER: case ID_DRAWDIST: case ID_SCREEN:
        if (code == CBN_SELCHANGE) player_settings_changed();
        break;
    case ID_INPUT:
        if (code == CBN_SELCHANGE) {
            EnableWindow(item(ID_INPUT_CFG), combo_sel(ID_INPUT) == 1);
            save_settings();
        }
        break;
    case ID_INPUT_CFG:
        show_joy_dialog(g_main, g_inst, g_font, g_ini);
        break;
    case ID_HOSTGAME: host_game(); break;
    case ID_JOINGAME: join_selected(); break;
    case ID_JOINIP: join_by_address(); break;
    case ID_SINGLE: if (name_ok()) start_race(MODE_SINGLE, NULL); break;
    case ID_SEND: send_chat(); break;
    case ID_READY:
        send_line("READY\t%d", checked(ID_READY));
        break;
    case ID_START: host_start(); break;
    case ID_LEAVE:
        if (g_role == ROLE_HOST) send_line("BYE\tclosed");
        leave_room(L"Left the game.");
        break;
    case IDOK: { /* Enter */
        HWND focus = GetFocus();
        if (focus == item(ID_CHATIN)) send_chat();
        else if (focus == item(ID_HOSTIP)) join_by_address();
        else if (focus == item(ID_GAMES)) join_selected();
        break;
    }
    }
}

static LRESULT CALLBACK main_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        on_command(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)lp;
        if (n->idFrom == ID_GAMES && n->code == NM_DBLCLK) join_selected();
        return 0;
    }
    case WM_TIMER:
        if (wp == TIMER_TICK) {
            if (g_role == ROLE_HOST) send_beacon();
            expire_games();
        } else if (wp == TIMER_JOIN) {
            KillTimer(hwnd, TIMER_JOIN);
            if (g_role == ROLE_CLIENT && start_race(MODE_JOIN, g_host_ip)) send_line("INGAME\t1");
        }
        return 0;
    case WM_APP_UDP:
        read_beacons();
        return 0;
    case WM_APP_LISTEN:
        if (WSAGETSELECTEVENT(lp) == FD_ACCEPT && g_listen != INVALID_SOCKET) accept_peer();
        return 0;
    case WM_APP_PEER:
        peer_event((SOCKET)wp, WSAGETSELECTEVENT(lp), WSAGETSELECTERROR(lp));
        return 0;
    case WM_APP_RACE_DONE:
        race_done();
        return 0;
    case WM_APP_UPNP:
        on_upnp_done((int)wp, (UpnpState *)lp);
        return 0;
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == item(ID_CHATLOG)) break;
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_CLOSE:
        save_settings();
        if (g_role == ROLE_HOST) send_line("BYE\tclosed");
        upnp_stop(TRUE);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS | ICC_LISTVIEW_CLASSES};
    NONCLIENTMETRICSW ncm;
    WNDCLASSW wc;
    WSADATA wsa;
    HMENU menu, file_menu;
    RECT wr = {0, 0, 864, 504};
    MSG m;
    (void)prev; (void)cmdline;

    g_inst = inst;
    InitCommonControlsEx(&icc);
    WSAStartup(MAKEWORD(2, 2), &wsa);
    find_paths();
    SHCreateDirectoryExW(NULL, g_data_dir, NULL);
    if (!ensure_game_files()) { WSACleanup(); return 0; }
    load_drivers();
    g_my_id = GetTickCount() ^ (GetCurrentProcessId() << 16) ^ 0x5A17C0DEu;

    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"NWRShell";
    RegisterClassW(&wc);
    menu = CreateMenu();
    file_menu = CreatePopupMenu();
    AppendMenuW(file_menu, MF_STRING, IDM_REINSTALL, L"&Reinstall game files...");
    AppendMenuW(file_menu, MF_STRING, IDM_ABOUT, L"&About...");
    AppendMenuW(file_menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file_menu, MF_STRING, IDM_EXIT, L"E&xit");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)file_menu, L"&File");
    AdjustWindowRect(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, TRUE);
    g_main = CreateWindowW(L"NWRShell", L"NWR 2000 Restoration " NWR_VERSION, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                           NULL, menu, inst, NULL);
    set_window_icon(g_main, L"eacom.ico");
    create_controls(load_icons());
    show_room(FALSE);
    update_ui();
    set_status(g_driver_count ? L"Host a game, join one, or start a single race against AI cars."
                              : L"Could not read the driver list; is the game extracted to unpacked\\?");
    open_lobby_socket();
    SetTimer(g_main, TIMER_TICK, 1000, NULL);
    g_ui_ready = TRUE;
    ShowWindow(g_main, show);

    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (IsDialogMessageW(g_main, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    close_socket(&g_peer);
    close_socket(&g_listen);
    close_socket(&g_udp);
    close_socket(&g_tx);
    WSACleanup();
    return 0;
}
