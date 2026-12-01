#include "launcher.h"

#include <commctrl.h>
#include <process.h>
#include <shellapi.h>
#include <wchar.h>
#include <windowsx.h>

#include "canvas.h"
#include "catalog.h"
#include "common/array.h"
#include "common/dpi.h"
#include "log/log.h"

/* Common Controls version 6 gives the edit control Ctrl+A and IME support. */
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' " \
    "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

/* Sizes are in 96-DPI pixels. */
#define MORA_LAUNCHER_WIDTH 720
#define MORA_LAUNCHER_SEARCH 58
#define MORA_LAUNCHER_SECTION 32
#define MORA_LAUNCHER_ROW 40
#define MORA_LAUNCHER_ROWS 9
#define MORA_LAUNCHER_FOOTER 42
#define MORA_LAUNCHER_INSET 8
#define MORA_LAUNCHER_ICON 22
#define MORA_LAUNCHER_RADIUS 8
#define MORA_LAUNCHER_CORNER 12

#define MORA_LAUNCHER_QUERY_LIMIT 128
#define MORA_LAUNCHER_WHEEL_ROWS 3
#define MORA_LAUNCHER_STALE_MS (5 * 60 * 1000)
#define MORA_LAUNCHER_SHUTDOWN_WAIT_MS 150
#define MORA_LAUNCHER_CARET_TIMER 1

#define WM_MORA_LAUNCHER_REFRESH (WM_APP + 1)
#define WM_MORA_LAUNCHER_LOADED (WM_APP + 2)
#define WM_MORA_LAUNCHER_REDRAW (WM_APP + 3)
#define WM_MORA_LAUNCHER_WARM (WM_APP + 4)
#define MORA_LAUNCHER_WARM_BUDGET_MS 8

static const wchar_t MORA_LAUNCHER_CLASS[] = L"MoraWM.Launcher";

/* The popup is a layered window: the dark panel is slightly see-through. */
static const COLORREF MORA_TINT = RGB(10, 10, 12);
static const BYTE MORA_TINT_ALPHA = 0xe4;
static const COLORREF MORA_WHITE = RGB(255, 255, 255);
static const COLORREF MORA_TEXT = RGB(238, 238, 240);
static const COLORREF MORA_MUTED = RGB(150, 150, 156);
static const COLORREF MORA_FAINT = RGB(110, 110, 116);
static const COLORREF MORA_ERROR = RGB(245, 125, 125);

/* Match strength; lower ranks sort first. */
enum {
    MORA_RANK_EXACT,
    MORA_RANK_PREFIX,
    MORA_RANK_WORD,
    MORA_RANK_SUBSTRING,
    MORA_RANK_INITIALS,
    MORA_RANK_COUNT,
    MORA_RANK_NONE = -1,
};

typedef struct {
    const mora_launcher_app_t* app;
    int rank;
} mora_launcher_match_t;

typedef struct {
    RECT search, section, list, footer;
    int row;
} mora_launcher_layout_t;

static struct {
    HWND popup, search, previous, hotkey_receiver;
    HFONT search_font, row_font, small_font, glyph_font;
    HICON mark;
    UINT dpi;
    mora_canvas_t canvas;

    mora_launcher_catalog_t catalog, pending;
    HANDLE worker;
    ULONGLONG loaded_at;
    BOOL loaded, load_failed;

    /* Visible results, best first. Each points into the catalog. */
    const mora_launcher_app_t** hits;
    size_t hit_count, hit_capacity, top;
    int selected; /* -1 when nothing is selected. */
    mora_launcher_match_t* matches;
    size_t match_capacity;

    HIMAGELIST icons[2];
    /* Rendered app icons by system image list index, at icon_size pixels. */
    UINT32** icon_pixels;
    size_t icon_count;
    int icon_size;
    size_t warm_next; /* The next catalog app whose icon is prepared ahead of time. */
    UINT backdrop_dpi; /* The DPI the canvas' saved backdrop was drawn at. */
    RECT dirty; /* Client area waiting to be redrawn. */
    BOOL redraw_posted;
    POINT mouse;
    BOOL caret_visible, launch_failed, launching, composing, com_initialized;
} g = { .selected = -1 };

/* ---- Scale and layout --------------------------------------------------- */

static int mora_launcher_scale(int value)
{
    return mora_scale(value, g.dpi);
}

static mora_launcher_layout_t mora_launcher_layout(void)
{
    RECT client = { 0 };
    mora_launcher_layout_t layout = { .row = max(1, mora_launcher_scale(MORA_LAUNCHER_ROW)) };
    int inset = mora_launcher_scale(MORA_LAUNCHER_INSET);

    GetClientRect(g.popup, &client);
    layout.search = (RECT){ 0, 0, client.right, mora_launcher_scale(MORA_LAUNCHER_SEARCH) };
    layout.footer = (RECT){ 0, client.bottom - mora_launcher_scale(MORA_LAUNCHER_FOOTER), client.right, client.bottom };
    layout.section = (RECT){ inset, layout.search.bottom, client.right - inset,
        layout.search.bottom + mora_launcher_scale(MORA_LAUNCHER_SECTION) };
    layout.list = (RECT){ inset, layout.section.bottom, client.right - inset,
        max(layout.section.bottom, layout.footer.top - inset) };

    return layout;
}

