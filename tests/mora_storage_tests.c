#include "common/array.h"
#include "manager/manager.h"
#include "mora_test.h"

static const mora_monitor_t PRIMARY = { .work_area = { 0, 0, 800, 600 }, .reserved_top = 30 };

void setUp(void)
{
    mora_manager_dispose();
}

void tearDown(void)
{
    mora_manager_dispose();
}

static void test_init_rejects_invalid_monitor_counts(void)
{
    mora_monitor_t monitors[MORA_WORKSPACE_COUNT + 1] = { 0 };

    TEST_ASSERT_FALSE(mora_manager_init(NULL, 1));
    TEST_ASSERT_FALSE(mora_manager_init(monitors, 0));
    TEST_ASSERT_FALSE(mora_manager_init(monitors, MORA_WORKSPACE_COUNT + 1));
    TEST_ASSERT_TRUE(mora_manager_init(monitors, MORA_WORKSPACE_COUNT));
    TEST_ASSERT_FALSE(mora_manager_init(monitors, 1));
}

static void test_layout_growth_preserves_tiling_order(void)
{
    TEST_ASSERT_TRUE(mora_manager_init(&PRIMARY, 1));
    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(0, (mora_layout_config_t){ MORA_LAYOUT_COLUMNS }));
    unsigned int tokens[40] = { 0 };

    for (size_t i = 0; i < 40; ++i) {
        tracked_window_t window = { .hwnd = (HWND)&tokens[i], .tileable = TRUE };

        TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(0, &window));
    }

    mora_manager_calculate_layout();
    const mora_tiling_layout_t* layout = mora_manager_layout();

    TEST_ASSERT_EQUAL_UINT(40, layout->count);

    for (size_t i = 0; i < 40; ++i) {
        TEST_ASSERT_EQUAL_PTR(&tokens[i], layout->entries[i].hwnd);

        if (i > 0) {
            TEST_ASSERT_GREATER_THAN_INT(layout->entries[i - 1].pos.x, layout->entries[i].pos.x);
        }
    }
}

static void test_reserve_overflow_preserves_existing_allocation(void)
{
    size_t capacity = 0;
    unsigned int* entries = mora_array_reserve(NULL, &capacity, 1, sizeof(*entries));

    TEST_ASSERT_NOT_NULL(entries);
    entries[0] = 42;
    size_t old_capacity = capacity;
    void* overflow = mora_array_reserve(entries, &capacity, SIZE_MAX, sizeof(*entries));
    unsigned int saved_value = entries[0];

    free(entries);
    TEST_ASSERT_NULL(overflow);
    TEST_ASSERT_EQUAL_UINT(old_capacity, capacity);
    TEST_ASSERT_EQUAL_UINT(42, saved_value);
}

static void test_dispose_resets_storage_for_reuse(void)
{
    TEST_ASSERT_TRUE(mora_manager_init(&PRIMARY, 1));
    unsigned int token = 0;
    tracked_window_t window = { .hwnd = (HWND)&token, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(0, &window));
    mora_manager_defer_window(window.hwnd);
    mora_manager_calculate_layout();
    mora_manager_dispose();

    const mora_workspace_state_t* state = mora_manager_state();
    const mora_tiling_layout_t* layout = mora_manager_layout();

    TEST_ASSERT_NULL(state->windows.entries);
    TEST_ASSERT_EQUAL_UINT(0, state->windows.count);
    TEST_ASSERT_EQUAL_UINT(0, state->windows.capacity);
    TEST_ASSERT_EQUAL_UINT(0, state->monitor_count);
    TEST_ASSERT_NULL(layout->entries);
    TEST_ASSERT_EQUAL_UINT(0, layout->count);
    TEST_ASSERT_EQUAL_UINT(0, layout->capacity);
    TEST_ASSERT_FALSE(mora_manager_has_pending_windows());

    TEST_ASSERT_TRUE(mora_manager_init(&PRIMARY, 1));
    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(0, &window));
    TEST_ASSERT_EQUAL_UINT32(0, mora_manager_find_window(window.hwnd));
}

