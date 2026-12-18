#include "keyboard/keyboard.h"
#include "manager/manager.h"
#include "mora_test.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include "mora_test_focus.h"

static const wchar_t TEST_CLASS[] = L"MORA_WORKSPACE_TEST";
static HWND fixtures[8];
static size_t fixture_count;
static HWND previous_foreground;
static unsigned minmax_queries;

/* Keep monitor 2 far away so routing never picks it. */
static const mora_monitor_t MONITORS[2] = {
    { .work_area = { 0, 0, 700, 600 } },
    { .work_area = { 100000, 0, 100700, 600 } },
};

static const mora_workspace_state_t* state(void)
{
    return mora_manager_state();
}

static const mora_tiling_layout_t* layout(void)
{
    return mora_manager_layout();
}

static LRESULT CALLBACK fixture_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_GETMINMAXINFO) {
        ++minmax_queries;
        MINMAXINFO* info = (MINMAXINFO*)lparam;
        LONG width = (LONG)(INT_PTR)GetPropW(hwnd, L"Test.MinWidth");
        LONG height = (LONG)(INT_PTR)GetPropW(hwnd, L"Test.MinHeight");

        if (width) {
            info->ptMinTrackSize.x = width;
        }

        if (height) {
            info->ptMinTrackSize.y = height;
        }

        LONG max_width = (LONG)(INT_PTR)GetPropW(hwnd, L"Test.MaxWidth");

        if (max_width) {
            info->ptMaxTrackSize.x = max_width;
        }

        return 0;
    }

    if (message == WM_WINDOWPOSCHANGING) {
        WINDOWPOS* pos = (WINDOWPOS*)lparam;

        if (!(pos->flags & SWP_NOSIZE)) {
            LONG width = (LONG)(INT_PTR)GetPropW(hwnd, L"Test.EnforcedWidth");
            LONG height = (LONG)(INT_PTR)GetPropW(hwnd, L"Test.EnforcedHeight");

            pos->cx = max(pos->cx, width);
            pos->cy = max(pos->cy, height);
        }

        if (GetPropW(hwnd, L"Test.RejectMove")) {
            pos->flags |= SWP_NOMOVE;
        }
    }

    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void pump(void)
{
    MSG message;

    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

static void settle(void)
{
    ULONGLONG until = GetTickCount64() + 180;

    do { pump(); Sleep(5); } while (GetTickCount64() < until);
}

static void assert_tile_interiors_do_not_overlap(HWND first, HWND second)
{
    RECT a, b, overlap;

    TEST_ASSERT_TRUE(GetWindowRect(first, &a));
    TEST_ASSERT_TRUE(GetWindowRect(second, &b));
    (void)DwmGetWindowAttribute(first, DWMWA_EXTENDED_FRAME_BOUNDS, &a, sizeof(a));
    (void)DwmGetWindowAttribute(second, DWMWA_EXTENDED_FRAME_BOUNDS, &b, sizeof(b));
    /* MoraWM extends uncapped window edges one pixel into adjacent tiles. */
    TEST_ASSERT_TRUE(InflateRect(&a, -1, -1));
    TEST_ASSERT_TRUE(InflateRect(&b, -1, -1));
    TEST_ASSERT_TRUE(!IsRectEmpty(&a) && !IsRectEmpty(&b));
    TEST_ASSERT_FALSE(IntersectRect(&overlap, &a, &b));
}

static HWND fixture(void)
{
    HWND hwnd = CreateWindowExW(0, TEST_CLASS, L"MORA workspace fixture",
        WS_OVERLAPPEDWINDOW, 70, 70, 320, 240, NULL, NULL, GetModuleHandleW(NULL), NULL);
    TEST_ASSERT_NOT_NULL(hwnd);
    TEST_ASSERT_LESS_THAN(8, fixture_count);
    fixtures[fixture_count++] = hwnd;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    pump();

    return hwnd;
}

static BOOL track(HWND hwnd)
{
    tracked_window_t window = { .hwnd = hwnd, .tileable = TRUE };

    GetWindowRect(hwnd, &window.rect);

    return mora_manager_add_window_to_workspace(state()->active_workspace[0], &window);
}

static void event(DWORD kind, HWND hwnd)
{
    (void)mora_manager_handle_event(kind, hwnd);
}

/* Fixtures live on the real primary monitor, which is also fake monitor 0. */
static BOOL on_screen(HWND hwnd)
{
    RECT rect;

    return IsWindowVisible(hwnd) && GetWindowRect(hwnd, &rect) &&
        MonitorFromRect(&rect, MONITOR_DEFAULTTONULL) != NULL;
}

/* Parked windows stay visible but lie past every monitor, real or fake. */
static BOOL parked(HWND hwnd)
{
    RECT rect, overlap;

    if (!IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &rect) ||
        MonitorFromRect(&rect, MONITOR_DEFAULTTONULL) != NULL) {
        return FALSE;
    }

    for (size_t i = 0; i < _countof(MONITORS); ++i) {
        if (IntersectRect(&overlap, &rect, &MONITORS[i].work_area)) {
            return FALSE;
        }
    }

    return TRUE;
}

void setUp(void)
{
    previous_foreground = GetForegroundWindow();
    fixture_count = 0;
    TEST_ASSERT_TRUE(mora_manager_init(MONITORS, 2));

    for (mora_index_t w = 0; w < MORA_WORKSPACE_COUNT; ++w) {
        TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(w, (mora_layout_config_t){ MORA_LAYOUT_COLUMNS }));
    }
}

void tearDown(void)
{
    mora_manager_dispose();

    for (size_t i = 0; i < fixture_count; ++i) {
        if (IsWindow(fixtures[i])) {
            DestroyWindow(fixtures[i]);
        }
    }

    if (IsWindow(previous_foreground)) {
        (void)SetForegroundWindow(previous_foreground);
    }

    pump();
}

static void test_switch_preserves_context_and_only_parks_managed_windows(void)
{
    HWND first = fixture(), second = fixture(), unmanaged = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_index_t first_index = mora_manager_find_window(first);
    mora_index_t second_index = mora_manager_find_window(second);

    mora_manager_tile();
    RECT first_tile;

    GetWindowRect(first, &first_tile);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(parked(first));
    TEST_ASSERT_TRUE(parked(second));
    TEST_ASSERT_TRUE(on_screen(unmanaged));
    TEST_ASSERT_EQUAL_UINT(2, state()->workspaces[0].window_count);
    TEST_ASSERT_EQUAL_UINT(0, layout()->count);

    HWND incoming = fixture();

    event(EVENT_OBJECT_SHOW, incoming);
    mora_index_t incoming_index = mora_manager_find_window(incoming);

    TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, incoming_index);
    TEST_ASSERT_EQUAL_UINT32(2, state()->windows.entries[incoming_index].workspace_index);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    TEST_ASSERT_TRUE(on_screen(first));
    TEST_ASSERT_TRUE(on_screen(second));
    TEST_ASSERT_TRUE(parked(incoming));
    RECT first_back;

    GetWindowRect(first, &first_back);
    TEST_ASSERT_TRUE(EqualRect(&first_tile, &first_back));
    TEST_ASSERT_EQUAL_UINT32(first_index, mora_manager_find_window(first));
    TEST_ASSERT_EQUAL_UINT32(second_index, mora_manager_find_window(second));
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
}

