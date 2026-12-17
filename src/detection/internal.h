#pragma once

#include "common/limits.h"
#include "detection/window_detection.h"

mora_window_snapshot_t mora_get_window_snapshot(HWND hwnd);

/* Expensive; unresolved UWP frames stay pending instead of blocking. */
void mora_read_process_info(HWND hwnd, mora_window_snapshot_t* snapshot);
