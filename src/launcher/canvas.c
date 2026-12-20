#include "canvas.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(_MSC_VER)
#define MORA_INLINE __forceinline
#else
#define MORA_INLINE inline
#endif

static MORA_INLINE unsigned mora_div255(unsigned value)
{
    return (value + 1 + (value >> 8)) >> 8;
}

static MORA_INLINE unsigned mora_round255(unsigned value)
{
    return mora_div255(value + 127);
}

static BOOL mora_canvas_surface(HDC* dc, HBITMAP* bitmap, HGDIOBJ* old, UINT32** pixels, int width, int height)
{
    BITMAPINFO info = { .bmiHeader = {
        .biSize = sizeof(BITMAPINFOHEADER),
        .biWidth = width,
        .biHeight = -height,
        .biPlanes = 1,
        .biBitCount = 32,
        .biCompression = BI_RGB,
    } };

    *dc = CreateCompatibleDC(NULL);
    *bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void**)pixels, NULL, 0);
    if (!*dc || !*bitmap) {
        return FALSE;
    }

    *old = SelectObject(*dc, *bitmap);
    SetBkMode(*dc, TRANSPARENT);

    return TRUE;
}

static void mora_canvas_release(HDC dc, HBITMAP bitmap, HGDIOBJ old)
{
    if (dc && old) {
        SelectObject(dc, old);
    }
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void mora_canvas_free(mora_canvas_t* canvas)
{
    mora_canvas_release(canvas->dc, canvas->bitmap, canvas->old);
    mora_canvas_release(canvas->scratch_dc, canvas->scratch_bitmap, canvas->scratch_old);
    free(canvas->saved);
    *canvas = (mora_canvas_t){ 0 };
}

BOOL mora_canvas_resize(mora_canvas_t* canvas, int width, int height)
{
    if (canvas->pixels && canvas->width == width && canvas->height == height) {
        return TRUE;
    }

    mora_canvas_free(canvas);
    if (width <= 0 || height <= 0 ||
        !mora_canvas_surface(&canvas->dc, &canvas->bitmap, &canvas->old, &canvas->pixels, width, height) ||
        !mora_canvas_surface(&canvas->scratch_dc, &canvas->scratch_bitmap, &canvas->scratch_old,
            &canvas->scratch, width, height)) {
        mora_canvas_free(canvas);
        return FALSE;
    }

    canvas->width = width;
    canvas->height = height;

    return TRUE;
}

static MORA_INLINE UINT32 mora_premultiply(COLORREF color, unsigned alpha)
{
    unsigned red = mora_div255(GetRValue(color) * alpha);
    unsigned green = mora_div255(GetGValue(color) * alpha);
    unsigned blue = mora_div255(GetBValue(color) * alpha);

    return alpha << 24 | red << 16 | green << 8 | blue;
}

static MORA_INLINE void mora_blend(UINT32* target, UINT32 source)
{
    unsigned alpha = source >> 24;

    if (alpha == 255) {
        *target = source;
        return;
    }
    if (!source) {
        return;
    }

    unsigned keep = 255 - alpha;
    UINT32 old = *target;
    unsigned red = min(((source >> 16) & 0xff) + mora_round255(((old >> 16) & 0xff) * keep), 255u);
    unsigned green = min(((source >> 8) & 0xff) + mora_round255(((old >> 8) & 0xff) * keep), 255u);
    unsigned blue = min((source & 0xff) + mora_round255((old & 0xff) * keep), 255u);
    unsigned covered = min(alpha + mora_round255((old >> 24) * keep), 255u);

    *target = covered << 24 | red << 16 | green << 8 | blue;
}

static void mora_fill_span(UINT32* row, int left, int right, UINT32 source)
{
    unsigned alpha = source >> 24;

    if (alpha == 255) {
        for (int x = left; x < right; ++x) {
            row[x] = source;
        }
        return;
    }
    if (!source) {
        return;
    }

    unsigned keep = 255 - alpha;
    unsigned red = (source >> 16) & 0xff;
    unsigned green = (source >> 8) & 0xff;
    unsigned blue = source & 0xff;

    for (int x = left; x < right; ++x) {
        UINT32 old = row[x];
        unsigned r = min(red + mora_round255(((old >> 16) & 0xff) * keep), 255u);
        unsigned g = min(green + mora_round255(((old >> 8) & 0xff) * keep), 255u);
        unsigned b = min(blue + mora_round255((old & 0xff) * keep), 255u);
        unsigned covered = min(alpha + mora_round255((old >> 24) * keep), 255u);

        row[x] = covered << 24 | r << 16 | g << 8 | b;
    }
}

static BOOL mora_canvas_bound(const mora_canvas_t* canvas, RECT* rect)
{
    RECT whole = { 0, 0, canvas->width, canvas->height };

    return canvas->pixels && IntersectRect(rect, rect, &whole);
}

BOOL mora_canvas_save(mora_canvas_t* canvas)
{
    size_t bytes = (size_t)canvas->width * canvas->height * sizeof(UINT32);

    if (!canvas->pixels) {
        return FALSE;
    }
    if (!canvas->saved && !(canvas->saved = malloc(bytes))) {
        return FALSE;
    }
    GdiFlush();
    memcpy(canvas->saved, canvas->pixels, bytes);

    return TRUE;
}

void mora_canvas_restore(mora_canvas_t* canvas, RECT rect)
{
    if (!canvas->saved || !mora_canvas_bound(canvas, &rect)) {
        return;
    }

    for (int y = rect.top; y < rect.bottom; ++y) {
        size_t offset = (size_t)y * canvas->width + rect.left;

        memcpy(canvas->pixels + offset, canvas->saved + offset, (size_t)(rect.right - rect.left) * sizeof(UINT32));
    }
}

void mora_canvas_clear(mora_canvas_t* canvas, COLORREF color, BYTE alpha)
{
    UINT32 pixel = mora_premultiply(color, alpha);

    for (size_t i = 0; canvas->pixels && i < (size_t)canvas->width * canvas->height; ++i) {
        canvas->pixels[i] = pixel;
    }
}

static float mora_corner_coverage(float x, float y, RECT rect, float radius)
{
    float dx = max(max(rect.left + radius - x, x - (rect.right - radius)), 0.0f);
    float dy = max(max(rect.top + radius - y, y - (rect.bottom - radius)), 0.0f);

    if (dx == 0.0f || dy == 0.0f) {
        return 1.0f;
    }

    return min(max(radius + 0.5f - sqrtf(dx * dx + dy * dy), 0.0f), 1.0f);
}

void mora_canvas_fill(mora_canvas_t* canvas, RECT rect, int radius, COLORREF color, BYTE alpha)
{
    RECT area = rect;

    if (!mora_canvas_bound(canvas, &area)) {
        return;
    }

    radius = max(0, min(radius, min(rect.right - rect.left, rect.bottom - rect.top) / 2));
    UINT32 solid = mora_premultiply(color, alpha);
    float top_edge = (float)rect.top + (float)radius;
    float bottom_edge = (float)rect.bottom - (float)radius;
    int full_left = rect.left + radius;
    int full_right = rect.right - radius;
    for (int y = area.top; y < area.bottom; ++y) {
        UINT32* row = canvas->pixels + (size_t)y * canvas->width;
        float py = y + 0.5f;
        float dy = max(max(top_edge - py, py - bottom_edge), 0.0f);

        if (!radius || dy == 0.0f) {
            mora_fill_span(row, area.left, area.right, solid);
            continue;
        }

        int left_end = min(area.right, max(area.left, full_left));
        int right_start = min(area.right, max(area.left, full_right));

        for (int x = area.left; x < left_end; ++x) {
            float coverage = mora_corner_coverage(x + 0.5f, py, rect, (float)radius);

            if (coverage > 0.0f) {
                mora_blend(row + x, mora_premultiply(color, (unsigned)(alpha * coverage + 0.5f)));
            }
        }
        mora_fill_span(row, left_end, right_start, solid);
        for (int x = right_start; x < area.right; ++x) {
            float coverage = mora_corner_coverage(x + 0.5f, py, rect, (float)radius);

            if (coverage > 0.0f) {
                mora_blend(row + x, mora_premultiply(color, (unsigned)(alpha * coverage + 0.5f)));
            }
        }
    }
}

static void mora_canvas_clear_scratch(mora_canvas_t* canvas, RECT area)
{
    for (int y = area.top; y < area.bottom; ++y) {
        memset(canvas->scratch + (size_t)y * canvas->width + area.left, 0,
            (size_t)(area.right - area.left) * sizeof(UINT32));
    }
}

void mora_canvas_text(mora_canvas_t* canvas, HFONT font, const wchar_t* text, int length, RECT rect,
    RECT clip, UINT flags, COLORREF color, BYTE alpha)
{
    RECT area;

    if (!IntersectRect(&area, &rect, &clip) || !mora_canvas_bound(canvas, &area)) {
        return;
    }

    mora_canvas_clear_scratch(canvas, area);
    HGDIOBJ old = SelectObject(canvas->scratch_dc, font);
    HRGN region = CreateRectRgnIndirect(&area);

    SelectClipRgn(canvas->scratch_dc, region);
    SetTextColor(canvas->scratch_dc, RGB(255, 255, 255));
    DrawTextW(canvas->scratch_dc, text, length, &rect, DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP | flags);
    SelectClipRgn(canvas->scratch_dc, NULL);
    DeleteObject(region);
    SelectObject(canvas->scratch_dc, old);
    GdiFlush();

    for (int y = area.top; y < area.bottom; ++y) {
        const UINT32* mask = canvas->scratch + (size_t)y * canvas->width;
        UINT32* row = canvas->pixels + (size_t)y * canvas->width;

        for (int x = area.left; x < area.right; ++x) {
            UINT32 sample = mask[x];

            if (!sample) {
                continue;
            }

            unsigned coverage = max(max(sample & 0xff, (sample >> 8) & 0xff), (sample >> 16) & 0xff);

            if (coverage) {
                unsigned a = alpha == 255 ? coverage : mora_div255(coverage * alpha);

                if (a) {
                    mora_blend(row + x, mora_premultiply(color, a));
                }
            }
        }
    }
}

int mora_canvas_text_width(mora_canvas_t* canvas, HFONT font, const wchar_t* text, int length)
{
    SIZE size = { 0 };
    HDC dc = canvas->scratch_dc ? canvas->scratch_dc : GetDC(NULL);
    HGDIOBJ old = SelectObject(dc, font);

    GetTextExtentPoint32W(dc, text, length < 0 ? (int)wcslen(text) : length, &size);
    SelectObject(dc, old);
    if (dc != canvas->scratch_dc) {
        ReleaseDC(NULL, dc);
    }

    return size.cx;
}

UINT32* mora_canvas_render_icon(mora_canvas_t* canvas, HICON icon, int size)
{
    RECT area = { 0, 0, size, size };

    if (!icon || size <= 0 || size > canvas->width || size > canvas->height || !canvas->scratch) {
        return NULL;
    }

    UINT32* pixels = malloc((size_t)size * size * sizeof(UINT32));

    if (!pixels) {
        return NULL;
    }

    mora_canvas_clear_scratch(canvas, area);
    DrawIconEx(canvas->scratch_dc, 0, 0, icon, size, size, 0, NULL, DI_NORMAL);
    GdiFlush();

    BOOL has_alpha = FALSE;

    for (int y = 0; y < size; ++y) {
        memcpy(pixels + (size_t)y * size, canvas->scratch + (size_t)y * canvas->width, (size_t)size * sizeof(UINT32));
    }
    for (size_t i = 0; i < (size_t)size * size; ++i) {
        has_alpha |= (pixels[i] >> 24) != 0;
    }
    if (!has_alpha) {
        for (size_t i = 0; i < (size_t)size * size; ++i) {
            if (pixels[i]) {
                pixels[i] |= 0xff000000;
            }
        }
    }

    return pixels;
}

void mora_canvas_blit_rect(mora_canvas_t* canvas, const UINT32* pixels, int left, int top, int width, int height)
{
    RECT area = { left, top, left + width, top + height };

    if (!pixels || width <= 0 || height <= 0 || !mora_canvas_bound(canvas, &area)) {
        return;
    }

    for (int y = area.top; y < area.bottom; ++y) {
        const UINT32* source = pixels + (size_t)(y - top) * width + (area.left - left);
        UINT32* row = canvas->pixels + (size_t)y * canvas->width + area.left;

        for (int x = 0; x < area.right - area.left; ++x) {
            UINT32 sample = source[x];

            if (sample) {
                mora_blend(row + x, sample);
            }
        }
    }
}

void mora_canvas_blit(mora_canvas_t* canvas, const UINT32* pixels, int left, int top, int size)
{
    mora_canvas_blit_rect(canvas, pixels, left, top, size, size);
}

void mora_pixels_blend(UINT32* target, const UINT32* source, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        UINT32 sample = source[i];

        if (sample) {
            mora_blend(target + i, sample);
        }
    }
}

