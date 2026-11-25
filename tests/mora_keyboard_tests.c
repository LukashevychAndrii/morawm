#include <Windows.h>
#include <stdint.h>
#include "mora_test.h"
#include "keyboard/keyboard.h"

static int register_calls, unregister_calls, fail_at, refuse_id;
static BOOL registered[0x1200];
static BOOL WINAPI fake_register(HWND hwnd, int id, UINT modifiers, UINT key)
{
    (void)hwnd;
    if (id >= MORA_PICK_ID_BASE) {
        UINT offset = (UINT)(id - MORA_PICK_ID_BASE);
        TEST_ASSERT_EQUAL_UINT(offset % 0x80, key);
        TEST_ASSERT_EQUAL_UINT(MOD_NOREPEAT | (offset >= 0x80 ? MOD_ALT : 0), modifiers);
    }
    ++register_calls;

    if (id == refuse_id) {
        return FALSE;
    }

    if (id == fail_at) { SetLastError(ERROR_HOTKEY_ALREADY_REGISTERED); return FALSE; }

    registered[id] = TRUE;

    return TRUE;
}
static BOOL WINAPI fake_unregister(HWND hwnd, int id)
{
    (void)hwnd;
    ++unregister_calls;
    registered[id] = FALSE;

    return TRUE;
}
#define RegisterHotKey fake_register
#define UnregisterHotKey fake_unregister
#include "keyboard/keyboard.c"

void setUp(void)
{
    register_calls = unregister_calls = fail_at = refuse_id = 0;
    ZeroMemory(registered, sizeof(registered));
}
void tearDown(void) {}

static void test_bindings_are_unique_alt_chords_and_cover_all_workspaces(void)
{
    int switches = 0, moves = 0;

    TEST_ASSERT_NULL(mora_keyboard_binding(0));
    TEST_ASSERT_NULL(mora_keyboard_binding(SIZE_MAX));

    for (size_t id = 1; mora_keyboard_binding(id); ++id) {
        const mora_key_binding_t* binding = mora_keyboard_binding(id);

        TEST_ASSERT_BITS_HIGH(MOD_ALT | MOD_NOREPEAT, binding->modifiers);
        TEST_ASSERT_BITS_LOW(MOD_CONTROL | MOD_WIN, binding->modifiers);

        if (binding->command == MORA_KEY_WORKSPACE) {
            switches |= 1 << binding->argument;
        }

        if (binding->command == MORA_KEY_MOVE_WORKSPACE) {
            moves |= 1 << binding->argument;
        }

        for (size_t other = 1; other < id; ++other) {
            const mora_key_binding_t* previous = mora_keyboard_binding(other);

            TEST_ASSERT_FALSE(binding->modifiers == previous->modifiers && binding->key == previous->key);
        }
    }

    TEST_ASSERT_EQUAL_HEX(0x1ff, switches);
    TEST_ASSERT_EQUAL_HEX(0x1ff, moves);
}

static void test_registration_rolls_back_at_every_failure_and_can_retry(void)
{
    for (int failure = 1; mora_keyboard_binding((size_t)failure); ++failure) {
        setUp();
        fail_at = failure;
        size_t failed_id = 0;
        DWORD error = 0;

        TEST_ASSERT_FALSE(mora_keyboard_register(NULL, &failed_id, &error));
        TEST_ASSERT_EQUAL_UINT(failure, failed_id);
        TEST_ASSERT_EQUAL_UINT(ERROR_HOTKEY_ALREADY_REGISTERED, error);
        TEST_ASSERT_EQUAL_INT(failure - 1, unregister_calls);

        for (size_t id = 1; mora_keyboard_binding(id); ++id) {
            TEST_ASSERT_FALSE(registered[id]);
        }

        fail_at = 0;
        TEST_ASSERT_TRUE(mora_keyboard_register(NULL, NULL, NULL));

        for (size_t id = 1; mora_keyboard_binding(id); ++id) {
            TEST_ASSERT_TRUE(registered[id]);
        }

        mora_keyboard_unregister(NULL);

        for (size_t id = 1; mora_keyboard_binding(id); ++id) {
            TEST_ASSERT_FALSE(registered[id]);
        }
    }
}

static size_t registered_count(void)
{
    size_t count = 0;

    for (size_t id = 0; id < _countof(registered); ++id) {
        count += registered[id];
    }

    return count;
}

