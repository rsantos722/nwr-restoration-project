/* File > About: name, version, project link, and a "Check for updates" button
   that asks the GitHub releases API for the newest tag. */
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "aboutdlg.h"

#define REPO_URL L"https://github.com/rsantos722/nwr-restoration-project"
#define RELEASES_URL REPO_URL L"/releases/latest"
#define API_HOST L"api.github.com"
#define API_PATH L"/repos/rsantos722/nwr-restoration-project/releases/latest"

enum { ID_LINK = 200, ID_STATUS, ID_CHECK };
#define WM_APP_CHECKED (WM_APP + 1)

typedef struct UpdateResult {
    BOOL ok;
    char tag[64];
} UpdateResult;

typedef struct AboutDlg {
    HWND hwnd;
    HFONT font, bold, link_font;
    const WCHAR *version;
    WCHAR download_url[256];
    BOOL running, checking, has_update;
} AboutDlg;

/* "v1.2.3..." -> 1, 2, 3. Returns FALSE for anything else (e.g. a bare hash). */
static BOOL parse_version(const char *s, int v[3])
{
    if (*s == 'v' || *s == 'V') s++;
    return sscanf(s, "%d.%d.%d", &v[0], &v[1], &v[2]) == 3;
}

/* Background thread: GET the latest release and pull out "tag_name". */
static DWORD WINAPI check_thread(LPVOID param)
{
    HWND hwnd = (HWND)param;
    UpdateResult *r = calloc(1, sizeof(*r));
    HINTERNET s = NULL, c = NULL, q = NULL;
    char *body = NULL, *p;
    DWORD len = 0, got, status = 0, size = sizeof(status);

    if (!r) return 0;
    s = WinHttpOpen(L"NWR2000Restoration-UpdateCheck", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s) WinHttpSetTimeouts(s, 5000, 5000, 5000, 5000);
    if (s) c = WinHttpConnect(s, API_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (c) q = WinHttpOpenRequest(c, L"GET", API_PATH, NULL, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (q && WinHttpSendRequest(q, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, NULL, 0, 0, 0) &&
        WinHttpReceiveResponse(q, NULL) &&
        WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) &&
        status == 200) {
        /* The response is a few KB; cap it so a misbehaving server can't balloon it. */
        while (len < 256 * 1024 && WinHttpQueryDataAvailable(q, &got) && got) {
            char *nb = realloc(body, len + got + 1);
            if (!nb) break;
            body = nb;
            if (!WinHttpReadData(q, body + len, got, &got) || !got) break;
            len += got;
        }
        if (body) {
            body[len] = 0;
            if ((p = strstr(body, "\"tag_name\"")) && (p = strchr(p + 10, '"')) &&
                sscanf(p + 1, "%63[^\"]", r->tag) == 1)
                r->ok = TRUE;
        }
    }
    free(body);
    if (q) WinHttpCloseHandle(q);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    /* The window may be gone by now; then nobody will free r but us. */
    if (!PostMessageW(hwnd, WM_APP_CHECKED, 0, (LPARAM)r)) free(r);
    return 0;
}

static void on_checked(AboutDlg *d, UpdateResult *r)
{
    WCHAR msg[160];
    int latest[3], mine[3];
    d->checking = FALSE;
    EnableWindow(GetDlgItem(d->hwnd, ID_CHECK), TRUE);
    if (!r->ok) {
        lstrcpynW(msg, L"Could not reach GitHub. Check your connection and try again.", 160);
    } else if (!parse_version(r->tag, latest)) {
        _snwprintf(msg, 160, L"Latest release: %hs", r->tag);
    } else {
        char mine_a[64];
        WideCharToMultiByte(CP_UTF8, 0, d->version, -1, mine_a, sizeof(mine_a), NULL, NULL);
        if (!parse_version(mine_a, mine)) {
            _snwprintf(msg, 160, L"Latest release is %hs. This is a development build.", r->tag);
        } else if (memcmp(latest, mine, sizeof(latest)) != 0 &&
                   (latest[0] > mine[0] ||
                    (latest[0] == mine[0] && (latest[1] > mine[1] ||
                                              (latest[1] == mine[1] && latest[2] > mine[2]))))) {
            _snwprintf(msg, 160, L"Version %hs is available.", r->tag);
            _snwprintf(d->download_url, 256, REPO_URL L"/releases/tag/%hs", r->tag);
            d->has_update = TRUE;
            SetDlgItemTextW(d->hwnd, ID_CHECK, L"Open download page");
        } else {
            lstrcpynW(msg, L"You have the latest version.", 160);
        }
    }
    msg[159] = 0;
    SetDlgItemTextW(d->hwnd, ID_STATUS, msg);
    free(r);
}

static LRESULT CALLBACK about_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    AboutDlg *d = (AboutDlg *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_COMMAND:
        if (!d) break;
        switch (LOWORD(wp)) {
        case IDOK: case IDCANCEL:
            d->running = FALSE;
            return 0;
        case ID_LINK:
            if (HIWORD(wp) == STN_CLICKED) ShellExecuteW(hwnd, L"open", REPO_URL, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        case ID_CHECK:
            if (d->has_update) {
                ShellExecuteW(hwnd, L"open", d->download_url[0] ? d->download_url : RELEASES_URL,
                              NULL, NULL, SW_SHOWNORMAL);
            } else if (!d->checking) {
                HANDLE t = CreateThread(NULL, 0, check_thread, hwnd, 0, NULL);
                if (t) {
                    CloseHandle(t);
                    d->checking = TRUE;
                    EnableWindow(GetDlgItem(hwnd, ID_CHECK), FALSE);
                    SetDlgItemTextW(hwnd, ID_STATUS, L"Checking for updates...");
                }
            }
            return 0;
        }
        break;
    case WM_APP_CHECKED:
        if (d) on_checked(d, (UpdateResult *)lp);
        else free((void *)lp);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        if (GetDlgCtrlID((HWND)lp) == ID_LINK) SetTextColor((HDC)wp, GetSysColor(COLOR_HOTLIGHT));
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_SETCURSOR:
        if ((HWND)wp == GetDlgItem(hwnd, ID_LINK)) {
            SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_HAND));
            return TRUE;
        }
        break;
    case WM_CLOSE:
        if (d) d->running = FALSE;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND add(AboutDlg *d, const WCHAR *cls, const WCHAR *text, DWORD style, int id,
                int x, int y, int w, int h, HFONT font)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                             d->hwnd, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, FALSE);
    return c;
}

