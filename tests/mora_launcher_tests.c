#include <Windows.h>
#include <shlobj.h>
#include <wchar.h>
#include "mora_test.h"

static UINT hotkeys[2], hotkey_count;
static BOOL WINAPI register_hotkey(HWND receiver, int id, UINT modifiers, UINT key)
{
    if (!receiver || id != 0x2000 || key != VK_SPACE || hotkey_count >= 2) {
        return FALSE;
    }
    hotkeys[hotkey_count++] = modifiers;
    return (modifiers & MOD_CONTROL) != 0;
}

static BOOL WINAPI unregister_hotkey(HWND receiver, int id)
{
    (void)receiver;
    (void)id;
    return TRUE;
}

static PCIDLIST_ABSOLUTE expected_id;
static BOOL shell_succeeds, opened_expected;
static unsigned shell_calls;
static BOOL WINAPI open_fixture(SHELLEXECUTEINFOW* info)
{
    ++shell_calls;
    opened_expected = expected_id && ILIsEqual(expected_id, info->lpIDList);
    return shell_succeeds;
}

/* Run real launcher code; stub only global hotkeys and shell launch. */
#define RegisterHotKey register_hotkey
#define UnregisterHotKey unregister_hotkey
#define ShellExecuteExW open_fixture
#include "launcher/launcher.c"
#include "manager/internal.h"

/* Sorted by name, as the catalog loader leaves them. */
static mora_launcher_app_t apps[] = {
    { .name = L"Browser", .icon = -1 }, { .name = L"Cloud One Drive Editor", .icon = -1 },
    { .name = L"Code", .icon = -1 }, { .name = L"Codec", .icon = -1 },
    { .name = L"Codepad", .icon = -1 }, { .name = L"My Code", .icon = -1 },
    { .name = L"Unicode Viewer", .icon = -1 },
};

void setUp(void)
{
    shell_calls = 0;
    shell_succeeds = opened_expected = FALSE;
    expected_id = NULL;
    g.launch_failed = FALSE;
    g.catalog = (mora_launcher_catalog_t){ .apps = apps, .count = _countof(apps) };
    mora_launcher_set_scale(96);
    SetWindowPos(g.popup, NULL, 0, 0, MORA_LAUNCHER_WIDTH, mora_launcher_popup_height(),
        SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowTextW(g.search, L"");
    mora_launcher_filter(NULL, NULL);
}

void tearDown(void)
{
    g.open_count = 0;
    g_state = (mora_workspace_state_t){ 0 };
    ShowWindow(g.popup, SW_HIDE);
    g.composing = FALSE;
}

static void expect_row(int index, const wchar_t* expected)
{
    TEST_ASSERT_TRUE(index >= 0 && (size_t)index < g.hit_count);
    TEST_ASSERT_EQUAL_INT(MORA_LAUNCHER_ITEM_APP, (int)g.hits[index].kind);
    TEST_ASSERT_TRUE(g.hits[index].app != NULL);
    TEST_ASSERT_TRUE(wcscmp(expected, g.hits[index].app->name) == 0);
}

static void test_trims_and_ranks_exact_prefix_word_substring_then_abbreviation(void)
{
    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L"  cOdE\t"));
    TEST_ASSERT_EQUAL_INT(6, (int)g.hit_count);
    expect_row(0, L"Code");
    expect_row(1, L"Codec");
    expect_row(2, L"Codepad");
    expect_row(3, L"My Code");
    expect_row(4, L"Unicode Viewer");
    expect_row(5, L"Cloud One Drive Editor");
    TEST_ASSERT_EQUAL_INT(0, g.selected);
}

static void test_unmatched_query_clears_selection_and_enter_is_inert(void)
{
    ShowWindow(g.popup, SW_SHOWNOACTIVATE);
    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L"zyxwv"));
    TEST_ASSERT_EQUAL_INT(0, (int)g.hit_count);
    TEST_ASSERT_EQUAL_INT(-1, g.selected);
    SendMessageW(g.search, WM_KEYDOWN, VK_RETURN, 0);
    TEST_ASSERT_EQUAL_UINT(0, shell_calls);
    TEST_ASSERT_TRUE(IsWindowVisible(g.popup));
    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L" \t "));
    TEST_ASSERT_EQUAL_INT(_countof(apps), (int)g.hit_count);
    expect_row(0, L"Browser");
}

