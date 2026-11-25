#include <share.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "config/internal.h"
#include "manager/manager.h"
#include "mora_test.h"

static const wchar_t* CONFIG_PATH = L"mora_config_test.conf";
static mora_config_t config;

void setUp(void)
{
    config = (mora_config_t){ 0 };
    mora_manager_dispose();
    (void)DeleteFileW(CONFIG_PATH);
}

void tearDown(void)
{
    mora_config_free(&config);
    mora_manager_dispose();
    (void)DeleteFileW(CONFIG_PATH);
}

static void assert_wide(const wchar_t* expected, const wchar_t* actual)
{
    TEST_ASSERT_NOT_NULL(actual);
    TEST_ASSERT_TRUE_MESSAGE(wcscmp(expected, actual) == 0, "wide strings differ");
}

static void write_bytes(const void* bytes, size_t size)
{
    FILE* file = _wfsopen(CONFIG_PATH, L"wb", _SH_DENYNO);

    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_size_t(size, fwrite(bytes, 1, size, file));
    fclose(file);
}

static void test_parse_collects_placements_and_launches(void)
{
    mora_config_parse(L"# the startup file\n"
        L"workspace 2 monitor 1\n"
        L"\n"
        L"exec firefox.exe workspace 2\n"
        L"exec \"C:\\Program Files\\App\\app.exe\" --flag monitor 2\n", &config);

    TEST_ASSERT_EQUAL_size_t(1, config.placement_count);
    TEST_ASSERT_EQUAL_UINT32(1, config.placements[0].workspace);
    TEST_ASSERT_EQUAL_UINT32(0, config.placements[0].monitor);
    TEST_ASSERT_EQUAL_size_t(2, config.launch_count);
    assert_wide(L"firefox.exe", config.launches[0].command);
    TEST_ASSERT_EQUAL_UINT32(1, config.launches[0].placement.workspace);
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, config.launches[0].placement.monitor);
    assert_wide(L"\"C:\\Program Files\\App\\app.exe\" --flag", config.launches[1].command);
    TEST_ASSERT_EQUAL_UINT32(MORA_INVALID_INDEX, config.launches[1].placement.workspace);
    TEST_ASSERT_EQUAL_UINT32(1, config.launches[1].placement.monitor);
    TEST_ASSERT_FALSE(config.launches[0].launched);
}

static void test_parse_accepts_case_comments_and_crlf(void)
{
    mora_config_parse(L"  WORKSPACE 3 MONITOR 2  # second monitor\r\n"
        L"\tExec  notepad.exe  # note\r\n", &config);
    TEST_ASSERT_EQUAL_size_t(1, config.placement_count);
    TEST_ASSERT_EQUAL_UINT32(2, config.placements[0].workspace);
    TEST_ASSERT_EQUAL_UINT32(1, config.placements[0].monitor);
    TEST_ASSERT_EQUAL_size_t(1, config.launch_count);
    assert_wide(L"notepad.exe", config.launches[0].command);
}

static void test_parse_clauses_come_after_the_command_in_any_order(void)
{
    mora_config_parse(L"exec cmd.exe /c dir monitor 2 workspace 3\n", &config);
    TEST_ASSERT_EQUAL_size_t(1, config.launch_count);
    TEST_ASSERT_EQUAL_UINT32(2, config.launches[0].placement.workspace);
    TEST_ASSERT_EQUAL_UINT32(1, config.launches[0].placement.monitor);
    assert_wide(L"cmd.exe /c dir", config.launches[0].command);
}

static void test_parse_keeps_a_hash_inside_a_command(void)
{
    mora_config_parse(L"exec chrome.exe https://x.test/#/room\n", &config);
    TEST_ASSERT_EQUAL_size_t(1, config.launch_count);
    assert_wide(L"chrome.exe https://x.test/#/room", config.launches[0].command);
}

static void test_parse_rejects_bad_lines_and_continues(void)
{
    mora_config_parse(L"blah blah\n"
        L"workspace 0 monitor 1\n"
        L"workspace 1\n"
        L"workspace x monitor 1\n"
        L"workspace 1 monitor z\n"
        L"workspace 1 monitor 1 extra\n"
        L"exec\n"
        L"exec monitor 2\n"
        L"exec cmd.exe workspace 1 workspace 2\n"
        L"exec cmd.exe monitor 0\n"
        L"workspace 5 monitor 2\n", &config);
    TEST_ASSERT_EQUAL_size_t(1, config.placement_count);
    TEST_ASSERT_EQUAL_UINT32(4, config.placements[0].workspace);
    TEST_ASSERT_EQUAL_UINT32(1, config.placements[0].monitor);
    TEST_ASSERT_EQUAL_size_t(0, config.launch_count);
}

static void test_parse_rejects_an_overlong_command(void)
{
    wchar_t line[1150] = L"exec ";

    for (size_t i = 5; i < _countof(line) - 1; ++i) {
        line[i] = L'a';
    }

    line[_countof(line) - 1] = L'\0';
    mora_config_parse(line, &config);
    TEST_ASSERT_EQUAL_size_t(0, config.launch_count);
}

