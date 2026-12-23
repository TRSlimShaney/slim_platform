/* port_font.h - the platform menu's text (font_win.c), for menu.c. */
#ifndef PORT_FONT_H
#define PORT_FONT_H

typedef struct PortGlyph {
    short x, y, w, advance;  /* its cell in the texture, its width drawn, and the pen's step */
} PortGlyph;

typedef struct PortFont {
    int tex;             /* the overlay texture (gl_sdl.c), 0 until built */
    int px, bold;        /* what it was built for */
    int w, h;            /* the texture's size */
    int height, ascent;  /* a line's, in pixels */
    PortGlyph glyph[95]; /* ' ' to '~' */
} PortFont;

/* built for px pixels high (again only if px or bold changed); 0 if GDI failed */
int port_FontBuild(PortFont *f, int px, int bold);
void port_FontFree(PortFont *f);
float port_FontWidth(const PortFont *f, const char *s);
void port_FontDraw(const PortFont *f, float x, float y, const char *s, const float *colour);

#endif
