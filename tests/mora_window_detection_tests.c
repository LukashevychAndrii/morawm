#include "detection/window_detection.h"
#include "mora_test.h"

void setUp(void) {}
void tearDown(void) {}

static mora_window_snapshot_t mora_test_candidate(void)
{
    return (mora_window_snapshot_t){
        .is_visible = TRUE,
        .is_hung = FALSE,
        .is_minimized = FALSE,
        .is_system_window = FALSE,
        .is_class_blacklisted = FALSE,
        .is_process_blacklisted = FALSE,
        .is_root_window = TRUE,
        .has_visible_owner = FALSE,
        .is_cloaked = FALSE,
        .is_core_window = FALSE,
        .is_on_current_desktop = TRUE,
        .has_rect = TRUE,
        .style = WS_OVERLAPPEDWINDOW,
        .ex_style = 0,
        .rect = { 0, 0, 800, 600 },
    };
}

static void mora_assert_filter(mora_window_snapshot_t snapshot, mora_window_filter_result_t expected)
{
    TEST_ASSERT_EQUAL_INT(expected, mora_window_filter_snapshot(&snapshot));
}

static void test_accepts_normal_overlapped_window(void)
{
    mora_assert_filter(mora_test_candidate(), MORA_WINDOW_FILTER_ACCEPTED);
}

static void test_rejects_invisible_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_visible = FALSE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_NOT_VISIBLE);
}

static void test_rejects_hung_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_hung = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_HUNG);
}

static void test_rejects_minimized_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_minimized = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_MINIMIZED);
}

static void test_rejects_tool_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.ex_style = WS_EX_TOOLWINDOW;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_TOOL);
}

static void test_rejects_noactivate_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.ex_style = WS_EX_NOACTIVATE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_NOACTIVATE);
}

static void test_rejects_non_root_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_root_window = FALSE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_NON_ROOT);
}

static void test_rejects_child_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.style = WS_CHILD | WS_VISIBLE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_CHILD);
}

static void test_rejects_menu_like_popups(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.style = WS_POPUP | WS_VISIBLE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_POPUP);
}

static void test_accepts_framed_caption_popups(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.style = WS_POPUP | WS_VISIBLE | WS_THICKFRAME | WS_CAPTION;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_ACCEPTED);
}

static void test_accepts_framed_minmax_popups(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.style = WS_POPUP | WS_VISIBLE | WS_THICKFRAME | WS_MINIMIZEBOX;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_ACCEPTED);
}

static void test_rejects_owned_secondary_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.has_visible_owner = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_OWNED);
}

static void test_accepts_appwindow_owned_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.has_visible_owner = TRUE;
    snapshot.ex_style = WS_EX_APPWINDOW;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_ACCEPTED);
}

static void test_rejects_cloaked_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_cloaked = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_CLOAKED);
}

static void test_rejects_empty_rects(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.rect.right = 0;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_EMPTY_RECT);
}

static void test_rejects_other_desktop_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_on_current_desktop = FALSE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_OTHER_DESKTOP);
}

static void test_rejects_blacklisted_processes(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_process_blacklisted = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_PROCESS_BLACKLISTED);
}

static void test_unresolved_uwp_host_is_pending(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_process_pending = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_UWP_PENDING);
    snapshot.is_process_blacklisted = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_PROCESS_BLACKLISTED);
}

static void test_rejects_elevated_windows(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_elevated = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_ELEVATED);
    snapshot.is_process_pending = TRUE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_ELEVATED);
}

static void test_class_and_process_denylists(void)
{
    TEST_ASSERT_TRUE(mora_is_class_name_blacklisted(L"Shell_TrayWnd"));
    TEST_ASSERT_TRUE(mora_is_class_name_blacklisted(L"Chrome_RenderWidgetHostHWND"));
    TEST_ASSERT_FALSE(mora_is_class_name_blacklisted(L"Windows.UI.Core.CoreWindow"));
    TEST_ASSERT_FALSE(mora_is_class_name_blacklisted(L"Chrome_WidgetWin_1"));
    TEST_ASSERT_TRUE(mora_is_process_path_blacklisted(L"C:\\WINDOWS\\SYSTEMAPPS\\SHELL.EXE"));
    TEST_ASSERT_TRUE(mora_is_process_path_blacklisted(L"C:\\WINDOWS\\SEARCHUI.EXE"));
    TEST_ASSERT_TRUE(mora_is_process_path_blacklisted(L"C:\\WINDOWS\\SYSTEM32\\TEXTINPUTHOST.EXE"));
    TEST_ASSERT_FALSE(mora_is_process_path_blacklisted(L"C:\\PROGRAM FILES\\APP\\APP.EXE"));
}

static void test_accepts_uwp_core_window_popups(void)
{
    mora_window_snapshot_t snapshot = mora_test_candidate();

    snapshot.is_core_window = TRUE;
    snapshot.style = WS_POPUP | WS_VISIBLE;
    mora_assert_filter(snapshot, MORA_WINDOW_FILTER_ACCEPTED);
}

int main(void)
{
    TESTS_BEGIN();
    RUN_TEST(test_accepts_normal_overlapped_window);
    RUN_TEST(test_rejects_invisible_windows);
    RUN_TEST(test_rejects_hung_windows);
    RUN_TEST(test_rejects_minimized_windows);
    RUN_TEST(test_rejects_tool_windows);
    RUN_TEST(test_rejects_noactivate_windows);
    RUN_TEST(test_rejects_non_root_windows);
    RUN_TEST(test_rejects_child_windows);
    RUN_TEST(test_rejects_menu_like_popups);
    RUN_TEST(test_accepts_framed_caption_popups);
    RUN_TEST(test_accepts_framed_minmax_popups);
    RUN_TEST(test_rejects_owned_secondary_windows);
    RUN_TEST(test_accepts_appwindow_owned_windows);
    RUN_TEST(test_rejects_cloaked_windows);
    RUN_TEST(test_rejects_empty_rects);
    RUN_TEST(test_rejects_other_desktop_windows);
    RUN_TEST(test_rejects_blacklisted_processes);
    RUN_TEST(test_unresolved_uwp_host_is_pending);
    RUN_TEST(test_rejects_elevated_windows);
    RUN_TEST(test_class_and_process_denylists);
    RUN_TEST(test_accepts_uwp_core_window_popups);

    return TESTS_END();
}
