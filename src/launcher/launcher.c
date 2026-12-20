#include "launcher.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <process.h>
#include <shellapi.h>
#include <string.h>
#include <wchar.h>
#include <windowsx.h>

#include "bar/bar.h"
#include "canvas.h"
#include "catalog.h"
#include "common/array.h"
#include "common/dpi.h"
#include "log/log.h"
#include "manager/manager.h"

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' " \
    "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

/* 96-DPI pixels. */
#define MORA_LAUNCHER_WIDTH 720
#define MORA_LAUNCHER_SEARCH 58
#define MORA_LAUNCHER_SECTION 32
#define MORA_LAUNCHER_ROW 40
#define MORA_LAUNCHER_ROWS 9
#define MORA_LAUNCHER_FOOTER 42
#define MORA_LAUNCHER_INSET 8
#define MORA_LAUNCHER_ICON 22
#define MORA_LAUNCHER_CHIP 22
#define MORA_LAUNCHER_MARK 28
#define MORA_LAUNCHER_RADIUS 8

#define MORA_LAUNCHER_QUERY_LIMIT 128
#define MORA_LAUNCHER_WHEEL_ROWS 3
#define MORA_LAUNCHER_STALE_MS (5 * 60 * 1000)
#define MORA_LAUNCHER_SHUTDOWN_WAIT_MS 150
#define MORA_LAUNCHER_CARET_TIMER 1

#define WM_MORA_LAUNCHER_REFRESH (WM_APP + 1)
#define WM_MORA_LAUNCHER_LOADED (WM_APP + 2)
#define WM_MORA_LAUNCHER_REDRAW (WM_APP + 3)
#define WM_MORA_LAUNCHER_WARM (WM_APP + 4)
#define MORA_LAUNCHER_WARM_BUDGET_MS 4
#define MORA_LAUNCHER_DIRTY_MAX 12
#define MORA_LAUNCHER_OVERLAY_ROWS 32

static const wchar_t MORA_LAUNCHER_CLASS[] = L"MoraWM.Launcher";

static const COLORREF MORA_PANEL = RGB(10, 10, 12);
static const COLORREF MORA_BORDER = RGB(58, 58, 63);
static const COLORREF MORA_WHITE = RGB(255, 255, 255);
static const COLORREF MORA_TEXT = RGB(238, 238, 240);
static const COLORREF MORA_MUTED = RGB(160, 160, 167);
static const COLORREF MORA_FAINT = RGB(130, 130, 137);
static const COLORREF MORA_ERROR = RGB(245, 125, 125);

/* Lower ranks sort first. */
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

typedef enum {
    MORA_LAUNCHER_ITEM_WINDOW,
    MORA_LAUNCHER_ITEM_APP,
} mora_launcher_item_kind_t;

typedef struct {
    HWND hwnd;
    DWORD pid;
    mora_index_t workspace;
    BOOL current; /* Its workspace is on screen. */
    wchar_t app[128];
    wchar_t title[MORA_TITLE_CAPACITY];
} mora_launcher_open_t;

typedef struct {
    mora_launcher_item_kind_t kind;
    const mora_launcher_app_t* app;
    const mora_launcher_open_t* window;
} mora_launcher_item_t;

typedef struct {
    BOOL named;
    int title_rank;
} mora_launcher_ranked_open_t;

typedef struct {
    HWND hwnd;
    DWORD pid;
    int size;
    UINT32* pixels;
} mora_launcher_window_icon_t;

typedef struct {
    RECT search, section, list, footer;
    int row;
} mora_launcher_layout_t;

static struct {
    HWND popup, search, previous, hotkey_receiver;
    HFONT search_font, row_font, small_font, glyph_font;
    UINT32* mark_pixels;
    int mark_size;
    UINT dpi;
    mora_canvas_t canvas;
    mora_canvas_t row_canvas;
    UINT32* row_normal[MORA_LAUNCHER_OVERLAY_ROWS];
    UINT32* row_selected[MORA_LAUNCHER_OVERLAY_ROWS];
    BOOL row_overlay_valid[MORA_LAUNCHER_OVERLAY_ROWS];
    UINT32* row_overlay_scratch;
    UINT32* row_selected_bg;
    int row_overlay_width, row_overlay_height;
    UINT32* footer_cache[3];
    BOOL footer_cache_valid[3];
    int footer_cache_width, footer_cache_height;

    mora_launcher_catalog_t catalog, pending;
    HANDLE worker;
    ULONGLONG loaded_at;
    BOOL loaded, load_failed;

    mora_launcher_open_t* open;
    size_t open_count, open_capacity, open_hits;
    mora_launcher_ranked_open_t* open_ranks;
    size_t open_rank_capacity;
    mora_launcher_item_t* hits;
    size_t hit_count, hit_capacity;
    size_t top; /* First visible line. */
    int selected, wheel;
    mora_launcher_match_t* matches;
    size_t match_capacity;
    wchar_t** folded_names;
    size_t folded_count, folded_capacity;
    const mora_launcher_app_t* folded_source;
    size_t folded_source_count;

    HIMAGELIST icons[2];
    UINT32** icon_pixels;
    size_t icon_count;
    int icon_size;
    mora_launcher_window_icon_t* window_icons;
    size_t window_icon_count, window_icon_capacity;
    size_t warm_next, window_warm_next;
    UINT backdrop_dpi;
    RECT dirty[MORA_LAUNCHER_DIRTY_MAX];
    size_t dirty_count;
    BOOL redraw_posted;
    int painted_selected;
    size_t painted_top;
    BOOL painted_valid;
    POINT mouse;
    BOOL caret_visible, launch_failed, launching, composing, com_initialized;
} g = { .selected = -1, .painted_selected = -1 };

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

/* One line per item, plus a heading between windows and apps. */
static BOOL mora_launcher_has_heading(void)
{
    return g.open_hits > 0 && g.hit_count > g.open_hits;
}

static size_t mora_launcher_line_count(void)
{
    return g.hit_count + (mora_launcher_has_heading() ? 1 : 0);
}

static size_t mora_launcher_line_of(int index)
{
    return (size_t)index + (mora_launcher_has_heading() && (size_t)index >= g.open_hits ? 1 : 0);
}

/* -1 for the heading and for lines past the end. */
static int mora_launcher_item_at(size_t line)
{
    if (line >= mora_launcher_line_count() || (mora_launcher_has_heading() && line == g.open_hits)) {
        return -1;
    }

    return (int)(mora_launcher_has_heading() && line > g.open_hits ? line - 1 : line);
}

static void mora_launcher_redraw(void);

static void mora_launcher_request_redraw(void)
{
    if (!g.redraw_posted && g.popup) {
        g.redraw_posted = PostMessageW(g.popup, WM_MORA_LAUNCHER_REDRAW, 0, 0);
    }
}

