#include "workspace/workspace.h"
#include "mora_test.h"

static mora_workspace_state_t state;
static unsigned int tokens[64];

static HWND handle(size_t token) { return (HWND)&tokens[token]; }

void setUp(void)
{
    TEST_ASSERT_TRUE(mora_workspaces_init(&state, 2));
}

void tearDown(void) { mora_workspaces_dispose(&state); }

static mora_index_t add(size_t token, mora_index_t workspace)
{
    tracked_window_t window = { .hwnd = handle(token), .pid = (DWORD)token, .tileable = TRUE };

    return mora_workspace_add_window(&state, workspace, &window);
}

static HWND at(mora_index_t workspace, size_t n)
{
    for (size_t i = 0; i < state.windows.count; ++i) {
        if (state.windows.entries[i].workspace_index == workspace && n-- == 0) {
            return state.windows.entries[i].hwnd;
        }
    }

    return NULL;
}

static void assert_invariants(void)
{
    unsigned int seen[64] = { 0 };
    size_t counts[MORA_WORKSPACE_COUNT] = { 0 };

    TEST_ASSERT_LESS_OR_EQUAL(state.windows.capacity, state.windows.count);

    for (size_t i = 0; i < state.windows.count; ++i) {
        const tracked_window_t* window = &state.windows.entries[i];
        size_t token = (size_t)((unsigned int*)window->hwnd - tokens);

        TEST_ASSERT_LESS_THAN(64, token);
        TEST_ASSERT_EQUAL_UINT(0, seen[token]++);
        TEST_ASSERT_LESS_THAN(MORA_WORKSPACE_COUNT, window->workspace_index);
        ++counts[window->workspace_index];
    }

    for (mora_index_t w = 0; w < MORA_WORKSPACE_COUNT; ++w) {
        const workspace_t* workspace = &state.workspaces[w];

        TEST_ASSERT_EQUAL_UINT(counts[w], workspace->window_count);

        if (workspace->focused_window) {
            mora_index_t focused = mora_workspace_find_window(&state, workspace->focused_window);

            TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, focused);
            TEST_ASSERT_EQUAL_UINT32(w, state.windows.entries[focused].workspace_index);
        } else {
            TEST_ASSERT_EQUAL_UINT(0, counts[w]);
        }
    }

    for (mora_index_t m = 0; m < state.monitor_count; ++m) {
        mora_index_t w = state.active_workspace[m];

        TEST_ASSERT_LESS_THAN(MORA_WORKSPACE_COUNT, w);
        TEST_ASSERT_TRUE(mora_workspace_is_active(&state, w));
        TEST_ASSERT_EQUAL_UINT32(m, state.workspaces[w].monitor_index);
    }
}

static void test_initialization_assigns_distinct_workspaces(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(1, state.active_workspace[1]);

    for (mora_index_t i = 0; i < MORA_WORKSPACE_COUNT; ++i) {
        TEST_ASSERT_EQUAL_UINT(0, state.workspaces[i].window_count);
        TEST_ASSERT_NULL(state.workspaces[i].focused_window);
        TEST_ASSERT_EQUAL_UINT32(i % 2, state.workspaces[i].monitor_index);
        TEST_ASSERT_EQUAL_INT(i < 2, mora_workspace_is_active(&state, i));
    }

    assert_invariants();
}

static void test_context_survives_repeated_switches(void)
{
    add(0, 0);
    add(1, 0);
    add(2, 2);
    mora_layout_config_t rows = { MORA_LAYOUT_ROWS };

    TEST_ASSERT_TRUE(mora_workspace_set_layout(&state, 0, rows));
    TEST_ASSERT_TRUE(mora_workspace_remember_focus(&state, handle(1)));

    for (int i = 0; i < 50; ++i) {
        TEST_ASSERT_TRUE(mora_workspace_activate(&state, 0, 2));
        TEST_ASSERT_FALSE(mora_workspace_is_active(&state, 0));
        TEST_ASSERT_TRUE(mora_workspace_activate(&state, 0, 0));
    }

    TEST_ASSERT_EQUAL_PTR(handle(0), at(0, 0));
    TEST_ASSERT_EQUAL_PTR(handle(1), at(0, 1));
    TEST_ASSERT_NULL(at(0, 2));
    TEST_ASSERT_EQUAL_PTR(handle(1), state.workspaces[0].focused_window);
    TEST_ASSERT_EQUAL_PTR(handle(2), state.workspaces[2].focused_window);
    TEST_ASSERT_EQUAL_INT(MORA_LAYOUT_ROWS, state.workspaces[0].layout.kind);
    TEST_ASSERT_EQUAL_INT(MORA_LAYOUT_MAIN, state.workspaces[2].layout.kind);
    assert_invariants();
}

