#pragma once

#include <Windows.h>
#include <shlobj.h>

/* Catalog order: pinned first, clutter last. */
typedef enum {
    MORA_LAUNCHER_PINNED,
    MORA_LAUNCHER_APP,
    MORA_LAUNCHER_CLUTTER,
} mora_launcher_group_t;

typedef struct {
    wchar_t* name;
    PIDLIST_ABSOLUTE id;
    int icon;
    int group;
} mora_launcher_app_t;

typedef struct {
    mora_launcher_app_t* apps;
    size_t count;
    size_t capacity;
} mora_launcher_catalog_t;

/* Fills an empty catalog with installed apps (blocking). */
HRESULT mora_launcher_load_catalog(mora_launcher_catalog_t* catalog);
/* Product name of the program that owns a window, such as "Telegram Desktop". */
BOOL mora_launcher_window_app_name(HWND hwnd, wchar_t* name, size_t capacity);

void mora_launcher_free_catalog(mora_launcher_catalog_t* catalog);

/* Web links never enter the catalog; other clutter sorts last. */
BOOL mora_launcher_is_web_link(const wchar_t* target);
BOOL mora_launcher_is_clutter(const wchar_t* name, const wchar_t* target);
