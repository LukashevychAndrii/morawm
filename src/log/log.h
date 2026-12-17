#pragma once

#include <Windows.h>

/* Always-on log in %LOCALAPPDATA%\MoraWM\morawm.log; writes flush per line. */

#define MORA_LOG_LIMIT (1024 * 1024)

BOOL mora_log_open(void);
BOOL mora_log_open_path(const wchar_t* path, DWORD limit);
void mora_log_close(void);
void mora_log(_Printf_format_string_ const wchar_t* format, ...);