static int mora_launcher_popup_height(void)
{
    return mora_launcher_scale(MORA_LAUNCHER_SEARCH + MORA_LAUNCHER_SECTION + MORA_LAUNCHER_INSET +
        MORA_LAUNCHER_FOOTER) + MORA_LAUNCHER_ROWS * mora_launcher_scale(MORA_LAUNCHER_ROW);
}

static size_t mora_launcher_visible_rows(void)
{
    mora_launcher_layout_t layout = mora_launcher_layout();

    return (size_t)max(1, (layout.list.bottom - layout.list.top) / layout.row);
}

static void mora_launcher_redraw(void);

/* A layered window gets WM_PAINT only after input messages, so a moving
 * mouse starves it. A posted message is handled before the next mouse move. */
static void mora_launcher_invalidate(const RECT* rect)
{
    RECT client = { 0 };

    if (!g.popup) {
        return;
    }
    GetClientRect(g.popup, &client);
    if (rect) {
        IntersectRect(&client, &client, rect);
    }
    UnionRect(&g.dirty, &g.dirty, &client);
    if (!g.redraw_posted && !IsRectEmpty(&g.dirty)) {
        g.redraw_posted = PostMessageW(g.popup, WM_MORA_LAUNCHER_REDRAW, 0, 0);
    }
}

/* The slot showing hit index, or an empty rect when it is scrolled out of view. */
static RECT mora_launcher_row_rect(int index)
{
    mora_launcher_layout_t layout = mora_launcher_layout();

    if (index < 0 || (size_t)index < g.top || (size_t)index - g.top >= mora_launcher_visible_rows()) {
        return (RECT){ 0 };
    }

    int top = layout.list.top + (int)((size_t)index - g.top) * layout.row;

    return (RECT){ layout.list.left, top, layout.list.right, top + layout.row };
}

static int CALLBACK mora_launcher_font_found(const LOGFONTW* font, const TEXTMETRICW* metrics,
    DWORD type, LPARAM found)
{
    (void)font;
    (void)metrics;
    (void)type;
    *(BOOL*)found = TRUE;

    return 0;
}

static const wchar_t* mora_launcher_face(const wchar_t* preferred, const wchar_t* fallback)
{
    LOGFONTW query = { .lfCharSet = DEFAULT_CHARSET };
    BOOL found = FALSE;
    HDC screen = GetDC(NULL);

    wcscpy_s(query.lfFaceName, _countof(query.lfFaceName), preferred);
    EnumFontFamiliesExW(screen, &query, mora_launcher_font_found, (LPARAM)&found, 0);
    ReleaseDC(NULL, screen);

    return found ? preferred : fallback;
}

static HFONT mora_launcher_font(const wchar_t* face, int size, int weight)
{
    /* Grayscale AA: ClearType fringes look wrong on the panel. */
    return CreateFontW(-mora_launcher_scale(size), 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_SWISS, face);
}

static void mora_launcher_set_scale(UINT dpi)
{
    if (g.dpi == dpi) {
        return;
    }

    static const wchar_t *text_face, *symbol_face;

    if (!text_face) {
        text_face = mora_launcher_face(L"Segoe UI Variable Text", L"Segoe UI");
        symbol_face = mora_launcher_face(L"Segoe Fluent Icons", L"Segoe MDL2 Assets");
    }

    HFONT old[] = { g.search_font, g.row_font, g.small_font, g.glyph_font };

    g.dpi = dpi;
    g.search_font = mora_launcher_font(text_face, 18, FW_NORMAL);
    g.row_font = mora_launcher_font(text_face, 14, FW_NORMAL);
    g.small_font = mora_launcher_font(text_face, 12, FW_NORMAL);
    g.glyph_font = mora_launcher_font(symbol_face, 16, FW_NORMAL);

    for (size_t i = 0; i < _countof(old); ++i) {
        DeleteObject(old[i]);
    }
}

/* ---- Search ------------------------------------------------------------ */

static BOOL mora_launcher_is_separator(wchar_t c)
{
    return c == L' ' || c == L'-' || c == L'_' || c == L'.' || c == L'(';
}

static int mora_launcher_rank(const wchar_t* name, const wchar_t* query)
{
    if (!*query || CompareStringOrdinal(name, -1, query, -1, TRUE) == CSTR_EQUAL) {
        return MORA_RANK_EXACT;
    }

    int offset = FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
        name, -1, query, -1, NULL, NULL, NULL, 0);

    if (offset == 0) {
        return MORA_RANK_PREFIX;
    }
    if (offset > 0) {
        return mora_launcher_is_separator(name[offset - 1]) ? MORA_RANK_WORD : MORA_RANK_SUBSTRING;
    }

    /* Initials and abbreviations match as an ordered subsequence. */
    for (; *query; ++query) {
        if (*query == L' ' || *query == L'\t') {
            continue;
        }
        while (*name && CompareStringOrdinal(name, 1, query, 1, TRUE) != CSTR_EQUAL) {
            ++name;
        }
        if (!*name++) {
            return MORA_RANK_NONE;
        }
    }

    return MORA_RANK_INITIALS;
}

static const wchar_t* mora_launcher_read_query(wchar_t* query, int capacity)
{
    int length = GetWindowTextW(g.search, query, capacity);

    while (length > 0 && (query[length - 1] == L' ' || query[length - 1] == L'\t')) {
        query[--length] = L'\0';
    }

    return query + wcsspn(query, L" \t");
}