static void test_active_workspace_cannot_appear_on_two_monitors(void)
{
    TEST_ASSERT_FALSE(mora_workspace_activate(&state, 0, 1));
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(1, state.active_workspace[1]);
    TEST_ASSERT_TRUE(mora_workspace_activate(&state, 1, 3));
    TEST_ASSERT_TRUE(mora_workspace_activate(&state, 0, 1));
    TEST_ASSERT_EQUAL_UINT32(0, state.workspaces[1].monitor_index);
    TEST_ASSERT_EQUAL_UINT32(3, state.active_workspace[1]);
    assert_invariants();
}

static void test_move_repairs_source_focus_and_appends_to_destination(void)
{
    add(0, 0);
    add(1, 0);
    add(2, 2);
    TEST_ASSERT_TRUE(mora_workspace_move_window(&state, handle(0), 2));
    TEST_ASSERT_EQUAL_PTR(handle(1), state.workspaces[0].focused_window);
    TEST_ASSERT_EQUAL_PTR(handle(1), at(0, 0));
    TEST_ASSERT_EQUAL_PTR(handle(2), at(2, 0));
    TEST_ASSERT_EQUAL_PTR(handle(0), at(2, 1));
    TEST_ASSERT_EQUAL_PTR(handle(2), state.workspaces[2].focused_window);
    TEST_ASSERT_TRUE(mora_workspace_move_window(&state, handle(0), 2));
    TEST_ASSERT_EQUAL_UINT(2, state.workspaces[2].window_count);
    TEST_ASSERT_TRUE(mora_workspace_move_window(&state, handle(1), 4));
    TEST_ASSERT_NULL(state.workspaces[0].focused_window);
    assert_invariants();
}

static void test_remove_from_inactive_workspace_repairs_focus(void)
{
    add(0, 0);
    add(1, 0);
    add(2, 0);
    TEST_ASSERT_TRUE(mora_workspace_activate(&state, 0, 2));
    TEST_ASSERT_TRUE(mora_workspace_remove_window(&state, handle(0)));
    TEST_ASSERT_EQUAL_PTR(handle(1), state.workspaces[0].focused_window);
    TEST_ASSERT_FALSE(mora_workspace_remove_window(&state, handle(0)));
    TEST_ASSERT_TRUE(mora_workspace_remember_focus(&state, handle(2)));
    TEST_ASSERT_TRUE(mora_workspace_remove_window(&state, handle(2)));
    TEST_ASSERT_EQUAL_PTR(handle(1), state.workspaces[0].focused_window);
    TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, add(3, 2));
    TEST_ASSERT_EQUAL_PTR(handle(1), state.workspaces[0].focused_window);
    TEST_ASSERT_EQUAL_PTR(handle(3), state.workspaces[2].focused_window);
    assert_invariants();
}

static void test_growth_preserves_membership_and_metadata(void)
{
    for (size_t i = 0; i < 64; ++i) {
        TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, add(i, (mora_index_t)(i % 9)));
    }

    for (size_t i = 0; i < 64; ++i) {
        mora_index_t index = mora_workspace_find_window(&state, handle(i));

        TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, index);
        TEST_ASSERT_EQUAL_UINT(i, state.windows.entries[index].pid);
        TEST_ASSERT_EQUAL_UINT(i % 9, state.windows.entries[index].workspace_index);
    }

    assert_invariants();
}

static void test_invalid_requests_leave_context_unchanged(void)
{
    add(0, 0);
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, add(0, 2));
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, add(1, 9));
    TEST_ASSERT_FALSE(mora_workspace_activate(&state, 9, 0));
    TEST_ASSERT_FALSE(mora_workspace_activate(&state, 0, 9));
    TEST_ASSERT_FALSE(mora_workspace_move_window(&state, handle(0), 9));
    TEST_ASSERT_FALSE(mora_workspace_move_window(&state, handle(1), 0));
    TEST_ASSERT_FALSE(mora_workspace_remember_focus(&state, handle(1)));
    TEST_ASSERT_FALSE(mora_workspace_set_layout(&state, 0, (mora_layout_config_t){ (mora_layout_kind_t)99 }));
    TEST_ASSERT_EQUAL_INT(MORA_LAYOUT_MAIN, state.workspaces[0].layout.kind);
    TEST_ASSERT_EQUAL_UINT(1, state.workspaces[0].window_count);
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[0]);
    assert_invariants();
}

