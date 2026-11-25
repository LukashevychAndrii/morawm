#include "bar/bar.h"
#include "bar/internal.h"
#include "manager/manager.h"
#include "mora_test.h"

void setUp(void) {}
void tearDown(void) {}

static void test_metrics_scale_with_dpi(void)
{
    mora_bar_metrics_t normal = mora_bar_metrics(96);
    mora_bar_metrics_t large = mora_bar_metrics(144);

    TEST_ASSERT_EQUAL_INT(28, normal.height);
    TEST_ASSERT_EQUAL_INT(42, large.height);
    TEST_ASSERT_EQUAL_INT(36, large.cell);
    TEST_ASSERT_EQUAL_INT(1, normal.hairline);
    TEST_ASSERT_GREATER_THAN_INT(normal.inset + normal.mark, normal.origin);
}

static void test_slots_show_where_each_workspace_is(void)
{
    mora_workspace_state_t state = { 0 };

    TEST_ASSERT_TRUE(mora_workspaces_init(&state, 2));
    unsigned int tokens[2] = { 0 };
    tracked_window_t window = { .hwnd = (HWND)&tokens[0] };

    TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, mora_workspace_add_window(&state, 4, &window));
    window.hwnd = (HWND)&tokens[1];
    TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, mora_workspace_add_window(&state, 3, &window));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_SHOWN, mora_bar_slot(&state, 0, 0));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_ELSEWHERE, mora_bar_slot(&state, 0, 1));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_EMPTY, mora_bar_slot(&state, 0, 2));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_ELSEWHERE, mora_bar_slot(&state, 0, 3));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_OCCUPIED, mora_bar_slot(&state, 0, 4));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_ELSEWHERE, mora_bar_slot(&state, 1, 0));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_SHOWN, mora_bar_slot(&state, 1, 1));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_OCCUPIED, mora_bar_slot(&state, 1, 3));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_ELSEWHERE, mora_bar_slot(&state, 1, 4));
    TEST_ASSERT_EQUAL_INT(MORA_SLOT_EMPTY, mora_bar_slot(&state, 2, 0));
    mora_workspaces_dispose(&state);
}

static void test_workspace_slots_widen_only_with_programs(void)
{
    mora_bar_metrics_t metrics = mora_bar_metrics(96);
    UINT icons[MORA_WORKSPACE_COUNT] = { 0 };
    int middle = metrics.height / 2;
    int x = metrics.origin;
    int right = mora_bar_workspaces_right(&metrics, icons);

    TEST_ASSERT_EQUAL_INT(metrics.origin + MORA_WORKSPACE_COUNT * metrics.cell, right);
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, mora_bar_hit_workspace(&metrics, icons, x - 1, middle));
    TEST_ASSERT_EQUAL_UINT32(0, mora_bar_hit_workspace(&metrics, icons, x, middle));
    TEST_ASSERT_EQUAL_UINT32(4, mora_bar_hit_workspace(&metrics, icons, x + 4 * metrics.cell, middle));
    TEST_ASSERT_EQUAL_UINT32(8, mora_bar_hit_workspace(&metrics, icons, right - 1, middle));
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, mora_bar_hit_workspace(&metrics, icons, right, middle));
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, mora_bar_hit_workspace(&metrics, icons, x, metrics.height));

    icons[0] = 2;
    int first = mora_bar_slot_width(&metrics, 2);

    TEST_ASSERT_GREATER_THAN_INT(metrics.cell + 2 * metrics.slot_icon, first);
    TEST_ASSERT_EQUAL_UINT32(0, mora_bar_hit_workspace(&metrics, icons, x + first - 1, middle));
    TEST_ASSERT_EQUAL_UINT32(1, mora_bar_hit_workspace(&metrics, icons, x + first, middle));
}

static HWND fixture(HINSTANCE instance, const wchar_t* class_name)
{
    HWND hwnd = CreateWindowExW(0, class_name, L"Bar chip fixture", WS_OVERLAPPEDWINDOW,
        60, 60, 300, 200, NULL, NULL, instance, NULL);
    TEST_ASSERT_NOT_NULL(hwnd);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);

    return hwnd;
}

/* A nested WM_PAINT used to corrupt the half-built chip list. */
static void test_painting_refuses_a_nested_paint(void)
{
    static const mora_monitor_t monitors[2] = {
        { .work_area = { 0, 0, 700, 600 } },
        { .work_area = { 100000, 0, 100700, 600 } },
    };
    TEST_ASSERT_TRUE(mora_manager_init(monitors, _countof(monitors)));
    HINSTANCE instance = GetModuleHandleW(NULL);

    WNDCLASSW fixture_class = { .lpfnWndProc = DefWindowProcW, .hInstance = instance,
        .lpszClassName = L"MORA_BAR_TEST_FIXTURE" };
    TEST_ASSERT_TRUE(RegisterClassW(&fixture_class) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
    HWND fixtures[3];

    for (size_t i = 0; i < _countof(fixtures); ++i) {
        fixtures[i] = fixture(instance, fixture_class.lpszClassName);
        tracked_window_t window = { .hwnd = fixtures[i], .tileable = TRUE };

        TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(mora_manager_state()->active_workspace[0], &window));
    }

    WNDCLASSW bar_class = { .lpfnWndProc = mora_bar_wnd_proc, .hInstance = instance,
        .lpszClassName = L"MORA_BAR_TEST_CLASS" };
    TEST_ASSERT_TRUE(RegisterClassW(&bar_class) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
    mora_bar_t bar = { .monitor = 0, .hot_button = -1 };

    bar.metrics = mora_bar_metrics(96);
    HWND bar_hwnd = CreateWindowExW(0, bar_class.lpszClassName, L"bar", WS_POPUP,
        0, 0, 700, bar.metrics.height, NULL, NULL, instance, &bar);
    TEST_ASSERT_NOT_NULL(bar_hwnd);

    bar.painting = TRUE;
    bar.chip_count = 7;
    (void)SendMessageW(bar_hwnd, WM_PAINT, 0, 0);
    TEST_ASSERT_EQUAL_UINT(7, bar.chip_count);
    bar.painting = FALSE;

    (void)SendMessageW(bar_hwnd, WM_PAINT, 0, 0);
    TEST_ASSERT_EQUAL_UINT(3, bar.chip_count);
    TEST_ASSERT_EQUAL_PTR(fixtures[0], bar.chips[0].hwnd);

    DestroyWindow(bar_hwnd);

    for (size_t i = 0; i < _countof(fixtures); ++i) {
        DestroyWindow(fixtures[i]);
    }

    mora_manager_dispose();
    UnregisterClassW(bar_class.lpszClassName, instance);
    UnregisterClassW(fixture_class.lpszClassName, instance);
}

int main(void)
{
    TESTS_BEGIN();
    RUN_TEST(test_metrics_scale_with_dpi);
    RUN_TEST(test_slots_show_where_each_workspace_is);
    RUN_TEST(test_workspace_slots_widen_only_with_programs);
    RUN_TEST(test_painting_refuses_a_nested_paint);

    return TESTS_END();
}