static void mora_launcher_select(int index)
{
    if (!g.hit_count) {
        g.selected = -1;
        g.top = 0;
        return;
    }

    size_t rows = mora_launcher_visible_rows();
    int previous = g.selected;
    size_t previous_top = g.top;
    BOOL failed = g.launch_failed;

    g.selected = min(max(index, 0), (int)g.hit_count - 1);
    if ((size_t)g.selected < g.top) {
        g.top = (size_t)g.selected;
    } else if ((size_t)g.selected >= g.top + rows) {
        g.top = (size_t)g.selected + 1 - rows;
    }
    g.launch_failed = FALSE;

    if (failed || g.top != previous_top) {
        mora_launcher_invalidate(NULL);
    } else if (g.selected != previous) {
        /* Hovering only repaints the two rows that changed. */
        RECT old_row = mora_launcher_row_rect(previous);
        RECT new_row = mora_launcher_row_rect(g.selected);

        mora_launcher_invalidate(&old_row);
        mora_launcher_invalidate(&new_row);
    }
}

static void mora_launcher_filter(PCIDLIST_ABSOLUTE keep_selection)
{
    wchar_t query[MORA_LAUNCHER_QUERY_LIMIT + 1];
    const wchar_t* term = mora_launcher_read_query(query, _countof(query));
    size_t matched = 0;
    int selected = 0;

    g.hit_count = 0;
    g.top = 0;

    const mora_launcher_app_t** hits = mora_array_reserve(g.hits, &g.hit_capacity,
        g.catalog.count, sizeof(*hits));
    if (hits) {
        g.hits = hits;
    }
    mora_launcher_match_t* matches = mora_array_reserve(g.matches, &g.match_capacity,
        g.catalog.count, sizeof(*matches));
    if (matches) {
        g.matches = matches;
    }

    if (hits && matches) {
        for (size_t i = 0; i < g.catalog.count; ++i) {
            int rank = mora_launcher_rank(g.catalog.apps[i].name, term);

            if (rank != MORA_RANK_NONE) {
                g.matches[matched++] = (mora_launcher_match_t){ &g.catalog.apps[i], rank };
            }
        }

        /* Grouping by rank keeps the catalog's order: pins first, then by name. */
        for (int rank = 0; rank < MORA_RANK_COUNT; ++rank) {
            for (size_t i = 0; i < matched; ++i) {
                if (g.matches[i].rank != rank) {
                    continue;
                }
                if (keep_selection && ILIsEqual(keep_selection, g.matches[i].app->id)) {
                    selected = (int)g.hit_count;
                }
                g.hits[g.hit_count++] = g.matches[i].app;
            }
        }
    }

    mora_launcher_select(selected);
    mora_launcher_invalidate(NULL);
}

static const mora_launcher_app_t* mora_launcher_selected_app(void)
{
    return g.selected >= 0 && (size_t)g.selected < g.hit_count ? g.hits[g.selected] : NULL;
}

/* ---- Catalog loading ---------------------------------------------------- */

static unsigned __stdcall mora_launcher_worker(void* popup)
{
    HRESULT result = mora_launcher_load_catalog(&g.pending);

    PostMessageW(popup, WM_MORA_LAUNCHER_LOADED, 0, (LPARAM)result);

    return 0;
}

static void mora_launcher_refresh(void)
{
    if (g.worker) {
        return;
    }

    g.worker = (HANDLE)_beginthreadex(NULL, 0, mora_launcher_worker, g.popup, 0, NULL);
    if (!g.worker) {
        mora_log(L"launcher: could not start app search");
        g.load_failed = TRUE;
    }
}

static void mora_launcher_loaded(HRESULT result)
{
    if (!g.worker) {
        return;
    }

    WaitForSingleObject(g.worker, INFINITE);
    CloseHandle(g.worker);
    g.worker = NULL;

    if (FAILED(result)) {
        mora_log(L"launcher: could not enumerate apps (0x%08lx)", result);
        mora_launcher_free_catalog(&g.pending);
        g.load_failed = !g.loaded;
        mora_launcher_invalidate(NULL);
        return;
    }

    const mora_launcher_app_t* selected = mora_launcher_selected_app();
    PIDLIST_ABSOLUTE keep = selected ? ILCloneFull(selected->id) : NULL;
    mora_launcher_catalog_t old = g.catalog;

    g.catalog = g.pending;
    g.pending = (mora_launcher_catalog_t){ 0 };
    g.loaded = TRUE;
    g.load_failed = FALSE;
    g.loaded_at = GetTickCount64();
    mora_launcher_filter(keep);
    mora_launcher_free_catalog(&old);
    CoTaskMemFree(keep);
    g.warm_next = 0;
    PostMessageW(g.popup, WM_MORA_LAUNCHER_WARM, 0, 0);
}

/* ---- Showing, hiding and launching -------------------------------------- */

static void mora_launcher_close(BOOL restore_focus)
{
    if (!g.popup || !IsWindowVisible(g.popup)) {
        return;
    }

    HWND previous = g.previous;

    g.previous = NULL;
    g.composing = FALSE;
    KillTimer(g.popup, MORA_LAUNCHER_CARET_TIMER);
    if (restore_focus && IsWindowVisible(previous)) {
        SetForegroundWindow(previous);
    }
    ShowWindow(g.popup, SW_HIDE);
}

void mora_launcher_dismiss(void)
{
    mora_launcher_close(TRUE);
}