static void test_initialization_limits_and_disposal(void)
{
    mora_workspace_state_t other = { 0 };

    TEST_ASSERT_FALSE(mora_workspaces_init(&other, 0));
    TEST_ASSERT_FALSE(mora_workspaces_init(&other, 10));
    TEST_ASSERT_TRUE(mora_workspaces_init(&other, 9));
    TEST_ASSERT_FALSE(mora_workspaces_init(&other, 1));
    mora_workspaces_dispose(&other);
    TEST_ASSERT_TRUE(mora_workspaces_init(&other, 1));
    mora_workspaces_dispose(&other);
    mora_workspaces_dispose(&other);
}

static void test_layout_columns_rows_and_rounding(void)
{
    RECT area = { -1000, 40, 0, 640 };
    RECT first, middle, last;
    mora_layout_config_t layout = { MORA_LAYOUT_COLUMNS };

    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 0, 3, &first));
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 1, 3, &middle));
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 2, 3, &last));
    TEST_ASSERT_EQUAL_INT(-1000, first.left);
    TEST_ASSERT_EQUAL_INT(40, first.top);
    TEST_ASSERT_EQUAL_INT(640, first.bottom);
    TEST_ASSERT_EQUAL_INT(first.right, middle.left);
    TEST_ASSERT_EQUAL_INT(middle.right, last.left);
    TEST_ASSERT_EQUAL_INT(0, last.right);
    layout.kind = MORA_LAYOUT_ROWS;
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 0, 2, &first));
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 1, 2, &last));
    TEST_ASSERT_EQUAL_INT(-1000, first.left);
    TEST_ASSERT_EQUAL_INT(0, first.right);
    TEST_ASSERT_EQUAL_INT(first.bottom, last.top);
    TEST_ASSERT_EQUAL_INT(640, last.bottom);
}

static void test_main_layout_puts_one_window_left_and_stacks_the_rest(void)
{
    RECT area = { 0, 40, 1000, 640 };
    RECT tile, main, top, bottom;
    mora_layout_config_t layout = { MORA_LAYOUT_MAIN };

    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 0, 1, &tile));
    TEST_ASSERT_EQUAL_INT(0, tile.left);
    TEST_ASSERT_EQUAL_INT(1000, tile.right);
    TEST_ASSERT_EQUAL_INT(640, tile.bottom);

    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 0, 2, &main));
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 1, 2, &tile));
    TEST_ASSERT_EQUAL_INT(600, main.right);
    TEST_ASSERT_EQUAL_INT(600, tile.left);
    TEST_ASSERT_EQUAL_INT(1000, tile.right);
    TEST_ASSERT_EQUAL_INT(40, tile.top);
    TEST_ASSERT_EQUAL_INT(640, tile.bottom);

    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 0, 3, &main));
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 1, 3, &top));
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 2, 3, &bottom));
    TEST_ASSERT_EQUAL_INT(640, main.bottom);
    TEST_ASSERT_EQUAL_INT(top.left, bottom.left);
    TEST_ASSERT_EQUAL_INT(40, top.top);
    TEST_ASSERT_EQUAL_INT(top.bottom, bottom.top);
    TEST_ASSERT_EQUAL_INT(640, bottom.bottom);

    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, (RECT){ 0, 0, 10, 10 }, 1, 3, &tile));
    TEST_ASSERT_GREATER_THAN_INT(tile.left, tile.right);
    TEST_ASSERT_FALSE(mora_workspace_tile_rect(layout, (RECT){ 0, 0, 1, 10 }, 1, 2, &tile));
}

static void test_main_layout_shows_the_focused_window_in_the_last_side_tile(void)
{
    mora_layout_config_t config = { MORA_LAYOUT_MAIN };
    mora_layout_item_t items[5] = { 0 };
    BOOL oversized;

    TEST_ASSERT_EQUAL_UINT(3, mora_layout_select(config, (RECT){ 0, 0, 1000, 600 }, items, 5, 0, &oversized));
    TEST_ASSERT_TRUE(items[0].selected && items[1].selected && items[2].selected);
    TEST_ASSERT_FALSE(items[3].selected || items[4].selected);
    TEST_ASSERT_EQUAL_INT(0, items[0].tile.left);

    TEST_ASSERT_EQUAL_UINT(3, mora_layout_select(config, (RECT){ 0, 0, 1000, 600 }, items, 5, 4, &oversized));
    TEST_ASSERT_TRUE(items[0].selected && items[1].selected && items[4].selected);
    TEST_ASSERT_FALSE(items[2].selected);
    TEST_ASSERT_EQUAL_INT(items[1].tile.left, items[4].tile.left);
    TEST_ASSERT_EQUAL_INT(items[1].tile.bottom, items[4].tile.top);
}