void mora_canvas_copy_rect(mora_canvas_t* canvas, const UINT32* pixels, int left, int top, int width, int height)
{
    RECT area = { left, top, left + width, top + height };

    if (!pixels || width <= 0 || height <= 0 || !mora_canvas_bound(canvas, &area)) {
        return;
    }

    for (int y = area.top; y < area.bottom; ++y) {
        memcpy(canvas->pixels + (size_t)y * canvas->width + area.left,
            pixels + (size_t)(y - top) * width + (area.left - left),
            (size_t)(area.right - area.left) * sizeof(UINT32));
    }
}

void mora_canvas_read_rect(const mora_canvas_t* canvas, UINT32* pixels, int left, int top, int width, int height)
{
    RECT area = { left, top, left + width, top + height };

    if (!canvas->pixels || !pixels || width <= 0 || height <= 0 || !mora_canvas_bound(canvas, &area)) {
        return;
    }

    for (int y = area.top; y < area.bottom; ++y) {
        memcpy(pixels + (size_t)(y - top) * width + (area.left - left),
            canvas->pixels + (size_t)y * canvas->width + area.left,
            (size_t)(area.right - area.left) * sizeof(UINT32));
    }
}

void mora_canvas_present(const mora_canvas_t* canvas, HWND hwnd, const RECT* dirty)
{
    RECT area = { 0, 0, canvas->width, canvas->height };

    if (!canvas->pixels || (dirty && !IntersectRect(&area, &area, dirty))) {
        return;
    }

    HDC dc = GetDC(hwnd);

    BitBlt(dc, area.left, area.top, area.right - area.left, area.bottom - area.top,
        canvas->dc, area.left, area.top, SRCCOPY);
    GdiFlush();
    ReleaseDC(hwnd, dc);
}

void mora_canvas_present_many(const mora_canvas_t* canvas, HWND hwnd, const RECT* rects, size_t count)
{
    RECT whole = { 0, 0, canvas->width, canvas->height };

    if (!canvas->pixels || !rects || !count) {
        return;
    }

    HDC dc = GetDC(hwnd);

    for (size_t i = 0; i < count; ++i) {
        RECT area;

        if (IntersectRect(&area, &whole, &rects[i])) {
            BitBlt(dc, area.left, area.top, area.right - area.left, area.bottom - area.top,
                canvas->dc, area.left, area.top, SRCCOPY);
        }
    }
    GdiFlush();
    ReleaseDC(hwnd, dc);
}