static void test_new_windows_join_the_monitors_active_workspace(void)
{
    mora_monitor_t monitors[2] = {
        { .work_area = { 0, 0, 800, 600 } },
        { .work_area = { -800, 0, 0, 600 } },
    };
    TEST_ASSERT_TRUE(mora_manager_init(monitors, 2));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(1, 5));
    unsigned int token = 0;
    tracked_window_t window = { .hwnd = (HWND)&token, .rect = { -500, 50, -100, 450 }, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_tracked_window(&window));

    const mora_workspace_state_t* state = mora_manager_state();
    mora_index_t index = mora_manager_find_window(window.hwnd);

    TEST_ASSERT_EQUAL_UINT32(5, state->windows.entries[index].workspace_index);
    TEST_ASSERT_EQUAL_UINT(0, state->workspaces[1].window_count);
    TEST_ASSERT_EQUAL_UINT(1, state->workspaces[5].window_count);
}

static void test_tiling_uses_only_active_and_tileable_windows(void)
{
    TEST_ASSERT_TRUE(mora_manager_init(&PRIMARY, 1));
    unsigned int tokens[3] = { 0 };
    tracked_window_t first = { .hwnd = (HWND)&tokens[0], .tileable = TRUE };
    tracked_window_t minimized = { .hwnd = (HWND)&tokens[1], .tileable = FALSE, .minimized = TRUE };
    tracked_window_t inactive = { .hwnd = (HWND)&tokens[2], .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(0, &first));
    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(0, &minimized));
    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(2, &inactive));
    mora_manager_calculate_layout();

    const mora_tiling_layout_t* layout = mora_manager_layout();

    TEST_ASSERT_EQUAL_UINT(1, layout->count);
    TEST_ASSERT_EQUAL_PTR(first.hwnd, layout->entries[0].hwnd);
    /* Uncapped frames extend one pixel past each edge of the usable tile. */
    TEST_ASSERT_EQUAL_INT(-1, layout->entries[0].pos.x);
    TEST_ASSERT_EQUAL_INT(29, layout->entries[0].pos.y);
    TEST_ASSERT_EQUAL_INT(802, layout->entries[0].pos.width);
    TEST_ASSERT_EQUAL_INT(572, layout->entries[0].pos.height);
}

static void test_destroyed_pending_window_is_dropped(void)
{
    TEST_ASSERT_TRUE(mora_manager_init(&PRIMARY, 1));
    unsigned int token = 0;

    mora_manager_defer_window((HWND)&token);
    mora_manager_defer_window((HWND)&token);
    TEST_ASSERT_TRUE(mora_manager_has_pending_windows());
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_OBJECT_DESTROY, (HWND)&token));
    TEST_ASSERT_FALSE(mora_manager_has_pending_windows());

    /* A handle that is not a window classifies as rejected and is dropped. */
    mora_manager_defer_window((HWND)&token);
    TEST_ASSERT_FALSE(mora_manager_retry_pending_windows());
    TEST_ASSERT_FALSE(mora_manager_has_pending_windows());
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, mora_manager_find_window((HWND)&token));
}

int main(void)
{
    TESTS_BEGIN();
    RUN_TEST(test_init_rejects_invalid_monitor_counts);
    RUN_TEST(test_layout_growth_preserves_tiling_order);
    RUN_TEST(test_reserve_overflow_preserves_existing_allocation);
    RUN_TEST(test_dispose_resets_storage_for_reuse);
    RUN_TEST(test_new_windows_join_the_monitors_active_workspace);
    RUN_TEST(test_tiling_uses_only_active_and_tileable_windows);
    RUN_TEST(test_destroyed_pending_window_is_dropped);

    return TESTS_END();
}