static void test_layout_handles_small_areas_and_invalid_inputs(void)
{
    mora_layout_config_t layout = { MORA_LAYOUT_COLUMNS };
    RECT area = { 0, 0, 5, 10 }, first, last;

    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 0, 3, &first));
    TEST_ASSERT_TRUE(mora_workspace_tile_rect(layout, area, 2, 3, &last));
    TEST_ASSERT_EQUAL_INT(1, first.right - first.left);
    TEST_ASSERT_EQUAL_INT(5, last.right);
    TEST_ASSERT_FALSE(mora_workspace_tile_rect(layout, area, 0, 6, &first));
    TEST_ASSERT_FALSE(mora_workspace_tile_rect(layout, area, 0, 0, &first));
    TEST_ASSERT_FALSE(mora_workspace_tile_rect(layout, area, 3, 3, &first));
}

static void test_minimum_sizes_are_checked_per_equal_tile_in_both_axes(void)
{
    mora_layout_config_t config = { MORA_LAYOUT_COLUMNS };
    mora_layout_item_t items[] = { { .minimum = { 500, 100 } }, { .minimum = { 100, 100 } } };
    BOOL oversized;

    TEST_ASSERT_EQUAL_UINT(1, mora_layout_select(config, (RECT){ 0, 30, 700, 600 }, items, 2, 0, &oversized));
    TEST_ASSERT_TRUE(items[0].selected);
    TEST_ASSERT_FALSE(items[1].selected);
    TEST_ASSERT_FALSE(oversized);
    config.kind = MORA_LAYOUT_ROWS;
    items[0].minimum = (SIZE){ 100, 400 };
    TEST_ASSERT_EQUAL_UINT(1, mora_layout_select(config, (RECT){ 0, 30, 700, 600 }, items, 2, 0, &oversized));
    items[1].minimum.cx = 800;
    TEST_ASSERT_EQUAL_UINT(1, mora_layout_select(config, (RECT){ 0, 30, 700, 600 }, items, 2, 1, &oversized));
    TEST_ASSERT_TRUE(oversized);
    TEST_ASSERT_TRUE(items[1].selected);
    TEST_ASSERT_EQUAL_INT(800, items[1].tile.right - items[1].tile.left);
    TEST_ASSERT_EQUAL_INT(30, items[1].tile.top);
}

static void test_capacity_respects_focus_and_scaled_minimums(void)
{
    mora_layout_config_t config = { MORA_LAYOUT_COLUMNS };
    mora_layout_item_t items[3] = {
        { .minimum = { 330, 200 } }, { .minimum = { 330, 200 } }, { .minimum = { 330, 200 } }
    };
    BOOL oversized;

    TEST_ASSERT_EQUAL_UINT(2, mora_layout_select(config, (RECT){ -700, 28, 0, 600 }, items, 3, 2, &oversized));
    TEST_ASSERT_TRUE(items[0].selected);
    TEST_ASSERT_FALSE(items[1].selected);
    TEST_ASSERT_TRUE(items[2].selected);
    TEST_ASSERT_EQUAL_INT(-700, items[0].tile.left);
    TEST_ASSERT_EQUAL_INT(items[0].tile.right, items[2].tile.left);
    TEST_ASSERT_EQUAL_INT(28, items[0].tile.top);

    for (size_t i = 0; i < 3; ++i) {
        items[i].minimum.cx = 495;
    }

    TEST_ASSERT_EQUAL_UINT(1, mora_layout_select(config, (RECT){ -700, 28, 0, 600 }, items, 3, 2, &oversized));
    TEST_ASSERT_EQUAL_UINT(3, mora_layout_select(config, (RECT){ -1600, 28, 0, 900 }, items, 3, 2, &oversized));
}

