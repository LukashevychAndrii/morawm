#include "internal.h"

#include "detection/window_detection.h"
#include "log/log.h"

#pragma comment(lib, "user32.lib")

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

static void mora_hide_window(tracked_window_t* window)
{
    HWND hwnd = window->hwnd;
    BOOL minimized = IsIconic(hwnd);

    if (!SetPropW(hwnd, MORA_PROP_HIDDEN, (HANDLE)(INT_PTR)(minimized ? 2 : 1))) {
        return;
    }
    ShowWindowAsync(hwnd, SW_HIDE);
    window->hidden = TRUE;
    window->placement.verify = FALSE;
}

static void mora_show_window(tracked_window_t* window)
{
    mora_undo_placement_props(window->hwnd);
    window->hidden = FALSE;
}

static void mora_sync_window(tracked_window_t* window, BOOL recheck, BOOL* changed)
{
    BOOL active = mora_workspace_is_active(&g_state, window->workspace_index);

    if (window->elevated) {
        if (active) {
            mora_restore_elevated_window(window);
            BOOL tileable = mora_is_workspace_candidate(window->hwnd);
            if (window->tileable != tileable) {
                window->tileable = tileable;
                *changed = TRUE;
            }
        }
        else {
            if (window->tileable) {
                window->tileable = FALSE;
                *changed = TRUE;
            }
            mora_minimize_elevated_window(window);
        }
        return;
    }

    BOOL iconic = IsIconic(window->hwnd);

    if (!active) {
        if (window->hidden) {
            return;
        }
        if (!IsWindowVisible(window->hwnd)) {
            if (window->tileable && recheck) {
                window->tileable = FALSE;
                *changed = TRUE;
            }
            return;
        }
        if (iconic) {
            if (window->tileable) {
                window->tileable = FALSE;
                *changed = TRUE;
            }
            window->minimized = TRUE;
        }
        else {
            window->minimized = FALSE;
        }
        mora_hide_window(window);
        return;
    }

    if (iconic) {
        if (window->hidden) {
            mora_show_window(window);
        }
        if (window->tileable) {
            window->tileable = FALSE;
            *changed = TRUE;
        }
        window->minimized = TRUE;
        return;
    }

    window->minimized = FALSE;

    BOOL want_hidden = window->overflow != FALSE;
    if (window->hidden != want_hidden) {
        if (want_hidden) {
            mora_hide_window(window);
        }
        else {
            mora_show_window(window);
        }
    }
    if (window->hidden) {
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
            mora_sync_window(window, recheck, &changed);
        }
        ++i;
    }

    for (mora_index_t i = 0; i < g_state.windows.count; ++i) {
        tracked_window_t* window = mora_window(i);

        if (!mora_workspace_is_active(&g_state, window->workspace_index)) {
            mora_sync_window(window, recheck, &changed);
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
        window->hidden = FALSE;
        window->overflow = FALSE;
        window->placement.verify = FALSE;
    }
}
