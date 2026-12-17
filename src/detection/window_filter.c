#include "detection/window_detection.h"

#include <wchar.h>

static const wchar_t* const MORA_BLACKLIST_CLASSES[] = {
    L"Shell_TrayWnd",
    L"Shell_SecondaryTrayWnd",
    L"Progman",
    L"WorkerW",
    L"SysListView32",
    L"MsoSplash",
    L"MultitaskingViewFrame",
    L"TaskManagerWindow",
    L"InputSwitchToastHandler",
    L"MSCTFIME UI",
    L"EdgeUiInputTopWndClass",
    L"Internet Explorer_Hidden",
    L"Chrome_RenderWidgetHostHWND",
    L"OPContainerClass",
    L"IHWindowClass",
};

static const wchar_t* const MORA_BLACKLIST_PROCESSES[] = {
    L"\\SYSTEMAPPS\\",
    L"SEARCHUI.EXE",
    L"SHELLEXPERIENCEHOST.EXE",
    L"LOCKAPP.EXE",
    L"PEOPLEEXPERIENCEHOST.EXE",
    L"STARTMENUEXPERIENCEHOST.EXE",
    L"TEXTINPUTHOST.EXE",
    L"CORTANA.EXE",
};

static BOOL mora_is_popup(const mora_window_snapshot_t* snapshot)
{
    if (!(snapshot->style & WS_POPUP) || snapshot->is_core_window) {
        return FALSE;
    }

    BOOL has_frame = (snapshot->style & WS_THICKFRAME) != 0;
    BOOL has_caption = (snapshot->style & WS_CAPTION) != 0;
    BOOL has_min_max = (snapshot->style & (WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) != 0;

    return !(has_frame && (has_caption || has_min_max));
}

static BOOL mora_has_empty_rect(const mora_window_snapshot_t* snapshot)
{
    if (!snapshot->has_rect) {
        return FALSE;
    }

    return snapshot->rect.right <= snapshot->rect.left || snapshot->rect.bottom <= snapshot->rect.top;
}

mora_window_filter_result_t mora_window_filter_snapshot(const mora_window_snapshot_t* snapshot)
{
    if (!snapshot || !snapshot->is_visible) {
        return MORA_WINDOW_FILTER_NOT_VISIBLE;
    }

    if (snapshot->is_hung) {
        return MORA_WINDOW_FILTER_HUNG;
    }

    if (snapshot->is_minimized) {
        return MORA_WINDOW_FILTER_MINIMIZED;
    }

    if (snapshot->is_system_window) {
        return MORA_WINDOW_FILTER_SYSTEM_WINDOW;
    }

    if (snapshot->is_class_blacklisted) {
        return MORA_WINDOW_FILTER_CLASS_BLACKLISTED;
    }

    if (!snapshot->is_root_window) {
        return MORA_WINDOW_FILTER_NON_ROOT;
    }

    if (snapshot->style & WS_CHILD) {
        return MORA_WINDOW_FILTER_CHILD;
    }

    if (mora_is_popup(snapshot)) {
        return MORA_WINDOW_FILTER_POPUP;
    }

    if (snapshot->has_visible_owner && !(snapshot->ex_style & WS_EX_APPWINDOW)) {
        return MORA_WINDOW_FILTER_OWNED;
    }

    if (snapshot->ex_style & WS_EX_TOOLWINDOW) {
        return MORA_WINDOW_FILTER_TOOL;
    }

    if (snapshot->ex_style & WS_EX_NOACTIVATE) {
        return MORA_WINDOW_FILTER_NOACTIVATE;
    }

    if (snapshot->is_cloaked) {
        return MORA_WINDOW_FILTER_CLOAKED;
    }

    if (mora_has_empty_rect(snapshot)) {
        return MORA_WINDOW_FILTER_EMPTY_RECT;
    }

    if (!snapshot->is_on_current_desktop) {
        return MORA_WINDOW_FILTER_OTHER_DESKTOP;
    }

    if (snapshot->is_process_blacklisted) {
        return MORA_WINDOW_FILTER_PROCESS_BLACKLISTED;
    }

    if (snapshot->is_elevated) {
        return MORA_WINDOW_FILTER_ELEVATED;
    }

    if (snapshot->is_process_pending) {
        return MORA_WINDOW_FILTER_UWP_PENDING;
    }

    return MORA_WINDOW_FILTER_ACCEPTED;
}

BOOL mora_is_class_name_blacklisted(const wchar_t* class_name)
{
    if (!class_name) {
        return FALSE;
    }

    for (size_t i = 0; i < _countof(MORA_BLACKLIST_CLASSES); i++) {
        if (wcscmp(class_name, MORA_BLACKLIST_CLASSES[i]) == 0) {
            return TRUE;
        }
    }

    return FALSE;
}

static BOOL mora_contains_ci(const wchar_t* text, const wchar_t* part)
{
    size_t length = wcslen(part);

    for (; *text; ++text) {
        if (_wcsnicmp(text, part, length) == 0) {
            return TRUE;
        }
    }

    return FALSE;
}

BOOL mora_is_process_path_blacklisted(const wchar_t* process_path)
{
    if (!process_path) {
        return FALSE;
    }

    for (size_t i = 0; i < _countof(MORA_BLACKLIST_PROCESSES); i++) {
        if (mora_contains_ci(process_path, MORA_BLACKLIST_PROCESSES[i])) {
            return TRUE;
        }
    }

    return FALSE;
}

const wchar_t* mora_window_filter_name(mora_window_filter_result_t result)
{
    static const wchar_t* const NAMES[] = {
        [MORA_WINDOW_FILTER_ACCEPTED] = L"ACCEPTED",
        [MORA_WINDOW_FILTER_NOT_VISIBLE] = L"NOT_VISIBLE",
        [MORA_WINDOW_FILTER_HUNG] = L"HUNG",
        [MORA_WINDOW_FILTER_MINIMIZED] = L"MINIMIZED",
        [MORA_WINDOW_FILTER_SYSTEM_WINDOW] = L"SYSTEM_WINDOW",
        [MORA_WINDOW_FILTER_CLASS_BLACKLISTED] = L"CLASS_BLACKLISTED",
        [MORA_WINDOW_FILTER_NON_ROOT] = L"NON_ROOT",
        [MORA_WINDOW_FILTER_CHILD] = L"CHILD",
        [MORA_WINDOW_FILTER_POPUP] = L"POPUP",
        [MORA_WINDOW_FILTER_OWNED] = L"OWNED",
        [MORA_WINDOW_FILTER_TOOL] = L"TOOL",
        [MORA_WINDOW_FILTER_NOACTIVATE] = L"NOACTIVATE",
        [MORA_WINDOW_FILTER_CLOAKED] = L"CLOAKED",
        [MORA_WINDOW_FILTER_EMPTY_RECT] = L"EMPTY_RECT",
        [MORA_WINDOW_FILTER_OTHER_DESKTOP] = L"OTHER_DESKTOP",
        [MORA_WINDOW_FILTER_PROCESS_BLACKLISTED] = L"PROCESS_BLACKLISTED",
        [MORA_WINDOW_FILTER_ELEVATED] = L"ELEVATED",
        [MORA_WINDOW_FILTER_UWP_PENDING] = L"UWP_PENDING",
    };

    return result >= 0 && (size_t)result < _countof(NAMES) ? NAMES[result] : L"UNKNOWN";
}