static void test_navigation_and_enter_use_the_selected_app(void)
{
    ShowWindow(g.popup, SW_SHOWNOACTIVATE);
    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L"code"));
    SendMessageW(g.search, WM_KEYDOWN, VK_UP, 0);
    TEST_ASSERT_EQUAL_INT(0, g.selected);
    SendMessageW(g.search, WM_KEYDOWN, VK_NEXT, 0);
    TEST_ASSERT_EQUAL_INT(5, g.selected);
    SendMessageW(g.search, WM_KEYDOWN, VK_PRIOR, 0);
    TEST_ASSERT_EQUAL_INT(0, g.selected);
    SendMessageW(g.search, WM_KEYDOWN, VK_DOWN, 0);
    TEST_ASSERT_EQUAL_INT(1, g.selected);
    expected_id = apps[3].id;
    SendMessageW(g.search, WM_KEYDOWN, VK_RETURN, 0);
    TEST_ASSERT_EQUAL_UINT(1, shell_calls);
    TEST_ASSERT_TRUE(opened_expected && g.launch_failed && IsWindowVisible(g.popup));
    shell_succeeds = TRUE;
    SendMessageW(g.search, WM_KEYDOWN, VK_RETURN, 0);
    TEST_ASSERT_EQUAL_UINT(2, shell_calls);
    TEST_ASSERT_TRUE(opened_expected);
    TEST_ASSERT_FALSE(IsWindowVisible(g.popup));
}

static void test_escape_waits_for_ime_composition(void)
{
    ShowWindow(g.popup, SW_SHOWNOACTIVATE);
    SendMessageW(g.search, WM_IME_STARTCOMPOSITION, 0, 0);
    SendMessageW(g.search, WM_KEYDOWN, VK_ESCAPE, 0);
    TEST_ASSERT_TRUE(IsWindowVisible(g.popup));
    SendMessageW(g.search, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(g.search, WM_KEYDOWN, VK_ESCAPE, 0);
    TEST_ASSERT_FALSE(IsWindowVisible(g.popup));
}

static void test_ctrl_backspace_deletes_a_word_instead_of_typing_a_box(void)
{
    wchar_t text[32];

    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L"visual studio"));
    SendMessageW(g.search, EM_SETSEL, 13, 13);
    BYTE keys[256];
    GetKeyboardState(keys);
    keys[VK_CONTROL] = 0x80;
    SetKeyboardState(keys);
    SendMessageW(g.search, WM_KEYDOWN, VK_BACK, 0);
    SendMessageW(g.search, WM_CHAR, 0x7f, 0);
    keys[VK_CONTROL] = 0;
    SetKeyboardState(keys);
    GetWindowTextW(g.search, text, _countof(text));
    TEST_ASSERT_TRUE(wcscmp(L"visual ", text) == 0);
}

/* Tracked out of workspace order, as windows arrive in real use. */
static HWND open_windows[3];
static tracked_window_t tracked[3];
static void track_open_windows(void)
{
    static const wchar_t* titles[] = { L"Third", L"First", L"Second" };
    static const mora_index_t workspaces[] = { 8, 0, 1 };

    for (int i = 0; i < 3; ++i) {
        if (!open_windows[i]) {
            open_windows[i] = CreateWindowExW(0, L"STATIC", titles[i], WS_POPUP, 0, 0, 1, 1, NULL, NULL, NULL, NULL);
        }
        tracked[i] = (tracked_window_t){ .hwnd = open_windows[i], .workspace_index = workspaces[i] };
    }
    g_state.windows = (window_array_t){ .entries = tracked, .count = 3, .capacity = 3 };
    mora_launcher_collect_open();
    /* The real app name is this test program; give each window its own. */
    wcscpy_s(g.open[0].app, _countof(g.open[0].app), L"Ardia");
    wcscpy_s(g.open[1].app, _countof(g.open[1].app), L"Editor");
    wcscpy_s(g.open[1].title, _countof(g.open[1].title), L"Second - Ardia codepad notes");
    mora_launcher_filter(NULL, NULL);
}

