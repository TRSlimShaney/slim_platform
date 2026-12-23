/* font_win.c - the platform menu's text (menu.c): a Windows font drawn by GDI into a texture once
 * for each size, printable ASCII, white with the coverage as alpha; drawn with the overlay's quads
 * (gl_sdl.c), at the window's own pixels.
 *
 * No game's font: the menu is the port's own, the same in every game.
 *
 * Normal C conventions.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#include "port_sdl.h"
#include "port_font.h"

#define FIRST 32
#define LAST 126
#define COLS 16

int port_FontBuild(PortFont *f, int px, int bold)
{
    HDC dc;
    HFONT font, old;
    HBITMAP bmp;
    BITMAPINFO bi;
    TEXTMETRICA tm;
    unsigned char *bits, *rgba;
    int cw, ch, rows, w, h, c, x, y;

    if (f->tex && f->px == px && f->bold == bold)
        return 1;
    dc = CreateCompatibleDC(NULL);
    if (!dc)
        return 0;
    font = CreateFontA(-px, 0, 0, 0, bold ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, ANSI_CHARSET, OUT_TT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    old = SelectObject(dc, font);
    GetTextMetricsA(dc, &tm);
    cw = tm.tmMaxCharWidth + 4;
    ch = tm.tmHeight + 2;
    rows = (LAST - FIRST + COLS) / COLS;
    w = cw * COLS;
    h = ch * rows;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  /* top down */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    rgba = malloc((size_t)w * h * 4);
    if (!bmp || !rgba) {
        SelectObject(dc, old);
        DeleteObject(font);
        if (bmp)
            DeleteObject(bmp);
        DeleteDC(dc);
        free(rgba);
        return 0;
    }
    SelectObject(dc, bmp);
    memset(bits, 0, (size_t)w * h * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    for (c = FIRST; c <= LAST; c++) {
        char s = (char)c;
        SIZE size;
        int i = c - FIRST;

        GetTextExtentPoint32A(dc, &s, 1, &size);
        f->glyph[i].x = (short)((i % COLS) * cw + 1);
        f->glyph[i].y = (short)((i / COLS) * ch + 1);
        f->glyph[i].w = (short)(size.cx + 2 < cw - 1 ? size.cx + 2 : cw - 1);
        f->glyph[i].advance = (short)size.cx;
        TextOutA(dc, f->glyph[i].x, f->glyph[i].y, &s, 1);
    }
    GdiFlush();
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            const unsigned char *p = bits + ((size_t)y * w + x) * 4;
            unsigned char *q = rgba + ((size_t)y * w + x) * 4;

            q[0] = q[1] = q[2] = 255;
            q[3] = p[1];  /* grey text on black: any channel is the coverage */
        }
    }
    f->tex = port_GpuOverlayTexture(f->tex, w, h, rgba);
    f->px = px;
    f->bold = bold;
    f->w = w;
    f->h = h;
    f->height = ch - 2;
    f->ascent = tm.tmAscent;
    free(rgba);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteObject(font);
    DeleteDC(dc);
    return f->tex != 0;
}

void port_FontFree(PortFont *f)
{
    port_GpuOverlayFreeTexture(f->tex);
    memset(f, 0, sizeof(*f));
}

float port_FontWidth(const PortFont *f, const char *s)
{
    float w = 0.0f;

    for (; *s; s++) {
        int c = (unsigned char)*s;

        if (c >= FIRST && c <= LAST)
            w += f->glyph[c - FIRST].advance;
    }
    return w;
}

/* s with its top-left at x, y, in colour rgba (0..1) */
void port_FontDraw(const PortFont *f, float x, float y, const char *s, const float *colour)
{
    PortOverlayVertex v[6 * 128];
    int n = 0;

    if (!f->tex)
        return;
    for (; *s && n + 6 <= (int)(sizeof(v) / sizeof(v[0])); s++) {
        int c = (unsigned char)*s;
        const PortGlyph *g;
        float x0, y0, x1, y1, u0, v0, u1, v1;
        int k;

        if (c < FIRST || c > LAST)
            continue;
        g = &f->glyph[c - FIRST];
        x0 = x;
        y0 = y;
        x1 = x + g->w;
        y1 = y + f->height;
        u0 = (float)g->x / f->w;
        v0 = (float)g->y / f->h;
        u1 = (float)(g->x + g->w) / f->w;
        v1 = (float)(g->y + f->height) / f->h;
        {
            const float q[6][4] = { { x0, y0, u0, v0 }, { x1, y0, u1, v0 }, { x1, y1, u1, v1 },
                                    { x0, y0, u0, v0 }, { x1, y1, u1, v1 }, { x0, y1, u0, v1 } };

            for (k = 0; k < 6; k++, n++) {
                v[n].x = q[k][0];
                v[n].y = q[k][1];
                v[n].u = q[k][2];
                v[n].v = q[k][3];
                v[n].r = colour[0];
                v[n].g = colour[1];
                v[n].b = colour[2];
                v[n].a = colour[3];
            }
        }
        x += g->advance;
    }
    port_GpuOverlayDraw(f->tex, v, n);
}
