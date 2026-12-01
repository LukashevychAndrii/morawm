#pragma once

#include <Windows.h>
#include <shlobj.h>

/* Taskbar pins come first and entries that are not programs last, so the
 * list is useful before anything is typed. */
typedef enum {
    MORA_LAUNCHER_PINNED,
    MORA_LAUNCHER_APP,
    MORA_LAUNCHER_CLUTTER,
} mora_launcher_group_t;

typedef struct {
    wchar_t* name;
    PIDLIST_ABSOLUTE id;
    int icon; /* Index in the system image list, or -1. */
    int group; /* A mora_launcher_group_t: the catalog's first sort key. */
} mora_launcher_app_t;

typedef struct {
    mora_launcher_app_t* apps; /* Sorted by group, then by name. */
    size_t count;
    size_t capacity;
} mora_launcher_catalog_t;

/* Fills an empty catalog with the installed apps. Blocking: call it from a
 * worker thread, since shell enumeration and icon lookup can take a while. */
HRESULT mora_launcher_load_catalog(mora_launcher_catalog_t* catalog);
void mora_launcher_free_catalog(mora_launcher_catalog_t* catalog);

/* The target is an entry's parsing name in the Apps folder. Web links are left
 * out of the catalog; other clutter (uninstallers, documents, folders) sorts last. */
BOOL mora_launcher_is_web_link(const wchar_t* target);
BOOL mora_launcher_is_clutter(const wchar_t* name, const wchar_t* target);