static void test_capped_window_gives_spare_space_to_its_neighbour(void)
{
    mora_layout_config_t config = { MORA_LAYOUT_COLUMNS };
    RECT area = { 0, 30, 700, 600 };
    mora_layout_item_t items[2] = { { .minimum = { 100, 100 }, .maximum = { 200, 0 } },
        { .minimum = { 100, 100 } } };
    BOOL oversized;

    TEST_ASSERT_EQUAL_UINT(2, mora_layout_select(config, area, items, 2, 0, &oversized));
    TEST_ASSERT_EQUAL_INT(0, items[0].tile.left);
    TEST_ASSERT_EQUAL_INT(200, items[0].tile.right);
    TEST_ASSERT_EQUAL_INT(200, items[1].tile.left);
    TEST_ASSERT_EQUAL_INT(700, items[1].tile.right);

    /* A cap on the second window moves the split the other way. */
    items[0].maximum = (SIZE){ 0 };
    items[1].maximum = (SIZE){ 150, 0 };
    TEST_ASSERT_EQUAL_UINT(2, mora_layout_select(config, area, items, 2, 0, &oversized));
    TEST_ASSERT_EQUAL_INT(550, items[0].tile.right);
    TEST_ASSERT_EQUAL_INT(550, items[1].tile.left);
    TEST_ASSERT_EQUAL_INT(700, items[1].tile.right);

    config.kind = MORA_LAYOUT_ROWS;
    items[1].maximum = (SIZE){ 0 };
    items[0].maximum = (SIZE){ 0, 170 };
    TEST_ASSERT_EQUAL_UINT(2, mora_layout_select(config, area, items, 2, 0, &oversized));
    TEST_ASSERT_EQUAL_INT(30, items[0].tile.top);
    TEST_ASSERT_EQUAL_INT(200, items[0].tile.bottom);
    TEST_ASSERT_EQUAL_INT(200, items[1].tile.top);
    TEST_ASSERT_EQUAL_INT(600, items[1].tile.bottom);
}

static void test_caps_that_fit_or_cross_the_split_keep_equal_tiles(void)
{
    mora_layout_config_t config = { MORA_LAYOUT_COLUMNS };
    RECT area = { 0, 30, 700, 600 };
    mora_layout_item_t items[3] = { { .minimum = { 100, 100 }, .maximum = { 400, 0 } },
        { .minimum = { 100, 100 }, .maximum = { 0, 200 } }, { .minimum = { 100, 100 } } };
    BOOL oversized;

    /* A cap larger than the tile, or on the other axis, changes nothing. */
    TEST_ASSERT_EQUAL_UINT(2, mora_layout_select(config, area, items, 2, 0, &oversized));
    TEST_ASSERT_EQUAL_INT(350, items[0].tile.right);
    TEST_ASSERT_EQUAL_INT(350, items[1].tile.left);

    /* Only pairs are adjusted: three tiles keep their equal split. */
    items[0].maximum = (SIZE){ 100, 0 };
    TEST_ASSERT_EQUAL_UINT(3, mora_layout_select(config, (RECT){ 0, 30, 900, 600 }, items, 3, 0, &oversized));
    TEST_ASSERT_EQUAL_INT(300, items[0].tile.right);
    TEST_ASSERT_EQUAL_INT(300, items[1].tile.left);
    TEST_ASSERT_EQUAL_INT(600, items[2].tile.left);
}

static void test_oversized_window_remains_accessible(void)
{
    mora_layout_item_t items[2] = { { .minimum = { 1000, 800 } }, { .minimum = { 100, 100 } } };
    BOOL oversized;

    TEST_ASSERT_EQUAL_UINT(1, mora_layout_select((mora_layout_config_t){ MORA_LAYOUT_COLUMNS },
        (RECT){ 0, 28, 400, 300 }, items, 2, 0, &oversized));
    TEST_ASSERT_TRUE(oversized);
    TEST_ASSERT_EQUAL_INT(0, items[0].tile.left);
    TEST_ASSERT_EQUAL_INT(28, items[0].tile.top);
    TEST_ASSERT_EQUAL_INT(1000, items[0].tile.right);
    TEST_ASSERT_FALSE(items[1].selected);
}

static void test_swaps_preserve_order_focus_and_membership(void)
{
    for (size_t count = 1; count <= 5; ++count) {
        for (size_t first = 0; first < count; ++first) {
            for (size_t second = 0; second < count; ++second) {
                mora_workspaces_dispose(&state);
                TEST_ASSERT_TRUE(mora_workspaces_init(&state, 2));

                for (size_t i = 0; i < count; ++i) {
                    add(i, 0);
                }

                add(10, 1);
                TEST_ASSERT_TRUE(mora_workspace_remember_focus(&state, handle(first)));
                HWND focus = state.workspaces[0].focused_window;

                TEST_ASSERT_FALSE(mora_workspace_swap_windows(&state, handle(first), handle(10)));
                TEST_ASSERT_FALSE(mora_workspace_swap_windows(&state, NULL, handle(first)));
                TEST_ASSERT_TRUE(mora_workspace_swap_windows(&state, handle(first), handle(second)));
                TEST_ASSERT_EQUAL_PTR(focus, state.workspaces[0].focused_window);

                for (size_t i = 0; i < count; ++i) {
                    size_t expected = i == first ? second : i == second ? first : i;

                    TEST_ASSERT_EQUAL_PTR(handle(expected), at(0, i));
                }

                assert_invariants();
            }
        }
    }
}

