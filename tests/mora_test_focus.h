#pragma once
#include <stdio.h>

static BOOL test_focus_fixture(HWND hwnd)
{
    ULONGLONG until = GetTickCount64() + 1000;

    do {
        DWORD current = GetCurrentThreadId();
        DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), NULL);
        BOOL attached = foreground && foreground != current && AttachThreadInput(current, foreground, TRUE);
        DWORD target = GetWindowThreadProcessId(hwnd, NULL);
        BOOL target_attached = target && target != current && target != foreground && AttachThreadInput(current, target, TRUE);
        BOOL focused = SetForegroundWindow(hwnd);

        /* Cross-thread activation is asynchronous; wait for the fixture queue. */
        DWORD_PTR result;

        if (focused) {
            (void)SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 200, &result);
        }

        if (attached) {
            AttachThreadInput(current, foreground, FALSE);
        }

        if (target_attached) {
            AttachThreadInput(current, target, FALSE);
        }

        if (GetForegroundWindow() == hwnd) {
            return TRUE;
        }

        MSG msg;

        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            DispatchMessageW(&msg);
        }

        Sleep(10);
    } while (GetTickCount64() < until);
    fprintf(stderr, "Could not focus fixture %p (visible=%d iconic=%d); foreground=%p\n",
        (void*)hwnd, IsWindowVisible(hwnd), IsIconic(hwnd), (void*)GetForegroundWindow());

    return FALSE;
}
