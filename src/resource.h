#pragma once

#define IDI_APPICON   101
#define IDR_BG_PNG    201
#define IDR_MANIFEST  202
#define IDR_LOGO_SVG  203

// Custom window messages
#define WM_APP_LAUNCH_STATUS   (WM_APP + 10)
#define WM_APP_LAUNCH_DONE     (WM_APP + 11)
#define WM_APP_LAUNCH_FAILED   (WM_APP + 12)
#define WM_APP_GAME_EXITED     (WM_APP + 13)
#define WM_APP_VERIFY_DONE     (WM_APP + 20)
#define WM_APP_VERIFY_PROGRESS (WM_APP + 21)
#define WM_APP_FW_DONE         (WM_APP + 22)
#define WM_APP_UPDATE_DONE     (WM_APP + 23)
#define WM_APP_TSS_DL_DONE     (WM_APP + 24)
#define WM_APP_TSS_DL_PROGRESS (WM_APP + 25)
#define WM_APP_SCALE_CHANGED   (WM_APP + 30)
#define WM_APP_SETTINGS_CLOSED (WM_APP + 31)