static void test_exchange_across_workspaces_trades_places_and_focus(void)
{
    add(0, 0);
    add(1, 0);
    add(2, 1);
    add(3, 1);
    TEST_ASSERT_TRUE(mora_workspace_remember_focus(&state, handle(0)));
    TEST_ASSERT_TRUE(mora_workspace_remember_focus(&state, handle(2)));
    TEST_ASSERT_FALSE(mora_workspace_exchange_windows(&state, handle(0), handle(9)));
    TEST_ASSERT_TRUE(mora_workspace_exchange_windows(&state, handle(0), handle(3)));
    TEST_ASSERT_EQUAL_PTR(handle(3), at(0, 0));
    TEST_ASSERT_EQUAL_PTR(handle(1), at(0, 1));
    TEST_ASSERT_EQUAL_PTR(handle(2), at(1, 0));
    TEST_ASSERT_EQUAL_PTR(handle(0), at(1, 1));
    TEST_ASSERT_EQUAL_PTR(handle(3), state.workspaces[0].focused_window);
    TEST_ASSERT_EQUAL_PTR(handle(2), state.workspaces[1].focused_window);
    TEST_ASSERT_TRUE(mora_workspace_exchange_windows(&state, handle(3), handle(1)));
    TEST_ASSERT_EQUAL_PTR(handle(1), at(0, 0));
    TEST_ASSERT_EQUAL_PTR(handle(3), state.workspaces[0].focused_window);
    assert_invariants();
}

static void test_move_to_front_keeps_other_workspaces_in_order(void)
{
    add(0, 0);
    add(1, 1);
    add(2, 0);
    add(3, 1);
    add(4, 0);
    TEST_ASSERT_FALSE(mora_workspace_move_to_front(&state, handle(9)));
    TEST_ASSERT_TRUE(mora_workspace_move_to_front(&state, handle(4)));
    TEST_ASSERT_EQUAL_PTR(handle(4), at(0, 0));
    TEST_ASSERT_EQUAL_PTR(handle(0), at(0, 1));
    TEST_ASSERT_EQUAL_PTR(handle(2), at(0, 2));
    TEST_ASSERT_EQUAL_PTR(handle(1), at(1, 0));
    TEST_ASSERT_EQUAL_PTR(handle(3), at(1, 1));
    TEST_ASSERT_TRUE(mora_workspace_move_to_front(&state, handle(4)));
    TEST_ASSERT_EQUAL_PTR(handle(4), at(0, 0));
    assert_invariants();
}

static void test_mixed_operations_preserve_all_list_invariants(void)
{
    uint32_t random = 12345;

    for (size_t step = 0; step < 1000; ++step) {
        random = random * 1664525u + 1013904223u;
        size_t token = (random >> 8) % 64;
        mora_index_t workspace = (random >> 16) % MORA_WORKSPACE_COUNT;

        switch (random % 8) {
        case 0: (void)add(token, workspace); break;

        case 1: (void)mora_workspace_remove_window(&state, handle(token)); break;

        case 2: (void)mora_workspace_move_window(&state, handle(token), workspace); break;

        case 3: (void)mora_workspace_activate(&state, (random >> 24) % 2, workspace); break;

        case 4: (void)mora_workspace_remember_focus(&state, handle(token)); break;

        case 5: (void)mora_workspace_swap_windows(&state, handle(token), handle((random >> 24) % 64)); break;

        case 6: (void)mora_workspace_exchange_windows(&state, handle(token), handle((random >> 24) % 64)); break;

        case 7: (void)mora_workspace_move_to_front(&state, handle(token)); break;
        }

        assert_invariants();
    }
}

static void test_swapping_monitors_exchanges_shown_workspaces(void)
{
    add(0, 0);
    TEST_ASSERT_TRUE(mora_workspace_swap_monitors(&state, 0, 1));
    TEST_ASSERT_EQUAL_UINT32(1, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[1]);
    TEST_ASSERT_EQUAL_PTR(handle(0), state.workspaces[0].focused_window);
    TEST_ASSERT_EQUAL_UINT32(0, state.workspaces[2].monitor_index);
    TEST_ASSERT_FALSE(mora_workspace_swap_monitors(&state, 0, 2));
    assert_invariants();
}