static void test_delayed_hide_event_does_not_remove_a_restored_window(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    event(EVENT_OBJECT_HIDE, hwnd);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].window_count);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    event(EVENT_OBJECT_HIDE, hwnd);
    TEST_ASSERT_TRUE(IsWindowVisible(hwnd));
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].window_count);
    TEST_ASSERT_TRUE(state()->windows.entries[mora_manager_find_window(hwnd)].tileable);
}

static void test_destroyed_inactive_window_is_removed_even_with_invalid_handle(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    DestroyWindow(hwnd);
    TEST_ASSERT_FALSE(IsWindow(hwnd));
    event(EVENT_OBJECT_DESTROY, hwnd);
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, mora_manager_find_window(hwnd));
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[0].window_count);
    TEST_ASSERT_NULL(state()->workspaces[0].focused_window);
}

static void test_minimized_window_keeps_membership_and_stays_minimized(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    event(EVENT_SYSTEM_MINIMIZESTART, hwnd);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].window_count);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    TEST_ASSERT_TRUE(IsIconic(hwnd));
    TEST_ASSERT_EQUAL_UINT(0, layout()->count);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    event(EVENT_SYSTEM_MINIMIZEEND, hwnd);
    mora_manager_calculate_layout();
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
}

static void test_application_hidden_window_is_not_shown_by_switching(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    ShowWindow(hwnd, SW_HIDE);
    event(EVENT_OBJECT_HIDE, hwnd);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    TEST_ASSERT_FALSE(IsWindowVisible(hwnd));
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].window_count);
    mora_manager_restore_windows();
    TEST_ASSERT_FALSE(IsWindowVisible(hwnd));
}

static void test_window_transfer_to_inactive_and_other_monitor_workspaces(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    TEST_ASSERT_TRUE(mora_manager_move_window_to_workspace(hwnd, 2));
    TEST_ASSERT_TRUE(parked(hwnd));
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[0].window_count);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[2].window_count);
    TEST_ASSERT_TRUE(mora_manager_move_window_to_workspace(hwnd, 1));
    TEST_ASSERT_TRUE(IsWindowVisible(hwnd));
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[2].window_count);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[1].window_count);
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    /* Compare centres: invisible DWM borders extend past the monitor edge. */
    const mora_tile_pos_t* pos = &layout()->entries[0].pos;

    TEST_ASSERT_GREATER_OR_EQUAL_INT(100000, pos->x + pos->width / 2);
}

static void test_workspace_switches_reuse_cached_layout_without_queries(void)
{
    HWND first = fixture(), second = fixture(), other = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    TEST_ASSERT_TRUE(track(other));
    TEST_ASSERT_TRUE(mora_manager_move_window_to_workspace(other, 2));
    mora_manager_tile();
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    settle();
    unsigned before_queries = minmax_queries;
    RECT before;
    GetWindowRect(first, &before);

    for (int i = 0; i < 10; ++i) {
        TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
        TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    }
    settle();

    RECT after;
    GetWindowRect(first, &after);
    TEST_ASSERT_EQUAL_UINT(before_queries, minmax_queries);
    TEST_ASSERT_TRUE(EqualRect(&before, &after));
    TEST_ASSERT_TRUE(on_screen(first));
    TEST_ASSERT_TRUE(on_screen(second));
    TEST_ASSERT_TRUE(parked(other));
}

static void test_inactive_workspace_layout_is_restored_and_exit_reveals_windows(void)
{
    HWND first = fixture(), second = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(0, (mora_layout_config_t){ MORA_LAYOUT_ROWS }));
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    TEST_ASSERT_EQUAL_INT(layout()->entries[0].pos.x, layout()->entries[1].pos.x);
    TEST_ASSERT_GREATER_THAN_INT(layout()->entries[0].pos.y, layout()->entries[1].pos.y);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    TEST_ASSERT_EQUAL_INT(MORA_LAYOUT_ROWS, state()->workspaces[0].layout.kind);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(parked(first));
    mora_manager_restore_windows();
    TEST_ASSERT_TRUE(on_screen(first));
    TEST_ASSERT_TRUE(on_screen(second));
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

static void test_keyboard_switch_move_and_monitor_routing(void)
{
    HWND first = fixture(), unmanaged = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_EQUAL_UINT32(0, mora_manager_hotkey_monitor(first));
    TEST_ASSERT_FALSE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_MOVE_WORKSPACE, 2), unmanaged, 0));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_MOVE_WORKSPACE, 2), first, 0));
    TEST_ASSERT_TRUE(parked(first));
    TEST_ASSERT_EQUAL_UINT32(0, state()->active_workspace[0]);
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 2), NULL, 0));
    TEST_ASSERT_TRUE(on_screen(first));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_PICK, 0), first, 0));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 1), first, 0));
    TEST_ASSERT_NULL(mora_manager_pick()->held);
    TEST_ASSERT_EQUAL_UINT32(1, mora_manager_hotkey_monitor(first));
    TEST_ASSERT_EQUAL_UINT32(1, state()->windows.entries[mora_manager_find_window(first)].workspace_index);
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 1), NULL, 0));
    TEST_ASSERT_EQUAL_UINT32(2, state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(1, state()->active_workspace[1]);
    TEST_ASSERT_TRUE(mora_manager_pick_up(first));
    TEST_ASSERT_TRUE(mora_manager_pick_key(L'3'));
    TEST_ASSERT_EQUAL_UINT32(2, state()->windows.entries[mora_manager_find_window(first)].workspace_index);
}

