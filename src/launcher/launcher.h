#pragma once

#include <Windows.h>

#define MORA_LAUNCHER_HOTKEY 0x2000

/* Call from the application's message thread. */
void mora_launcher_init(HINSTANCE instance, HWND hotkey_receiver);
void mora_launcher_toggle(void);
void mora_launcher_dismiss(void);
void mora_launcher_dispose(void);
