#include "keyboard/keyboard.h"
#include "manager/manager.h"
#include "mora_test.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <stdio.h>
#include <stdlib.h>
#include "mora_test_focus.h"

static const wchar_t TEST_CLASS[] = L"MORA_MONITORS_TEST";
static mora_monitor_t monitors[MORA_WORKSPACE_COUNT];
static size_t monitor_count;
static HWND fixtures[8];
static size_t fixture_count;
static HWINEVENTHOOK move_hook;

static BOOL CALLBACK collect_monitor(HMONITOR hmonitor, HDC dc, LPRECT rect, LPARAM data)
{
    (void)dc; (void)rect; (void)data;
    MONITORINFOEXW info = { .cbSize = sizeof(info) };

    if (monitor_count >= MORA_WORKSPACE_COUNT || !GetMonitorInfoW(hmonitor, (MONITORINFO*)&info)) {
        return TRUE;
    }

    UINT dpi = 96, dpi_y = 96;

    (void)GetDpiForMonitor(hmonitor, MDT_EFFECTIVE_DPI, &dpi, &dpi_y);
    mora_monitor_t* monitor = &monitors[monitor_count++];

    *monitor = (mora_monitor_t){ .hmonitor = hmonitor, .work_area = info.rcWork, .dpi = dpi,
        .primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0 };
    wcscpy_s(monitor->device, _countof(monitor->device), info.szDevice);

    return TRUE;
}

static int compare_monitors(const void* a, const void* b)
{
    LONG first = ((const mora_monitor_t*)a)->work_area.left;
    LONG second = ((const mora_monitor_t*)b)->work_area.left;

    return (first > second) - (first < second);
}

static void pump(void)
{
    MSG message;

    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

static void settle(DWORD ms)
{
    ULONGLONG until = GetTickCount64() + ms;

    do { pump(); Sleep(5); } while (GetTickCount64() < until);
}

static HWND open_on(size_t m, const wchar_t* title)
{
    const RECT* area = &monitors[m].work_area;
    HWND hwnd = CreateWindowExW(0, TEST_CLASS, title, WS_OVERLAPPEDWINDOW,
        area->left + 100, area->top + 100, 500, 400, NULL, NULL, GetModuleHandleW(NULL), NULL);
    TEST_ASSERT_NOT_NULL(hwnd);
    fixtures[fixture_count++] = hwnd;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    pump();
    TEST_ASSERT_TRUE(mora_manager_add_window(hwnd));

    return hwnd;
}

static const tracked_window_t* entry(HWND hwnd)
{
    mora_index_t index = mora_manager_find_window(hwnd);

    TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, index);

    return &mora_manager_state()->windows.entries[index];
}

static size_t hotkey(mora_key_command_t command, int argument)
{
    for (size_t id = 1; mora_keyboard_binding(id); ++id) {
        const mora_key_binding_t* binding = mora_keyboard_binding(id);

        if (binding->command == command && binding->argument == argument) {
            return id;
        }
    }

    TEST_FAIL_MESSAGE("Missing keyboard binding");
}

static BOOL press(mora_key_command_t command, int argument)
{
    HWND foreground = GetForegroundWindow();

    return mora_manager_dispatch_hotkey(hotkey(command, argument), foreground,
        mora_manager_hotkey_monitor(foreground));
}

static size_t cursor_monitor(void)
{
    POINT cursor;

    GetCursorPos(&cursor);
    HMONITOR hmonitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);

    for (size_t m = 0; m < monitor_count; ++m) {
        if (monitors[m].hmonitor == hmonitor) {
            return m;
        }
    }

    return SIZE_MAX;
}

static size_t window_monitor(HWND hwnd)
{
    HMONITOR hmonitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);

    for (size_t m = 0; m < monitor_count; ++m) {
        if (monitors[m].hmonitor == hmonitor) {
            return m;
        }
    }

    return SIZE_MAX;
}

static void print_window(const char* label, HWND hwnd)
{
    RECT rect;

    GetWindowRect(hwnd, &rect);
    printf("  %-8s workspace %u, monitor %d, (%ld,%ld)-(%ld,%ld)\n", label,
        entry(hwnd)->workspace_index + 1, (int)window_monitor(hwnd),
        rect.left, rect.top, rect.right, rect.bottom);
}

static void center_cursor_on(size_t m)
{
    const RECT* area = &monitors[m].work_area;

    SetCursorPos((area->left + area->right) / 2, (area->top + area->bottom) / 2);
}