static void test_keyboard_navigation_skips_hidden_and_minimized_windows(void)
{
    HWND first = fixture(), hidden = fixture(), minimized = fixture(), last = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(hidden));
    TEST_ASSERT_TRUE(track(minimized));
    TEST_ASSERT_TRUE(track(last));
    ShowWindow(hidden, SW_HIDE);
    ShowWindow(minimized, SW_SHOWMINNOACTIVE);
    pump();
    TEST_ASSERT_FALSE(IsWindowVisible(hidden));
    TEST_ASSERT_TRUE(IsIconic(minimized));
    mora_index_t a = mora_manager_find_window(first), b = mora_manager_find_window(last);

    TEST_ASSERT_EQUAL_UINT32(b, mora_manager_next_window(0, a, 1));
    TEST_ASSERT_EQUAL_UINT32(a, mora_manager_next_window(0, b, 1));
    TEST_ASSERT_EQUAL_UINT32(b, mora_manager_next_window(0, a, -1));
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, mora_manager_next_window(2, MORA_INVALID_INDEX, 1));
    TEST_ASSERT_TRUE(mora_manager_pick_up(first));
    TEST_ASSERT_EQUAL_UINT16(0, mora_manager_pick_key_of(hidden));
    TEST_ASSERT_EQUAL_UINT16(0, mora_manager_pick_key_of(minimized));
    TEST_ASSERT_TRUE(mora_manager_pick_key(mora_manager_pick_key_of(last)));
    TEST_ASSERT_EQUAL_UINT32(b, mora_manager_find_window(first));
    TEST_ASSERT_EQUAL_UINT32(a, mora_manager_find_window(last));
    TEST_ASSERT_FALSE(IsWindowVisible(hidden));
    TEST_ASSERT_TRUE(IsIconic(minimized));
}

static void test_main_layout_shows_three_and_reveals_a_focused_fourth(void)
{
    HWND windows[4];

    for (size_t i = 0; i < 4; ++i) {
        windows[i] = fixture();
        TEST_ASSERT_TRUE(track(windows[i]));
    }

    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(0, (mora_layout_config_t){ MORA_LAYOUT_MAIN }));
    TEST_ASSERT_EQUAL_UINT(3, layout()->count);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].overflow_count);
    TEST_ASSERT_TRUE(parked(windows[3]));
    const mora_tiled_window_t* tiles = layout()->entries;

    TEST_ASSERT_EQUAL_PTR(windows[0], tiles[0].hwnd);
    TEST_ASSERT_GREATER_THAN_INT(tiles[1].pos.width, tiles[0].pos.width);
    TEST_ASSERT_EQUAL_INT(tiles[1].pos.x, tiles[2].pos.x);
    TEST_ASSERT_GREATER_THAN_INT(tiles[1].pos.y, tiles[2].pos.y);
    (void)mora_manager_focus_window(windows[3]);
    TEST_ASSERT_TRUE(on_screen(windows[3]));
    TEST_ASSERT_TRUE(parked(windows[2]));
    TEST_ASSERT_TRUE(on_screen(windows[0]));
    TEST_ASSERT_TRUE(on_screen(windows[1]));
}

static void test_pick_trades_places_or_sends_to_a_workspace(void)
{
    HWND a = fixture(), b = fixture(), c = fixture();

    TEST_ASSERT_TRUE(track(a));
    TEST_ASSERT_TRUE(track(b));
    TEST_ASSERT_TRUE(track(c));
    TEST_ASSERT_TRUE(mora_manager_move_window_to_workspace(c, 1));

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_PICK, 0), a, 0));
    TEST_ASSERT_EQUAL_PTR(a, mora_manager_pick()->held);
    TEST_ASSERT_EQUAL_UINT(2, mora_manager_pick()->target_count);
    wchar_t key_b = mora_manager_pick_key_of(b), key_c = mora_manager_pick_key_of(c);

    TEST_ASSERT_EQUAL_UINT16(0, mora_manager_pick_key_of(a));
    TEST_ASSERT_TRUE(key_b >= L'A' && key_b <= L'Z');
    TEST_ASSERT_TRUE(key_c >= L'A' && key_c <= L'Z');
    TEST_ASSERT_NOT_EQUAL(key_b, key_c);
    TEST_ASSERT_TRUE(mora_manager_pick_key(MORA_PICK_ESCAPE));
    TEST_ASSERT_NULL(mora_manager_pick()->held);
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_PICK, 0), a, 0));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_PICK, 0), a, 0));
    TEST_ASSERT_NULL(mora_manager_pick()->held);
    TEST_ASSERT_TRUE(mora_manager_pick_up(a));

    TEST_ASSERT_TRUE(test_focus_fixture(b));
    event(EVENT_SYSTEM_FOREGROUND, b);
    TEST_ASSERT_NULL(mora_manager_pick()->held);

    TEST_ASSERT_TRUE(mora_manager_pick_up(a));
    TEST_ASSERT_TRUE(mora_manager_pick_key(key_c));
    TEST_ASSERT_NULL(mora_manager_pick()->held);
    TEST_ASSERT_EQUAL_UINT32(1, state()->windows.entries[mora_manager_find_window(a)].workspace_index);
    TEST_ASSERT_EQUAL_UINT32(0, state()->windows.entries[mora_manager_find_window(c)].workspace_index);
    TEST_ASSERT_LESS_THAN_UINT32(mora_manager_find_window(b), mora_manager_find_window(c));
    mora_manager_calculate_layout();
    TEST_ASSERT_EQUAL_UINT(3, layout()->count);

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_PICK, 0), b, 0));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 1), b, 0));
    TEST_ASSERT_NULL(mora_manager_pick()->held);
    TEST_ASSERT_EQUAL_UINT32(1, state()->windows.entries[mora_manager_find_window(b)].workspace_index);
    TEST_ASSERT_LESS_THAN_UINT32(mora_manager_find_window(a), mora_manager_find_window(b));
    TEST_ASSERT_TRUE(mora_manager_pick_up(c));
    wchar_t unused = L'A';

    while (unused == mora_manager_pick_key_of(a) || unused == mora_manager_pick_key_of(b)) {
        ++unused;
    }

    TEST_ASSERT_TRUE(mora_manager_pick_key(unused));
    TEST_ASSERT_NULL(mora_manager_pick()->held);
}

static void test_pick_swap_with_an_out_of_view_window_parks_the_picked_window(void)
{
    HWND windows[4];

    for (size_t i = 0; i < 4; ++i) {
        windows[i] = fixture();
        TEST_ASSERT_TRUE(track(windows[i]));
    }

    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(0, (mora_layout_config_t){ MORA_LAYOUT_MAIN }));
    TEST_ASSERT_EQUAL_UINT(3, layout()->count);
    TEST_ASSERT_TRUE(parked(windows[3]));

    TEST_ASSERT_TRUE(mora_manager_pick_up(windows[0]));
    wchar_t key = mora_manager_pick_key_of(windows[3]);

    TEST_ASSERT_NOT_EQUAL(0, key);
    TEST_ASSERT_TRUE(mora_manager_pick_key(key));

    TEST_ASSERT_EQUAL_UINT(3, layout()->count);
    TEST_ASSERT_EQUAL_PTR(windows[3], layout()->entries[0].hwnd);
    TEST_ASSERT_TRUE(on_screen(windows[3]));
    TEST_ASSERT_TRUE(parked(windows[0]));
    TEST_ASSERT_TRUE(on_screen(windows[1]));
    TEST_ASSERT_TRUE(on_screen(windows[2]));
    TEST_ASSERT_EQUAL_PTR(windows[3], state()->workspaces[0].focused_window);
}