static void test_search_prefers_app_names_over_window_titles(void)
{
    track_open_windows();
    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L"ardia"));
    TEST_ASSERT_EQUAL_INT(2, (int)g.open_hits);
    TEST_ASSERT_TRUE(wcscmp(L"Ardia", g.hits[0].window->app) == 0);
    TEST_ASSERT_TRUE(wcscmp(L"Editor", g.hits[1].window->app) == 0);
    TEST_ASSERT_EQUAL_INT(0, g.selected);

    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L"codepad"));
    TEST_ASSERT_EQUAL_INT(1, (int)g.open_hits);
    expect_row(g.selected, L"Codepad");
}

static void test_a_workspace_number_lists_its_windows(void)
{
    track_open_windows();
    TEST_ASSERT_TRUE(SetWindowTextW(g.search, L"9"));
    TEST_ASSERT_EQUAL_INT(1, (int)g.open_hits);
    TEST_ASSERT_TRUE(g.hits[0].window->workspace == 8);
    TEST_ASSERT_EQUAL_INT(0, g.selected);
}

static void test_abbreviations_match_word_starts_only(void)
{
    TEST_ASSERT_EQUAL_INT(MORA_RANK_INITIALS, mora_launcher_rank(L"Visual Studio Code", L"vsc"));
    TEST_ASSERT_EQUAL_INT(MORA_RANK_NONE, mora_launcher_rank(L"Mozilla Thunderbird ESR", L"order"));
}

static void test_windows_are_named_after_their_program(void)
{
    wchar_t name[128];

    track_open_windows();
    TEST_ASSERT_TRUE(mora_launcher_window_app_name(open_windows[0], name, _countof(name)));
    TEST_ASSERT_TRUE(wcscmp(L"mora_launcher_tests", name) == 0);
}

static void test_open_windows_come_first_in_workspace_order(void)
{
    track_open_windows();
    TEST_ASSERT_EQUAL_INT(3 + _countof(apps), (int)g.hit_count);
    TEST_ASSERT_EQUAL_INT(3, (int)g.open_hits);
    TEST_ASSERT_TRUE(wcscmp(L"First", g.hits[0].window->title) == 0);
    TEST_ASSERT_TRUE(wcscmp(L"Editor", g.hits[1].window->app) == 0);
    TEST_ASSERT_TRUE(wcscmp(L"Third", g.hits[2].window->title) == 0);
    expect_row(3, L"Browser");

    /* Reload keeps the selected window. */
    mora_launcher_filter(NULL, open_windows[0]);
    TEST_ASSERT_EQUAL_INT(2, g.selected);
}

static void test_heading_between_groups_is_skipped(void)
{
    track_open_windows();
    mora_launcher_layout_t layout = mora_launcher_layout();
    POINT point = { layout.list.left + 5, layout.list.top + 3 * layout.row + 5 };

    TEST_ASSERT_EQUAL_INT(-1, mora_launcher_row_at(point));
    point.y += layout.row;
    TEST_ASSERT_EQUAL_INT(3, mora_launcher_row_at(point));

    mora_launcher_select(2);
    SendMessageW(g.search, WM_KEYDOWN, VK_DOWN, 0);
    TEST_ASSERT_EQUAL_INT(3, g.selected);

    mora_launcher_select((int)g.hit_count - 1);
    RECT last = mora_launcher_row_rect(g.selected);
    TEST_ASSERT_FALSE(IsRectEmpty(&last));
    TEST_ASSERT_TRUE(last.bottom <= layout.list.bottom);
}

