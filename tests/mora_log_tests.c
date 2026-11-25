#include <share.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "log/log.h"
#include "mora_test.h"

static const wchar_t LOG_PATH[] = L"mora_log_test.log";
static const wchar_t OLD_PATH[] = L"mora_log_test.log.old";

void setUp(void)
{
    (void)DeleteFileW(LOG_PATH);
    (void)DeleteFileW(OLD_PATH);
}

void tearDown(void)
{
    mora_log_close();
    (void)DeleteFileW(LOG_PATH);
    (void)DeleteFileW(OLD_PATH);
}

static size_t mora_read(const wchar_t* path, char* out, size_t capacity)
{
    out[0] = '\0';
    FILE* file = _wfsopen(path, L"rb", _SH_DENYNO);

    TEST_ASSERT_NOT_NULL(file);

    size_t read = fread(out, 1, capacity - 1, file);

    out[read] = '\0';
    fclose(file);

    return read;
}

static void test_logging_while_closed_does_nothing(void)
{
    TEST_ASSERT_TRUE(mora_log_open_path(LOG_PATH, MORA_LOG_LIMIT));
    mora_log(L"before close");
    mora_log_close();
    char before[256], after[256];
    size_t size = mora_read(LOG_PATH, before, sizeof(before));

    TEST_ASSERT_NOT_NULL(strstr(before, "before close"));
    mora_log(L"after close");
    TEST_ASSERT_EQUAL_size_t(size, mora_read(LOG_PATH, after, sizeof(after)));
    TEST_ASSERT_EQUAL_INT(0, strcmp(before, after));
}

static void test_lines_are_timestamped_utf8_and_written_through(void)
{
    TEST_ASSERT_TRUE(mora_log_open_path(LOG_PATH, MORA_LOG_LIMIT));
    mora_log(L"track %ls on workspace %u", L"Café.exe", 3u);
    char text[256];

    mora_read(LOG_PATH, text, sizeof(text));
    TEST_ASSERT_EQUAL_CHAR('-', text[4]);
    TEST_ASSERT_NOT_NULL(strstr(text, "  track Caf\xc3\xa9.exe on workspace 3\r\n"));
}

static void test_appends_across_opens(void)
{
    TEST_ASSERT_TRUE(mora_log_open_path(LOG_PATH, MORA_LOG_LIMIT));
    mora_log(L"first");
    mora_log_close();
    TEST_ASSERT_TRUE(mora_log_open_path(LOG_PATH, MORA_LOG_LIMIT));
    mora_log(L"second");
    char text[256];

    mora_read(LOG_PATH, text, sizeof(text));
    char* first = strstr(text, "first");

    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NOT_NULL(strstr(first, "second"));
}

static void test_rolls_over_at_the_limit_keeping_one_old_file(void)
{
    TEST_ASSERT_TRUE(mora_log_open_path(LOG_PATH, 200));

    for (int i = 0; i < 20; ++i) {
        mora_log(L"line %02d", i);
    }

    char text[512], old[512];
    size_t size = mora_read(LOG_PATH, text, sizeof(text));
    size_t old_size = mora_read(OLD_PATH, old, sizeof(old));

    TEST_ASSERT_TRUE(size < 200);
    TEST_ASSERT_TRUE(old_size >= 200);
    TEST_ASSERT_NOT_NULL(strstr(text, "line 19"));
    TEST_ASSERT_NULL(strstr(old, "line 19"));
}

static void test_a_full_log_rolls_over_when_opened(void)
{
    TEST_ASSERT_TRUE(mora_log_open_path(LOG_PATH, MORA_LOG_LIMIT));

    for (int i = 0; i < 10; ++i) {
        mora_log(L"earlier run");
    }

    mora_log_close();
    TEST_ASSERT_TRUE(mora_log_open_path(LOG_PATH, 100));
    char text[256];

    TEST_ASSERT_EQUAL_size_t(0, mora_read(LOG_PATH, text, sizeof(text)));
    TEST_ASSERT_NOT_EQUAL(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(OLD_PATH));
}

int main(void)
{
    TESTS_BEGIN();
    RUN_TEST(test_logging_while_closed_does_nothing);
    RUN_TEST(test_lines_are_timestamped_utf8_and_written_through);
    RUN_TEST(test_appends_across_opens);
    RUN_TEST(test_rolls_over_at_the_limit_keeping_one_old_file);
    RUN_TEST(test_a_full_log_rolls_over_when_opened);

    return TESTS_END();
}