static void test_keyboard_layout_and_invalid_commands(void)
{
    TEST_ASSERT_FALSE(mora_manager_dispatch_hotkey(0, NULL, 0));
    TEST_ASSERT_FALSE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_LAYOUT, 0), NULL, 9));
    TEST_ASSERT_FALSE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_PICK, 0), NULL, 0));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_LAYOUT, 0), NULL, 0));
    TEST_ASSERT_EQUAL_INT(MORA_LAYOUT_ROWS, state()->workspaces[0].layout.kind);
    TEST_ASSERT_EQUAL_INT(MORA_LAYOUT_COLUMNS, state()->workspaces[1].layout.kind);

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_QUIT, 0), NULL, 0));
    MSG message;

    TEST_ASSERT_TRUE(PeekMessageW(&message, NULL, WM_QUIT, WM_QUIT, PM_REMOVE));
}

static void test_minimized_inactive_window_is_hidden_not_parked(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_FALSE(IsWindowVisible(hwnd));
    TEST_ASSERT_FALSE(state()->windows.entries[mora_manager_find_window(hwnd)].parked);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    TEST_ASSERT_TRUE(IsWindowVisible(hwnd));
    TEST_ASSERT_TRUE(IsIconic(hwnd));
}

static void test_stale_foreground_event_for_parked_window_is_ignored(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(parked(hwnd));

    HWND foreground = fixture();
    TEST_ASSERT_TRUE(test_focus_fixture(foreground));

    event(EVENT_SYSTEM_FOREGROUND, hwnd);
    TEST_ASSERT_EQUAL_UINT32(2, state()->active_workspace[0]);
    TEST_ASSERT_TRUE(parked(hwnd));
}

static void test_recovery_undoes_what_a_killed_run_left_behind(void)
{
    HWND hwnd = fixture(), minimized = fixture();

    TEST_ASSERT_TRUE(track(hwnd));
    TEST_ASSERT_TRUE(track(minimized));
    mora_manager_tile();
    RECT tile;

    GetWindowRect(hwnd, &tile);
    ShowWindow(minimized, SW_SHOWMINNOACTIVE);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(parked(hwnd));
    TEST_ASSERT_FALSE(IsWindowVisible(minimized));

    mora_manager_recover_windows();
    RECT back;

    GetWindowRect(hwnd, &back);
    TEST_ASSERT_TRUE(EqualRect(&tile, &back));
    TEST_ASSERT_TRUE(IsWindowVisible(minimized));
    TEST_ASSERT_TRUE(IsIconic(minimized));
}

static void test_styling_is_recorded_and_undone_on_exit(void)
{
    HWND hwnd = fixture();

    TEST_ASSERT_TRUE(mora_manager_add_window(hwnd));
    TEST_ASSERT_NOT_NULL(GetPropW(hwnd, L"MoraWM.Styled"));
    mora_manager_restore_windows();
    TEST_ASSERT_NULL(GetPropW(hwnd, L"MoraWM.Styled"));
}

static void test_deferred_window_is_tracked_once_classified(void)
{
    HWND hwnd = fixture();

    mora_manager_defer_window(hwnd);
    TEST_ASSERT_TRUE(mora_manager_has_pending_windows());
    TEST_ASSERT_TRUE(mora_manager_retry_pending_windows());
    TEST_ASSERT_FALSE(mora_manager_has_pending_windows());
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].window_count);
    TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, mora_manager_find_window(hwnd));
}

static void test_close_and_minimize_keep_the_current_workspace_in_either_event_order(void)
{
    HWND parked_window = fixture(), first = fixture(), second = fixture();

    TEST_ASSERT_TRUE(track(parked_window));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    TEST_ASSERT_TRUE(test_focus_fixture(first));
    event(EVENT_SYSTEM_FOREGROUND, first);
    DestroyWindow(first);
    /* Windows chooses the parked HWND before delivering DESTROY. */
    TEST_ASSERT_TRUE(test_focus_fixture(parked_window));
    event(EVENT_SYSTEM_FOREGROUND, parked_window);
    event(EVENT_OBJECT_DESTROY, first);
    TEST_ASSERT_EQUAL_UINT32(2, state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_PTR(second, GetForegroundWindow());
    TEST_ASSERT_TRUE(parked(parked_window));

    event(EVENT_SYSTEM_FOREGROUND, second);
    ShowWindow(second, SW_MINIMIZE);
    event(EVENT_SYSTEM_MINIMIZESTART, second);
    TEST_ASSERT_TRUE(test_focus_fixture(parked_window));
    event(EVENT_SYSTEM_FOREGROUND, parked_window);
    TEST_ASSERT_EQUAL_UINT32(2, state()->active_workspace[0]);
    TEST_ASSERT_TRUE(parked(parked_window));
    settle();
    TEST_ASSERT_TRUE(test_focus_fixture(parked_window));
    event(EVENT_SYSTEM_FOREGROUND, parked_window);
    TEST_ASSERT_EQUAL_UINT32(0, state()->active_workspace[0]);
    TEST_ASSERT_TRUE(on_screen(parked_window));
}

static void test_background_close_does_not_steal_focus_or_block_workspace_activation(void)
{
    HWND first = fixture(), background = fixture(), hidden = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(background));
    TEST_ASSERT_TRUE(track(hidden));
    TEST_ASSERT_TRUE(mora_manager_move_window_to_workspace(hidden, 2));
    TEST_ASSERT_TRUE(test_focus_fixture(first));
    event(EVENT_SYSTEM_FOREGROUND, first);
    DestroyWindow(background);
    event(EVENT_OBJECT_DESTROY, background);
    TEST_ASSERT_EQUAL_PTR(first, GetForegroundWindow());
    TEST_ASSERT_TRUE(test_focus_fixture(hidden));
    event(EVENT_SYSTEM_FOREGROUND, hidden);
    TEST_ASSERT_EQUAL_UINT32(2, state()->active_workspace[0]);
}

static void test_minimum_sizes_overflow_cycle_and_restore_when_space_returns(void)
{
    HWND first = fixture(), second = fixture(), third = fixture();

    SetPropW(first, L"Test.MinWidth", (HANDLE)450);
    SetPropW(second, L"Test.MinWidth", (HANDLE)450);
    SetPropW(third, L"Test.MinWidth", (HANDLE)450);
    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    TEST_ASSERT_TRUE(track(third));
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    TEST_ASSERT_EQUAL_UINT(2, state()->workspaces[0].overflow_count);
    TEST_ASSERT_TRUE(on_screen(first));
    TEST_ASSERT_TRUE(parked(second));
    TEST_ASSERT_TRUE(parked(third));
    TEST_ASSERT_TRUE(test_focus_fixture(first));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_FOCUS, 1), first, 0));
    TEST_ASSERT_TRUE(on_screen(second));
    TEST_ASSERT_TRUE(parked(first));
    TEST_ASSERT_EQUAL_PTR(second, GetForegroundWindow());
    mora_manager_set_work_area(0, (RECT){ 0, 0, 1500, 600 });
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(3, layout()->count);
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[0].overflow_count);
    settle();
    assert_tile_interiors_do_not_overlap(first, second);
    assert_tile_interiors_do_not_overlap(second, third);
    mora_manager_set_work_area(0, MONITORS[0].work_area);
    mora_manager_tile();
    DestroyWindow(second);
    event(EVENT_OBJECT_DESTROY, second);
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    TEST_ASSERT_TRUE(on_screen(third));
    mora_manager_restore_windows();
    TEST_ASSERT_TRUE(on_screen(first));
    TEST_ASSERT_NULL(GetPropW(first, L"MoraWM.ParkedFrom"));
}