static HMONITOR mora_launcher_target_monitor(HWND foreground)
{
    HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL);
    POINT cursor = { 0 };

    if (!monitor) {
        GetCursorPos(&cursor);
        monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    }

    return monitor;
}

static void mora_launcher_invalidate_search(void)
{
    RECT search = mora_launcher_layout().search;

    mora_launcher_invalidate(&search);
}

static void mora_launcher_restart_caret(void)
{
    g.caret_visible = TRUE;
    SetTimer(g.popup, MORA_LAUNCHER_CARET_TIMER, GetCaretBlinkTime(), NULL);
    mora_launcher_invalidate_search();
}

void mora_launcher_toggle(void)
{
    if (!g.popup || g.launching) {
        return;
    }

    if (IsWindowVisible(g.popup)) {
        mora_launcher_dismiss();
        return;
    }

    HWND foreground = GetForegroundWindow();
    HMONITOR monitor = mora_launcher_target_monitor(foreground);
    MONITORINFO info = { .cbSize = sizeof(info) };

    if (!GetMonitorInfoW(monitor, &info)) {
        return;
    }

    g.previous = foreground;
    g.launch_failed = FALSE;
    mora_launcher_set_scale(mora_dpi_of_monitor(monitor));

    /* The catalog is loaded at startup; reload it now and then so new installs show up. */
    if (!g.loaded || GetTickCount64() - g.loaded_at > MORA_LAUNCHER_STALE_MS) {
        mora_launcher_refresh();
    }

    RECT area = info.rcWork;
    int margin = mora_launcher_scale(12);
    int width = max(1, min(mora_launcher_scale(MORA_LAUNCHER_WIDTH), area.right - area.left - 2 * margin));
    int height = max(1, min(mora_launcher_popup_height(), area.bottom - area.top - 2 * margin));

    SetWindowPos(g.popup, HWND_TOPMOST, area.left + (area.right - area.left - width) / 2,
        area.top + (area.bottom - area.top - height) / 4, width, height, SWP_NOACTIVATE);

    if (GetWindowTextLengthW(g.search)) {
        SetWindowTextW(g.search, L""); /* Refilters through EN_CHANGE. */
    } else {
        mora_launcher_filter(NULL);
    }

    GetCursorPos(&g.mouse);
    mora_launcher_redraw();
    ShowWindow(g.popup, SW_SHOWNOACTIVATE);

    if (SetForegroundWindow(g.popup)) {
        SetFocus(g.search);
        mora_launcher_restart_caret();
    } else {
        mora_launcher_close(FALSE);
    }
}

static void mora_launcher_open_selection(void)
{
    const mora_launcher_app_t* app = mora_launcher_selected_app();

    if (g.launching || !IsWindowVisible(g.popup) || !app) {
        return;
    }

    /* Shell execution can pump messages while a fresh catalog replaces the old one. */
    PIDLIST_ABSOLUTE id = ILCloneFull(app->id);
    SHELLEXECUTEINFOW info = {
        .cbSize = sizeof(info),
        .fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI,
        .hwnd = g.popup,
        .lpIDList = id,
        .nShow = SW_SHOWNORMAL,
    };

    g.launching = TRUE;
    BOOL launched = id && ShellExecuteExW(&info);
    DWORD error = !id ? ERROR_OUTOFMEMORY : launched ? ERROR_SUCCESS : GetLastError();

    CoTaskMemFree(id);
    g.launching = FALSE;

    if (launched) {
        mora_launcher_close(FALSE);
    } else {
        mora_log(L"launcher: could not open app (error %lu)", error);
        g.launch_failed = TRUE;
        mora_launcher_invalidate(NULL);
    }
}

static void mora_launcher_move_selection(WPARAM key)
{
    int page = (int)mora_launcher_visible_rows();
    int step = key == VK_UP ? -1 : key == VK_DOWN ? 1 : key == VK_PRIOR ? -page : page;

    mora_launcher_select(g.selected + step);
}

static void mora_launcher_scroll(int rows)
{
    size_t visible = mora_launcher_visible_rows();
    size_t last_top = g.hit_count > visible ? g.hit_count - visible : 0;
    ptrdiff_t top = (ptrdiff_t)g.top + rows;

    g.top = (size_t)min(max(top, 0), (ptrdiff_t)last_top);
    mora_launcher_invalidate(NULL);
}

static int mora_launcher_row_at(POINT point)
{
    mora_launcher_layout_t layout = mora_launcher_layout();

    if (!PtInRect(&layout.list, point)) {
        return -1;
    }

    size_t index = g.top + (size_t)((point.y - layout.list.top) / layout.row);

    return index < g.hit_count ? (int)index : -1;
}

/* ---- Search box input --------------------------------------------------- */

/* Ctrl+Backspace: the edit control would type a DEL box instead. */
static void mora_launcher_delete_word(HWND edit)
{
    DWORD start = 0, end = 0;
    wchar_t text[MORA_LAUNCHER_QUERY_LIMIT + 1];

    SendMessageW(edit, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
    if (start == end) {
        GetWindowTextW(edit, text, _countof(text));
        while (start > 0 && text[start - 1] == L' ') {
            --start;
        }
        while (start > 0 && text[start - 1] != L' ') {
            --start;
        }
        SendMessageW(edit, EM_SETSEL, start, end);
    }
    SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)L"");
}

