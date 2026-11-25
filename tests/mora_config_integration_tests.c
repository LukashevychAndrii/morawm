#include <share.h>
#include <shellscalingapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "config/internal.h"
#include "manager/manager.h"
#include "mora_test.h"

static const wchar_t CLASS_NAME[] = L"MORA_CONFIG_TEST";
static const wchar_t* CONFIG_PATH = L"mora_config_integration_test.conf";
static const wchar_t* FIXTURE_PATH = L"mora_config_fixture.exe";

static HWND fixture_window;

static LRESULT CALLBACK fixture_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);

        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL is_fixture_window(HWND hwnd)
{
    wchar_t class_name[64];

    GetClassNameW(hwnd, class_name, _countof(class_name));

    if (wcscmp(class_name, CLASS_NAME) != 0) {
        return FALSE;
    }

    return GetAncestor(hwnd, GA_ROOT) == hwnd && IsWindowVisible(hwnd);
}

static BOOL CALLBACK find_fixture(HWND hwnd, LPARAM parameter)
{
    (void)parameter;

    if (!is_fixture_window(hwnd)) {
        return TRUE;
    }

    fixture_window = hwnd;

    return FALSE;
}

static BOOL CALLBACK count_fixture(HWND hwnd, LPARAM parameter)
{
    if (!is_fixture_window(hwnd)) {
        return TRUE;
    }

    ++*(int*)parameter;

    return TRUE;
}

static int fixture_count(void)
{
    int count = 0;

    EnumWindows(count_fixture, (LPARAM)&count);

    return count;
}

void setUp(void)
{
    fixture_window = NULL;
    mora_manager_dispose();
    mora_config_dispose();
    (void)DeleteFileW(CONFIG_PATH);
    mora_monitor_t monitor = { .work_area = { 0, 0, 800, 600 } };

    TEST_ASSERT_TRUE(mora_manager_init(&monitor, 1));
}

void tearDown(void)
{
    for (int attempt = 0; attempt < 8; ++attempt) {
        fixture_window = NULL;
        EnumWindows(find_fixture, 0);

        if (!fixture_window) {
            break;
        }

        DWORD pid = 0;

        GetWindowThreadProcessId(fixture_window, &pid);
        HANDLE process = pid ? OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid) : NULL;

        PostMessageW(fixture_window, WM_CLOSE, 0, 0);

        if (process) {
            if (WaitForSingleObject(process, 2000) == WAIT_TIMEOUT) {
                TerminateProcess(process, 1); /* Only a fixture this suite launched. */
                WaitForSingleObject(process, 1000);
            }

            CloseHandle(process);
        }

        fixture_window = NULL;
    }

    mora_config_dispose();
    mora_manager_dispose();
    (void)DeleteFileW(CONFIG_PATH);
    (void)DeleteFileW(FIXTURE_PATH);
}

static const wchar_t* fixture_copy(void)
{
    wchar_t self[MAX_PATH];

    TEST_ASSERT_TRUE(GetModuleFileNameW(NULL, self, _countof(self)) > 0);
    TEST_ASSERT_TRUE(CopyFileW(self, FIXTURE_PATH, FALSE));

    return FIXTURE_PATH;
}

static void write_config(const wchar_t* text)
{
    FILE* file = _wfsopen(CONFIG_PATH, L"wb", _SH_DENYNO);

    TEST_ASSERT_NOT_NULL(file);
    const char bom[] = "\xFF\xFE";

    TEST_ASSERT_EQUAL_size_t(sizeof(bom) - 1, fwrite(bom, 1, sizeof(bom) - 1, file));
    TEST_ASSERT_EQUAL_size_t(wcslen(text), fwrite(text, sizeof(wchar_t), wcslen(text), file));
    fclose(file);
}

static void run_fixture(const wchar_t* path, DWORD* pid)
{
    wchar_t command[2 * MAX_PATH];

    TEST_ASSERT_GREATER_THAN_INT(0, swprintf_s(command, _countof(command),
        L"\"%ls\" --fixture", path));
    TEST_ASSERT_TRUE(mora_config_spawn(command, pid));
}

static HWND wait_for_fixture(void)
{
    ULONGLONG until = GetTickCount64() + 10000;

    do {
        EnumWindows(find_fixture, 0);
        Sleep(10);
    } while (!fixture_window && GetTickCount64() < until);
    TEST_ASSERT_NOT_NULL(fixture_window);

    return fixture_window;
}

static HWND launch_fixture(void)
{
    mora_config_launch();

    return wait_for_fixture();
}

