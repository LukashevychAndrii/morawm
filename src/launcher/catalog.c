#define COBJMACROS
#include "catalog.h"
#include "detection/window_detection.h"

#include "common/array.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

typedef struct {
    wchar_t** names;
    size_t count, capacity;
} mora_launcher_pins_t;

static const wchar_t* const MORA_CLUTTER_WORDS[] = {
    L"uninstall", L"uninstaller", L"help", L"readme", L"manual", L"manuals",
    L"documentation", L"docs", L"license", L"faq", L"website",
};

/* These extensions are programs; anything else is a document. */
static const wchar_t* const MORA_PROGRAM_EXTENSIONS[] = {
    L".exe", L".msc", L".lnk", L".bat", L".cmd", L".com", L".cpl", L".ps1", L".appref-ms",
};

static BOOL mora_launcher_has_clutter_word(const wchar_t* name)
{
    while (*name) {
        while (*name && !iswalnum(*name)) {
            ++name;
        }

        const wchar_t* word = name;

        while (iswalnum(*name)) {
            ++name;
        }
        for (size_t i = 0; name > word && i < _countof(MORA_CLUTTER_WORDS); ++i) {
            if (CompareStringOrdinal(word, (int)(name - word), MORA_CLUTTER_WORDS[i], -1, TRUE) == CSTR_EQUAL) {
                return TRUE;
            }
        }
    }

    return FALSE;
}

BOOL mora_launcher_is_web_link(const wchar_t* target)
{
    size_t length = wcslen(target);

    return wcsstr(target, L"://") ||
        (length >= 4 && CompareStringOrdinal(target + length - 4, -1, L".url", -1, TRUE) == CSTR_EQUAL);
}

static BOOL mora_launcher_targets_document(const wchar_t* target)
{
    const wchar_t* file = wcsrchr(target, L'\\');

    if (!file) {
        return FALSE;
    }

    const wchar_t* extension = wcsrchr(file, L'.');

    for (size_t i = 0; extension && i < _countof(MORA_PROGRAM_EXTENSIONS); ++i) {
        if (CompareStringOrdinal(extension, -1, MORA_PROGRAM_EXTENSIONS[i], -1, TRUE) == CSTR_EQUAL) {
            return FALSE;
        }
    }

    return TRUE;
}

BOOL mora_launcher_is_clutter(const wchar_t* name, const wchar_t* target)
{
    return mora_launcher_has_clutter_word(name) || (target && mora_launcher_targets_document(target));
}

static void mora_launcher_load_pins(mora_launcher_pins_t* pins)
{
    wchar_t* folder = NULL;
    wchar_t pattern[MAX_PATH];
    WIN32_FIND_DATAW found;
    HANDLE search = INVALID_HANDLE_VALUE;

    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_UserPinned, 0, NULL, &folder)) &&
        swprintf(pattern, _countof(pattern), L"%ls\\TaskBar\\*.lnk", folder) > 0) {
        search = FindFirstFileW(pattern, &found);
    }
    CoTaskMemFree(folder);

    if (search == INVALID_HANDLE_VALUE) {
        return;
    }

    do {
        wchar_t** names = mora_array_reserve(pins->names, &pins->capacity, pins->count + 1, sizeof(*names));

        if (!names) {
            break;
        }
        pins->names = names;
        *wcsrchr(found.cFileName, L'.') = L'\0';
        if ((pins->names[pins->count] = _wcsdup(found.cFileName)) != NULL) {
            ++pins->count;
        }
    } while (FindNextFileW(search, &found));

    FindClose(search);
}

static void mora_launcher_free_pins(mora_launcher_pins_t* pins)
{
    for (size_t i = 0; i < pins->count; ++i) {
        free(pins->names[i]);
    }
    free(pins->names);
}

static BOOL mora_launcher_is_pinned(const mora_launcher_pins_t* pins, const wchar_t* name)
{
    for (size_t i = 0; i < pins->count; ++i) {
        if (CompareStringOrdinal(pins->names[i], -1, name, -1, TRUE) == CSTR_EQUAL) {
            return TRUE;
        }
    }

    return FALSE;
}