static LRESULT CALLBACK fixture_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void CALLBACK on_move_event(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
    LONG object, LONG child, DWORD thread, DWORD time)
{
    (void)hook; (void)thread; (void)time;

    if (object != OBJID_WINDOW || child != CHILDID_SELF) {
        return;
    }

    if (mora_manager_handle_event(event, hwnd)) {
        mora_manager_tile();
    }
}

void setUp(void)
{
    fixture_count = 0;
    TEST_ASSERT_TRUE(mora_manager_init(monitors, monitor_count));
    move_hook = SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, NULL,
        on_move_event, GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
    TEST_ASSERT_NOT_NULL(move_hook);
}

void tearDown(void)
{
    if (move_hook) {
        UnhookWinEvent(move_hook);
    }

    move_hook = NULL;
    mora_manager_dispose();

    for (size_t i = 0; i < fixture_count; ++i) {
        if (IsWindow(fixtures[i])) {
            DestroyWindow(fixtures[i]);
        }
    }

    pump();
}

static void test_workspace_on_the_other_monitor_is_jumped_to_with_the_cursor(void)
{
    HWND left = open_on(0, L"MORA left");
    HWND right = open_on(1, L"MORA right");
    HWND sent = open_on(1, L"MORA sent");

    mora_manager_tile();
    settle(200);
    TEST_ASSERT_EQUAL_UINT32(0, entry(left)->workspace_index);
    TEST_ASSERT_EQUAL_UINT32(1, entry(sent)->workspace_index);

    TEST_ASSERT_TRUE(test_focus_fixture(sent));
    TEST_ASSERT_TRUE(press(MORA_KEY_MOVE_WORKSPACE, 4));
    TEST_ASSERT_EQUAL_UINT32(1, mora_manager_state()->workspaces[4].monitor_index);
    settle(200);
    TEST_ASSERT_TRUE(entry(sent)->hidden);

    TEST_ASSERT_TRUE(test_focus_fixture(left));
    center_cursor_on(0);
    TEST_ASSERT_TRUE(press(MORA_KEY_WORKSPACE, 4));
    settle(250);
    TEST_ASSERT_EQUAL_UINT32(0, mora_manager_state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(4, mora_manager_state()->active_workspace[1]);
    TEST_ASSERT_EQUAL_size_t(1, cursor_monitor());
    TEST_ASSERT_EQUAL_size_t(1, window_monitor(sent));
    TEST_ASSERT_TRUE(entry(right)->hidden);
    printf("After Alt+5 from the left monitor (foreground: %s):\n",
        GetForegroundWindow() == sent ? "sent" : "other");
    print_window("left", left);
    print_window("sent", sent);

    TEST_ASSERT_TRUE(press(MORA_KEY_WORKSPACE, 1));
    settle(250);
    TEST_ASSERT_EQUAL_UINT32(1, mora_manager_state()->active_workspace[1]);
    TEST_ASSERT_EQUAL_size_t(1, window_monitor(right));

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_MONITOR, 1), right, 1));
    TEST_ASSERT_EQUAL_size_t(0, cursor_monitor());
    POINT before, after;

    GetCursorPos(&before);
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 0), left, 0));
    GetCursorPos(&after);
    TEST_ASSERT_EQUAL_INT(before.x, after.x);
    TEST_ASSERT_EQUAL_INT(before.y, after.y);
}

typedef struct {
    POINT from, to;
} drag_t;

static void send_mouse(DWORD flags, POINT point)
{
    int left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int width = GetSystemMetrics(SM_CXVIRTUALSCREEN), height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    INPUT input = { .type = INPUT_MOUSE };

    input.mi.dx = (LONG)(((point.x - left) * 65535LL + width / 2) / (width - 1));
    input.mi.dy = (LONG)(((point.y - top) * 65535LL + height / 2) / (height - 1));
    input.mi.dwFlags = flags | MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    SendInput(1, &input, sizeof(input));
}

static DWORD WINAPI drag_with_mouse(void* data)
{
    const drag_t* drag = data;

    send_mouse(0, drag->from);
    Sleep(100);
    send_mouse(MOUSEEVENTF_LEFTDOWN, drag->from);
    Sleep(100);

    for (int step = 1; step <= 30; ++step) {
        POINT point = { drag->from.x + (drag->to.x - drag->from.x) * step / 30,
            drag->from.y + (drag->to.y - drag->from.y) * step / 30 };
        send_mouse(0, point);
        Sleep(15);
    }

    Sleep(100);
    send_mouse(MOUSEEVENTF_LEFTUP, drag->to);

    return 0;
}