static void test_capped_window_hands_its_spare_width_to_the_neighbour(void)
{
    HWND capped = fixture(), wide = fixture();
    RECT a, b;

    SetPropW(capped, L"Test.MaxWidth", (HANDLE)250);
    TEST_ASSERT_TRUE(track(capped));
    TEST_ASSERT_TRUE(track(wide));
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    settle();
    TEST_ASSERT_TRUE(GetWindowRect(capped, &a));
    TEST_ASSERT_TRUE(GetWindowRect(wide, &b));
    (void)DwmGetWindowAttribute(capped, DWMWA_EXTENDED_FRAME_BOUNDS, &a, sizeof(a));
    (void)DwmGetWindowAttribute(wide, DWMWA_EXTENDED_FRAME_BOUNDS, &b, sizeof(b));
    /* Spare space beside the capped window goes to its neighbour. */
    TEST_ASSERT_INT_WITHIN(2, MONITORS[0].work_area.left, a.left);
    TEST_ASSERT_LESS_OR_EQUAL(250, a.right - a.left);
    TEST_ASSERT_INT_WITHIN(2, a.right, b.left);
    TEST_ASSERT_INT_WITHIN(2, MONITORS[0].work_area.right, b.right);
    assert_tile_interiors_do_not_overlap(capped, wide);
}

static void test_unreported_minimum_is_learned_after_placement_settles(void)
{
    HWND first = fixture(), second = fixture();

    SetPropW(first, L"Test.EnforcedWidth", (HANDLE)500);
    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    settle();
    TEST_ASSERT_TRUE(mora_manager_verify_layout());
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    TEST_ASSERT_TRUE(parked(second));
    settle();
    TEST_ASSERT_FALSE(mora_manager_verify_layout());
    TEST_ASSERT_FALSE(mora_manager_layout_pending());
    RemovePropW(first, L"Test.EnforcedWidth");
    SetWindowPos(first, NULL, 0, 0, 300, 240, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_OBJECT_LOCATIONCHANGE, first));
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
}

static void test_oversized_and_rejected_placements_have_a_stable_fallback(void)
{
    HWND first = fixture(), second = fixture();

    SetPropW(first, L"Test.MinWidth", (HANDLE)900);
    SetPropW(first, L"Test.MinHeight", (HANDLE)800);
    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    TEST_ASSERT_TRUE(state()->workspaces[0].oversized);
    TEST_ASSERT_TRUE(parked(second));
    TEST_ASSERT_TRUE(on_screen(first));
    TEST_ASSERT_TRUE(test_focus_fixture(first));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_FOCUS, 1), first, 0));
    TEST_ASSERT_TRUE(on_screen(second));
    TEST_ASSERT_TRUE(parked(first));
    SetPropW(second, L"Test.RejectMove", (HANDLE)1);
    mora_manager_set_work_area(0, (RECT){ 100, 50, 800, 650 });
    mora_manager_tile();
    settle();
    TEST_ASSERT_TRUE(mora_manager_verify_layout());
    TEST_ASSERT_TRUE(state()->windows.entries[mora_manager_find_window(second)].placement.failed);
    settle();
    TEST_ASSERT_FALSE(mora_manager_verify_layout());
    TEST_ASSERT_FALSE(mora_manager_layout_pending());
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    /* Even a window that refuses to park must not overlap the next selection. */
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_FOCUS, 1), second, 0));
    settle();
    (void)mora_manager_verify_layout();
    TEST_ASSERT_FALSE(IsWindowVisible(second));
    TEST_ASSERT_TRUE(state()->windows.entries[mora_manager_find_window(second)].overflow);
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_FOCUS, 1), first, 0));
    TEST_ASSERT_TRUE(IsWindowVisible(second));
    TEST_ASSERT_EQUAL_PTR(second, GetForegroundWindow());
}

static void test_rows_and_minimizing_a_tile_restore_overflow(void)
{
    HWND first = fixture(), second = fixture(), third = fixture();
    HWND windows[] = { first, second, third };

    for (size_t i = 0; i < _countof(windows); ++i) {
        SetPropW(windows[i], L"Test.MinHeight", (HANDLE)250);
        TEST_ASSERT_TRUE(track(windows[i]));
    }

    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(0, (mora_layout_config_t){ MORA_LAYOUT_ROWS }));
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    TEST_ASSERT_TRUE(parked(third));
    settle();
    assert_tile_interiors_do_not_overlap(first, second);
    ShowWindow(first, SW_MINIMIZE);
    event(EVENT_SYSTEM_MINIMIZESTART, first);
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[0].overflow_count);
    TEST_ASSERT_TRUE(on_screen(third));
    settle();
    assert_tile_interiors_do_not_overlap(second, third);
}

static const tracked_window_t* entry(HWND hwnd)
{
    return &state()->windows.entries[mora_manager_find_window(hwnd)];
}

static void assert_rect(RECT expected, HWND hwnd)
{
    RECT actual;

    TEST_ASSERT_TRUE(GetWindowRect(hwnd, &actual));
    TEST_ASSERT_EQUAL_INT(expected.left, actual.left);
    TEST_ASSERT_EQUAL_INT(expected.top, actual.top);
    TEST_ASSERT_EQUAL_INT(expected.right, actual.right);
    TEST_ASSERT_EQUAL_INT(expected.bottom, actual.bottom);
}

static void test_user_moved_window_floats_until_retiled(void)
{
    HWND first = fixture(), second = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_manager_tile();
    settle();
    (void)mora_manager_verify_layout();
    /* Clicking a title bar enters the move loop without moving anything. */
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZESTART, first));
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZEEND, first));
    TEST_ASSERT_FALSE(entry(first)->floating);

    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZESTART, first));
    SetWindowPos(first, NULL, 50, 60, 300, 200, SWP_NOZORDER | SWP_NOACTIVATE);
    /* Interim drag bounds neither retile nor add constraints. */
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_OBJECT_LOCATIONCHANGE, first));
    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZEEND, first));
    TEST_ASSERT_TRUE(entry(first)->floating);
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    TEST_ASSERT_EQUAL_PTR(second, layout()->entries[0].hwnd);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].floating_count);
    assert_rect((RECT){ 50, 60, 350, 260 }, first);
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(parked(first));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    assert_rect((RECT){ 50, 60, 350, 260 }, first);

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_RETILE, 0), first, 0));
    TEST_ASSERT_FALSE(entry(first)->floating);
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[0].floating_count);
}