static int mora_launcher_group(const mora_launcher_pins_t* pins, const wchar_t* name, const wchar_t* target)
{
    if (mora_launcher_is_pinned(pins, name)) {
        return MORA_LAUNCHER_PINNED;
    }

    return mora_launcher_is_clutter(name, target) ? MORA_LAUNCHER_CLUTTER : MORA_LAUNCHER_APP;
}

static int mora_launcher_icon_index(PCIDLIST_ABSOLUTE id)
{
    SHFILEINFOW info = { 0 };

    if (!SHGetFileInfoW((LPCWSTR)id, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_SYSICONINDEX)) {
        return -1;
    }

    return info.iIcon;
}

static BOOL mora_launcher_add_app(mora_launcher_catalog_t* catalog, const mora_launcher_pins_t* pins,
    PCIDLIST_ABSOLUTE parent, PCUIDLIST_RELATIVE child)
{
    PIDLIST_ABSOLUTE id = ILCombine(parent, child);
    wchar_t* name = NULL;
    wchar_t* target = NULL;

    if (id && FAILED(SHGetNameFromIDList(id, SIGDN_NORMALDISPLAY, &name))) {
        name = NULL;
    }
    if (id && FAILED(SHGetNameFromIDList(id, SIGDN_PARENTRELATIVEPARSING, &target))) {
        target = NULL;
    }

    /* Drop web links before icon lookup: that loads Windows' internet shortcut handler. */
    BOOL keep = id && name && *name && !(target && mora_launcher_is_web_link(target));
    mora_launcher_app_t* apps = keep ? mora_array_reserve(catalog->apps, &catalog->capacity,
        catalog->count + 1, sizeof(*apps)) : NULL;

    if (apps) {
        catalog->apps = apps;
        catalog->apps[catalog->count++] = (mora_launcher_app_t){
            .name = name,
            .id = id,
            .icon = mora_launcher_icon_index(id),
            .group = mora_launcher_group(pins, name, target),
        };
    } else {
        CoTaskMemFree(name);
        CoTaskMemFree(id);
    }
    CoTaskMemFree(target);

    return !keep || apps;
}

static HRESULT mora_launcher_enumerate_apps(mora_launcher_catalog_t* catalog, const mora_launcher_pins_t* pins)
{
    PIDLIST_ABSOLUTE root = NULL;
    IShellFolder* folder = NULL;
    IEnumIDList* items = NULL;
    HRESULT result = SHGetKnownFolderIDList(&FOLDERID_AppsFolder, 0, NULL, &root);

    if (SUCCEEDED(result)) {
        result = SHBindToObject(NULL, root, NULL, &IID_IShellFolder, (void**)&folder);
    }
    if (SUCCEEDED(result)) {
        result = IShellFolder_EnumObjects(folder, NULL, SHCONTF_NONFOLDERS, &items);
    }

    if (result == S_OK && items) {
        PITEMID_CHILD child = NULL;

        while ((result = IEnumIDList_Next(items, 1, &child, NULL)) == S_OK) {
            BOOL added = mora_launcher_add_app(catalog, pins, root, child);

            CoTaskMemFree(child);
            if (!added) {
                result = E_OUTOFMEMORY;
                break;
            }
        }
    }

    if (items) {
        IEnumIDList_Release(items);
    }
    if (folder) {
        IShellFolder_Release(folder);
    }
    CoTaskMemFree(root);

    return result;
}

static int mora_launcher_compare_apps(const void* a, const void* b)
{
    const mora_launcher_app_t* first = a;
    const mora_launcher_app_t* second = b;

    if (first->group != second->group) {
        return first->group - second->group;
    }

    int order = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
        first->name, -1, second->name, -1, NULL, NULL, 0);

    return order == CSTR_LESS_THAN ? -1 : order == CSTR_GREATER_THAN ? 1 : 0;
}