static mora_index_t workspace_of(HWND hwnd)
{
    mora_index_t index = mora_manager_find_window(hwnd);

    TEST_ASSERT_NOT_EQUAL(MORA_INVALID_INDEX, index);

    return mora_manager_state()->windows.entries[index].workspace_index;
}

static void test_launched_windows_open_in_the_configured_workspace(void)
{
    const wchar_t* path = fixture_copy();
    wchar_t text[2 * MAX_PATH];

    TEST_ASSERT_GREATER_THAN_INT(0, swprintf_s(text, _countof(text),
        L"exec \"%ls\" --fixture workspace 3\n", path));
    write_config(text);

    mora_config_load_path(CONFIG_PATH);
    HWND hwnd = launch_fixture();

    TEST_ASSERT_TRUE(mora_manager_add_window(hwnd));
    TEST_ASSERT_EQUAL_UINT32(2, workspace_of(hwnd));
}

static void test_a_launch_rule_without_a_target_keeps_the_default_workspace(void)
{
    const wchar_t* path = fixture_copy();
    wchar_t text[2 * MAX_PATH];

    TEST_ASSERT_GREATER_THAN_INT(0, swprintf_s(text, _countof(text), L"exec \"%ls\" --fixture\n", path));
    write_config(text);

    mora_config_load_path(CONFIG_PATH);
    HWND hwnd = launch_fixture();

    TEST_ASSERT_TRUE(mora_manager_add_window(hwnd));
    TEST_ASSERT_EQUAL_UINT32(0, workspace_of(hwnd));
}

static void test_a_running_program_is_moved_instead_of_started_again(void)
{
    const wchar_t* path = fixture_copy();

    DWORD pid = 0;

    run_fixture(path, &pid);
    HWND hwnd = wait_for_fixture();

    TEST_ASSERT_TRUE(mora_manager_add_window(hwnd));
    TEST_ASSERT_EQUAL_UINT32(0, workspace_of(hwnd));

    wchar_t text[2 * MAX_PATH];

    TEST_ASSERT_GREATER_THAN_INT(0, swprintf_s(text, _countof(text),
        L"exec \"%ls\" --fixture workspace 3\n", path));
    write_config(text);

    mora_config_load_path(CONFIG_PATH);
    mora_config_launch();

    TEST_ASSERT_EQUAL_UINT32(2, workspace_of(hwnd));
    TEST_ASSERT_EQUAL_INT(1, fixture_count());
}

static void test_running_pids_find_a_program_by_its_executable_name(void)
{
    wchar_t path[MAX_PATH];

    TEST_ASSERT_TRUE(GetModuleFileNameW(NULL, path, _countof(path)) > 0);

    DWORD pids[16];
    wchar_t command[2 * MAX_PATH];

    TEST_ASSERT_GREATER_THAN_INT(0, swprintf_s(command, _countof(command),
        L"\"%ls\" --fixture", path));
    size_t count = mora_config_running_pids(command, pids, _countof(pids));

    TEST_ASSERT_TRUE(count > 0);
    BOOL includes_self = FALSE;

    for (size_t i = 0; i < count; ++i) {
        includes_self = includes_self || pids[i] == GetCurrentProcessId();
    }

    TEST_ASSERT_TRUE(includes_self);

    TEST_ASSERT_TRUE(mora_config_running_pids(L"mora_config_integration_tests", pids,
        _countof(pids)) > 0);
    TEST_ASSERT_EQUAL_size_t(0, mora_config_running_pids(
        L"\"C:\\nonexistent\\no_such_mora_program.exe\"", pids, _countof(pids)));
}

int main(int argc, char** argv)
{
    (void)SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);

    if (argc > 1 && strcmp(argv[1], "--fixture") == 0) {
        FreeConsole();
        WNDCLASSW cls = { .lpfnWndProc = fixture_proc, .hInstance = GetModuleHandleW(NULL),
            .lpszClassName = CLASS_NAME };

        if (!RegisterClassW(&cls)) {
            return 1;
        }

        HWND hwnd = CreateWindowExW(0, CLASS_NAME, L"MORA config fixture", WS_OVERLAPPEDWINDOW,
            70, 70, 320, 240, NULL, NULL, cls.hInstance, NULL);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        MSG msg;

        while (GetMessageW(&msg, NULL, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        return 0;
    }

    TESTS_BEGIN();
    RUN_TEST(test_launched_windows_open_in_the_configured_workspace);
    RUN_TEST(test_a_launch_rule_without_a_target_keeps_the_default_workspace);
    RUN_TEST(test_a_running_program_is_moved_instead_of_started_again);
    RUN_TEST(test_running_pids_find_a_program_by_its_executable_name);

    return TESTS_END();
}
