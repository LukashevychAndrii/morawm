#include "internal.h"

#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "user32.lib")

static const wchar_t MORA_PROP_STYLED[] = L"MoraWM.Styled";
const wchar_t MORA_PROP_HIDDEN[] = L"MoraWM.Hidden";

static void mora_set_window_style(HWND hwnd, BOOL managed)
{
    BOOL no_transitions = managed;
    DWM_WINDOW_CORNER_PREFERENCE corners = managed ? DWMWCP_DONOTROUND : DWMWCP_DEFAULT;
    COLORREF border = managed ? DWMWA_COLOR_NONE : DWMWA_COLOR_DEFAULT;

    (void)DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &no_transitions, sizeof(no_transitions));
    (void)DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    (void)DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
}

void mora_style_window(HWND hwnd)
{
    mora_set_window_style(hwnd, TRUE);
    (void)SetPropW(hwnd, MORA_PROP_STYLED, (HANDLE)1);
}

void mora_undo_placement_props(HWND hwnd)
{
    HANDLE hidden = RemovePropW(hwnd, MORA_PROP_HIDDEN);

    if (hidden) {
        ShowWindowAsync(hwnd, (INT_PTR)hidden == 2 ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
    }
}

void mora_release_window(HWND hwnd)
{
    HANDLE hidden = RemovePropW(hwnd, MORA_PROP_HIDDEN);

    if (hidden) {
        ShowWindow(hwnd, (INT_PTR)hidden == 2 ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
    }
    if (RemovePropW(hwnd, MORA_PROP_STYLED)) {
        mora_set_window_style(hwnd, FALSE);
    }
}

static BOOL CALLBACK mora_recover_window_proc(HWND hwnd, LPARAM data)
{
    (void)data;
    mora_release_window(hwnd);

    return TRUE;
}

void mora_manager_recover_windows(void)
{
    EnumWindows(mora_recover_window_proc, 0);
}