static void test_scrolling_keeps_the_selection_visible(void)
{
    track_open_windows();
    g.mouse = (POINT){ -10000, -10000 };
    mora_launcher_select(0);
    mora_launcher_wheel(-WHEEL_DELTA / 4);
    TEST_ASSERT_EQUAL_INT(0, (int)g.top);
    g.wheel = 0;
    mora_launcher_wheel(-WHEEL_DELTA);
    TEST_ASSERT_TRUE(g.top > 0);
    RECT row = mora_launcher_row_rect(g.selected);
    TEST_ASSERT_FALSE(IsRectEmpty(&row));
}

static void test_hover_marks_only_the_changed_rows(void)
{
    track_open_windows();
    mora_launcher_redraw(); /* Consume the filter redraw first. */
    mora_launcher_select(2);

    RECT dirty[MORA_LAUNCHER_DIRTY_MAX];
    size_t count = g.dirty_count;
    RECT client;
    memcpy(dirty, g.dirty, count * sizeof(dirty[0]));
    GetClientRect(g.popup, &client);
    mora_launcher_layout_t layout = mora_launcher_layout();

    TEST_ASSERT_FALSE(mora_launcher_add_selection_dirty(dirty, &count, client, &layout));
    TEST_ASSERT_EQUAL_INT(2, (int)count);
    for (size_t i = 0; i < count; ++i) {
        TEST_ASSERT_TRUE(dirty[i].top >= layout.list.top);
        TEST_ASSERT_TRUE(dirty[i].bottom <= layout.list.bottom);
        TEST_ASSERT_EQUAL_INT(layout.row, dirty[i].bottom - dirty[i].top);
    }
    mora_launcher_redraw();
}

static void test_fast_hover_skips_intermediate_rows(void)
{
    track_open_windows();
    mora_launcher_redraw();
    mora_launcher_select(1);
    mora_launcher_select(2);
    mora_launcher_select(1);
    mora_launcher_select(2);

    RECT dirty[MORA_LAUNCHER_DIRTY_MAX];
    size_t count = g.dirty_count;
    RECT client;
    memcpy(dirty, g.dirty, count * sizeof(dirty[0]));
    GetClientRect(g.popup, &client);
    mora_launcher_layout_t layout = mora_launcher_layout();

    TEST_ASSERT_FALSE(mora_launcher_add_selection_dirty(dirty, &count, client, &layout));
    TEST_ASSERT_EQUAL_INT(2, (int)count);
    for (size_t i = 0; i < count; ++i) {
        int item = i ? 2 : 0;

        TEST_ASSERT_EQUAL_INT(layout.list.top + (int)mora_launcher_line_of(item) * layout.row,
            dirty[i].top);
    }
    mora_launcher_redraw();
    TEST_ASSERT_EQUAL_INT(2, g.painted_selected);
}

static void test_highlight_and_text_never_thin_the_panel(void)
{
    track_open_windows();
    mora_launcher_invalidate(NULL);
    mora_launcher_redraw();
    mora_launcher_select(4);
    mora_launcher_redraw();

    unsigned transparent = 0;

    for (int y = 0; y < g.canvas.height; ++y) {
        for (int x = 0; x < g.canvas.width; ++x) {
            transparent += g.canvas.pixels[y * g.canvas.width + x] >> 24 != 255;
        }
    }
    TEST_ASSERT_EQUAL_UINT(0, transparent);
}

static void test_fallback_hotkey_is_registered_after_primary_is_refused(void)
{
    TEST_ASSERT_EQUAL_UINT(2, hotkey_count);
    TEST_ASSERT_EQUAL_UINT(MOD_ALT | MOD_NOREPEAT, hotkeys[0]);
    TEST_ASSERT_EQUAL_UINT(MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, hotkeys[1]);
}

