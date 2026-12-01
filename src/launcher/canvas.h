#pragma once

#include <Windows.h>

/* A 32-bit premultiplied-alpha drawing surface for a layered window, so parts
 * of it can be see-through. Plain GDI drawing cannot do that: it ignores alpha.
 * Text and icons are drawn with GDI into a scratch surface and blended in. */
typedef struct {
    HDC dc, scratch_dc;
    HBITMAP bitmap, scratch_bitmap;
    HGDIOBJ old, scratch_old;
    UINT32 *pixels, *scratch;
    UINT32* saved; /* A copy of pixels to restore parts from, or NULL. */
    int width, height;
} mora_canvas_t;

BOOL mora_canvas_resize(mora_canvas_t* canvas, int width, int height);
void mora_canvas_free(mora_canvas_t* canvas);

/* Remembers the current pixels so parts can be restored cheaply. Resizing forgets them. */
BOOL mora_canvas_save(mora_canvas_t* canvas);
void mora_canvas_restore(mora_canvas_t* canvas, RECT rect);

void mora_canvas_clear(mora_canvas_t* canvas, COLORREF color, BYTE alpha);
/* Blends an anti-aliased rounded rectangle; radius 0 gives a plain one. */
void mora_canvas_fill(mora_canvas_t* canvas, RECT rect, int radius, COLORREF color, BYTE alpha);
/* Blends a one-pixel anti-aliased rounded border just inside rect. */
void mora_canvas_outline(mora_canvas_t* canvas, RECT rect, int radius, COLORREF color, BYTE alpha);
/* Draws single-line text in rect, clipped to clip. Takes DrawText flags. */
void mora_canvas_text(mora_canvas_t* canvas, HFONT font, const wchar_t* text, int length, RECT rect,
    RECT clip, UINT flags, COLORREF color, BYTE alpha);
int mora_canvas_text_width(mora_canvas_t* canvas, HFONT font, const wchar_t* text, int length);
void mora_canvas_icon(mora_canvas_t* canvas, HICON icon, int left, int top, int size);
/* Renders an icon into a new size*size premultiplied buffer (free it with free). */
UINT32* mora_canvas_render_icon(mora_canvas_t* canvas, HICON icon, int size);
void mora_canvas_blit(mora_canvas_t* canvas, const UINT32* pixels, int left, int top, int size);
/* Shows the canvas as the per-pixel-alpha content of a WS_EX_LAYERED window.
 * Only dirty, if given, is sent to the compositor. */
void mora_canvas_present(const mora_canvas_t* canvas, HWND layered, const RECT* dirty);
