#pragma once

#include <Windows.h>

/* Premultiplied-alpha drawing surface for layered windows. */
typedef struct {
    HDC dc, scratch_dc;
    HBITMAP bitmap, scratch_bitmap;
    HGDIOBJ old, scratch_old;
    UINT32 *pixels, *scratch;
    UINT32* saved;
    int width, height;
} mora_canvas_t;

BOOL mora_canvas_resize(mora_canvas_t* canvas, int width, int height);
void mora_canvas_free(mora_canvas_t* canvas);

BOOL mora_canvas_save(mora_canvas_t* canvas);
void mora_canvas_restore(mora_canvas_t* canvas, RECT rect);

void mora_canvas_clear(mora_canvas_t* canvas, COLORREF color, BYTE alpha);
void mora_canvas_fill(mora_canvas_t* canvas, RECT rect, int radius, COLORREF color, BYTE alpha);
void mora_canvas_outline(mora_canvas_t* canvas, RECT rect, int radius, COLORREF color, BYTE alpha);
void mora_canvas_text(mora_canvas_t* canvas, HFONT font, const wchar_t* text, int length, RECT rect,
    RECT clip, UINT flags, COLORREF color, BYTE alpha);
int mora_canvas_text_width(mora_canvas_t* canvas, HFONT font, const wchar_t* text, int length);
UINT32* mora_canvas_render_icon(mora_canvas_t* canvas, HICON icon, int size);
void mora_canvas_blit(mora_canvas_t* canvas, const UINT32* pixels, int left, int top, int size);
void mora_canvas_present(const mora_canvas_t* canvas, HWND layered, const RECT* dirty);
