#include "detection/window_detection.h"
#include "mora_test.h"

#include <stdio.h>

static const wchar_t MORA_TEST_WINDOW_CLASS[] = L"MORA_WINDOW_DETECTION_TEST";
static HWND g_test_windows[8];
static size_t g_test_window_count;

static LRESULT CALLBACK mora_test_window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void mora_test_pump_messages(void)
{
    MSG message;

    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

static HWND mora_test_create_window(
    DWORD ex_style,
    DWORD style,
    HWND owner,
    int width,
    int height,
    BOOL show)
{
    HINSTANCE instance = GetModuleHandleW(NULL);
    HWND hwnd = CreateWindowExW(
        ex_style,
        MORA_TEST_WINDOW_CLASS,
        L"MORA integration fixture",
        style,
        40,
        40,
        width,
        height,
        owner,
        NULL,
        instance,
        NULL);

    TEST_ASSERT_NOT_NULL_MESSAGE(hwnd, "CreateWindowExW failed");

    if (!hwnd) {
        return NULL;
    }

    TEST_ASSERT_LESS_THAN_MESSAGE(
        sizeof(g_test_windows) / sizeof(g_test_windows[0]),
        g_test_window_count,
        "test window fixture capacity exceeded");
    g_test_windows[g_test_window_count++] = hwnd;

    if (show) {
        SetWindowPos(
            hwnd,
            NULL,
            40,
            40,
            width,
            height,
            SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_SHOWWINDOW);
        UpdateWindow(hwnd);
        mora_test_pump_messages();
        TEST_ASSERT_TRUE_MESSAGE(IsWindowVisible(hwnd), "fixture window was not visible");
    }

    return hwnd;
}

void setUp(void)
{
    g_test_window_count = 0;
}

void tearDown(void)
{
    while (g_test_window_count > 0) {
        HWND hwnd = g_test_windows[--g_test_window_count];

        if (IsWindow(hwnd)) {
            DestroyWindow(hwnd);
        }
    }

    mora_test_pump_messages();
}

static void test_live_overlapped_window_is_accepted(void)
{
    HWND hwnd = mora_test_create_window(0, WS_OVERLAPPEDWINDOW, NULL, 640, 480, TRUE);

    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_ACCEPTED, mora_classify_window(hwnd));
    TEST_ASSERT_TRUE(mora_is_tiling_candidate(hwnd));
}

static void test_live_hidden_window_is_rejected(void)
{
    HWND hwnd = mora_test_create_window(0, WS_OVERLAPPEDWINDOW, NULL, 640, 480, FALSE);

    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_NOT_VISIBLE, mora_classify_window(hwnd));
}

static void test_live_minimized_window_is_rejected(void)
{
    HWND hwnd = mora_test_create_window(0, WS_OVERLAPPEDWINDOW, NULL, 640, 480, TRUE);

    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    mora_test_pump_messages();

    TEST_ASSERT_TRUE_MESSAGE(IsIconic(hwnd), "fixture window was not minimized");
    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_MINIMIZED, mora_classify_window(hwnd));
}

static void test_live_tool_window_is_rejected(void)
{
    HWND hwnd = mora_test_create_window(
        WS_EX_TOOLWINDOW,
        WS_OVERLAPPEDWINDOW,
        NULL,
        640,
        480,
        TRUE);

    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_TOOL, mora_classify_window(hwnd));
}

static void test_live_noactivate_window_is_rejected(void)
{
    HWND hwnd = mora_test_create_window(
        WS_EX_NOACTIVATE,
        WS_OVERLAPPEDWINDOW,
        NULL,
        640,
        480,
        TRUE);

    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_NOACTIVATE, mora_classify_window(hwnd));
}

static void test_live_unframed_popup_is_rejected(void)
{
    HWND hwnd = mora_test_create_window(0, WS_POPUP, NULL, 320, 240, TRUE);

    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_POPUP, mora_classify_window(hwnd));
}

static void test_live_framed_popup_is_accepted(void)
{
    HWND hwnd = mora_test_create_window(
        WS_EX_APPWINDOW,
        WS_POPUP | WS_THICKFRAME | WS_CAPTION,
        NULL,
        640,
        480,
        TRUE);

    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_ACCEPTED, mora_classify_window(hwnd));
}

static void test_live_owned_window_requires_appwindow_style(void)
{
    HWND owner = mora_test_create_window(0, WS_OVERLAPPEDWINDOW, NULL, 640, 480, TRUE);
    HWND owned = mora_test_create_window(0, WS_OVERLAPPEDWINDOW, owner, 320, 240, TRUE);
    HWND appwindow = mora_test_create_window(
        WS_EX_APPWINDOW,
        WS_OVERLAPPEDWINDOW,
        owner,
        320,
        240,
        TRUE);

    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_OWNED, mora_classify_window(owned));
    TEST_ASSERT_EQUAL_INT(MORA_WINDOW_FILTER_ACCEPTED, mora_classify_window(appwindow));
}

typedef struct {
    HWND accepted;
    HWND rejected;
    BOOL saw_accepted;
    BOOL saw_rejected;
} mora_detect_test_context_t;

static BOOL mora_test_detect_callback(HWND hwnd, void* raw_context)
{
    mora_detect_test_context_t* context = (mora_detect_test_context_t*)raw_context;

    if (hwnd == context->accepted) {
        context->saw_accepted = TRUE;
    }

    if (hwnd == context->rejected) {
        context->saw_rejected = TRUE;
    }

    return TRUE;
}

static void test_live_enumeration_returns_only_candidates(void)
{
    mora_detect_test_context_t context = { 0 };

    context.accepted = mora_test_create_window(
        0,
        WS_OVERLAPPEDWINDOW,
        NULL,
        640,
        480,
        TRUE);
    context.rejected = mora_test_create_window(
        WS_EX_TOOLWINDOW,
        WS_OVERLAPPEDWINDOW,
        NULL,
        640,
        480,
        TRUE);

    TEST_ASSERT_EQUAL_INT(
        MORA_WINDOW_FILTER_ACCEPTED,
        mora_classify_window(context.accepted));
    mora_detect_windows(mora_test_detect_callback, &context);

    TEST_ASSERT_TRUE(context.saw_accepted);
    TEST_ASSERT_FALSE(context.saw_rejected);
}

int main(void)
{
    WNDCLASSW window_class = { 0 };

    window_class.lpfnWndProc = mora_test_window_proc;
    window_class.hInstance = GetModuleHandleW(NULL);
    window_class.lpszClassName = MORA_TEST_WINDOW_CLASS;

    if (!RegisterClassW(&window_class)) {
        fprintf(stderr, "RegisterClassW failed: %lu\n", GetLastError());

        return 1;
    }

    TESTS_BEGIN();
    RUN_TEST(test_live_overlapped_window_is_accepted);
    RUN_TEST(test_live_hidden_window_is_rejected);
    RUN_TEST(test_live_minimized_window_is_rejected);
    RUN_TEST(test_live_tool_window_is_rejected);
    RUN_TEST(test_live_noactivate_window_is_rejected);
    RUN_TEST(test_live_unframed_popup_is_rejected);
    RUN_TEST(test_live_framed_popup_is_accepted);
    RUN_TEST(test_live_owned_window_requires_appwindow_style);
    RUN_TEST(test_live_enumeration_returns_only_candidates);
    int result = TESTS_END();

    UnregisterClassW(MORA_TEST_WINDOW_CLASS, window_class.hInstance);

    return result;
}