static void test_user_maximized_tile_floats_and_moved_windows_tile_again(void)
{
    HWND first = fixture(), second = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_manager_tile();
    settle();
    (void)mora_manager_verify_layout();
    ShowWindow(first, SW_MAXIMIZE);
    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_OBJECT_LOCATIONCHANGE, first));
    TEST_ASSERT_TRUE(entry(first)->floating);
    mora_manager_tile();
    TEST_ASSERT_TRUE(IsZoomed(first));
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    TEST_ASSERT_TRUE(mora_manager_move_window_to_workspace(first, 3));
    TEST_ASSERT_FALSE(entry(first)->floating);
}

static void test_float_hotkey_centres_window_until_toggled_back(void)
{
    HWND first = fixture(), second = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_manager_tile();
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_FLOAT, 0), first, 0));
    TEST_ASSERT_TRUE(entry(first)->floating);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].floating_count);
    TEST_ASSERT_EQUAL_UINT(1, layout()->count);
    TEST_ASSERT_EQUAL_PTR(second, layout()->entries[0].hwnd);
    settle();
    assert_rect((RECT){ 117, 100, 583, 500 }, first);
    TEST_ASSERT_FALSE(mora_manager_verify_layout());
    TEST_ASSERT_TRUE(entry(first)->floating);

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_FLOAT, 0), first, 0));
    TEST_ASSERT_FALSE(entry(first)->floating);
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[0].floating_count);

    TEST_ASSERT_TRUE(mora_manager_toggle_manual(0));
    TEST_ASSERT_FALSE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_FLOAT, 0), first, 0));
    TEST_ASSERT_FALSE(entry(first)->floating);
}

static void test_close_hotkey_closes_only_managed_windows(void)
{
    HWND first = fixture(), second = fixture(), unmanaged = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_manager_tile();
    TEST_ASSERT_FALSE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_CLOSE, 0), unmanaged, 0));
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_CLOSE, 0), first, 0));
    pump();
    TEST_ASSERT_FALSE(IsWindow(first));
    TEST_ASSERT_TRUE(IsWindow(second));
    TEST_ASSERT_TRUE(IsWindow(unmanaged));
    event(EVENT_OBJECT_DESTROY, first);
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[0].window_count);
}

static void work_in(HWND hwnd)
{
    TEST_ASSERT_TRUE(test_focus_fixture(hwnd));
    event(EVENT_SYSTEM_FOREGROUND, hwnd);
}

static mora_index_t workspace_of(HWND hwnd)
{
    return entry(hwnd)->workspace_index;
}

static void test_new_window_joins_the_workspace_the_user_works_in(void)
{
    mora_index_t left = state()->active_workspace[0], right = state()->active_workspace[1];
    HWND worker = fixture();
    tracked_window_t tracked = { .hwnd = worker, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(right, &tracked));
    work_in(worker);

    HWND opened = fixture();

    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_OBJECT_SHOW, opened));
    TEST_ASSERT_EQUAL_UINT(right, workspace_of(opened));

    HWND restored = fixture();

    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_SYSTEM_MINIMIZEEND, restored));
    TEST_ASSERT_EQUAL_UINT(left, workspace_of(restored));

    TEST_ASSERT_TRUE(mora_manager_toggle_manual(right));
    HWND unmanaged = fixture();

    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_OBJECT_SHOW, unmanaged));
    TEST_ASSERT_EQUAL_UINT(left, workspace_of(unmanaged));
}

static void test_new_window_follows_focus_to_the_other_monitor(void)
{
    mora_index_t left = state()->active_workspace[0], right = state()->active_workspace[1];
    HWND on_left = fixture(), on_right = fixture();

    TEST_ASSERT_TRUE(track(on_left));
    tracked_window_t tracked = { .hwnd = on_right, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(right, &tracked));

    work_in(on_right);
    work_in(on_left);
    HWND opened = fixture();

    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_OBJECT_SHOW, opened));
    TEST_ASSERT_EQUAL_UINT(left, workspace_of(opened));

    work_in(on_right);
    HWND startup = fixture();

    TEST_ASSERT_TRUE(mora_manager_add_window(startup));
    TEST_ASSERT_EQUAL_UINT(left, workspace_of(startup));
}

static void test_manual_mode_keeps_every_position_until_retiled(void)
{
    HWND first = fixture(), second = fixture(), third = fixture();
    HWND windows[] = { first, second, third };

    for (size_t i = 0; i < _countof(windows); ++i) {
        SetPropW(windows[i], L"Test.MinWidth", (HANDLE)450);
        TEST_ASSERT_TRUE(track(windows[i]));
    }

    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(2, state()->workspaces[0].overflow_count);
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_MANUAL, 0), first, 0));
    TEST_ASSERT_TRUE(state()->workspaces[0].manual);
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[0].overflow_count);
    TEST_ASSERT_EQUAL_UINT(0, layout()->count);
    TEST_ASSERT_TRUE(on_screen(second));
    TEST_ASSERT_TRUE(on_screen(third));

    SetWindowPos(first, NULL, 10, 20, 460, 210, SWP_NOZORDER | SWP_NOACTIVATE);
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZEEND, first));
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_OBJECT_LOCATIONCHANGE, first));
    HWND incoming = fixture();
    RECT incoming_rect;

    GetWindowRect(incoming, &incoming_rect);
    event(EVENT_OBJECT_SHOW, incoming);
    mora_manager_set_work_area(0, (RECT){ 0, 0, 1500, 600 });
    mora_manager_tile();
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 2));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 0));
    assert_rect((RECT){ 10, 20, 470, 230 }, first);
    assert_rect(incoming_rect, incoming);

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_RETILE, 0), first, 0));
    TEST_ASSERT_FALSE(state()->workspaces[0].manual);
    TEST_ASSERT_EQUAL_UINT(4, layout()->count + state()->workspaces[0].overflow_count);
    TEST_ASSERT_EQUAL_UINT(3, layout()->count);
}

