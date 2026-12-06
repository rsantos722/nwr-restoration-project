#ifndef NWR_ABOUTDLG_H
#define NWR_ABOUTDLG_H

#include <windows.h>

/* Modal File > About window: app name, version, GitHub link and an update
   check against the latest GitHub release. */
void show_about_dialog(HWND parent, HINSTANCE inst, HFONT font, const WCHAR *version);

#endif