HRESULT mora_launcher_load_catalog(mora_launcher_catalog_t* catalog)
{
    HRESULT result = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    if (FAILED(result)) {
        return result;
    }

    mora_launcher_pins_t pins = { 0 };

    mora_launcher_load_pins(&pins);
    result = mora_launcher_enumerate_apps(catalog, &pins);
    mora_launcher_free_pins(&pins);
    CoUninitialize();

    if (FAILED(result)) {
        mora_launcher_free_catalog(catalog);
        return result;
    }

    qsort(catalog->apps, catalog->count, sizeof(*catalog->apps), mora_launcher_compare_apps);

    return S_OK;
}

void mora_launcher_free_catalog(mora_launcher_catalog_t* catalog)
{
    for (size_t i = 0; i < catalog->count; ++i) {
        CoTaskMemFree(catalog->apps[i].name);
        CoTaskMemFree(catalog->apps[i].id);
    }

    free(catalog->apps);
    *catalog = (mora_launcher_catalog_t){ 0 };
}

static BOOL mora_launcher_file_description(const wchar_t* path, wchar_t* name, size_t capacity)
{
    DWORD size = GetFileVersionInfoSizeW(path, NULL);
    void* info = size ? malloc(size) : NULL;
    const WORD* language = NULL;
    const wchar_t* text = NULL;
    wchar_t key[64];
    UINT length = 0;

    name[0] = L'\0';
    if (info && GetFileVersionInfoW(path, 0, size, info) &&
        VerQueryValueW(info, L"\\VarFileInfo\\Translation", (void**)&language, &length) &&
        length >= 2 * sizeof(*language)) {
        swprintf_s(key, _countof(key), L"\\StringFileInfo\\%04x%04x\\FileDescription", language[0], language[1]);
        if (VerQueryValueW(info, key, (void**)&text, &length) && length) {
            text += wcsspn(text, L" \t");
            wcsncpy_s(name, capacity, text, _TRUNCATE);
        }
    }
    free(info);

    return name[0] != L'\0';
}

/* Version resources come from disk; cache per path. */
#define MORA_LAUNCHER_NAME_CACHE 64
#define MORA_LAUNCHER_NAME_CAPACITY 128

typedef struct {
    wchar_t path[MAX_PATH];
    wchar_t name[MORA_LAUNCHER_NAME_CAPACITY];
} mora_launcher_name_entry_t;

static mora_launcher_name_entry_t g_name_cache[MORA_LAUNCHER_NAME_CACHE];
static size_t g_name_cache_count, g_name_cache_next;

static void mora_launcher_program_name(const wchar_t* path, wchar_t* name, size_t capacity)
{
    wchar_t result[MORA_LAUNCHER_NAME_CAPACITY];

    for (size_t i = 0; i < g_name_cache_count; ++i) {
        if (_wcsicmp(g_name_cache[i].path, path) == 0) {
            wcsncpy_s(name, capacity, g_name_cache[i].name, _TRUNCATE);

            return;
        }
    }

    if (!mora_launcher_file_description(path, result, _countof(result))) {
        wcsncpy_s(result, _countof(result), mora_file_name(path), _TRUNCATE);

        wchar_t* dot = wcsrchr(result, L'.');

        if (dot) {
            *dot = L'\0';
        }
    }

    size_t at = g_name_cache_count < MORA_LAUNCHER_NAME_CACHE
        ? g_name_cache_count++ : g_name_cache_next++ % MORA_LAUNCHER_NAME_CACHE;

    wcsncpy_s(g_name_cache[at].path, _countof(g_name_cache[at].path), path, _TRUNCATE);
    wcsncpy_s(g_name_cache[at].name, _countof(g_name_cache[at].name), result, _TRUNCATE);
    wcsncpy_s(name, capacity, result, _TRUNCATE);
}

BOOL mora_launcher_window_app_name(HWND hwnd, wchar_t* name, size_t capacity)
{
    wchar_t path[MAX_PATH];

    if (!mora_window_image_path(hwnd, path, _countof(path)) || mora_is_app_frame_host_path(path)) {
        return FALSE;
    }

    mora_launcher_program_name(path, name, capacity);

    return name[0] != L'\0';
}