static void mora_launcher_dirty_add(RECT* dirty, size_t* count, RECT area, RECT client)
{
    if (EqualRect(&area, &client)) {
        dirty[0] = client;
        *count = 1;
        return;
    }

    BOOL merged;

    do {
        merged = FALSE;
        for (size_t i = 0; i < *count; ++i) {
            RECT overlap;

            if (IntersectRect(&overlap, &dirty[i], &area)) {
                UnionRect(&area, &dirty[i], &area);
                memmove(&dirty[i], &dirty[i + 1], (*count - i - 1) * sizeof(dirty[0]));
                --*count;
                merged = TRUE;
                break;
            }
        }
    } while (merged);

    if (EqualRect(&area, &client)) {
        dirty[0] = client;
        *count = 1;
    } else if (*count < MORA_LAUNCHER_DIRTY_MAX) {
        dirty[(*count)++] = area;
    } else {
        dirty[0] = client;
        *count = 1;
    }
}

/* WM_PAINT is starved by mouse input; posting a redraw runs first. */
static void mora_launcher_invalidate(const RECT* rect)
{
    RECT client = { 0 };

    if (!g.popup) {
        return;
    }
    GetClientRect(g.popup, &client);
    if (client.right <= client.left || client.bottom <= client.top) {
        return;
    }

    RECT area = client;

    if (rect && !IntersectRect(&area, &client, rect)) {
        return;
    }

    mora_launcher_dirty_add(g.dirty, &g.dirty_count, area, client);
    if (g.dirty_count) {
        mora_launcher_request_redraw();
    }
}

static RECT mora_launcher_row_rect_in(const mora_launcher_layout_t* layout, int index)
{
    size_t line = index < 0 ? 0 : mora_launcher_line_of(index);
    size_t visible = (size_t)max(1, (layout->list.bottom - layout->list.top) / layout->row);

    if (index < 0 || line < g.top || line - g.top >= visible) {
        return (RECT){ 0 };
    }

    int top = layout->list.top + (int)(line - g.top) * layout->row;

    return (RECT){ layout->list.left, top, layout->list.right, top + layout->row };
}

static RECT mora_launcher_row_rect(int index)
{
    mora_launcher_layout_t layout = mora_launcher_layout();

    return mora_launcher_row_rect_in(&layout, index);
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

    int mark = mora_launcher_scale(MORA_LAUNCHER_MARK);

    free(g.mark_pixels);
    g.mark_pixels = mark > 0 ? malloc((size_t)mark * mark * sizeof(*g.mark_pixels)) : NULL;
    g.mark_size = 0;
    if (g.mark_pixels) {
        mora_bar_mark_pixels(g.mark_pixels, mark);
        g.mark_size = mark;
    }

    for (size_t i = 0; i < _countof(old); ++i) {
        DeleteObject(old[i]);
    }
}

static BOOL mora_launcher_is_separator(wchar_t c)
{
    return c == L' ' || c == L'-' || c == L'_' || c == L'.' || c == L'(';
}

static void mora_launcher_fold(wchar_t* dst, size_t capacity, const wchar_t* src)
{
    if (!capacity) {
        return;
    }
    dst[0] = L'\0';
    if (*src &&
        LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_LOWERCASE, src, -1, dst, (int)capacity,
            NULL, NULL, 0) <= 0) {
        wcsncpy_s(dst, capacity, src, _TRUNCATE);
    }
}

static wchar_t* mora_launcher_fold_alloc(const wchar_t* src)
{
    size_t length = wcslen(src);
    size_t capacity = length * 2 + 2;
    wchar_t* folded = malloc(capacity * sizeof(*folded));

    if (folded) {
        mora_launcher_fold(folded, capacity, src);
    }

    return folded;
}

/* "vsc" matches the initials of successive words. */
static BOOL mora_launcher_initials_match(const wchar_t* name, const wchar_t* query)
{
    const wchar_t* start = name;

    for (; *query; ++query) {
        if (*query == L' ' || *query == L'\t') {
            continue;
        }
        while (*name && ((name != start && !mora_launcher_is_separator(name[-1])) ||
            *name != *query)) {
            ++name;
        }
        if (!*name) {
            return FALSE;
        }
        ++name;
    }
    return TRUE;
}

static int mora_launcher_rank_folded(const wchar_t* name, const wchar_t* query)
{
    if (!*query || wcscmp(name, query) == 0) {
        return MORA_RANK_EXACT;
    }

    const wchar_t* at = wcsstr(name, query);

    if (at == name) {
        return MORA_RANK_PREFIX;
    }
    if (at) {
        return mora_launcher_is_separator(at[-1]) ? MORA_RANK_WORD : MORA_RANK_SUBSTRING;
    }

    return mora_launcher_initials_match(name, query) ? MORA_RANK_INITIALS : MORA_RANK_NONE;
}

static int mora_launcher_rank(const wchar_t* name, const wchar_t* query)
{
    if (!*query) {
        return MORA_RANK_EXACT;
    }

    wchar_t* lower_name = mora_launcher_fold_alloc(name);
    wchar_t* lower_query = mora_launcher_fold_alloc(query);

    if (!lower_name || !lower_query) {
        free(lower_name);
        free(lower_query);

        return MORA_RANK_NONE;
    }

    int rank = mora_launcher_rank_folded(lower_name, lower_query);

    free(lower_name);
    free(lower_query);

    return rank;
}

static void mora_launcher_names_reset(void)
{
    for (size_t i = 0; i < g.folded_count; ++i) {
        free(g.folded_names[i]);
    }
    free(g.folded_names);
    g.folded_names = NULL;
    g.folded_count = 0;
    g.folded_capacity = 0;
    g.folded_source = NULL;
    g.folded_source_count = 0;
}

/* Fold app names once per catalog, not per key press. */
static BOOL mora_launcher_names_prepare(void)
{
    if (g.folded_source == g.catalog.apps && g.folded_source_count == g.catalog.count) {
        return g.folded_count == g.catalog.count;
    }

    mora_launcher_names_reset();
    g.folded_source = g.catalog.apps;
    g.folded_source_count = g.catalog.count;

    if (!g.catalog.count) {
        return TRUE;
    }

    wchar_t** names = mora_array_reserve(NULL, &g.folded_capacity, g.catalog.count, sizeof(*names));

    if (!names) {
        mora_launcher_names_reset();

        return FALSE;
    }
    g.folded_names = names;

    for (size_t i = 0; i < g.catalog.count; ++i) {
        wchar_t* folded = mora_launcher_fold_alloc(g.catalog.apps[i].name);

        if (!folded) {
            mora_launcher_names_reset();

            return FALSE;
        }
        g.folded_names[g.folded_count++] = folded;
    }

    return TRUE;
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

    size_t line = mora_launcher_line_of(g.selected);

    if (line < g.top) {
        g.top = line;
    } else if (line >= g.top + rows) {
        g.top = line + 1 - rows;
        /* The section label already names the group of the first row. */
        if (g.top < line && mora_launcher_item_at(g.top) < 0) {
            ++g.top;
        }
    }
    g.launch_failed = FALSE;

    if (failed || g.top != previous_top) {
        mora_launcher_invalidate(NULL);
    } else if (g.selected != previous) {
        mora_launcher_request_redraw();
    }
}

