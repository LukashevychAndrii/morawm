#pragma once

#include <Windows.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t mora_index_t;
#define MORA_INVALID_INDEX UINT32_MAX
#define MORA_WORKSPACE_COUNT 9
#define MORA_TITLE_CAPACITY 256

typedef enum {
    MORA_LAYOUT_COLUMNS,
    MORA_LAYOUT_ROWS,
    MORA_LAYOUT_MAIN
} mora_layout_kind_t;

#define MORA_MAIN_PERCENT 60
#define MORA_MAIN_SIDE_TILES 2

typedef struct {
    mora_layout_kind_t kind;
} mora_layout_config_t;

typedef struct {
    SIZE reported_minimum;
    /* App size cap (ptMaxTrackSize), 0 per axis = uncapped. */
    SIZE reported_maximum;
    UINT constraints_dpi;
    BOOL constraints_known;
    SIZE observed_minimum;
    unsigned corrections;

    /* App rejects placement; show it alone. */
    BOOL failed;
    BOOL verify;
    RECT target;

    /* Last verified outer bounds and DPI. */
    RECT geometry;
    UINT geometry_dpi;

    /* Last known invisible DWM border and the one used for the current tile. */
    RECT border;
    UINT border_dpi;
    BOOL border_known;
    RECT layout_border;
} mora_placement_t;

typedef struct {
    HWND hwnd;
    RECT rect;
    wchar_t title[MORA_TITLE_CAPACITY];
    DWORD pid;
    mora_index_t workspace_index;
    BOOL tileable;
    BOOL hidden;
    BOOL minimized;
    BOOL parked;
    BOOL overflow;

    /* User moved/resized/maximized it; layout leaves it alone until retile. */
    BOOL floating;

    /* Fullscreen: keeps its tile but is not placed. */
    BOOL fullscreen;

    /* Elevated window: never placed, minimized while inactive. */
    BOOL elevated;
    BOOL minimized_by_workspace;

    /* When MoraWM restored it, to ignore its activation. */
    ULONGLONG restored_at;
    mora_placement_t placement;
} tracked_window_t;

typedef struct {
    tracked_window_t* entries;
    size_t count;
    size_t capacity;
} window_array_t;

typedef struct {
    size_t window_count;
    mora_index_t monitor_index;
    HWND focused_window;
    mora_layout_config_t layout;
    size_t overflow_count;
    BOOL oversized;
    size_t floating_count;
    size_t elevated_count;
    BOOL manual;
    BOOL layout_dirty;
} workspace_t;

typedef struct {
    workspace_t workspaces[MORA_WORKSPACE_COUNT];
    mora_index_t active_workspace[MORA_WORKSPACE_COUNT];
    size_t monitor_count;
    window_array_t windows;
} mora_workspace_state_t;

/* Pure state API; indices shift when windows are removed or moved. */
BOOL mora_workspaces_init(mora_workspace_state_t* state, size_t monitor_count);
void mora_workspaces_dispose(mora_workspace_state_t* state);
BOOL mora_workspace_is_active(const mora_workspace_state_t* state, mora_index_t workspace);
BOOL mora_workspace_activate(mora_workspace_state_t* state, mora_index_t monitor, mora_index_t workspace);
BOOL mora_workspace_place(mora_workspace_state_t* state, mora_index_t workspace, mora_index_t monitor);
BOOL mora_workspace_swap_monitors(mora_workspace_state_t* state, mora_index_t first, mora_index_t second);
BOOL mora_workspaces_set_monitors(mora_workspace_state_t* state, size_t monitor_count,
    const mora_index_t* old_to_new, const mora_index_t target[MORA_WORKSPACE_COUNT],
    const BOOL preferred[MORA_WORKSPACE_COUNT]);
mora_index_t mora_workspace_find_window(const mora_workspace_state_t* state, HWND hwnd);
mora_index_t mora_workspace_add_window(mora_workspace_state_t* state, mora_index_t workspace, const tracked_window_t* window);
BOOL mora_workspace_remove_window(mora_workspace_state_t* state, HWND hwnd);

BOOL mora_workspace_move_window(mora_workspace_state_t* state, HWND hwnd, mora_index_t workspace);
BOOL mora_workspace_remember_focus(mora_workspace_state_t* state, HWND hwnd);
BOOL mora_workspace_swap_windows(mora_workspace_state_t* state, HWND first, HWND second);
/* Exchanges windows across workspaces, including their focus slots. */
BOOL mora_workspace_exchange_windows(mora_workspace_state_t* state, HWND first, HWND second);
BOOL mora_workspace_move_to_front(mora_workspace_state_t* state, HWND hwnd);
BOOL mora_layout_is_valid(mora_layout_config_t layout);
BOOL mora_workspace_set_layout(mora_workspace_state_t* state, mora_index_t workspace, mora_layout_config_t layout);

BOOL mora_workspace_tile_rect(mora_layout_config_t layout, RECT area, size_t index, size_t count, RECT* tile);

typedef struct {
    SIZE minimum;
    SIZE maximum;
    BOOL selected;
    RECT tile;
} mora_layout_item_t;

/* Selects the preferred window and as many later ones as fit; oversized gets the area. */
size_t mora_layout_select(mora_layout_config_t layout, RECT area,
    mora_layout_item_t* items, size_t count, size_t preferred, BOOL* oversized);
