/* Minimal single-header test framework for the mora tests. */
#ifndef MORA_TEST_H
#define MORA_TEST_H

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>

void setUp(void);
void tearDown(void);

static int mora_test_count;
static int mora_test_failures;
static int mora_test_ignored;
static const char* mora_test_name;
static jmp_buf mora_test_abort;

/* Asserts never return; this also silences MSVC C4715. */
#ifdef _MSC_VER
#define MORA_TEST_NORETURN __declspec(noreturn)
#else
#define MORA_TEST_NORETURN _Noreturn
#endif

static void mora_test_reset(void)
{
    mora_test_count = 0;
    mora_test_failures = 0;
    mora_test_ignored = 0;
}

static MORA_TEST_NORETURN void mora_test_fail(const char* file, int line, const char* format, ...)
{
    va_list args;

    va_start(args, format);
    printf("    %s:%d: ", file, line);
    vprintf(format, args);
    printf("\n");
    va_end(args);
    mora_test_failures++;
    fflush(stdout);
    longjmp(mora_test_abort, 1);
}

static int mora_test_summary(void)
{
    printf("\n%d Tests %d Failures %d Ignored\n", mora_test_count,
        mora_test_failures, mora_test_ignored);
    printf("%s\n", mora_test_failures ? "FAIL" : "OK");
    return mora_test_failures;
}

#define TESTS_BEGIN() mora_test_reset()
#define TESTS_END() mora_test_summary()

/* Isolate setUp/body/tearDown so a failed assert still runs tearDown. */
#define RUN_TEST(test_fn)                                                     \
    do {                                                                      \
        int mora_failed_before_ = mora_test_failures;                         \
        int mora_ignored_before_ = mora_test_ignored;                         \
        mora_test_name = #test_fn;                                            \
        mora_test_count++;                                                    \
        if (setjmp(mora_test_abort) == 0) {                                   \
            setUp();                                                          \
            test_fn();                                                        \
        }                                                                     \
        if (setjmp(mora_test_abort) == 0) {                                   \
            tearDown();                                                       \
        }                                                                     \
        printf("%s:%s\n", mora_test_name,                                     \
            mora_test_failures != mora_failed_before_ ? "FAIL"                \
                : mora_test_ignored != mora_ignored_before_ ? "IGNORE"        \
                : "PASS");                                                    \
        fflush(stdout);                                                       \
    } while (0)