static void mora_launcher_prune_window_icons(void)
{
    int size = mora_launcher_scale(MORA_LAUNCHER_ICON);
    size_t kept = 0;

    for (size_t i = 0; i < g.window_icon_count; ++i) {
        mora_launcher_window_icon_t entry = g.window_icons[i];
        BOOL keep = FALSE;

        if (entry.size == size) {
            for (size_t i_open = 0; i_open < g.open_count; ++i_open) {
                if (g.open[i_open].hwnd == entry.hwnd && g.open[i_open].pid == entry.pid) {
                    keep = TRUE;
                    break;
                }
            }
        }
        if (keep) {
            g.window_icons[kept++] = entry;
        } else {
            free(entry.pixels);
        }
    }
    g.window_icon_count = kept;
}

/* Snapshot open windows in workspace order when the popup opens. */
static void mora_launcher_collect_open(void)
{
    const mora_workspace_state_t* state = mora_manager_state();
    mora_launcher_open_t* open = mora_array_reserve(g.open, &g.open_capacity, state->windows.count, sizeof(*open));

    g.open_count = 0;
    if (!open) {
        return;
    }
    g.open = open;

    for (mora_index_t workspace = 0; workspace < MORA_WORKSPACE_COUNT; ++workspace) {
        for (size_t i = 0; i < state->windows.count; ++i) {
            const tracked_window_t* window = &state->windows.entries[i];

            if (window->workspace_index != workspace || !IsWindow(window->hwnd)) {
                continue;
            }

            mora_launcher_open_t* entry = &g.open[g.open_count++];

            *entry = (mora_launcher_open_t){ .hwnd = window->hwnd, .pid = window->pid, .workspace = workspace,
                .current = mora_workspace_is_active(state, workspace) };
            if (!GetWindowTextW(window->hwnd, entry->title, _countof(entry->title))) {
                wcsncpy_s(entry->title, _countof(entry->title), window->title, _TRUNCATE);
            }
            if (!mora_launcher_window_app_name(window->hwnd, entry->app, _countof(entry->app))) {
                wcsncpy_s(entry->app, _countof(entry->app), entry->title[0] ? entry->title : L"Window", _TRUNCATE);
            }
        }
    }

    mora_launcher_prune_window_icons();
    g.window_warm_next = 0;
    if (g.open_count) {
        PostMessageW(g.popup, WM_MORA_LAUNCHER_WARM, 0, 0);
    }
}

/* Typing just a workspace number lists that workspace. */
static BOOL mora_launcher_is_number(const wchar_t* term)
{
    return term[0] >= L'1' && term[0] < L'1' + MORA_WORKSPACE_COUNT && !term[1];
}

static void mora_launcher_add_window(const mora_launcher_open_t* window, HWND keep, int* selected)
{
    if (keep && window->hwnd == keep) {
        *selected = (int)g.hit_count;
    }
    g.hits[g.hit_count++] = (mora_launcher_item_t){ .kind = MORA_LAUNCHER_ITEM_WINDOW, .window = window };
}

static void mora_launcher_filter(PCIDLIST_ABSOLUTE keep_selection, HWND keep_window)
{
    wchar_t query[MORA_LAUNCHER_QUERY_LIMIT + 1];
    wchar_t folded_query[MORA_LAUNCHER_QUERY_LIMIT * 2 + 2];
    const wchar_t* term = mora_launcher_read_query(query, _countof(query));
    BOOL is_number = mora_launcher_is_number(term);
    BOOL names_ready = mora_launcher_names_prepare();
    size_t matched = 0, named = 0;
    int selected = 0;

    mora_launcher_fold(folded_query, _countof(folded_query), term);
    g.hit_count = 0;
    g.open_hits = 0;
    g.top = 0;

    mora_launcher_item_t* hits = mora_array_reserve(g.hits, &g.hit_capacity,
        g.open_count + g.catalog.count, sizeof(*hits));
    if (hits) {
        g.hits = hits;
    }
    mora_launcher_match_t* matches = mora_array_reserve(g.matches, &g.match_capacity,
        g.catalog.count, sizeof(*matches));
    if (matches) {
        g.matches = matches;
    }
    mora_launcher_ranked_open_t* ranks = mora_array_reserve(g.open_ranks, &g.open_rank_capacity,
        g.open_count, sizeof(*ranks));
    if (ranks) {
        g.open_ranks = ranks;
    }

    if (hits) {
        if (ranks) {
            for (size_t i = 0; i < g.open_count; ++i) {
                wchar_t app_folded[256 + 2];
                wchar_t title_folded[MORA_TITLE_CAPACITY * 2 + 2];
                mora_launcher_ranked_open_t rank = { 0 };

                mora_launcher_fold(app_folded, _countof(app_folded), g.open[i].app);
                rank.named = (is_number &&
                    (mora_index_t)(term[0] - L'1') == g.open[i].workspace) ||
                    mora_launcher_rank_folded(app_folded, folded_query) != MORA_RANK_NONE;
                if (!rank.named) {
                    mora_launcher_fold(title_folded, _countof(title_folded), g.open[i].title);
                    rank.title_rank = mora_launcher_rank_folded(title_folded, folded_query);
                } else {
                    rank.title_rank = MORA_RANK_NONE;
                }
                ranks[i] = rank;
                if (rank.named) {
                    mora_launcher_add_window(&g.open[i], keep_window, &selected);
                }
            }
            named = g.hit_count;
            /* Then title-only matches, such as a browser tab. */
            for (size_t i = 0; i < g.open_count && !(named && is_number); ++i) {
                if (!ranks[i].named && ranks[i].title_rank != MORA_RANK_NONE &&
                    ranks[i].title_rank != MORA_RANK_INITIALS) {
                    mora_launcher_add_window(&g.open[i], keep_window, &selected);
                }
            }
        }
        g.open_hits = g.hit_count;

        if (matches) {
            for (size_t i = 0; i < g.catalog.count; ++i) {
                int rank = names_ready && i < g.folded_count
                    ? mora_launcher_rank_folded(g.folded_names[i], folded_query)
                    : mora_launcher_rank(g.catalog.apps[i].name, term);

                if (rank != MORA_RANK_NONE) {
                    g.matches[matched++] = (mora_launcher_match_t){ &g.catalog.apps[i], rank };
                }
            }

            for (int rank = 0; rank < MORA_RANK_COUNT; ++rank) {
                for (size_t i = 0; i < matched; ++i) {
                    if (g.matches[i].rank != rank) {
                        continue;
                    }
                    /* An app called what was typed beats a window that mentions it. */
                    if (g.hit_count == g.open_hits && !named && rank <= MORA_RANK_WORD && !keep_window) {
                        selected = (int)g.hit_count;
                    }
                    if (keep_selection && ILIsEqual(keep_selection, g.matches[i].app->id)) {
                        selected = (int)g.hit_count;
                    }
                    g.hits[g.hit_count++] = (mora_launcher_item_t){
                        .kind = MORA_LAUNCHER_ITEM_APP, .app = g.matches[i].app };
                }
            }
        }
    }

    mora_launcher_select(selected);
    mora_launcher_invalidate(NULL);
}

