#define COBJMACROS
#include "catalog.h"

#include "common/array.h"

#include <stdio.h>
#include <wctype.h>

typedef struct {
    wchar_t** names;
    size_t count, capacity;
} mora_launcher_pins_t;

static const wchar_t* const MORA_CLUTTER_WORDS[] = {
    L"uninstall", L"uninstaller", L"help", L"readme", L"manual", L"manuals",
    L"documentation", L"docs", L"license", L"faq", L"website",
};

/* Targets with these extensions run something; any other file or folder is
 * opened as a document. */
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
        return FALSE; /* An app ID, which always names a program. */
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

/* Taskbar pins are plain shortcuts named after the app they open. */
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

    /* Skip unnamed entries and web links, which are not apps. Web links must
     * be dropped before their icon is looked up: that loads Windows' internet
     * shortcut handler, which writes to the protected Favorites folder. */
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

    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
        first->name, -1, second->name, -1, NULL, NULL, 0) - CSTR_EQUAL;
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

    /* Sorted once here, so searching only has to keep this order. */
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
