#include "manager/manager.h"
#include "keyboard/keyboard.h"
#include "mora_test.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <string.h>
#include "mora_test_focus.h"

static const wchar_t CLASS_NAME[] = L"MORA_PLACEMENT_TEST";
static const UINT CONFIGURE = WM_APP + 10;
static const UINT MINIMIZE = WM_APP + 11;
static const UINT CAP_WIDTH = WM_APP + 12;
static HANDLE children[3];
static DWORD child_ids[3];
static HWND windows[3];
static size_t child_count;
static HWND previous_foreground;
static HWND bar;
static HWINEVENTHOOK hooks[3];
static BOOL needs_tile;
static unsigned delivered_destroys;
static unsigned delivered_minimizes;
static LONG minimum_width;
static LONG enforced_width;
static LONG capped_width;
static BOOL slow_query;

static LRESULT CALLBACK fixture_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == CONFIGURE) {
        minimum_width = (LONG)wp;
        enforced_width = (LONG)lp;
        slow_query = wp == 1;

        return 0;
    }

    if (msg == CAP_WIDTH) {
        capped_width = (LONG)wp;

        return 0;
    }

    if (msg == MINIMIZE) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }

    if (msg == WM_GETMINMAXINFO && (minimum_width || capped_width)) {
        if (slow_query) {
            Sleep(300);
        }

        if (minimum_width) {
            ((MINMAXINFO*)lp)->ptMinTrackSize.x = minimum_width;
        }

        if (capped_width) {
            ((MINMAXINFO*)lp)->ptMaxTrackSize.x = capped_width;
        }

        return 0;
    }

    /* Width-locked app; refuses any width beyond its cap. */
    if (msg == WM_WINDOWPOSCHANGING && capped_width) {
        WINDOWPOS* pos = (WINDOWPOS*)lp;

        if (!(pos->flags & SWP_NOSIZE) && pos->cx > capped_width) {
            pos->cx = capped_width;
        }
    }

    if (msg == WM_WINDOWPOSCHANGING && enforced_width) {
        WINDOWPOS* pos = (WINDOWPOS*)lp;

        if (!(pos->flags & SWP_NOSIZE)) {
            pos->cx = max(pos->cx, enforced_width);
        }
    }

    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void pump_for(DWORD ms)
{
    ULONGLONG until = GetTickCount64() + ms;

    do {
        MSG msg;

        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (needs_tile) { needs_tile = FALSE; mora_manager_tile(); }

        (void)mora_manager_verify_layout();
        Sleep(5);
    } while (GetTickCount64() < until);
}

static void CALLBACK window_event(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)thread; (void)time;

    if (object != OBJID_WINDOW || child != CHILDID_SELF) {
        return;
    }

    BOOL ours = FALSE;

    for (size_t i = 0; i < child_count; ++i) {
        if (windows[i] == hwnd) {
            ours = TRUE;
        }
    }

    if (!ours && event != EVENT_SYSTEM_FOREGROUND) {
        return;
    }

    if (event == EVENT_OBJECT_DESTROY) {
        ++delivered_destroys;
    }

    if (event == EVENT_SYSTEM_MINIMIZESTART) {
        ++delivered_minimizes;
    }

    if (mora_manager_handle_event(event, hwnd)) {
        needs_tile = TRUE;
    }
}

void setUp(void)
{
    previous_foreground = GetForegroundWindow();
    child_count = 0;
    needs_tile = FALSE;
    delivered_destroys = delivered_minimizes = 0;
    bar = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"MORA test focus target", WS_POPUP,
        0, 0, 700, 28, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ShowWindow(bar, SW_SHOWNOACTIVATE);
    mora_monitor_t monitor = { .work_area = { 0, 0, 700, 600 }, .reserved_top = 28, .bar_hwnd = bar };

    TEST_ASSERT_TRUE(mora_manager_init(&monitor, 1));
    hooks[0] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL,
        window_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    hooks[1] = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, NULL,
        window_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    hooks[2] = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY, NULL,
        window_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    for (size_t i = 0; i < _countof(hooks); ++i) {
        TEST_ASSERT_NOT_NULL(hooks[i]);
    }
}

void tearDown(void)
{
    for (size_t i = 0; i < _countof(hooks); ++i) {
        if (hooks[i]) {
            UnhookWinEvent(hooks[i]);
        }
    }

    mora_manager_dispose();

    for (size_t i = 0; i < child_count; ++i) {
        PostMessageW(windows[i], WM_CLOSE, 0, 0);

        if (WaitForSingleObject(children[i], 2000) == WAIT_TIMEOUT) {
            TerminateProcess(children[i], 1);
            WaitForSingleObject(children[i], 1000);
        }

        CloseHandle(children[i]);
    }

    DestroyWindow(bar);

    if (IsWindow(previous_foreground)) {
        SetForegroundWindow(previous_foreground);
    }

    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        DispatchMessageW(&msg);
    }
}