static const mora_launcher_item_t* mora_launcher_selected_item(void)
{
    return g.selected >= 0 && (size_t)g.selected < g.hit_count ? &g.hits[g.selected] : NULL;
}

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

    const mora_launcher_item_t* selected = mora_launcher_selected_item();
    PIDLIST_ABSOLUTE keep = selected && selected->app ? ILCloneFull(selected->app->id) : NULL;
    HWND keep_window = selected && selected->window ? selected->window->hwnd : NULL;
    mora_launcher_catalog_t old = g.catalog;

    g.catalog = g.pending;
    g.pending = (mora_launcher_catalog_t){ 0 };
    mora_launcher_names_reset();
    g.loaded = TRUE;
    g.load_failed = FALSE;
    g.loaded_at = GetTickCount64();
    mora_launcher_filter(keep, keep_window);
    mora_launcher_free_catalog(&old);
    CoTaskMemFree(keep);
    g.warm_next = 0;
    PostMessageW(g.popup, WM_MORA_LAUNCHER_WARM, 0, 0);
}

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

static void mora_launcher_cloak(BOOL cloak)
{
    DwmSetWindowAttribute(g.popup, DWMWA_CLOAK, &cloak, sizeof(cloak));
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

    if (!g.loaded || GetTickCount64() - g.loaded_at > MORA_LAUNCHER_STALE_MS) {
        mora_launcher_refresh();
    }

    RECT area = info.rcWork;
    int margin = mora_launcher_scale(12);
    int width = max(1, min(mora_launcher_scale(MORA_LAUNCHER_WIDTH), area.right - area.left - 2 * margin));
    int height = max(1, min(mora_launcher_popup_height(), area.bottom - area.top - 2 * margin));

    SetWindowPos(g.popup, HWND_TOPMOST, area.left + (area.right - area.left - width) / 2,
        area.top + (area.bottom - area.top - height) / 4, width, height, SWP_NOACTIVATE);

    mora_launcher_collect_open();
    if (GetWindowTextLengthW(g.search)) {
        SetWindowTextW(g.search, L"");
    } else {
        mora_launcher_filter(NULL, NULL);
    }

    GetCursorPos(&g.mouse);
    mora_launcher_invalidate(NULL);
    mora_launcher_redraw();

    /* Hidden windows cannot be drawn to; stay cloaked until the content is there. */
    mora_launcher_cloak(TRUE);
    ShowWindow(g.popup, SW_SHOWNOACTIVATE);
    mora_canvas_present(&g.canvas, g.popup, NULL);
    mora_launcher_cloak(FALSE);

    if (SetForegroundWindow(g.popup)) {
        SetFocus(g.search);
        mora_launcher_restart_caret();
    } else {
        mora_launcher_close(FALSE);
    }
}

static void mora_launcher_focus_open(const mora_launcher_open_t* open)
{
    const mora_workspace_state_t* state = mora_manager_state();
    HWND hwnd = open->hwnd;
    mora_index_t index = mora_manager_find_window(hwnd);

    if (!IsWindow(hwnd) || index == MORA_INVALID_INDEX) {
        mora_launcher_collect_open(); /* It closed while the list was open. */
        mora_launcher_filter(NULL, NULL);
        return;
    }

    mora_index_t workspace = state->windows.entries[index].workspace_index;

    mora_launcher_close(FALSE);
    if (workspace < MORA_WORKSPACE_COUNT &&
        mora_manager_show_workspace(state->workspaces[workspace].monitor_index, workspace)) {
        if (IsIconic(hwnd)) {
            ShowWindowAsync(hwnd, SW_RESTORE);
        }
        (void)mora_manager_focus_window(hwnd);
    }
    mora_bars_refresh();
}

static void mora_launcher_open_selection(void)
{
    const mora_launcher_item_t* item = mora_launcher_selected_item();

    if (g.launching || !IsWindowVisible(g.popup) || !item) {
        return;
    }

    if (item->kind == MORA_LAUNCHER_ITEM_WINDOW) {
        mora_launcher_focus_open(item->window);
        return;
    }

    const mora_launcher_app_t* app = item->app;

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

static int mora_launcher_row_at(POINT point)
{
    mora_launcher_layout_t layout = mora_launcher_layout();

    if (!PtInRect(&layout.list, point)) {
        return -1;
    }

    size_t row = (size_t)((point.y - layout.list.top) / layout.row);

    return row < mora_launcher_visible_rows() ? mora_launcher_item_at(g.top + row) : -1;
}

/* Keep the selection visible so Enter matches what is shown. */
static void mora_launcher_scroll(int rows)
{
    size_t visible = mora_launcher_visible_rows();
    size_t lines = mora_launcher_line_count();
    size_t last_top = lines > visible ? lines - visible : 0;
    size_t top = (size_t)min(max((ptrdiff_t)g.top + rows, 0), (ptrdiff_t)last_top);

    if (!g.hit_count) {
        return;
    }
    if (mora_launcher_item_at(top) < 0) {
        top += rows > 0 ? 1 : -1;
    }
    if (top == g.top) {
        return;
    }
    g.top = top;

    POINT point = g.mouse;

    ScreenToClient(g.popup, &point);

    int hovered = mora_launcher_row_at(point);

    if (hovered >= 0) {
        g.selected = hovered;
    } else if (mora_launcher_line_of(g.selected) < top) {
        g.selected = mora_launcher_item_at(top);
    } else if (mora_launcher_line_of(g.selected) >= top + visible) {
        int last = mora_launcher_item_at(top + visible - 1);

        g.selected = last >= 0 ? last : (int)g.open_hits - 1;
    }
    g.launch_failed = FALSE;
    mora_launcher_invalidate(NULL);
}

static void mora_launcher_wheel(int delta)
{
    /* Touchpads report fractions of a notch. */
    g.wheel -= delta * MORA_LAUNCHER_WHEEL_ROWS;

    int rows = g.wheel / WHEEL_DELTA;

    g.wheel -= rows * WHEEL_DELTA;
    if (rows) {
        mora_launcher_scroll(rows);
    }
}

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
        if (!g.composing && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == 0x7f)) {
            return 0;
        }
        break;
    }

    LRESULT result = DefSubclassProc(hwnd, msg, wParam, lParam);

    if (msg == WM_KEYDOWN || msg == WM_CHAR || msg == EM_SETSEL || msg == EM_REPLACESEL) {
        mora_launcher_restart_caret();
    }

    return result;
}