static void test_placing_a_visible_workspace_elsewhere_exchanges_monitors(void)
{
    add(0, 0);
    add(1, 1);
    TEST_ASSERT_TRUE(mora_workspace_place(&state, 1, 0));
    TEST_ASSERT_EQUAL_UINT32(1, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[1]);
    TEST_ASSERT_EQUAL_UINT32(0, state.workspaces[1].monitor_index);
    TEST_ASSERT_EQUAL_UINT32(1, state.workspaces[0].monitor_index);
    TEST_ASSERT_EQUAL_UINT(1, state.workspaces[0].window_count);
    TEST_ASSERT_EQUAL_UINT(1, state.workspaces[1].window_count);
    TEST_ASSERT_TRUE(mora_workspace_place(&state, 1, 0));
    TEST_ASSERT_EQUAL_UINT32(1, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[1]);
    assert_invariants();
}

static void test_placing_a_hidden_workspace_hides_the_previous_occupant(void)
{
    add(0, 1);
    TEST_ASSERT_TRUE(mora_workspace_place(&state, 2, 1));
    TEST_ASSERT_EQUAL_UINT32(2, state.active_workspace[1]);
    TEST_ASSERT_EQUAL_UINT32(1, state.workspaces[2].monitor_index);
    TEST_ASSERT_FALSE(mora_workspace_is_active(&state, 1));
    TEST_ASSERT_EQUAL_UINT32(1, state.workspaces[1].monitor_index);
    TEST_ASSERT_EQUAL_UINT(1, state.workspaces[1].window_count);
    TEST_ASSERT_FALSE(mora_workspace_place(&state, 2, 2));
    TEST_ASSERT_FALSE(mora_workspace_place(&state, 9, 0));
    TEST_ASSERT_EQUAL_UINT32(2, state.active_workspace[1]);
    assert_invariants();
}

static void all_targets(mora_index_t target[MORA_WORKSPACE_COUNT], mora_index_t monitor)
{
    for (mora_index_t w = 0; w < MORA_WORKSPACE_COUNT; ++w) {
        target[w] = monitor;
    }
}

static void test_removed_monitor_moves_its_workspaces_hidden_to_the_fallback(void)
{
    add(0, 1);
    mora_index_t old_to_new[2] = { 0, MORA_INVALID_INDEX };
    mora_index_t target[MORA_WORKSPACE_COUNT];
    BOOL preferred[MORA_WORKSPACE_COUNT] = { [1] = TRUE };

    all_targets(target, 0);
    TEST_ASSERT_TRUE(mora_workspaces_set_monitors(&state, 1, old_to_new, target, preferred));
    TEST_ASSERT_EQUAL_UINT(1, state.monitor_count);
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, state.active_workspace[1]);
    TEST_ASSERT_FALSE(mora_workspace_is_active(&state, 1));
    TEST_ASSERT_EQUAL_UINT32(0, state.workspaces[1].monitor_index);
    TEST_ASSERT_EQUAL_UINT(1, state.workspaces[1].window_count);
    assert_invariants();
}

static void test_returning_monitor_shows_its_preferred_workspace(void)
{
    mora_index_t old_to_new[2] = { 0, MORA_INVALID_INDEX };
    mora_index_t target[MORA_WORKSPACE_COUNT];
    BOOL preferred[MORA_WORKSPACE_COUNT] = { 0 };

    all_targets(target, 0);
    TEST_ASSERT_TRUE(mora_workspaces_set_monitors(&state, 1, old_to_new, target, preferred));

    mora_index_t back[1] = { 1 };

    for (mora_index_t w = 1; w < MORA_WORKSPACE_COUNT; w += 2) {
        target[w] = 0;
    }

    for (mora_index_t w = 0; w < MORA_WORKSPACE_COUNT; w += 2) {
        target[w] = 1;
    }

    preferred[5] = TRUE;
    TEST_ASSERT_TRUE(mora_workspaces_set_monitors(&state, 2, back, target, preferred));
    TEST_ASSERT_EQUAL_UINT32(5, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[1]);
    TEST_ASSERT_EQUAL_UINT32(0, state.workspaces[3].monitor_index);
    TEST_ASSERT_EQUAL_UINT32(1, state.workspaces[4].monitor_index);

    mora_index_t same[2] = { MORA_INVALID_INDEX, 1 };

    all_targets(target, 1);
    target[7] = 0;
    target[3] = 0;
    preferred[5] = FALSE;
    TEST_ASSERT_TRUE(mora_workspaces_set_monitors(&state, 2, same, target, preferred));
    TEST_ASSERT_EQUAL_UINT32(3, state.active_workspace[0]);
    assert_invariants();
}