static BOOL CALLBACK find_child(HWND hwnd, LPARAM parameter)
{
    size_t index = (size_t)parameter;
    DWORD pid = 0;

    GetWindowThreadProcessId(hwnd, &pid);

    if (pid == child_ids[index] && GetAncestor(hwnd, GA_ROOT) == hwnd && IsWindowVisible(hwnd)) {
        windows[index] = hwnd;

        return FALSE;
    }

    return TRUE;
}

static HWND fixture(LONG reported, LONG enforced)
{
    TEST_ASSERT_LESS_THAN(3, child_count);
    wchar_t path[MAX_PATH], command[MAX_PATH + 32];

    GetModuleFileNameW(NULL, path, _countof(path));
    swprintf(command, _countof(command), L"\"%ls\" --fixture", path);
    STARTUPINFOW startup = { .cb = sizeof(startup), .dwFlags = STARTF_USESHOWWINDOW, .wShowWindow = SW_HIDE };
    PROCESS_INFORMATION process;

    TEST_ASSERT_TRUE(CreateProcessW(path, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process));
    size_t i = child_count++;

    children[i] = process.hProcess;
    child_ids[i] = process.dwProcessId;
    windows[i] = NULL;
    CloseHandle(process.hThread);
    ULONGLONG until = GetTickCount64() + 5000;

    do { EnumWindows(find_child, (LPARAM)i); Sleep(10); } while (!windows[i] && GetTickCount64() < until);
    TEST_ASSERT_NOT_NULL(windows[i]);
    DWORD_PTR result;

    TEST_ASSERT_TRUE(SendMessageTimeoutW(windows[i], CONFIGURE, (WPARAM)reported, (LPARAM)enforced,
        SMTO_ABORTIFHUNG, 1000, &result));
    tracked_window_t tracked = { .hwnd = windows[i], .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(mora_manager_state()->active_workspace[0], &tracked));

    return windows[i];
}

static void test_cross_process_minimum_query_and_async_size_rejection(void)
{
    HWND first = fixture(500, 0), second = fixture(0, 0);

    mora_manager_tile();
    pump_for(400);
    TEST_ASSERT_EQUAL_UINT(1, mora_manager_layout()->count);
    TEST_ASSERT_EQUAL_UINT(1, mora_manager_state()->workspaces[0].overflow_count);
    TEST_ASSERT_NOT_NULL(GetPropW(second, L"MoraWM.ParkedFrom"));
    DWORD_PTR result;

    TEST_ASSERT_TRUE(SendMessageTimeoutW(first, CONFIGURE, 0, 500, SMTO_ABORTIFHUNG, 1000, &result));
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(2, mora_manager_layout()->count);
    pump_for(600);
    TEST_ASSERT_EQUAL_UINT(1, mora_manager_layout()->count);
    TEST_ASSERT_FALSE(mora_manager_layout_pending());
    TEST_ASSERT_NOT_NULL(GetPropW(second, L"MoraWM.ParkedFrom"));
}

static void test_real_close_and_minimize_events_keep_an_empty_workspace(void)
{
    HWND inactive = fixture(0, 0);

    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    HWND active = fixture(0, 0);

    TEST_ASSERT_TRUE(test_focus_fixture(active));
    pump_for(100);
    PostMessageW(active, WM_CLOSE, 0, 0);
    pump_for(100);
    TEST_ASSERT_GREATER_THAN_UINT(0, delivered_destroys);
    TEST_ASSERT_EQUAL_UINT32(2, mora_manager_state()->active_workspace[0]);
    /* Windows may deny foreground activation to background processes. */
    TEST_ASSERT_EQUAL_UINT(0, mora_manager_state()->workspaces[2].window_count);
    TEST_ASSERT_NOT_EQUAL((UINT_PTR)inactive, (UINT_PTR)GetForegroundWindow());
    TEST_ASSERT_TRUE(mora_manager_state()->windows.entries[mora_manager_find_window(inactive)].parked);
    active = fixture(0, 0);
    TEST_ASSERT_TRUE(test_focus_fixture(active));
    pump_for(100);
    PostMessageW(active, MINIMIZE, 0, 0);
    pump_for(100);
    TEST_ASSERT_GREATER_THAN_UINT(0, delivered_minimizes);
    TEST_ASSERT_EQUAL_UINT32(2, mora_manager_state()->active_workspace[0]);
    TEST_ASSERT_TRUE(IsIconic(active));
    TEST_ASSERT_NOT_EQUAL((UINT_PTR)inactive, (UINT_PTR)GetForegroundWindow());
}