static LRESULT CALLBACK mora_launcher_input(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclass, DWORD_PTR data)
{
    (void)subclass;
    (void)data;

    switch (msg) {
    case WM_IME_STARTCOMPOSITION:
        g.composing = TRUE;
        break;
    case WM_IME_ENDCOMPOSITION:
        g.composing = FALSE;
        break;
    case WM_KEYDOWN:
        if (g.composing) {
            break;
        }
        switch (wParam) {
        case VK_ESCAPE:
            mora_launcher_dismiss();
            return 0;
        case VK_RETURN:
            mora_launcher_open_selection();
            return 0;
        case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT:
            mora_launcher_move_selection(wParam);
            return 0;
        case VK_BACK:
            if (GetKeyState(VK_CONTROL) < 0) {
                mora_launcher_delete_word(hwnd);
                return 0;
            }
            break;
        }
        break;
    case WM_CHAR:
        /* TranslateMessage also queues characters for the keys handled above. */
        if (!g.composing && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == 0x7f)) {
            return 0;
        }
        break;
    }

    LRESULT result = DefSubclassProc(hwnd, msg, wParam, lParam);

    /* The search box is drawn by the popup, so redraw after anything that may move the caret. */
    if (msg == WM_KEYDOWN || msg == WM_CHAR || msg == EM_SETSEL || msg == EM_REPLACESEL) {
        mora_launcher_restart_caret();
    }

    return result;
}

/* ---- Drawing ------------------------------------------------------------ */

static HIMAGELIST mora_launcher_icon_list(int size)
{
    static const IID image_list_iid = { 0x46eb5926, 0x582e, 0x4017,
        { 0x9f, 0xdf, 0xe8, 0x99, 0x8d, 0xaa, 0x09, 0x50 } };
    static const int kinds[] = { SHIL_LARGE, SHIL_EXTRALARGE };
    HIMAGELIST best = NULL;

    /* Use the smallest system list at least as big as the icon, else the biggest. */
    for (int i = 0; i < 2; ++i) {
        int width = 0, height = 0;

        if (!g.icons[i] && FAILED(SHGetImageList(kinds[i], &image_list_iid, (void**)&g.icons[i]))) {
            g.icons[i] = NULL;
        }
        if (g.icons[i] && ImageList_GetIconSize(g.icons[i], &width, &height)) {
            best = g.icons[i];
            if (width >= size) {
                break;
            }
        }
    }

    return best;
}

static void mora_launcher_free_icons(void)
{
    for (size_t i = 0; i < g.icon_count; ++i) {
        free(g.icon_pixels[i]);
    }
    free(g.icon_pixels);
    g.icon_pixels = NULL;
    g.icon_count = 0;
}

/* Icons are rendered once per size and reused: extracting one is slow. */
static const UINT32* mora_launcher_icon_pixels(int index, int size)
{
    if (index < 0) {
        return NULL;
    }
    if (g.icon_size != size) {
        mora_launcher_free_icons();
        g.icon_size = size;
    }
    if ((size_t)index >= g.icon_count) {
        size_t count = max((size_t)index + 1, 2 * g.icon_count);
        UINT32** grown = realloc(g.icon_pixels, count * sizeof(*grown));

        if (!grown) {
            return NULL;
        }
        ZeroMemory(grown + g.icon_count, (count - g.icon_count) * sizeof(*grown));
        g.icon_pixels = grown;
        g.icon_count = count;
    }
    if (!g.icon_pixels[index]) {
        HIMAGELIST list = mora_launcher_icon_list(size);
        HICON icon = list ? ImageList_GetIcon(list, index, ILD_NORMAL) : NULL;

        g.icon_pixels[index] = mora_canvas_render_icon(&g.canvas, icon, size);
        if (icon) {
            DestroyIcon(icon);
        }
    }

    return g.icon_pixels[index];
}

static void mora_launcher_draw_app_icon(int index, int left, int top, int size)
{
    mora_canvas_blit(&g.canvas, mora_launcher_icon_pixels(index, size), left, top, size);
}

/* Prepares catalog icons a few at a time while idle, so scrolling never waits for one. */
static void mora_launcher_warm_icons(void)
{
    int size = mora_launcher_scale(MORA_LAUNCHER_ICON);
    LARGE_INTEGER frequency, start, now;

    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);

    if (!g.canvas.scratch && !mora_canvas_resize(&g.canvas, mora_launcher_scale(MORA_LAUNCHER_WIDTH),
        mora_launcher_popup_height())) {
        return;
    }
    while (g.warm_next < g.catalog.count) {
        mora_launcher_icon_pixels(g.catalog.apps[g.warm_next++].icon, size);
        QueryPerformanceCounter(&now);
        if ((now.QuadPart - start.QuadPart) * 1000 >= MORA_LAUNCHER_WARM_BUDGET_MS * frequency.QuadPart) {
            break;
        }
    }
    if (g.warm_next < g.catalog.count) {
        PostMessageW(g.popup, WM_MORA_LAUNCHER_WARM, 0, 0);
    }
}

static void mora_launcher_text(HFONT font, const wchar_t* text, RECT rect, UINT flags, COLORREF color)
{
    mora_canvas_text(&g.canvas, font, text, -1, rect, rect, DT_VCENTER | flags, color, 255);
}

static int mora_launcher_width(HFONT font, const wchar_t* text)
{
    return mora_canvas_text_width(&g.canvas, font, text, -1);
}