static void test_pick_claims_each_key_with_and_without_alt_and_releases_them(void)
{
    refuse_id = MORA_PICK_ID_BASE + 0x80 + 'H';
    mora_keyboard_register_pick(NULL, L"12FH");
    TEST_ASSERT_EQUAL_UINT(8, registered_count());
    TEST_ASSERT_EQUAL_UINT16(MORA_PICK_ESCAPE, mora_keyboard_pick_key(MORA_PICK_ID_BASE + MORA_PICK_ESCAPE));
    TEST_ASSERT_EQUAL_UINT16(L'F', mora_keyboard_pick_key(MORA_PICK_ID_BASE + 'F'));
    TEST_ASSERT_EQUAL_UINT16(L'F', mora_keyboard_pick_key(MORA_PICK_ID_BASE + 0x80 + 'F'));
    TEST_ASSERT_EQUAL_UINT16(L'2', mora_keyboard_pick_key(MORA_PICK_ID_BASE + '2'));
    TEST_ASSERT_EQUAL_UINT16(0, mora_keyboard_pick_key(MORA_PICK_ID_BASE + 'a'));
    TEST_ASSERT_EQUAL_UINT16(0, mora_keyboard_pick_key(1));
    mora_keyboard_unregister_pick(NULL);
    TEST_ASSERT_EQUAL_UINT(0, registered_count());
}

static void test_alt_letters_and_digits_stand_for_pick_keys(void)
{
    BOOL saw_digit = FALSE, saw_letter = FALSE, saw_monitor = FALSE;

    for (size_t id = 1; mora_keyboard_binding(id); ++id) {
        const mora_key_binding_t* binding = mora_keyboard_binding(id);
        wchar_t key = mora_keyboard_binding_pick_key(binding);

        if (binding->modifiers & MOD_SHIFT) {
            TEST_ASSERT_EQUAL_UINT16(0, key);
        }

        if (binding->command == MORA_KEY_WORKSPACE) {
            TEST_ASSERT_EQUAL_UINT16(L'1' + binding->argument, key);
            saw_digit = TRUE;
        }

        if (binding->command == MORA_KEY_FOCUS) {
            TEST_ASSERT_EQUAL_UINT16(binding->key, key);
            saw_letter = TRUE;
        }

        if (binding->command == MORA_KEY_MONITOR) {
            TEST_ASSERT_EQUAL_UINT(VK_OEM_3, binding->key);
            saw_monitor = TRUE;
            TEST_ASSERT_EQUAL_UINT16(0, key);
        }
    }

    TEST_ASSERT_TRUE(saw_digit && saw_letter && saw_monitor);
    TEST_ASSERT_EQUAL_UINT16(0, mora_keyboard_binding_pick_key(NULL));
}

static void test_keys_prefer_initials_and_never_repeat(void)
{
    const wchar_t* names[] = { L"firefox.exe", L"Code.exe", L"chrome.exe", L"FILES", NULL, L"", L"123" };
    wchar_t keys[_countof(names)];

    mora_keyboard_assign_keys(names, _countof(names), keys);
    TEST_ASSERT_EQUAL_UINT16(L'F', keys[0]);
    TEST_ASSERT_EQUAL_UINT16(L'C', keys[1]);
    TEST_ASSERT_EQUAL_UINT16(L'H', keys[2]);
    TEST_ASSERT_EQUAL_UINT16(L'I', keys[3]);
    TEST_ASSERT_EQUAL_UINT16(L'A', keys[4]);
    TEST_ASSERT_EQUAL_UINT16(L'B', keys[5]);
    TEST_ASSERT_EQUAL_UINT16(L'D', keys[6]);

    const wchar_t* many[30];
    wchar_t many_keys[30];

    for (size_t i = 0; i < 30; ++i) {
        many[i] = L"same";
    }

    mora_keyboard_assign_keys(many, 30, many_keys);
    BOOL seen[26] = { 0 };

    for (size_t i = 0; i < 26; ++i) {
        TEST_ASSERT_TRUE(many_keys[i] >= L'A' && many_keys[i] <= L'Z');
        TEST_ASSERT_FALSE(seen[many_keys[i] - L'A']);
        seen[many_keys[i] - L'A'] = TRUE;
    }

    for (size_t i = 26; i < 30; ++i) {
        TEST_ASSERT_EQUAL_UINT16(0, many_keys[i]);
    }
}

int main(void)
{
    TESTS_BEGIN();
    RUN_TEST(test_pick_claims_each_key_with_and_without_alt_and_releases_them);
    RUN_TEST(test_alt_letters_and_digits_stand_for_pick_keys);
    RUN_TEST(test_keys_prefer_initials_and_never_repeat);
    RUN_TEST(test_bindings_are_unique_alt_chords_and_cover_all_workspaces);
    RUN_TEST(test_registration_rolls_back_at_every_failure_and_can_retry);

    return TESTS_END();
}