static void test_web_links_are_recognised(void)
{
    TEST_ASSERT_TRUE(mora_launcher_is_web_link(L"https://nodejs.org/"));
    TEST_ASSERT_TRUE(mora_launcher_is_web_link(L"{7C5A40EF}\\Windows Kits\\10\\Shortcuts\\DesktopAppsSamples.URL"));
    TEST_ASSERT_FALSE(mora_launcher_is_web_link(L"{6D809377}\\7-Zip\\7zFM.exe"));
    TEST_ASSERT_FALSE(mora_launcher_is_web_link(L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"));
    TEST_ASSERT_FALSE(mora_launcher_is_web_link(L"url"));
}

static void test_uninstallers_documents_and_folders_are_clutter(void)
{
    TEST_ASSERT_TRUE(mora_launcher_is_clutter(L"Uninstall Node.js", L"Microsoft.AutoGenerated.{6484DB21}"));
    TEST_ASSERT_TRUE(mora_launcher_is_clutter(L"Python 3.12 Module Docs (64-bit)", NULL));
    TEST_ASSERT_TRUE(mora_launcher_is_clutter(L"Git Release Notes", L"{6D809377}\\Git\\ReleaseNotes.html"));
    TEST_ASSERT_TRUE(mora_launcher_is_clutter(L"Edit CPU-Z Config File", L"{6D809377}\\CPUID\\CPU-Z\\cpuz.ini"));
    TEST_ASSERT_TRUE(mora_launcher_is_clutter(L"Database directory", L"{6D809377}\\MariaDB 12.0\\data"));

    TEST_ASSERT_FALSE(mora_launcher_is_clutter(L"7-Zip File Manager", L"{6D809377}\\7-Zip\\7zFM.exe"));
    TEST_ASSERT_FALSE(mora_launcher_is_clutter(L"Services", L"{1AC14E77}\\services.msc"));
    TEST_ASSERT_FALSE(mora_launcher_is_clutter(L"Calculator", L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App"));
    TEST_ASSERT_FALSE(mora_launcher_is_clutter(L"Helium", L"Helium.RTZCVXVXLZWGXKH6XXPPTE6UCA"));
    TEST_ASSERT_FALSE(mora_launcher_is_clutter(L"Python 3.12 (64-bit)", NULL));
}

int main(void)
{
    mora_launcher_init(GetModuleHandleW(NULL), HWND_MESSAGE);
    if (!g.popup || !g.search) {
        return 1;
    }
    /* Only the selected fixture needs a genuine, cloneable shell identifier. */
    if (FAILED(SHGetKnownFolderIDList(&FOLDERID_Windows, 0, NULL, &apps[3].id))) {
        return 1;
    }
    TESTS_BEGIN();
    RUN_TEST(test_trims_and_ranks_exact_prefix_word_substring_then_abbreviation);
    RUN_TEST(test_unmatched_query_clears_selection_and_enter_is_inert);
    RUN_TEST(test_navigation_and_enter_use_the_selected_app);
    RUN_TEST(test_escape_waits_for_ime_composition);
    RUN_TEST(test_ctrl_backspace_deletes_a_word_instead_of_typing_a_box);
    RUN_TEST(test_search_prefers_app_names_over_window_titles);
    RUN_TEST(test_a_workspace_number_lists_its_windows);
    RUN_TEST(test_abbreviations_match_word_starts_only);
    RUN_TEST(test_windows_are_named_after_their_program);
    RUN_TEST(test_open_windows_come_first_in_workspace_order);
    RUN_TEST(test_heading_between_groups_is_skipped);
    RUN_TEST(test_scrolling_keeps_the_selection_visible);
    RUN_TEST(test_hover_marks_only_the_changed_rows);
    RUN_TEST(test_fast_hover_skips_intermediate_rows);
    RUN_TEST(test_highlight_and_text_never_thin_the_panel);
    RUN_TEST(test_fallback_hotkey_is_registered_after_primary_is_refused);
    RUN_TEST(test_web_links_are_recognised);
    RUN_TEST(test_uninstallers_documents_and_folders_are_clutter);
    CoTaskMemFree(apps[3].id);
    g.catalog = (mora_launcher_catalog_t){ 0 };
    mora_launcher_dispose();
    return TESTS_END();
}
