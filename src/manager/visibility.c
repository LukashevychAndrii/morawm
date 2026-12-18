#include "internal.h"

#include "detection/window_detection.h"
#include "log/log.h"

#pragma comment(lib, "user32.lib")

#define MORA_PARKING_MARGIN 100
#define MORA_PARKING_MAX_LEFT 30000

LONG mora_parking_left(void)
{
    LONG right = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN);

    for (mora_index_t m = 0; m < g_state.monitor_count; ++m) {
        if (g_monitors[m].work_area.right > right) {
            right = g_monitors[m].work_area.right;
        }
    }

    right += MORA_PARKING_MARGIN;
    return right < MORA_PARKING_MAX_LEFT ? right : MORA_PARKING_MAX_LEFT;
}

void mora_move_window_left_edge(HWND hwnd, LONG left)
{
    if (IsIconic(hwnd)) {
        WINDOWPLACEMENT placement = { .length = sizeof(placement) };

        if (!GetWindowPlacement(hwnd, &placement)) {
            return;
        }
        RECT* normal = &placement.rcNormalPosition;
        OffsetRect(normal, left - normal->left, 0);
        placement.showCmd = SW_SHOWMINNOACTIVE;
        placement.flags |= WPF_ASYNCWINDOWPLACEMENT;
        SetWindowPlacement(hwnd, &placement);
        return;
    }

    RECT rect;

    if (!GetWindowRect(hwnd, &rect)) {
        return;
    }
    SetWindowPos(hwnd, NULL, left, rect.top, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

static void mora_park_window(tracked_window_t* window)
{
    RECT rect;

    if (window->parked) {
        return;
    }
    if (!GetWindowRect(window->hwnd, &rect) ||
        !SetPropW(window->hwnd, MORA_PROP_PARKED_FROM, mora_encode_prop(rect.left))) {
        return;
    }
    window->parked = TRUE;
    window->placement.verify = FALSE;
    mora_move_window_left_edge(window->hwnd, mora_parking_left());
}

static void mora_hide_window(tracked_window_t* window)
{
    if (!SetPropW(window->hwnd, MORA_PROP_HIDDEN, mora_encode_prop(window->minimized))) {
        return;
    }
    ShowWindow(window->hwnd, SW_HIDE);
    window->hidden = TRUE;
    window->placement.verify = FALSE;
}

static void mora_minimize_elevated_window(tracked_window_t* window)
{
    if (window->minimized_by_workspace || !IsWindowVisible(window->hwnd) || IsIconic(window->hwnd)) {
        return;
    }
    window->minimized_by_workspace = PostMessageW(window->hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
}

static void mora_restore_elevated_window(tracked_window_t* window)
{
    if (!window->minimized_by_workspace) {
        return;
    }
    window->minimized_by_workspace = FALSE;
    if (!IsIconic(window->hwnd)) {
        return;
    }
    if (PostMessageW(window->hwnd, WM_SYSCOMMAND, SC_RESTORE, 0)) {
        window->restored_at = GetTickCount64();
    }
}

static void mora_bring_back_window(tracked_window_t* window)
{
    HANDLE hidden = mora_undo_placement_props(window->hwnd);

    window->parked = FALSE;
    if (hidden) {
        window->hidden = !IsWindowVisible(window->hwnd);
        if (window->hidden) {
            (void)SetPropW(window->hwnd, MORA_PROP_HIDDEN, hidden);
        }
    }
}

void mora_unpark_window(tracked_window_t* window)
{
    if (window->parked || window->hidden) {
        mora_bring_back_window(window);
    }
}

void mora_verify_overflow_parking(tracked_window_t* window)
{
    if (!IsWindowVisible(window->hwnd) || IsIconic(window->hwnd)) {
        return;
    }
    if (MonitorFromWindow(window->hwnd, MONITOR_DEFAULTTONULL)) {
        mora_log_window(window->hwnd, L"overflow", L"refused to move off-screen; hidden");
        mora_hide_window(window);
    }
}

void mora_repark_windows(void)
{
    LONG left = mora_parking_left();

    for (mora_index_t i = 0; i < g_state.windows.count; ++i) {
        tracked_window_t* window = mora_window(i);

        if (window->parked) {
            mora_move_window_left_edge(window->hwnd, left);
        }
    }
}

static void mora_sync_inactive_window(tracked_window_t* window, BOOL* changed)
{
    if (window->elevated) {
        if (window->tileable) {
            window->tileable = FALSE;
            *changed = TRUE;
        }
        mora_minimize_elevated_window(window);
        return;
    }

    if (window->hidden || window->parked) {
        return;
    }
    if (!IsWindowVisible(window->hwnd)) {
        return;
    }

    window->minimized = IsIconic(window->hwnd);
    if (window->minimized) {
        if (window->tileable) {
            window->tileable = FALSE;
            *changed = TRUE;
        }
        mora_hide_window(window);
    }
    else {
        mora_park_window(window);
    }
}

static void mora_sync_active_window(tracked_window_t* window, BOOL recheck, BOOL* changed)
{
    if (window->elevated) {
        mora_restore_elevated_window(window);
        BOOL tileable = mora_is_workspace_candidate(window->hwnd);
        if (window->tileable != tileable) {
            window->tileable = tileable;
            *changed = TRUE;
        }
        return;
    }

    if (IsIconic(window->hwnd)) {
        if (window->hidden) {
            mora_bring_back_window(window);
        }
        if (window->tileable) {
            window->tileable = FALSE;
            *changed = TRUE;
        }
        window->minimized = TRUE;
        return;
    }

    window->minimized = FALSE;

    BOOL want_parked = window->overflow != FALSE;
    if (!want_parked) {
        if (window->parked || window->hidden) {
            mora_bring_back_window(window);
        }
    }
    else {
        if (window->hidden) {
            return;
        }
        if (!window->parked) {
            mora_park_window(window);
            window->placement.verify = !window->hidden;
        }
    }

    if (window->hidden || window->parked) {
        return;
    }
    if (recheck && !IsWindowVisible(window->hwnd)) {
        if (window->tileable) {
            window->tileable = FALSE;
            *changed = TRUE;
        }
        return;
    }
    if (recheck || !window->tileable) {
        BOOL tileable = mora_is_tiling_candidate(window->hwnd);
        if (window->tileable != tileable) {
            window->tileable = tileable;
            *changed = TRUE;
        }
    }
}

BOOL mora_sync_workspace_visibility_ex(BOOL recheck)
{
    BOOL changed = FALSE;

    for (mora_index_t i = 0; i < g_state.windows.count;) {
        tracked_window_t* window = mora_window(i);

        if (!IsWindow(window->hwnd)) {
            mora_log(L"untrack %p: gone", (void*)window->hwnd);
            mora_workspace_remove_window(&g_state, window->hwnd);
            changed = TRUE;
            continue;
        }
        if (mora_workspace_is_active(&g_state, window->workspace_index)) {
            mora_sync_active_window(window, recheck, &changed);
        }
        ++i;
    }

    for (mora_index_t i = 0; i < g_state.windows.count; ++i) {
        tracked_window_t* window = mora_window(i);

        if (!mora_workspace_is_active(&g_state, window->workspace_index)) {
            mora_sync_inactive_window(window, &changed);
        }
    }
    return changed;
}

BOOL mora_sync_workspace_visibility(void)
{
    return mora_sync_workspace_visibility_ex(FALSE);
}

void mora_manager_restore_windows(void)
{
    for (mora_index_t i = 0; i < g_state.windows.count; ++i) {
        tracked_window_t* window = mora_window(i);

        mora_restore_elevated_window(window);
        mora_release_window(window->hwnd);
        window->parked = FALSE;
        window->hidden = FALSE;
        window->overflow = FALSE;
        window->placement.verify = FALSE;
    }
}
