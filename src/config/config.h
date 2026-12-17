#pragma once

#include <Windows.h>

/* Optional startup config from %LOCALAPPDATA%\MoraWM\morawm.conf. */

void mora_config_load(void);
void mora_config_apply_workspaces(void);
void mora_config_launch(void);
void mora_config_dispose(void);