static HIMAGELIST mora_launcher_icon_list(int size)
{
    static const IID image_list_iid = { 0x46eb5926, 0x582e, 0x4017,
        { 0x9f, 0xdf, 0xe8, 0x99, 0x8d, 0xaa, 0x09, 0x50 } };
    static const int kinds[] = { SHIL_LARGE, SHIL_EXTRALARGE };
    HIMAGELIST best = NULL;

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

static void mora_launcher_draw_app_icon(mora_canvas_t* canvas, int index, int left, int top, int size)
{
    mora_canvas_blit(canvas, mora_launcher_icon_pixels(index, size), left, top, size);
}

static UINT32* mora_launcher_window_icon(const mora_launcher_open_t* window, int size)
{
    if (!window || size <= 0) {
        return NULL;
    }

    for (size_t i = 0; i < g.window_icon_count; ++i) {
        if (g.window_icons[i].hwnd == window->hwnd && g.window_icons[i].pid == window->pid &&
            g.window_icons[i].size == size) {
            return g.window_icons[i].pixels;
        }
    }

    if (g.window_icon_count == g.window_icon_capacity) {
        size_t capacity = g.window_icon_capacity ? g.window_icon_capacity * 2 : 16;
        mora_launcher_window_icon_t* grown = realloc(g.window_icons, capacity * sizeof(*grown));

        if (!grown) {
            return NULL;
        }
        g.window_icons = grown;
        g.window_icon_capacity = capacity;
    }

    size_t count = (size_t)size * (size_t)size;
    UINT32* pixels = malloc(count * sizeof(*pixels));

    if (!pixels) {
        return NULL;
    }
    if (!mora_bar_window_icon_pixels(window->hwnd, window->pid, size, pixels)) {
        free(pixels);
        pixels = NULL;
    }
    g.window_icons[g.window_icon_count++] = (mora_launcher_window_icon_t){
        .hwnd = window->hwnd, .pid = window->pid, .size = size, .pixels = pixels };
    return pixels;
}

static void mora_launcher_draw_window_icon(mora_canvas_t* canvas, const mora_launcher_open_t* window,
    int left, int top, int size)
{
    if (!window || size <= 0) {
        return;
    }

    UINT32* pixels = mora_launcher_window_icon(window, size);

    if (pixels) {
        mora_canvas_blit(canvas, pixels, left, top, size);
    }
}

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
    while (g.window_warm_next < g.open_count || g.warm_next < g.catalog.count) {
        if (g.window_warm_next < g.open_count) {
            mora_launcher_window_icon(&g.open[g.window_warm_next++], size);
        } else {
            mora_launcher_icon_pixels(g.catalog.apps[g.warm_next++].icon, size);
        }
        QueryPerformanceCounter(&now);
        double elapsed = (double)(now.QuadPart - start.QuadPart) * 1000.0 / (double)frequency.QuadPart;

        if (elapsed >= MORA_LAUNCHER_WARM_BUDGET_MS) {
            break;
        }
    }
    if (g.window_warm_next < g.open_count || g.warm_next < g.catalog.count) {
        PostMessageW(g.popup, WM_MORA_LAUNCHER_WARM, 0, 0);
    }
}

static void mora_launcher_text_on(mora_canvas_t* canvas, HFONT font, const wchar_t* text, RECT rect,
    UINT flags, COLORREF color)
{
    mora_canvas_text(canvas, font, text, -1, rect, rect, DT_VCENTER | flags, color, 255);
}

static void mora_launcher_text(HFONT font, const wchar_t* text, RECT rect, UINT flags, COLORREF color)
{
    mora_launcher_text_on(&g.canvas, font, text, rect, flags, color);
}

static int mora_launcher_width_on(mora_canvas_t* canvas, HFONT font, const wchar_t* text)
{
    return mora_canvas_text_width(canvas, font, text, -1);
}