static void mora_launcher_paint_search(RECT area)
{
    wchar_t text[MORA_LAUNCHER_QUERY_LIMIT + 1];
    int length = GetWindowTextW(g.search, text, _countof(text));
    int pad = mora_launcher_scale(20);
    RECT field = { mora_launcher_scale(52), area.top, area.right - pad, area.bottom };
    DWORD start = 0, end = 0;

    if (!length) {
        mora_launcher_text(g.search_font, L"Search apps\x2026", field, 0, MORA_FAINT);
    }

    SendMessageW(g.search, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
    start = min(start, (DWORD)length);
    end = min(end, (DWORD)length);

    /* Scroll long queries so the caret stays in view. */
    int caret = mora_canvas_text_width(&g.canvas, g.search_font, text, (int)end);
    int shift = max(0, caret - (field.right - field.left) + mora_launcher_scale(2));
    int left = field.left - shift;
    int height = mora_launcher_scale(24);
    int top = area.top + (area.bottom - area.top - height) / 2;

    if (start != end) {
        int from = mora_canvas_text_width(&g.canvas, g.search_font, text, (int)start);
        RECT selection = { max(field.left, left + from), top, min(field.right, left + caret), top + height };

        mora_canvas_fill(&g.canvas, selection, mora_launcher_scale(3), RGB(110, 140, 255), 0x70);
    }

    mora_canvas_text(&g.canvas, g.search_font, text, length, (RECT){ left, area.top, field.right, area.bottom },
        field, DT_VCENTER, MORA_TEXT, 255);

    if (g.caret_visible && GetFocus() == g.search) {
        int x = min(left + caret, field.right - 1);

        mora_canvas_fill(&g.canvas, (RECT){ x, top, x + max(1, mora_launcher_scale(1)), top + height }, 0, MORA_TEXT, 255);
    }
}

static void mora_launcher_paint_row(RECT area, const mora_launcher_app_t* app, BOOL selected)
{
    int pad = mora_launcher_scale(10);
    int icon = mora_launcher_scale(MORA_LAUNCHER_ICON);
    const wchar_t* kind = L"Application";

    if (selected) {
        mora_canvas_fill(&g.canvas, area, mora_launcher_scale(MORA_LAUNCHER_RADIUS), MORA_WHITE, 0x1c);
    }

    mora_launcher_draw_app_icon(app->icon, area.left + pad, area.top + (area.bottom - area.top - icon) / 2, icon);

    RECT label = { area.right - pad - mora_launcher_width(g.row_font, kind), area.top, area.right - pad, area.bottom };
    RECT name = { area.left + 2 * pad + icon, area.top, label.left - pad, area.bottom };

    mora_launcher_text(g.row_font, app->name, name, DT_END_ELLIPSIS, MORA_TEXT);
    mora_launcher_text(g.row_font, kind, label, 0, MORA_MUTED);
}

static const wchar_t* mora_launcher_status(void)
{
    if (g.load_failed) {
        return L"Couldn\x2019t load apps";
    }
    if (!g.loaded) {
        return L"Loading apps\x2026";
    }

    return g.catalog.count ? L"No results" : L"No apps found";
}

static BOOL mora_launcher_touches(const RECT* dirty, RECT area)
{
    RECT overlap;

    return IntersectRect(&overlap, dirty, &area);
}

/* Draws the list parts that touch dirty, or all of them when dirty is NULL. */
static void mora_launcher_paint_list(const mora_launcher_layout_t* layout, const RECT* dirty)
{
    RECT section = layout->section;

    if (!dirty || mora_launcher_touches(dirty, section)) {
        mora_canvas_restore(&g.canvas, section);
        section.left += mora_launcher_scale(10);
        mora_launcher_text(g.small_font, GetWindowTextLengthW(g.search) ? L"Results" : L"Applications",
            section, 0, MORA_MUTED);
    }

    if (!g.hit_count) {
        if (!dirty) {
            mora_launcher_text(g.row_font, mora_launcher_status(), layout->list, DT_CENTER, MORA_MUTED);
        }
        return;
    }

    for (size_t i = g.top; i < g.hit_count; ++i) {
        int top = layout->list.top + (int)(i - g.top) * layout->row;
        RECT row = { layout->list.left, top, layout->list.right, top + layout->row };

        if (top + layout->row > layout->list.bottom) {
            break;
        }
        if (dirty && !mora_launcher_touches(dirty, row)) {
            continue;
        }
        if (dirty) {
            mora_canvas_restore(&g.canvas, row);
        }
        mora_launcher_paint_row(row, g.hits[i], (int)i == g.selected);
    }
}

/* Draws "label [key]" ending at right; returns where the next item should end. */
static int mora_launcher_paint_hint(RECT footer, int right, const wchar_t* label, const wchar_t* key)
{
    int pad = mora_launcher_scale(6);
    int key_width = max(mora_launcher_scale(22), mora_launcher_width(g.small_font, key) + 2 * pad);
    int key_height = mora_launcher_scale(22);
    int top = footer.top + (footer.bottom - footer.top - key_height) / 2;
    RECT cap = { right - key_width, top, right, top + key_height };
    int label_width = mora_launcher_width(g.small_font, label);

    mora_canvas_fill(&g.canvas, cap, mora_launcher_scale(5), MORA_WHITE, 0x1c);
    mora_launcher_text(g.small_font, key, cap, DT_CENTER, MORA_TEXT);
    mora_launcher_text(g.small_font, label, (RECT){ cap.left - pad - label_width, footer.top, cap.left - pad, footer.bottom },
        0, MORA_TEXT);

    return cap.left - pad - label_width;
}

static void mora_launcher_paint_footer(RECT footer)
{
    int pad = mora_launcher_scale(14);
    int mark = mora_launcher_scale(16);
    wchar_t summary[48];

    int right = mora_launcher_paint_hint(footer, footer.right - pad, L"Close", L"Esc");
    int divider = right - pad;

    mora_canvas_fill(&g.canvas, (RECT){ divider, footer.top + mora_launcher_scale(13), divider + 1,
        footer.bottom - mora_launcher_scale(13) }, 0, MORA_WHITE, 0x28);
    if (g.hit_count) {
        right = mora_launcher_paint_hint(footer, divider - pad, L"Open Application", L"\x21B5");
    }

    if (g.launch_failed) {
        wcscpy_s(summary, _countof(summary), L"Couldn\x2019t open this app");
    } else {
        swprintf_s(summary, _countof(summary), g.hit_count == 1 ? L"%zu app" : L"%zu apps", g.hit_count);
    }
    mora_launcher_text(g.small_font, summary, (RECT){ pad + mark + mora_launcher_scale(8), footer.top,
        max(pad, right - pad), footer.bottom }, DT_END_ELLIPSIS, g.launch_failed ? MORA_ERROR : MORA_MUTED);
}

/* The parts that never change while the popup is open, drawn once per size and DPI. */
static void mora_launcher_paint_backdrop(RECT client, const mora_launcher_layout_t* layout)
{
    int radius = mora_launcher_scale(MORA_LAUNCHER_CORNER);
    int pad = mora_launcher_scale(20);
    int footer_pad = mora_launcher_scale(14);
    int mark = mora_launcher_scale(16);
    RECT search = layout->search;
    RECT footer = layout->footer;

    /* Outside the rounded panel stays fully transparent. */
    mora_canvas_clear(&g.canvas, MORA_TINT, 0);
    mora_canvas_fill(&g.canvas, client, radius, MORA_TINT, MORA_TINT_ALPHA);
    mora_canvas_outline(&g.canvas, client, radius, MORA_WHITE, 0x22);
    mora_launcher_text(g.glyph_font, L"\xE721", (RECT){ pad, search.top, mora_launcher_scale(52), search.bottom },
        0, MORA_MUTED);
    mora_canvas_fill(&g.canvas, (RECT){ 0, search.bottom - 1, search.right, search.bottom }, 0, MORA_WHITE, 0x18);
    mora_canvas_fill(&g.canvas, (RECT){ 0, footer.top, footer.right, footer.top + 1 }, 0, MORA_WHITE, 0x18);
    mora_canvas_icon(&g.canvas, g.mark, footer_pad, footer.top + (footer.bottom - footer.top - mark) / 2, mark);
}

/* Redraws whatever mora_launcher_invalidate collected. */
static void mora_launcher_redraw(void)
{
    RECT client;
    RECT dirty = g.dirty;

    g.dirty = (RECT){ 0 };
    g.redraw_posted = FALSE;
    GetClientRect(g.popup, &client);
    if (IsRectEmpty(&dirty)) {
        return;
    }
    if (mora_canvas_resize(&g.canvas, client.right, client.bottom)) {
        mora_launcher_layout_t layout = mora_launcher_layout();
        BOOL full = EqualRect(&dirty, &client);

        if (!g.canvas.saved || g.backdrop_dpi != g.dpi) {
            mora_launcher_paint_backdrop(client, &layout);
            mora_canvas_save(&g.canvas);
            g.backdrop_dpi = g.dpi;
            full = TRUE;
        } else if (full) {
            mora_canvas_restore(&g.canvas, client);
        }

        /* Small updates (hover, caret) only redraw and send the parts they touch. */
        if (full) {
            mora_launcher_paint_search(layout.search);
            mora_launcher_paint_list(&layout, NULL);
            mora_launcher_paint_footer(layout.footer);
            mora_canvas_present(&g.canvas, g.popup, NULL);
        } else {
            if (mora_launcher_touches(&dirty, layout.search)) {
                mora_canvas_restore(&g.canvas, layout.search);
                mora_launcher_paint_search(layout.search);
                UnionRect(&dirty, &dirty, &layout.search);
            }
            mora_launcher_paint_list(&layout, &dirty);
            mora_canvas_present(&g.canvas, g.popup, &dirty);
        }
    }
}

/* Keeps clicks on the transparent corners out of the popup. */
static void mora_launcher_shape(HWND hwnd)
{
    RECT client;
    int diameter = 2 * mora_launcher_scale(MORA_LAUNCHER_CORNER);

    GetClientRect(hwnd, &client);
    HRGN region = CreateRoundRectRgn(0, 0, client.right + 1, client.bottom + 1, diameter, diameter);

    if (region && !SetWindowRgn(hwnd, region, TRUE)) {
        DeleteObject(region);
    }
}

/* ---- Window ------------------------------------------------------------- */

static BOOL mora_launcher_create_search(HWND hwnd, HINSTANCE instance)
{
    /* A zero-size edit control holds the query, caret and IME state; the popup draws it. */
    g.search = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 0, 0, hwnd, NULL, instance, NULL);

    if (!g.search || !SetWindowSubclass(g.search, mora_launcher_input, 0, 0)) {
        return FALSE;
    }

    SendMessageW(g.search, EM_SETLIMITTEXT, MORA_LAUNCHER_QUERY_LIMIT, 0);

    return TRUE;
}

