#include "canvas.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static BOOL mora_canvas_surface(HDC* dc, HBITMAP* bitmap, HGDIOBJ* old, UINT32** pixels, int width, int height)
{
    BITMAPINFO info = { .bmiHeader = {
        .biSize = sizeof(BITMAPINFOHEADER),
        .biWidth = width,
        .biHeight = -height, /* Top-down rows. */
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

static UINT32 mora_premultiply(COLORREF color, unsigned alpha)
{
    return alpha << 24 | (GetRValue(color) * alpha / 255) << 16 |
        (GetGValue(color) * alpha / 255) << 8 | GetBValue(color) * alpha / 255;
}

/* x * keep / 255, rounded, without a division. */
static unsigned mora_scale255(unsigned x, unsigned keep)
{
    unsigned value = x * keep + 128;

    return (value + (value >> 8)) >> 8;
}

/* Source-over blend of a premultiplied pixel. */
static void mora_blend(UINT32* target, UINT32 source)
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
    UINT32 result = 0;

    for (int shift = 0; shift < 32; shift += 8) {
        unsigned value = (source >> shift & 0xff) + mora_scale255(old >> shift & 0xff, keep);

        result |= (UINT32)min(value, 255u) << shift;
    }

    *target = result;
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

static float mora_shape_coverage(float x, float y, RECT rect, float radius)
{
    if (x < rect.left || x >= rect.right || y < rect.top || y >= rect.bottom) {
        return 0.0f;
    }

    return radius > 0.0f ? mora_corner_coverage(x, y, rect, radius) : 1.0f;
}

void mora_canvas_outline(mora_canvas_t* canvas, RECT rect, int radius, COLORREF color, BYTE alpha)
{
    RECT area = rect;
    RECT inner = rect;

    InflateRect(&inner, -1, -1);
    if (!mora_canvas_bound(canvas, &area)) {
        return;
    }

    for (int y = area.top; y < area.bottom; ++y) {
        UINT32* row = canvas->pixels + (size_t)y * canvas->width;

        for (int x = area.left; x < area.right; ++x) {
            float px = x + 0.5f, py = y + 0.5f;
            float coverage = mora_shape_coverage(px, py, rect, (float)radius) -
                mora_shape_coverage(px, py, inner, (float)max(radius - 1, 0));

            if (coverage > 0.0f) {
                mora_blend(row + x, mora_premultiply(color, (unsigned)(alpha * coverage + 0.5f)));
            }
        }
    }
}

void mora_canvas_fill(mora_canvas_t* canvas, RECT rect, int radius, COLORREF color, BYTE alpha)
{
    RECT area = rect;

    if (!mora_canvas_bound(canvas, &area)) {
        return;
    }

    radius = min(radius, min(rect.right - rect.left, rect.bottom - rect.top) / 2);
    for (int y = area.top; y < area.bottom; ++y) {
        UINT32* row = canvas->pixels + (size_t)y * canvas->width;

        for (int x = area.left; x < area.right; ++x) {
            float coverage = radius ? mora_corner_coverage(x + 0.5f, y + 0.5f, rect, (float)radius) : 1.0f;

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

    /* White text on black: each pixel's brightness is its coverage. */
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
            unsigned coverage = max(max(mask[x] & 0xff, mask[x] >> 8 & 0xff), mask[x] >> 16 & 0xff);

            if (coverage) {
                mora_blend(row + x, mora_premultiply(color, coverage * alpha / 255));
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

    /* Icons without an alpha channel come out with alpha 0: treat drawn pixels as opaque. */
    BOOL has_alpha = FALSE;

    for (int y = 0; y < size; ++y) {
        memcpy(pixels + (size_t)y * size, canvas->scratch + (size_t)y * canvas->width, (size_t)size * sizeof(UINT32));
    }
    for (size_t i = 0; i < (size_t)size * size && !has_alpha; ++i) {
        has_alpha = pixels[i] >> 24 != 0;
    }
    for (size_t i = 0; !has_alpha && i < (size_t)size * size; ++i) {
        if (pixels[i]) {
            pixels[i] |= 0xff000000;
        }
    }

    return pixels;
}

void mora_canvas_blit(mora_canvas_t* canvas, const UINT32* pixels, int left, int top, int size)
{
    RECT area = { left, top, left + size, top + size };

    if (!pixels || !mora_canvas_bound(canvas, &area)) {
        return;
    }

    for (int y = area.top; y < area.bottom; ++y) {
        const UINT32* source = pixels + (size_t)(y - top) * size + (area.left - left);
        UINT32* row = canvas->pixels + (size_t)y * canvas->width + area.left;

        for (int x = 0; x < area.right - area.left; ++x) {
            mora_blend(row + x, source[x]);
        }
    }
}

void mora_canvas_icon(mora_canvas_t* canvas, HICON icon, int left, int top, int size)
{
    UINT32* pixels = mora_canvas_render_icon(canvas, icon, size);

    mora_canvas_blit(canvas, pixels, left, top, size);
    free(pixels);
}

void mora_canvas_present(const mora_canvas_t* canvas, HWND layered, const RECT* dirty)
{
    if (!canvas->pixels) {
        return;
    }

    SIZE size = { canvas->width, canvas->height };
    POINT origin = { 0, 0 };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

    UPDATELAYEREDWINDOWINFO info = {
        .cbSize = sizeof(info),
        .psize = &size,
        .hdcSrc = canvas->dc,
        .pptSrc = &origin,
        .pblend = &blend,
        .dwFlags = ULW_ALPHA,
        .prcDirty = dirty,
    };

    GdiFlush();
    if (!UpdateLayeredWindowIndirect(layered, &info) && dirty) {
        info.prcDirty = NULL; /* The first update must send the whole surface. */
        UpdateLayeredWindowIndirect(layered, &info);
    }
}