static void set_fullscreen(HWND hwnd, BOOL fullscreen, RECT restore)
{
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    MONITORINFO info = { .cbSize = sizeof(info) };

    TEST_ASSERT_TRUE(GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &info));
    SetWindowLongPtrW(hwnd, GWL_STYLE, fullscreen ? style & ~(WS_CAPTION | WS_THICKFRAME) : style | WS_OVERLAPPEDWINDOW);
    RECT rect = fullscreen ? info.rcMonitor : restore;

    SetWindowPos(hwnd, NULL, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static void test_fullscreen_tile_keeps_its_slot_and_returns_to_it(void)
{
    HWND first = fixture(), second = fixture();

    TEST_ASSERT_TRUE(track(first));
    TEST_ASSERT_TRUE(track(second));
    mora_manager_tile();
    settle();
    (void)mora_manager_verify_layout();
    RECT tile;

    GetWindowRect(first, &tile);
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_OBJECT_LOCATIONCHANGE, first));

    set_fullscreen(first, TRUE, tile);
    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_OBJECT_LOCATIONCHANGE, first));
    TEST_ASSERT_TRUE(entry(first)->fullscreen);
    RECT covered;

    GetWindowRect(first, &covered);
    mora_manager_tile();
    settle();
    TEST_ASSERT_FALSE(mora_manager_verify_layout());
    assert_rect(covered, first);
    TEST_ASSERT_FALSE(entry(first)->floating);
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    TEST_ASSERT_EQUAL_UINT(0, entry(first)->placement.observed_minimum.cx);

    set_fullscreen(first, FALSE, tile);
    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_OBJECT_LOCATIONCHANGE, first));
    TEST_ASSERT_FALSE(entry(first)->fullscreen);
    mora_manager_tile();
    assert_rect(tile, first);
}

static const mora_monitor_t LEFT = { .device = L"DISPLAY1", .primary = TRUE, .work_area = { 0, 0, 700, 600 } };
static const mora_monitor_t RIGHT = { .device = L"DISPLAY2", .work_area = { 700, 0, 1400, 600 } };

static void use_named_monitors(void)
{
    const mora_monitor_t monitors[] = { LEFT, RIGHT };

    mora_manager_dispose();
    TEST_ASSERT_TRUE(mora_manager_init(monitors, 2));
}

static const mora_tiled_window_t* tile_of(HWND hwnd)
{
    for (size_t i = 0; i < layout()->count; ++i) {
        if (layout()->entries[i].hwnd == hwnd) {
            return &layout()->entries[i];
        }
    }

    TEST_FAIL_MESSAGE("Window is not tiled");
}

static void test_swapping_monitors_moves_tiles_and_manual_arrangements(void)
{
    use_named_monitors();
    HWND tiled = fixture(), arranged = fixture();

    TEST_ASSERT_TRUE(track(tiled));
    tracked_window_t window = { .hwnd = arranged, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(1, &window));
    TEST_ASSERT_TRUE(mora_manager_toggle_manual(1));
    SetWindowPos(arranged, NULL, 710, 20, 300, 200, SWP_NOZORDER | SWP_NOACTIVATE);
    mora_manager_tile();

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_SWAP_MONITOR, 1), tiled, 0));
    TEST_ASSERT_EQUAL_UINT32(1, state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(0, state()->active_workspace[1]);
    TEST_ASSERT_TRUE(state()->workspaces[1].manual);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(700, tile_of(tiled)->pos.x + 8);
    settle();
    assert_rect((RECT){ 10, 20, 310, 220 }, arranged);
    TEST_ASSERT_FALSE(mora_manager_swap_monitors(0, 0));
}

static void test_unplugged_monitor_workspaces_return_when_it_does(void)
{
    use_named_monitors();
    HWND left = fixture(), right = fixture();

    TEST_ASSERT_TRUE(track(left));
    tracked_window_t window = { .hwnd = right, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(1, &window));
    TEST_ASSERT_TRUE(mora_manager_toggle_manual(1));
    mora_manager_tile();

    TEST_ASSERT_TRUE(mora_manager_set_monitors(&LEFT, 1));
    TEST_ASSERT_EQUAL_UINT(1, state()->monitor_count);
    TEST_ASSERT_EQUAL_UINT32(0, state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(0, state()->workspaces[1].monitor_index);
    TEST_ASSERT_FALSE(state()->workspaces[1].manual);
    TEST_ASSERT_TRUE(parked(right));
    TEST_ASSERT_TRUE(on_screen(left));

    const mora_monitor_t returned[] = { RIGHT, LEFT };

    TEST_ASSERT_TRUE(mora_manager_set_monitors(returned, 2));
    TEST_ASSERT_EQUAL_UINT32(1, state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(0, state()->active_workspace[1]);
    TEST_ASSERT_FALSE(entry(right)->parked);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(700, tile_of(right)->pos.x + 8);
    TEST_ASSERT_LESS_THAN_INT(700, tile_of(left)->pos.x);

    TEST_ASSERT_TRUE(mora_manager_set_monitors(&LEFT, 1));
    TEST_ASSERT_TRUE(mora_manager_activate_workspace(0, 1));
    TEST_ASSERT_TRUE(mora_manager_set_monitors(returned, 2));
    TEST_ASSERT_EQUAL_UINT32(1, state()->active_workspace[1]);
    TEST_ASSERT_FALSE(mora_manager_set_monitors(returned, 0));
}

static void test_window_dropped_on_another_monitor_joins_its_workspace(void)
{
    use_named_monitors();
    HWND dragged = fixture(), stays = fixture();

    TEST_ASSERT_TRUE(track(dragged));
    TEST_ASSERT_TRUE(track(stays));
    mora_manager_tile();
    settle();
    (void)mora_manager_verify_layout();

    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZESTART, dragged));
    SetWindowPos(dragged, NULL, 800, 50, 300, 200, SWP_NOZORDER | SWP_NOACTIVATE);
    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZEEND, dragged));
    TEST_ASSERT_EQUAL_UINT32(1, entry(dragged)->workspace_index);
    TEST_ASSERT_FALSE(entry(dragged)->floating);
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(2, layout()->count);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(700, tile_of(dragged)->pos.x + 8);
    TEST_ASSERT_LESS_THAN_INT(700, tile_of(stays)->pos.x);
}

static void test_window_dropped_on_a_full_workspace_takes_the_tile_it_lands_on(void)
{
    use_named_monitors();
    TEST_ASSERT_TRUE(mora_manager_set_workspace_layout(1, (mora_layout_config_t){ MORA_LAYOUT_COLUMNS }));
    HWND dragged = fixture(), first = fixture(), second = fixture();
    HWND windows[] = { dragged, first, second };

    for (size_t i = 0; i < _countof(windows); ++i) {
        SetPropW(windows[i], L"Test.MinWidth", (HANDLE)300);
    }

    TEST_ASSERT_TRUE(track(dragged));
    tracked_window_t tracked = { .hwnd = first, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(1, &tracked));
    tracked.hwnd = second;
    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(1, &tracked));
    mora_manager_tile();
    settle();
    (void)mora_manager_verify_layout();
    TEST_ASSERT_EQUAL_UINT(0, state()->workspaces[1].overflow_count);
    TEST_ASSERT_LESS_THAN_INT(tile_of(second)->pos.x, tile_of(first)->pos.x);

    SetCursorPos(0, 0);
    TEST_ASSERT_FALSE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZESTART, dragged));
    SetWindowPos(dragged, NULL, 750, 50, 300, 200, SWP_NOZORDER | SWP_NOACTIVATE);
    TEST_ASSERT_TRUE(mora_manager_handle_event(EVENT_SYSTEM_MOVESIZEEND, dragged));
    TEST_ASSERT_EQUAL_UINT32(1, entry(dragged)->workspace_index);
    mora_manager_tile();
    TEST_ASSERT_EQUAL_UINT(1, state()->workspaces[1].overflow_count);
    TEST_ASSERT_TRUE(entry(first)->overflow);
    TEST_ASSERT_FALSE(entry(second)->overflow);
    TEST_ASSERT_LESS_THAN_INT(tile_of(second)->pos.x, tile_of(dragged)->pos.x);
}