/* Cast covers any int/unsigned type. */
#define MORA_TEST_EQUAL(expected, actual, type, fmt)                          \
    do {                                                                      \
        type mora_expected_ = (type)(expected);                               \
        type mora_actual_ = (type)(actual);                                   \
        if (mora_expected_ != mora_actual_)                                   \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected " fmt ", got " fmt " (%s)", mora_expected_,         \
                mora_actual_, #actual);                                       \
    } while (0)

#define MORA_TEST_COMPARE(threshold, actual, op, type, fmt)                   \
    do {                                                                      \
        type mora_threshold_ = (type)(threshold);                             \
        type mora_actual_ = (type)(actual);                                   \
        if (!((mora_actual_) op (mora_threshold_)))                           \
            mora_test_fail(__FILE__, __LINE__, "expected " #op " " fmt        \
                ", got " fmt " (%s)", mora_threshold_, mora_actual_, #actual);\
    } while (0)

#define TEST_FAIL_MESSAGE(message) \
    mora_test_fail(__FILE__, __LINE__, "%s", (message))

#define TEST_FAIL() mora_test_fail(__FILE__, __LINE__, "explicit fail")

#define TEST_IGNORE_MESSAGE(message)                                          \
    do {                                                                      \
        printf("    %s:%d: %s\n", __FILE__, __LINE__, (message));             \
        mora_test_ignored++;                                                  \
        fflush(stdout);                                                       \
        longjmp(mora_test_abort, 1);                                          \
    } while (0)

#define TEST_IGNORE() TEST_IGNORE_MESSAGE("test ignored")

/* Assign before testing to avoid MSVC C4127 constant-condition warnings. */

#define TEST_ASSERT_TRUE(condition)                                           \
    do {                                                                      \
        int mora_ok_ = !!(condition);                                         \
        if (!mora_ok_)                                                        \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected TRUE, got FALSE (%s)", #condition);                 \
    } while (0)

#define TEST_ASSERT_TRUE_MESSAGE(condition, message)                          \
    do {                                                                      \
        int mora_ok_ = !!(condition);                                         \
        if (!mora_ok_)                                                        \
            mora_test_fail(__FILE__, __LINE__,                                \
                "%s: expected TRUE, got FALSE (%s)", (message), #condition);  \
    } while (0)

#define TEST_ASSERT_FALSE(condition)                                          \
    do {                                                                      \
        int mora_ok_ = !!(condition);                                         \
        if (mora_ok_)                                                         \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected FALSE, got TRUE (%s)", #condition);                 \
    } while (0)

#define TEST_ASSERT_NULL(pointer)                                             \
    do {                                                                      \
        const void* mora_pointer_ = (const void*)(pointer);                   \
        if (mora_pointer_ != NULL)                                            \
            mora_test_fail(__FILE__, __LINE__, "expected NULL (%s)",          \
                #pointer);                                                    \
    } while (0)

#define TEST_ASSERT_NOT_NULL(pointer)                                         \
    do {                                                                      \
        const void* mora_pointer_ = (const void*)(pointer);                   \
        if (mora_pointer_ == NULL)                                            \
            mora_test_fail(__FILE__, __LINE__, "expected non-NULL (%s)",      \
                #pointer);                                                    \
    } while (0)

#define TEST_ASSERT_NOT_NULL_MESSAGE(pointer, message)                        \
    do {                                                                      \
        const void* mora_pointer_ = (const void*)(pointer);                   \
        if (mora_pointer_ == NULL)                                            \
            mora_test_fail(__FILE__, __LINE__, "%s (%s)", (message),          \
                #pointer);                                                    \
    } while (0)

#define TEST_ASSERT_EQUAL_INT(expected, actual)                               \
    MORA_TEST_EQUAL(expected, actual, long long, "%lld")

#define TEST_ASSERT_EQUAL_UINT(expected, actual)                              \
    MORA_TEST_EQUAL(expected, actual, unsigned long long, "%llu")

#define TEST_ASSERT_EQUAL_UINT32(expected, actual)                            \
    MORA_TEST_EQUAL(expected, actual, unsigned long long, "%llu")

#define TEST_ASSERT_EQUAL_UINT16(expected, actual)                            \
    MORA_TEST_EQUAL(expected, actual, unsigned long long, "%llu")

#define TEST_ASSERT_EQUAL_size_t(expected, actual)                            \
    MORA_TEST_EQUAL(expected, actual, unsigned long long, "%llu")

#define TEST_ASSERT_EQUAL_HEX(expected, actual)                               \
    MORA_TEST_EQUAL(expected, actual, unsigned long long, "0x%llx")

#define TEST_ASSERT_EQUAL_CHAR(expected, actual)                              \
    do {                                                                      \
        int mora_expected_ = (int)(unsigned char)(expected);                  \
        int mora_actual_ = (int)(unsigned char)(actual);                      \
        if (mora_expected_ != mora_actual_)                                   \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected '%c' (0x%02x), got '%c' (0x%02x) (%s)",             \
                mora_expected_, mora_expected_, mora_actual_, mora_actual_,   \
                #actual);                                                     \
    } while (0)

#define TEST_ASSERT_EQUAL_PTR(expected, actual)                               \
    do {                                                                      \
        const void* mora_expected_ = (const void*)(expected);                 \
        const void* mora_actual_ = (const void*)(actual);                     \
        if (mora_expected_ != mora_actual_)                                   \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected %p, got %p (%s vs %s)", mora_expected_,             \
                mora_actual_, #expected, #actual);                            \
    } while (0)

#define TEST_ASSERT_NOT_EQUAL(expected, actual)                               \
    do {                                                                      \
        long long mora_expected_ = (long long)(expected);                     \
        long long mora_actual_ = (long long)(actual);                         \
        if (mora_expected_ == mora_actual_)                                   \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected different values, both %lld (%s)", mora_actual_,    \
                #actual);                                                     \
    } while (0)

#define TEST_ASSERT_LESS_THAN(threshold, actual)                              \
    MORA_TEST_COMPARE(threshold, actual, <, long long, "%lld")

#define TEST_ASSERT_LESS_THAN_INT(threshold, actual)                          \
    MORA_TEST_COMPARE(threshold, actual, <, long long, "%lld")

#define TEST_ASSERT_LESS_THAN_UINT(threshold, actual)                         \
    MORA_TEST_COMPARE(threshold, actual, <, unsigned long long, "%llu")

#define TEST_ASSERT_LESS_THAN_UINT32(threshold, actual)                       \
    MORA_TEST_COMPARE(threshold, actual, <, unsigned long long, "%llu")

#define TEST_ASSERT_GREATER_THAN(threshold, actual)                           \
    MORA_TEST_COMPARE(threshold, actual, >, long long, "%lld")

#define TEST_ASSERT_GREATER_THAN_INT(threshold, actual)                       \
    MORA_TEST_COMPARE(threshold, actual, >, long long, "%lld")

#define TEST_ASSERT_GREATER_THAN_UINT(threshold, actual)                      \
    MORA_TEST_COMPARE(threshold, actual, >, unsigned long long, "%llu")

#define TEST_ASSERT_LESS_OR_EQUAL(threshold, actual)                          \
    MORA_TEST_COMPARE(threshold, actual, <=, long long, "%lld")

#define TEST_ASSERT_GREATER_OR_EQUAL_INT(threshold, actual)                   \
    MORA_TEST_COMPARE(threshold, actual, >=, long long, "%lld")

#define TEST_ASSERT_LESS_THAN_MESSAGE(threshold, actual, message)             \
    do {                                                                      \
        long long mora_threshold_ = (long long)(threshold);                   \
        long long mora_actual_ = (long long)(actual);                         \
        if (!(mora_actual_ < mora_threshold_))                                \
            mora_test_fail(__FILE__, __LINE__,                                \
                "%s: expected %lld < %lld (%s)", (message), mora_actual_,     \
                mora_threshold_, #actual);                                    \
    } while (0)

#define TEST_ASSERT_INT_WITHIN(delta, expected, actual)                       \
    do {                                                                      \
        long long mora_delta_ = (long long)(delta);                           \
        long long mora_expected_ = (long long)(expected);                     \
        long long mora_actual_ = (long long)(actual);                         \
        long long mora_diff_ = mora_actual_ - mora_expected_;                 \
        if (mora_diff_ < 0)                                                   \
            mora_diff_ = -mora_diff_;                                         \
        if (mora_diff_ > mora_delta_)                                         \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected within %lld of %lld, got %lld (%s)", mora_delta_,   \
                mora_expected_, mora_actual_, #actual);                       \
    } while (0)

#define TEST_ASSERT_BITS_LOW(mask, value)                                     \
    do {                                                                      \
        unsigned long long mora_mask_ = (unsigned long long)(mask);           \
        unsigned long long mora_bits_ =                                       \
            (unsigned long long)(value) & mora_mask_;                         \
        if (mora_bits_ != 0)                                                  \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected mask 0x%llx clear, got 0x%llx set (%s)",            \
                mora_mask_, mora_bits_, #value);                              \
    } while (0)

#define TEST_ASSERT_BITS_HIGH(mask, value)                                    \
    do {                                                                      \
        unsigned long long mora_mask_ = (unsigned long long)(mask);           \
        unsigned long long mora_bits_ =                                       \
            (unsigned long long)(value) & mora_mask_;                         \
        if (mora_bits_ != mora_mask_)                                         \
            mora_test_fail(__FILE__, __LINE__,                                \
                "expected mask 0x%llx set, got 0x%llx (%s)", mora_mask_,      \
                mora_bits_, #value);                                          \
    } while (0)

#endif