static void test_file_decodes_utf8_utf8_bom_and_utf16le(void)
{
    const char utf8[] = "workspace 2 monitor 1\n";

    write_bytes(utf8, sizeof(utf8) - 1);
    wchar_t* text = mora_config_read_file(CONFIG_PATH);

    assert_wide(L"workspace 2 monitor 1\n", text);
    free(text);

    const char with_bom[] = "\xEF\xBB\xBF" "exec caf\xC3\xA9.exe\n";

    write_bytes(with_bom, sizeof(with_bom) - 1);
    text = mora_config_read_file(CONFIG_PATH);
    assert_wide(L"exec caf\x00E9.exe\n", text);
    free(text);

    const wchar_t content[] = L"workspace 4 monitor 1\n";
    char utf16le[2 + sizeof(content)];
    const unsigned char bom[] = { 0xFF, 0xFE };

    memcpy(utf16le, bom, sizeof(bom));
    memcpy(utf16le + 2, content, sizeof(content) - sizeof(wchar_t));
    write_bytes(utf16le, 2 + sizeof(content) - sizeof(wchar_t));
    text = mora_config_read_file(CONFIG_PATH);
    assert_wide(content, text);
    free(text);
}

static void test_file_missing_or_empty_returns_text_or_null(void)
{
    TEST_ASSERT_NULL(mora_config_read_file(CONFIG_PATH));

    write_bytes("", 0);
    wchar_t* text = mora_config_read_file(CONFIG_PATH);

    assert_wide(L"", text);
    free(text);
}

static void test_load_path_reads_the_file_and_logs_nothing_lost(void)
{
    FILE* file = _wfsopen(CONFIG_PATH, L"wb", _SH_DENYNO);

    TEST_ASSERT_NOT_NULL(file);
    const char content[] = "workspace 2 monitor 1\nexec notepad.exe workspace 3\n";

    TEST_ASSERT_EQUAL_size_t(sizeof(content) - 1, fwrite(content, 1, sizeof(content) - 1, file));
    fclose(file);

    mora_config_load_path(CONFIG_PATH);
    /* Rules live in the module; test their applied effect. */
    static const mora_monitor_t monitors[2] = {
        { .work_area = { 0, 0, 800, 600 } },
        { .work_area = { 800, 0, 1600, 600 } },
    };
    TEST_ASSERT_TRUE(mora_manager_init(monitors, 2));
    mora_config_apply_workspaces();
    const mora_workspace_state_t* state = mora_manager_state();

    TEST_ASSERT_EQUAL_UINT32(1, state->active_workspace[0]);
    mora_config_dispose();
}

static void test_configure_workspace_places_swaps_and_refuses(void)
{
    static const mora_monitor_t monitors[2] = {
        { .work_area = { 0, 0, 800, 600 } },
        { .work_area = { 800, 0, 1600, 600 } },
    };
    TEST_ASSERT_TRUE(mora_manager_init(monitors, 2));
    const mora_workspace_state_t* state = mora_manager_state();

    TEST_ASSERT_TRUE(mora_manager_configure_workspace(5, 1));
    TEST_ASSERT_EQUAL_UINT32(5, state->active_workspace[1]);
    TEST_ASSERT_EQUAL_UINT32(1, state->workspaces[5].monitor_index);
    TEST_ASSERT_FALSE(mora_workspace_is_active(state, 1));

    TEST_ASSERT_TRUE(mora_manager_configure_workspace(0, 1));
    TEST_ASSERT_EQUAL_UINT32(0, state->active_workspace[1]);
    TEST_ASSERT_EQUAL_UINT32(5, state->active_workspace[0]);
    TEST_ASSERT_EQUAL_UINT32(1, state->workspaces[0].monitor_index);
    TEST_ASSERT_EQUAL_UINT32(0, state->workspaces[5].monitor_index);

    TEST_ASSERT_FALSE(mora_manager_configure_workspace(0, 2));
    TEST_ASSERT_FALSE(mora_manager_configure_workspace(9, 0));
}

int main(void)
{
    TESTS_BEGIN();
    RUN_TEST(test_parse_collects_placements_and_launches);
    RUN_TEST(test_parse_accepts_case_comments_and_crlf);
    RUN_TEST(test_parse_clauses_come_after_the_command_in_any_order);
    RUN_TEST(test_parse_keeps_a_hash_inside_a_command);
    RUN_TEST(test_parse_rejects_bad_lines_and_continues);
    RUN_TEST(test_parse_rejects_an_overlong_command);
    RUN_TEST(test_file_decodes_utf8_utf8_bom_and_utf16le);
    RUN_TEST(test_file_missing_or_empty_returns_text_or_null);
    RUN_TEST(test_load_path_reads_the_file_and_logs_nothing_lost);
    RUN_TEST(test_configure_workspace_places_swaps_and_refuses);

    return TESTS_END();
}