static void test_window_sent_to_an_empty_workspace_takes_it_to_its_monitor(void)
{
    use_named_monitors();
    HWND right = fixture();
    tracked_window_t window = { .hwnd = right, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(1, &window));
    mora_manager_tile();

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_MOVE_WORKSPACE, 4), right, 1));
    TEST_ASSERT_EQUAL_UINT32(1, state()->workspaces[4].monitor_index);
    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 4), NULL, 0));
    TEST_ASSERT_EQUAL_UINT32(0, state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(4, state()->active_workspace[1]);

    const mora_monitor_t monitors[] = { LEFT, RIGHT };

    TEST_ASSERT_TRUE(mora_manager_activate_workspace(1, 1));
    TEST_ASSERT_TRUE(mora_manager_set_monitors(&LEFT, 1));
    TEST_ASSERT_TRUE(mora_manager_set_monitors(monitors, 2));
    TEST_ASSERT_EQUAL_UINT32(1, state()->workspaces[4].monitor_index);
}

static void test_a_hidden_workspace_with_windows_opens_on_its_own_monitor(void)
{
    use_named_monitors();
    HWND right = fixture(), stay = fixture();
    tracked_window_t window = { .hwnd = right, .tileable = TRUE };

    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(1, &window));
    window.hwnd = stay;
    TEST_ASSERT_TRUE(mora_manager_add_window_to_workspace(2, &window));
    mora_manager_tile();

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 2), right, 1));
    TEST_ASSERT_EQUAL_UINT32(2, state()->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(1, state()->active_workspace[1]);
    TEST_ASSERT_LESS_THAN_INT(700, tile_of(stay)->pos.x + 8);

    TEST_ASSERT_TRUE(mora_manager_dispatch_hotkey(hotkey(MORA_KEY_WORKSPACE, 5), right, 1));
    TEST_ASSERT_EQUAL_UINT32(5, state()->active_workspace[1]);
    TEST_ASSERT_EQUAL_UINT32(2, state()->active_workspace[0]);
}

int main(void)
{
    (void)SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
    WNDCLASSW window_class = { .lpfnWndProc = fixture_proc,
        .hInstance = GetModuleHandleW(NULL), .lpszClassName = TEST_CLASS };

    if (!RegisterClassW(&window_class)) {
        return 1;
    }

    TESTS_BEGIN();
    RUN_TEST(test_switch_preserves_context_and_only_parks_managed_windows);
    RUN_TEST(test_delayed_hide_event_does_not_remove_a_restored_window);
    RUN_TEST(test_destroyed_inactive_window_is_removed_even_with_invalid_handle);
    RUN_TEST(test_minimized_window_keeps_membership_and_stays_minimized);
    RUN_TEST(test_application_hidden_window_is_not_shown_by_switching);
    RUN_TEST(test_window_transfer_to_inactive_and_other_monitor_workspaces);
    RUN_TEST(test_workspace_switches_reuse_cached_layout_without_queries);
    RUN_TEST(test_inactive_workspace_layout_is_restored_and_exit_reveals_windows);
    RUN_TEST(test_keyboard_switch_move_and_monitor_routing);
    RUN_TEST(test_keyboard_navigation_skips_hidden_and_minimized_windows);
    RUN_TEST(test_main_layout_shows_three_and_reveals_a_focused_fourth);
    RUN_TEST(test_pick_trades_places_or_sends_to_a_workspace);
    RUN_TEST(test_pick_swap_with_an_out_of_view_window_parks_the_picked_window);
    RUN_TEST(test_keyboard_layout_and_invalid_commands);
    RUN_TEST(test_minimized_inactive_window_is_hidden_not_parked);
    RUN_TEST(test_stale_foreground_event_for_parked_window_is_ignored);
    RUN_TEST(test_recovery_undoes_what_a_killed_run_left_behind);
    RUN_TEST(test_styling_is_recorded_and_undone_on_exit);
    RUN_TEST(test_deferred_window_is_tracked_once_classified);
    RUN_TEST(test_close_and_minimize_keep_the_current_workspace_in_either_event_order);
    RUN_TEST(test_background_close_does_not_steal_focus_or_block_workspace_activation);
    RUN_TEST(test_minimum_sizes_overflow_cycle_and_restore_when_space_returns);
    RUN_TEST(test_capped_window_hands_its_spare_width_to_the_neighbour);
    RUN_TEST(test_unreported_minimum_is_learned_after_placement_settles);
    RUN_TEST(test_oversized_and_rejected_placements_have_a_stable_fallback);
    RUN_TEST(test_rows_and_minimizing_a_tile_restore_overflow);
    RUN_TEST(test_user_moved_window_floats_until_retiled);
    RUN_TEST(test_user_maximized_tile_floats_and_moved_windows_tile_again);
    RUN_TEST(test_float_hotkey_centres_window_until_toggled_back);
    RUN_TEST(test_close_hotkey_closes_only_managed_windows);
    RUN_TEST(test_new_window_joins_the_workspace_the_user_works_in);
    RUN_TEST(test_new_window_follows_focus_to_the_other_monitor);
    RUN_TEST(test_manual_mode_keeps_every_position_until_retiled);
    RUN_TEST(test_fullscreen_tile_keeps_its_slot_and_returns_to_it);
    RUN_TEST(test_swapping_monitors_moves_tiles_and_manual_arrangements);
    RUN_TEST(test_unplugged_monitor_workspaces_return_when_it_does);
    RUN_TEST(test_window_dropped_on_another_monitor_joins_its_workspace);
    RUN_TEST(test_window_dropped_on_a_full_workspace_takes_the_tile_it_lands_on);
    RUN_TEST(test_window_sent_to_an_empty_workspace_takes_it_to_its_monitor);
    RUN_TEST(test_a_hidden_workspace_with_windows_opens_on_its_own_monitor);
    int result = TESTS_END();

    UnregisterClassW(TEST_CLASS, window_class.hInstance);

    return result;
}