static LRESULT CALLBACK mora_launcher_window(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        return mora_launcher_create_search(hwnd, ((const CREATESTRUCTW*)lParam)->hInstance) ? 0 : -1;
    case WM_CLOSE:
        mora_launcher_dismiss();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            mora_launcher_close(FALSE);
        }
        break;
    case WM_COMMAND:
        if ((HWND)lParam == g.search && HIWORD(wParam) == EN_CHANGE) {
            g.launch_failed = FALSE;
            mora_launcher_filter(NULL);
        }
        return 0;
    case WM_MOUSEMOVE: {
        POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }, screen = point;
        int row = mora_launcher_row_at(point);

        /* Only real movement selects, not the list scrolling under a still pointer. */
        ClientToScreen(hwnd, &screen);
        if ((screen.x != g.mouse.x || screen.y != g.mouse.y) && row >= 0 && row != g.selected) {
            mora_launcher_select(row);
        }
        g.mouse = screen;
        return 0;
    }
    case WM_LBUTTONUP: {
        int row = mora_launcher_row_at((POINT){ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });

        if (row >= 0) {
            mora_launcher_select(row);
            mora_launcher_open_selection();
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        mora_launcher_scroll(GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -MORA_LAUNCHER_WHEEL_ROWS : MORA_LAUNCHER_WHEEL_ROWS);
        return 0;
    case WM_TIMER:
        if (wParam == MORA_LAUNCHER_CARET_TIMER) {
            g.caret_visible = !g.caret_visible;
            mora_launcher_invalidate_search();
            return 0;
        }
        break;
    case WM_MORA_LAUNCHER_REFRESH:
        mora_launcher_refresh();
        return 0;
    case WM_MORA_LAUNCHER_LOADED:
        mora_launcher_loaded((HRESULT)lParam);
        return 0;
    case WM_SIZE:
        mora_launcher_shape(hwnd);
        return 0;
    case WM_DPICHANGED: {
        const RECT* rect = (const RECT*)lParam;

        mora_launcher_set_scale(LOWORD(wParam));
        SetWindowPos(hwnd, NULL, rect->left, rect->top, rect->right - rect->left,
            rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        mora_launcher_close(FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;

        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        mora_launcher_invalidate(NULL);
        return 0;
    }
    case WM_MORA_LAUNCHER_WARM:
        mora_launcher_warm_icons();
        return 0;
    case WM_MORA_LAUNCHER_REDRAW:
        mora_launcher_redraw();
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void mora_launcher_register_hotkey(HWND receiver)
{
    if (RegisterHotKey(receiver, MORA_LAUNCHER_HOTKEY, MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
        g.hotkey_receiver = receiver;
    } else if (RegisterHotKey(receiver, MORA_LAUNCHER_HOTKEY, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
        g.hotkey_receiver = receiver;
        mora_log(L"launcher: using Ctrl+Alt+Space because Alt+Space is unavailable");
    } else {
        mora_log(L"launcher: Alt+Space and Ctrl+Alt+Space are unavailable (error %lu)", GetLastError());
    }
}

void mora_launcher_init(HINSTANCE instance, HWND hotkey_receiver)
{
    WNDCLASSW cls = {
        .lpfnWndProc = mora_launcher_window,
        .hInstance = instance,
        .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
        .lpszClassName = MORA_LAUNCHER_CLASS,
    };

    if (RegisterClassW(&cls)) {
        g.popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, MORA_LAUNCHER_CLASS, L"MoraWM Launcher",
            WS_POPUP, 0, 0, 0, 0, NULL, NULL, instance, NULL);
    }
    if (!g.popup) {
        mora_log(L"launcher: could not create popup (error %lu)", GetLastError());
        return;
    }

    mora_launcher_set_scale(GetDpiForSystem());
    g.com_initialized = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    g.mark = LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 64, 64, 0);
    mora_launcher_register_hotkey(hotkey_receiver);

    /* Load apps once the message loop runs, so the first open is instant. */
    PostMessageW(g.popup, WM_MORA_LAUNCHER_REFRESH, 0, 0);
}

void mora_launcher_dispose(void)
{
    if (g.hotkey_receiver) {
        UnregisterHotKey(g.hotkey_receiver, MORA_LAUNCHER_HOTKEY);
    }
    if (g.popup) {
        DestroyWindow(g.popup);
    }

    HFONT fonts[] = { g.search_font, g.row_font, g.small_font, g.glyph_font };

    for (size_t i = 0; i < _countof(fonts); ++i) {
        DeleteObject(fonts[i]);
    }
    if (g.mark) {
        DestroyIcon(g.mark);
    }
    mora_canvas_free(&g.canvas);
    mora_launcher_free_icons();

    /* Shell extensions can stall. The process is exiting, so leave an
     * unfinished worker's private catalog alone. */
    if (!g.worker || WaitForSingleObject(g.worker, MORA_LAUNCHER_SHUTDOWN_WAIT_MS) == WAIT_OBJECT_0) {
        mora_launcher_free_catalog(&g.pending);
    }
    if (g.worker) {
        CloseHandle(g.worker);
    }

    mora_launcher_free_catalog(&g.catalog);
    free(g.hits);
    free(g.matches);

    if (g.com_initialized) {
        CoUninitialize();
    }

    ZeroMemory(&g, sizeof(g));
    g.selected = -1;
}