static void test_slow_minimum_query_is_bounded_and_uses_current_size(void)
{
    HWND hwnd = fixture(1, 0);
    RECT rect;

    GetWindowRect(hwnd, &rect);
    ULONGLONG start = GetTickCount64();

    mora_manager_calculate_layout();
    TEST_ASSERT_LESS_THAN_UINT(200, (unsigned)(GetTickCount64() - start));
    const tracked_window_t* window = &mora_manager_state()->windows.entries[mora_manager_find_window(hwnd)];

    TEST_ASSERT_EQUAL_INT(rect.right - rect.left, window->placement.reported_minimum.cx);
    TEST_ASSERT_EQUAL_INT(rect.bottom - rect.top, window->placement.reported_minimum.cy);
}

static void test_width_capped_window_is_centered_in_its_tile(void)
{
    HWND hwnd = fixture(0, 0);
    DWORD_PTR result;

    /* Width locked at its cap; height free. */
    TEST_ASSERT_TRUE(SendMessageTimeoutW(hwnd, CAP_WIDTH, 300, 0, SMTO_ABORTIFHUNG, 1000, &result));

    mora_manager_tile();
    pump_for(400);

    RECT outer, visible = { 0 };

    TEST_ASSERT_TRUE(GetWindowRect(hwnd, &outer));
    DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible));

    /* Spare space beside the capped window splits evenly. */
    TEST_ASSERT_EQUAL_INT(300, outer.right - outer.left);
    TEST_ASSERT_INT_WITHIN(4, 350, (visible.left + visible.right) / 2);
    TEST_ASSERT_INT_WITHIN(4, 314, (visible.top + visible.bottom) / 2);
}

static void test_moved_window_tiles_without_a_gap_cross_process(void)
{
    HWND stay = fixture(0, 0), other, moved;

    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(0, (mora_layout_config_t){ MORA_LAYOUT_MAIN }));
    mora_manager_tile();
    pump_for(200);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 1));
    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(1, (mora_layout_config_t){ MORA_LAYOUT_ROWS }));
    other = fixture(0, 0);
    moved = fixture(0, 0);
    mora_manager_tile();
    pump_for(300);
    RECT source;

    TEST_ASSERT_TRUE(GetWindowRect(moved, &source));
    TEST_ASSERT_GREATER_THAN_INT(200, source.top);
    TEST_ASSERT_TRUE(mora_manager_move_window_to_workspace(moved, 0));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    pump_for(600);

    RECT a, b, va, vb;

    TEST_ASSERT_TRUE(GetWindowRect(moved, &a));
    TEST_ASSERT_TRUE(GetWindowRect(stay, &b));
    va = a;
    vb = b;
    TEST_ASSERT_TRUE(SUCCEEDED(DwmGetWindowAttribute(moved, DWMWA_EXTENDED_FRAME_BOUNDS, &va, sizeof(va))));
    TEST_ASSERT_TRUE(SUCCEEDED(DwmGetWindowAttribute(stay, DWMWA_EXTENDED_FRAME_BOUNDS, &vb, sizeof(vb))));
    /* Both windows share the top edge, meet without a gap, and fill the work area. */
    TEST_ASSERT_INT_WITHIN(2, vb.top, va.top);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(vb.left, va.right);
    TEST_ASSERT_INT_WITHIN(2, 0, va.left);
    TEST_ASSERT_INT_WITHIN(2, 700, vb.right);
    (void)other;
}

int main(int argc, char** argv)
{
    (void)SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);

    if (argc > 1 && strcmp(argv[1], "--fixture") == 0) {
        WNDCLASSW cls = { .lpfnWndProc = fixture_proc, .hInstance = GetModuleHandleW(NULL), .lpszClassName = CLASS_NAME };

        if (!RegisterClassW(&cls)) {
            return 1;
        }

        HWND hwnd = CreateWindowExW(0, CLASS_NAME, L"MORA external fixture", WS_OVERLAPPEDWINDOW,
            70, 70, 320, 240, NULL, NULL, cls.hInstance, NULL);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE); /* STARTUPINFO consumes the first call. */
        MSG msg;

        while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }

        return 0;
    }

    TESTS_BEGIN();
    RUN_TEST(test_cross_process_minimum_query_and_async_size_rejection);
    RUN_TEST(test_real_close_and_minimize_events_keep_an_empty_workspace);
    RUN_TEST(test_slow_minimum_query_is_bounded_and_uses_current_size);
    RUN_TEST(test_width_capped_window_is_centered_in_its_tile);
    RUN_TEST(test_moved_window_tiles_without_a_gap_cross_process);

    return TESTS_END();
}