static void test_new_monitor_without_workspaces_takes_a_hidden_one(void)
{
    mora_index_t old_to_new[2] = { 0, 1 };
    mora_index_t target[MORA_WORKSPACE_COUNT];
    BOOL preferred[MORA_WORKSPACE_COUNT] = { 0 };

    all_targets(target, 0);
    target[1] = 1;
    TEST_ASSERT_TRUE(mora_workspaces_set_monitors(&state, 3, old_to_new, target, preferred));
    TEST_ASSERT_EQUAL_UINT32(0, state.active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(1, state.active_workspace[1]);
    TEST_ASSERT_EQUAL_UINT32(2, state.active_workspace[2]);
    TEST_ASSERT_EQUAL_UINT32(2, state.workspaces[2].monitor_index);
    target[0] = 3;
    TEST_ASSERT_FALSE(mora_workspaces_set_monitors(&state, 3, old_to_new, target, preferred));
    TEST_ASSERT_FALSE(mora_workspaces_set_monitors(&state, 0, old_to_new, target, preferred));
    assert_invariants();
}

static void test_empty_hidden_workspace_joins_the_monitor_of_its_first_window(void)
{
    add(0, 1);
    add(1, 4);
    TEST_ASSERT_TRUE(mora_workspace_move_window(&state, handle(0), 2));
    TEST_ASSERT_EQUAL_UINT32(1, state.workspaces[2].monitor_index);
    TEST_ASSERT_TRUE(mora_workspace_move_window(&state, handle(0), 4));
    TEST_ASSERT_EQUAL_UINT32(0, state.workspaces[4].monitor_index);
    TEST_ASSERT_TRUE(mora_workspace_move_window(&state, handle(1), 1));
    TEST_ASSERT_EQUAL_UINT32(1, state.workspaces[1].monitor_index);
    TEST_ASSERT_TRUE(mora_workspace_move_window(&state, handle(1), 0));
    TEST_ASSERT_EQUAL_UINT32(0, state.workspaces[0].monitor_index);
    assert_invariants();
}

int main(void)
{
    TESTS_BEGIN();
    RUN_TEST(test_initialization_assigns_distinct_workspaces);
    RUN_TEST(test_context_survives_repeated_switches);
    RUN_TEST(test_active_workspace_cannot_appear_on_two_monitors);
    RUN_TEST(test_move_repairs_source_focus_and_appends_to_destination);
    RUN_TEST(test_remove_from_inactive_workspace_repairs_focus);
    RUN_TEST(test_growth_preserves_membership_and_metadata);
    RUN_TEST(test_invalid_requests_leave_context_unchanged);
    RUN_TEST(test_initialization_limits_and_disposal);
    RUN_TEST(test_layout_columns_rows_and_rounding);
    RUN_TEST(test_main_layout_puts_one_window_left_and_stacks_the_rest);
    RUN_TEST(test_main_layout_shows_the_focused_window_in_the_last_side_tile);
    RUN_TEST(test_layout_handles_small_areas_and_invalid_inputs);
    RUN_TEST(test_minimum_sizes_are_checked_per_equal_tile_in_both_axes);
    RUN_TEST(test_capacity_respects_focus_and_scaled_minimums);
    RUN_TEST(test_oversized_window_remains_accessible);
    RUN_TEST(test_capped_window_gives_spare_space_to_its_neighbour);
    RUN_TEST(test_caps_that_fit_or_cross_the_split_keep_equal_tiles);
    RUN_TEST(test_mixed_operations_preserve_all_list_invariants);
    RUN_TEST(test_swaps_preserve_order_focus_and_membership);
    RUN_TEST(test_exchange_across_workspaces_trades_places_and_focus);
    RUN_TEST(test_move_to_front_keeps_other_workspaces_in_order);
    RUN_TEST(test_swapping_monitors_exchanges_shown_workspaces);
    RUN_TEST(test_placing_a_visible_workspace_elsewhere_exchanges_monitors);
    RUN_TEST(test_placing_a_hidden_workspace_hides_the_previous_occupant);
    RUN_TEST(test_removed_monitor_moves_its_workspaces_hidden_to_the_fallback);
    RUN_TEST(test_returning_monitor_shows_its_preferred_workspace);
    RUN_TEST(test_new_monitor_without_workspaces_takes_a_hidden_one);
    RUN_TEST(test_empty_hidden_workspace_joins_the_monitor_of_its_first_window);

    return TESTS_END();
}