static int mora_launcher_width(HFONT font, const wchar_t* text)
{
    return mora_launcher_width_on(&g.canvas, font, text);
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

static void mora_launcher_paint_workspace(mora_canvas_t* canvas, RECT area, int index)
{
    const mora_launcher_open_t* window = g.hits[index].window;
    int chip = mora_launcher_scale(MORA_LAUNCHER_CHIP);
    int left = area.left + mora_launcher_scale(10);
    int top = area.top + (area.bottom - area.top - chip) / 2;
    int line = max(1, mora_launcher_scale(1));
    int middle = (area.top + area.bottom) / 2;
    int x = left + (chip - line) / 2;
    BOOL first = (size_t)index == g.top || g.hits[index - 1].window->workspace != window->workspace;
    BOOL last = (size_t)index + 1 >= g.open_hits || g.hits[index + 1].window->workspace != window->workspace;

    if (first) {
        wchar_t number[] = { (wchar_t)(L'1' + window->workspace), L'\0' };
        RECT cap = { left, top, left + chip, top + chip };

        mora_canvas_fill(canvas, cap, mora_launcher_scale(6), MORA_WHITE, window->current ? 0xe6 : 0x18);
        mora_launcher_text_on(canvas, g.small_font, number, cap, DT_CENTER, window->current ? MORA_PANEL : MORA_TEXT);
        if (!last) {
            mora_canvas_fill(canvas, (RECT){ x, top + chip + mora_launcher_scale(3), x + line, area.bottom },
                0, MORA_WHITE, 0x30);
        }
        return;
    }

    mora_canvas_fill(canvas, (RECT){ x, area.top, x + line, last ? middle : area.bottom }, 0, MORA_WHITE, 0x30);
    mora_canvas_fill(canvas, (RECT){ last ? x : x + line, middle, left + chip, middle + line }, 0, MORA_WHITE, 0x30);
}

static void mora_launcher_render_row(mora_canvas_t* canvas, RECT area, int index)
{
    const mora_launcher_item_t* item = &g.hits[index];
    int pad = mora_launcher_scale(10);
    int icon = mora_launcher_scale(MORA_LAUNCHER_ICON);
    const wchar_t* kind = L"Application";
    const wchar_t* title = L"";

    if (item->kind == MORA_LAUNCHER_ITEM_WINDOW) {
        title = item->window->app;
        kind = L"";
        mora_launcher_paint_workspace(canvas, area, index);
        area.left += mora_launcher_scale(MORA_LAUNCHER_CHIP) + pad;
        mora_launcher_draw_window_icon(canvas, item->window, area.left + pad,
            area.top + (area.bottom - area.top - icon) / 2, icon);
    } else {
        title = item->app->name;
        mora_launcher_draw_app_icon(canvas, item->app->icon, area.left + pad,
            area.top + (area.bottom - area.top - icon) / 2, icon);
    }

    RECT label = { area.right - pad - mora_launcher_width_on(canvas, g.row_font, kind), area.top,
        area.right - pad, area.bottom };
    RECT name = { area.left + 2 * pad + icon, area.top, label.left - pad, area.bottom };

    mora_launcher_text_on(canvas, g.row_font, title, name, DT_END_ELLIPSIS, MORA_TEXT);
    if (item->window && wcscmp(item->window->app, item->window->title) != 0) {
        name.left += mora_launcher_width_on(canvas, g.row_font, title) + pad;
        mora_launcher_text_on(canvas, g.row_font, item->window->title, name, DT_END_ELLIPSIS, MORA_MUTED);
    }
    mora_launcher_text_on(canvas, g.row_font, kind, label, 0, MORA_MUTED);
}

static void mora_launcher_overlays_invalidate(void)
{
    for (size_t i = 0; i < _countof(g.row_overlay_valid); ++i) {
        g.row_overlay_valid[i] = FALSE;
    }
}

static void mora_launcher_overlays_free(void)
{
    for (size_t i = 0; i < _countof(g.row_normal); ++i) {
        free(g.row_normal[i]);
        free(g.row_selected[i]);
        g.row_normal[i] = NULL;
        g.row_selected[i] = NULL;
    }
    free(g.row_overlay_scratch);
    free(g.row_selected_bg);
    g.row_overlay_scratch = NULL;
    g.row_selected_bg = NULL;
}

static BOOL mora_launcher_overlays_prepare(int width, int height)
{
    if (g.row_overlay_width == width && g.row_overlay_height == height) {
        return g.row_canvas.pixels && g.row_overlay_scratch && g.row_selected_bg;
    }

    mora_launcher_overlays_free();
    mora_launcher_overlays_invalidate();
    g.row_overlay_width = width;
    g.row_overlay_height = height;

    size_t bytes = (size_t)width * (size_t)height * sizeof(UINT32);

    if (!width || !height || width > 0x7fff || height > 0x7fff ||
        !mora_canvas_resize(&g.row_canvas, width, height)) {
        return FALSE;
    }
    g.row_overlay_scratch = malloc(bytes);
    g.row_selected_bg = malloc(bytes);
    if (!g.row_overlay_scratch || !g.row_selected_bg) {
        mora_launcher_overlays_free();

        return FALSE;
    }

    mora_canvas_clear(&g.row_canvas, MORA_PANEL, 255);
    mora_canvas_fill(&g.row_canvas, (RECT){ 0, 0, width, height },
        mora_launcher_scale(MORA_LAUNCHER_RADIUS), MORA_WHITE, 0x1c);
    memcpy(g.row_selected_bg, g.row_canvas.pixels, bytes);

    return TRUE;
}

/* Rows are rendered once; hover just copies the opaque pixels. */
static const UINT32* mora_launcher_row_image(size_t slot, int index, int width, int height, BOOL selected)
{
    if (slot >= _countof(g.row_normal) || !mora_launcher_overlays_prepare(width, height)) {
        return NULL;
    }
    if (!g.row_overlay_valid[slot]) {
        size_t bytes = (size_t)width * (size_t)height * sizeof(UINT32);

        if (!g.row_normal[slot]) {
            g.row_normal[slot] = malloc(bytes);
        }
        if (!g.row_selected[slot]) {
            g.row_selected[slot] = malloc(bytes);
        }
        if (!g.row_normal[slot] || !g.row_selected[slot]) {
            return NULL;
        }
        memset(g.row_canvas.pixels, 0, bytes);
        mora_launcher_render_row(&g.row_canvas, (RECT){ 0, 0, width, height }, index);
        memcpy(g.row_overlay_scratch, g.row_canvas.pixels, bytes);

        UINT32 panel = 0xff000000u | (UINT32)GetRValue(MORA_PANEL) << 16 |
            (UINT32)GetGValue(MORA_PANEL) << 8 | GetBValue(MORA_PANEL);
        size_t count = (size_t)width * (size_t)height;

        for (size_t i = 0; i < count; ++i) {
            g.row_normal[slot][i] = panel;
        }
        mora_pixels_blend(g.row_normal[slot], g.row_overlay_scratch, count);
        memcpy(g.row_selected[slot], g.row_selected_bg, bytes);
        mora_pixels_blend(g.row_selected[slot], g.row_overlay_scratch, count);
        g.row_overlay_valid[slot] = TRUE;
    }

    return selected ? g.row_selected[slot] : g.row_normal[slot];
}

static void mora_launcher_paint_row(RECT area, int index, BOOL selected, size_t slot)
{
    int width = area.right - area.left;
    int height = area.bottom - area.top;
    const UINT32* image = mora_launcher_row_image(slot, index, width, height, selected);

    if (image) {
        mora_canvas_copy_rect(&g.canvas, image, area.left, area.top, width, height);

        return;
    }

    mora_canvas_restore(&g.canvas, area);
    if (selected) {
        mora_canvas_fill(&g.canvas, area, mora_launcher_scale(MORA_LAUNCHER_RADIUS), MORA_WHITE, 0x1c);
    }
    mora_launcher_render_row(&g.canvas, area, index);
}

static void mora_launcher_paint_heading(RECT area)
{
    int pad = mora_launcher_scale(10);
    int line = area.top + mora_launcher_scale(6);

    mora_canvas_fill(&g.canvas, (RECT){ area.left + pad, line, area.right - pad,
        line + max(1, mora_launcher_scale(1)) }, 0, MORA_WHITE, 0x18);
    mora_launcher_text(g.small_font, L"Applications",
        (RECT){ area.left + pad, line, area.right - pad, area.bottom }, 0, MORA_MUTED);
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

static BOOL mora_launcher_touches_any(const RECT* dirty, size_t count, RECT area)
{
    if (!dirty || !count) {
        return TRUE;
    }
    for (size_t i = 0; i < count; ++i) {
        if (mora_launcher_touches(&dirty[i], area)) {
            return TRUE;
        }
    }

    return FALSE;
}

static void mora_launcher_paint_list(const mora_launcher_layout_t* layout, const RECT* dirty, size_t dirty_count)
{
    RECT section = layout->section;
    BOOL full = !dirty || !dirty_count;

    if (full) {
        mora_launcher_overlays_invalidate();
    }
    if (full || mora_launcher_touches_any(dirty, dirty_count, section)) {
        if (!full) {
            mora_canvas_restore(&g.canvas, section);
        }
        section.left += mora_launcher_scale(10);
        const wchar_t* heading = !g.hit_count ? L"Results" : g.top < g.open_hits ? L"Open" : L"Applications";
        mora_launcher_text(g.small_font, heading, section, 0, MORA_MUTED);
    }

    if (!g.hit_count) {
        if (full) {
            mora_launcher_text(g.row_font, mora_launcher_status(), layout->list, DT_CENTER, MORA_MUTED);
        }
        return;
    }

    for (size_t line = g.top; line < mora_launcher_line_count(); ++line) {
        int top = layout->list.top + (int)(line - g.top) * layout->row;
        RECT row = { layout->list.left, top, layout->list.right, top + layout->row };

        if (top + layout->row > layout->list.bottom) {
            break;
        }
        if (!full && !mora_launcher_touches_any(dirty, dirty_count, row)) {
            continue;
        }
        int item = mora_launcher_item_at(line);

        if (item < 0) {
            if (!full) {
                mora_canvas_restore(&g.canvas, row);
            }
            mora_launcher_paint_heading(row);
        } else {
            mora_launcher_paint_row(row, item, item == g.selected, line - g.top);
        }
    }
}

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

static int mora_launcher_footer_action(void)
{
    if (!g.hit_count) {
        return 0;
    }

    const mora_launcher_item_t* selected = mora_launcher_selected_item();

    return selected && selected->kind == MORA_LAUNCHER_ITEM_WINDOW ? 1 : 2;
}

static void mora_launcher_footer_invalidate(void)
{
    for (size_t i = 0; i < _countof(g.footer_cache_valid); ++i) {
        g.footer_cache_valid[i] = FALSE;
    }
}

static BOOL mora_launcher_footer_prepare(int width, int height)
{
    if (g.footer_cache_width == width && g.footer_cache_height == height) {
        return TRUE;
    }

    for (size_t i = 0; i < _countof(g.footer_cache); ++i) {
        free(g.footer_cache[i]);
        g.footer_cache[i] = NULL;
        g.footer_cache_valid[i] = FALSE;
    }
    g.footer_cache_width = width;
    g.footer_cache_height = height;

    return width > 0 && height > 0;
}

static void mora_launcher_render_footer(RECT footer, int action)
{
    int pad = mora_launcher_scale(14);
    int mark = mora_launcher_scale(MORA_LAUNCHER_MARK);
    wchar_t summary[48];

    int right = mora_launcher_paint_hint(footer, footer.right - pad, L"Close", L"Esc");
    int divider = right - pad;

    mora_canvas_fill(&g.canvas, (RECT){ divider, footer.top + mora_launcher_scale(13), divider + 1,
        footer.bottom - mora_launcher_scale(13) }, 0, MORA_WHITE, 0x28);
    if (action > 0) {
        const wchar_t* label = action == 1 ? L"Switch Window" : L"Open Application";

        right = mora_launcher_paint_hint(footer, divider - pad, label, L"\x21B5");
    }

    if (g.launch_failed) {
        wcscpy_s(summary, _countof(summary), L"Couldn\x2019t open this app");
    } else if (g.open_hits && g.hit_count > g.open_hits) {
        size_t apps = g.hit_count - g.open_hits;

        swprintf_s(summary, _countof(summary), L"%zu %s \x00b7 %zu %s", g.open_hits,
            g.open_hits == 1 ? L"window" : L"windows", apps, apps == 1 ? L"app" : L"apps");
    } else if (g.open_hits) {
        swprintf_s(summary, _countof(summary), L"%zu %s", g.open_hits,
            g.open_hits == 1 ? L"window" : L"windows");
    } else {
        swprintf_s(summary, _countof(summary), g.hit_count == 1 ? L"%zu app" : L"%zu apps", g.hit_count);
    }
    mora_launcher_text(g.small_font, summary, (RECT){ pad + mark + mora_launcher_scale(8), footer.top,
        max(pad, right - pad), footer.bottom }, DT_END_ELLIPSIS, g.launch_failed ? MORA_ERROR : MORA_MUTED);
}

static void mora_launcher_paint_footer(RECT footer, int action, BOOL full)
{
    int width = footer.right - footer.left;
    int height = footer.bottom - footer.top;

    if (mora_launcher_footer_prepare(width, height)) {
        if (!g.footer_cache[action]) {
            g.footer_cache[action] = malloc((size_t)width * (size_t)height * sizeof(UINT32));
        }
        if (g.footer_cache[action]) {
            if (!g.footer_cache_valid[action]) {
                if (!full) {
                    mora_canvas_restore(&g.canvas, footer);
                }
                mora_launcher_render_footer(footer, action);
                mora_canvas_read_rect(&g.canvas, g.footer_cache[action], footer.left, footer.top, width, height);
                g.footer_cache_valid[action] = TRUE;
            } else {
                mora_canvas_copy_rect(&g.canvas, g.footer_cache[action], footer.left, footer.top, width, height);
            }

            return;
        }
    }

    if (!full) {
        mora_canvas_restore(&g.canvas, footer);
    }
    mora_launcher_render_footer(footer, action);
}

static void mora_launcher_paint_backdrop(const mora_launcher_layout_t* layout)
{
    int pad = mora_launcher_scale(20);
    int footer_pad = mora_launcher_scale(14);
    int mark = mora_launcher_scale(MORA_LAUNCHER_MARK);
    RECT search = layout->search;
    RECT footer = layout->footer;

    mora_canvas_clear(&g.canvas, MORA_PANEL, 255);
    mora_launcher_text(g.glyph_font, L"\xE721", (RECT){ pad, search.top, mora_launcher_scale(52), search.bottom },
        0, MORA_MUTED);
    mora_canvas_fill(&g.canvas, (RECT){ 0, search.bottom - 1, search.right, search.bottom }, 0, MORA_WHITE, 0x18);
    mora_canvas_fill(&g.canvas, (RECT){ 0, footer.top, footer.right, footer.top + 1 }, 0, MORA_WHITE, 0x18);
    if (g.mark_pixels && g.mark_size == mark) {
        mora_canvas_blit(&g.canvas, g.mark_pixels, footer_pad, footer.top + (footer.bottom - footer.top - mark) / 2, mark);
    }
}

static BOOL mora_launcher_add_selection_dirty(RECT* dirty, size_t* count, RECT client,
    const mora_launcher_layout_t* layout)
{
    if (!g.painted_valid) {
        return FALSE;
    }
    if (g.painted_top != g.top) {
        return TRUE;
    }
    if (g.painted_selected == g.selected) {
        return FALSE;
    }

    if (g.painted_selected >= 0) {
        RECT row = mora_launcher_row_rect_in(layout, g.painted_selected);

        if (!IsRectEmpty(&row)) {
            mora_launcher_dirty_add(dirty, count, row, client);
        }
    }
    if (g.selected >= 0) {
        RECT row = mora_launcher_row_rect_in(layout, g.selected);

        if (!IsRectEmpty(&row)) {
            mora_launcher_dirty_add(dirty, count, row, client);
        }
    }
    if (g.painted_selected < 0 ||
        ((size_t)g.painted_selected < g.open_hits) != ((size_t)g.selected < g.open_hits)) {
        mora_launcher_dirty_add(dirty, count, layout->footer, client);
    }

    return FALSE;
}

static void mora_launcher_redraw(void)
{
    RECT client;
    RECT dirty[MORA_LAUNCHER_DIRTY_MAX];
    size_t count = min(g.dirty_count, _countof(g.dirty));

    memcpy(dirty, g.dirty, count * sizeof(dirty[0]));
    g.dirty_count = 0;
    g.redraw_posted = FALSE;
    GetClientRect(g.popup, &client);
    if (IsRectEmpty(&client)) {
        return;
    }

    mora_launcher_layout_t layout = mora_launcher_layout();
    BOOL full = FALSE;

    for (size_t i = 0; i < count; ++i) {
        if (EqualRect(&dirty[i], &client)) {
            full = TRUE;
        }
    }
    if (!full && mora_launcher_add_selection_dirty(dirty, &count, client, &layout)) {
        full = TRUE;
    }
    for (size_t i = 0; i < count; ++i) {
        if (EqualRect(&dirty[i], &client)) {
            full = TRUE;
        }
    }
    if (!full && !count) {
        return;
    }
    if (!mora_canvas_resize(&g.canvas, client.right, client.bottom)) {
        g.painted_valid = FALSE;
        return;
    }

    if (!g.canvas.saved || g.backdrop_dpi != g.dpi) {
        mora_launcher_paint_backdrop(&layout);
        mora_canvas_save(&g.canvas);
        g.backdrop_dpi = g.dpi;
        full = TRUE;
    } else if (full) {
        mora_canvas_restore(&g.canvas, client);
    }

    int action = mora_launcher_footer_action();

    if (full) {
        mora_launcher_footer_invalidate();
        mora_launcher_paint_search(layout.search);
        mora_launcher_paint_list(&layout, NULL, 0);
        mora_launcher_paint_footer(layout.footer, action, TRUE);
        mora_canvas_present(&g.canvas, g.popup, NULL);
    } else {
        if (mora_launcher_touches_any(dirty, count, layout.search)) {
            mora_canvas_restore(&g.canvas, layout.search);
            mora_launcher_paint_search(layout.search);
        }
        mora_launcher_paint_list(&layout, dirty, count);
        if (mora_launcher_touches_any(dirty, count, layout.footer)) {
            mora_launcher_paint_footer(layout.footer, action, FALSE);
        }
        mora_canvas_present_many(&g.canvas, g.popup, dirty, count);
    }

    g.painted_selected = g.selected;
    g.painted_top = g.top;
    g.painted_valid = TRUE;
}

static BOOL mora_launcher_create_search(HWND hwnd, HINSTANCE instance)
{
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
            mora_launcher_filter(NULL, NULL);
        }
        return 0;
    case WM_MOUSEMOVE: {
        POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }, screen = point;
        int row = mora_launcher_row_at(point);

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
        mora_launcher_wheel(GET_WHEEL_DELTA_WPARAM(wParam));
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
    case WM_DPICHANGED: {
        const RECT* rect = (const RECT*)lParam;

        mora_launcher_set_scale(LOWORD(wParam));
        SetWindowPos(hwnd, NULL, rect->left, rect->top, rect->right - rect->left,
            rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        mora_launcher_invalidate(NULL);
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

/* DWM supplies the rounded corners, border and shadow on Windows 11. */
static void mora_launcher_style_popup(void)
{
    BOOL no_animation = TRUE;
    DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_ROUND;

    DwmSetWindowAttribute(g.popup, DWMWA_TRANSITIONS_FORCEDISABLED, &no_animation, sizeof(no_animation));
    DwmSetWindowAttribute(g.popup, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    DwmSetWindowAttribute(g.popup, DWMWA_BORDER_COLOR, &MORA_BORDER, sizeof(MORA_BORDER));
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
        g.popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, MORA_LAUNCHER_CLASS, L"MoraWM Launcher",
            WS_POPUP, 0, 0, 0, 0, NULL, NULL, instance, NULL);
    }
    if (!g.popup) {
        mora_log(L"launcher: could not create popup (error %lu)", GetLastError());
        return;
    }

    mora_launcher_style_popup();
    mora_launcher_set_scale(GetDpiForSystem());
    g.com_initialized = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    mora_launcher_register_hotkey(hotkey_receiver);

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
    free(g.mark_pixels);
    for (size_t i = 0; i < _countof(g.row_normal); ++i) {
        free(g.row_normal[i]);
        free(g.row_selected[i]);
    }
    free(g.row_overlay_scratch);
    free(g.row_selected_bg);
    for (size_t i = 0; i < _countof(g.footer_cache); ++i) {
        free(g.footer_cache[i]);
    }
    mora_canvas_free(&g.canvas);
    mora_canvas_free(&g.row_canvas);
    mora_launcher_free_icons();

    /* Shell extensions can stall; leave an unfinished worker's private catalog alone. */
    if (!g.worker || WaitForSingleObject(g.worker, MORA_LAUNCHER_SHUTDOWN_WAIT_MS) == WAIT_OBJECT_0) {
        mora_launcher_free_catalog(&g.pending);
    }
    if (g.worker) {
        CloseHandle(g.worker);
    }

    mora_launcher_free_catalog(&g.catalog);
    mora_launcher_names_reset();
    free(g.hits);
    free(g.open);
    free(g.open_ranks);
    for (size_t i = 0; i < g.window_icon_count; ++i) {
        free(g.window_icons[i].pixels);
    }
    free(g.window_icons);
    free(g.matches);

    if (g.com_initialized) {
        CoUninitialize();
    }

    ZeroMemory(&g, sizeof(g));
    g.selected = -1;
}