void show_about_dialog(HWND parent, HINSTANCE inst, HFONT font, const WCHAR *version)
{
    static BOOL registered = FALSE;
    AboutDlg d;
    RECT pr, wr = {0, 0, 380, 176};
    LOGFONTW lf;
    WCHAR ver[96];
    HICON icon;
    MSG m;
    int w, h;

    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = about_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = L"NWRAboutDlg";
        RegisterClassW(&wc);
        registered = TRUE;
    }

    memset(&d, 0, sizeof(d));
    d.font = font;
    d.version = version;
    d.running = TRUE;
    GetObjectW(font, sizeof(lf), &lf);
    lf.lfWeight = FW_BOLD;
    lf.lfHeight = lf.lfHeight * 3 / 2;
    d.bold = CreateFontIndirectW(&lf);
    GetObjectW(font, sizeof(lf), &lf);
    lf.lfUnderline = TRUE;
    d.link_font = CreateFontIndirectW(&lf);

    AdjustWindowRectEx(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
    w = wr.right - wr.left;
    h = wr.bottom - wr.top;
    GetWindowRect(parent, &pr);
    d.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"NWRAboutDlg", L"About NWR 2000 Restoration",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                             pr.left + ((pr.right - pr.left) - w) / 2, pr.top + ((pr.bottom - pr.top) - h) / 2,
                             w, h, parent, NULL, inst, NULL);
    if (!d.hwnd) goto done;
    SetWindowLongPtrW(d.hwnd, GWLP_USERDATA, (LONG_PTR)&d);
    /* No icon on the dialog frame itself; borrow the launcher's for the caption. */
    if ((icon = (HICON)SendMessageW(parent, WM_GETICON, ICON_SMALL, 0)))
        SendMessageW(d.hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);

    _snwprintf(ver, 96, L"Version %ls", version);
    ver[95] = 0;
    add(&d, L"STATIC", L"NWR 2000 Restoration", SS_LEFT, -1, 20, 16, 340, 28, d.bold);
    add(&d, L"STATIC", ver, SS_LEFT, -1, 20, 48, 340, 18, font);
    add(&d, L"STATIC", L"github.com/rsantos722/nwr-restoration-project", SS_LEFT | SS_NOTIFY, ID_LINK,
        20, 70, 300, 18, d.link_font);
    add(&d, L"STATIC", L"", SS_LEFT, ID_STATUS, 20, 100, 340, 18, font);
    add(&d, L"BUTTON", L"Check for updates", WS_TABSTOP | BS_PUSHBUTTON, ID_CHECK, 20, 134, 150, 28, font);
    add(&d, L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 270, 134, 90, 28, font);

    EnableWindow(parent, FALSE);
    ShowWindow(d.hwnd, SW_SHOW);
    SetFocus(GetDlgItem(d.hwnd, IDOK));

    while (d.running) {
        BOOL r = GetMessageW(&m, NULL, 0, 0);
        if (r <= 0) {
            if (r == 0) PostQuitMessage((int)m.wParam);
            break;
        }
        if (IsDialogMessageW(d.hwnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    EnableWindow(parent, TRUE);
    /* A check still in flight posts to a dead window; the thread frees its result. */
    SetWindowLongPtrW(d.hwnd, GWLP_USERDATA, 0);
    DestroyWindow(d.hwnd);
    SetForegroundWindow(parent);
done:
    DeleteObject(d.bold);
    DeleteObject(d.link_font);
}
