#ifndef NWR_JOYDLG_H
#define NWR_JOYDLG_H

#include <windows.h>

/* Opens the modal Controller Setup dialog, reading and saving the [joystick]
   section of ini_path. Returns TRUE if the user clicked OK. */
BOOL show_joy_dialog(HWND parent, HINSTANCE inst, HFONT font, const WCHAR *ini_path);

#endif
