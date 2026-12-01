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
    mora_launcher_filter(NULL);
}

void tearDown(void)
{
    ShowWindow(g.popup, SW_HIDE);
    g.composing = FALSE;
}

static void expect_row(int index, const wchar_t* expected)
{
    TEST_ASSERT_TRUE(index >= 0 && (size_t)index < g.hit_count);
    TEST_ASSERT_TRUE(wcscmp(expected, g.hits[index]->name) == 0);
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
    RUN_TEST(test_fallback_hotkey_is_registered_after_primary_is_refused);
    RUN_TEST(test_web_links_are_recognised);
    RUN_TEST(test_uninstallers_documents_and_folders_are_clutter);
    CoTaskMemFree(apps[3].id);
    g.catalog = (mora_launcher_catalog_t){ 0 };
    mora_launcher_dispose();
    return TESTS_END();
}