static POINT caption_point(HWND hwnd)
{
    RECT rect;

    TEST_ASSERT_TRUE(GetWindowRect(hwnd, &rect));
    LONG x = (rect.left + rect.right) / 2;

    for (LONG y = rect.top; y < rect.top + 100; ++y) {
        if (SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(x, y)) == HTCAPTION) {
            return (POINT){ x, y + 4 };
        }
    }

    TEST_FAIL_MESSAGE("No title bar found");
}

static void test_window_dragged_with_the_mouse_to_the_other_monitor_joins_it(void)
{
    HWND dragged = open_on(0, L"MORA dragged");
    HWND stays = open_on(0, L"MORA stays");
    HWND right = open_on(1, L"MORA right");

    mora_manager_tile();
    settle(250);
    (void)mora_manager_verify_layout();
    TEST_ASSERT_TRUE(test_focus_fixture(dragged));
    settle(100);

    const RECT* target = &monitors[1].work_area;
    drag_t drag = { caption_point(dragged), { (target->left + target->right) / 2, target->top + 200 } };
    HANDLE thread = CreateThread(NULL, 0, drag_with_mouse, &drag, 0, NULL);

    TEST_ASSERT_NOT_NULL(thread);

    while (MsgWaitForMultipleObjects(1, &thread, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0) {
        pump();
    }

    CloseHandle(thread);
    settle(400);
    (void)mora_manager_verify_layout();
    settle(100);

    printf("After dragging to the right monitor:\n");
    print_window("dragged", dragged);
    print_window("stays", stays);
    print_window("right", right);
    TEST_ASSERT_EQUAL_UINT32(1, entry(dragged)->workspace_index);
    TEST_ASSERT_FALSE(entry(dragged)->floating);
    TEST_ASSERT_EQUAL_size_t(1, window_monitor(dragged));
    RECT dragged_rect, right_rect, stays_rect, overlap;

    DwmGetWindowAttribute(dragged, DWMWA_EXTENDED_FRAME_BOUNDS, &dragged_rect, sizeof(dragged_rect));
    DwmGetWindowAttribute(right, DWMWA_EXTENDED_FRAME_BOUNDS, &right_rect, sizeof(right_rect));
    DwmGetWindowAttribute(stays, DWMWA_EXTENDED_FRAME_BOUNDS, &stays_rect, sizeof(stays_rect));
    TEST_ASSERT_FALSE(IntersectRect(&overlap, &dragged_rect, &right_rect));
    TEST_ASSERT_INT_WITHIN(2, target->top, dragged_rect.top);
    TEST_ASSERT_INT_WITHIN(2, target->bottom, dragged_rect.bottom);
    TEST_ASSERT_INT_WITHIN(2, monitors[0].work_area.left, stays_rect.left);
    TEST_ASSERT_INT_WITHIN(2, monitors[0].work_area.right, stays_rect.right);
}

int main(void)
{
    (void)SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
    EnumDisplayMonitors(NULL, NULL, collect_monitor, 0);
    if (monitor_count < 2) {
        puts("SKIP: two monitors are required");
        return 77;
    }

    qsort(monitors, monitor_count, sizeof(*monitors), compare_monitors);

    for (size_t m = 0; m < monitor_count; ++m) {
        const RECT* area = &monitors[m].work_area;

        printf("Monitor %zu: %ls (%ld,%ld)-(%ld,%ld) %u dpi\n", m, monitors[m].device,
            area->left, area->top, area->right, area->bottom, monitors[m].dpi);
    }

    POINT cursor;

    GetCursorPos(&cursor);

    WNDCLASSW window_class = { .lpfnWndProc = fixture_proc, .hInstance = GetModuleHandleW(NULL),
        .lpszClassName = TEST_CLASS, .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
        .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };

    if (!RegisterClassW(&window_class)) {
        return 1;
    }

    TESTS_BEGIN();
    RUN_TEST(test_workspace_on_the_other_monitor_is_jumped_to_with_the_cursor);
    RUN_TEST(test_window_dragged_with_the_mouse_to_the_other_monitor_joins_it);
    int result = TESTS_END();

    UnregisterClassW(TEST_CLASS, window_class.hInstance);
    SetCursorPos(cursor.x, cursor.y);

    return result;
}
