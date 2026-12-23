/* port_fsr.h - textures upscaled on the CPU as they're uploaded (platform/fsr.c): AMD's FSR 1
 * EASU to 2, 3 or 4 times the size, RCAS sharpening, and a dedither for 16-bit textures first;
 * each result kept on disk by the texture cache (port_texcache.h). A game's texture upload calls
 * them and uploads the result at the larger size, its texture coordinates unchanged.
 *
 * The settings are the game's (tex-upscale, tex-sharpen, tex-dedither): it sets these.
 */
#ifndef PORT_FSR_H
#define PORT_FSR_H

extern int g_portTexUpscale;     /* tex-upscale: 0 off, else the scale (2 fsr, 3 fsr3, 4 fsr4) */
extern float g_portTexSharpen;   /* tex-sharpen: RCAS stops, < 0 off */
extern int g_portTexDedither;    /* tex-dedither: 0 off, 1 low, 2 medium, 3 high */

/* Each returns the w*s x h*s result, 0xAARRGGBB (s: g_portTexUpscale), in a buffer of fsr.c's
   that the next call reuses; NULL when it's off, or the image is smaller than 4 or larger than 256
   texels a side (then the game uploads its own). */
/* w x h 16-bit texels, rows pitch bytes apart: ARGB4444 when argb4444, else ARGB1555 */
const unsigned int *__cdecl port_FsrUpscale(const unsigned short *pixels, int pitch, int w, int h, int argb4444);
/* w x h texels already at 8 bits a channel, rows packed */
const unsigned int *__cdecl port_FsrUpscaleARGB(const unsigned int *texels, int w, int h);
/* the same for a font sheet whose glyphs sit in rows of cells band texels high: each row alone */
const unsigned int *__cdecl port_FsrUpscaleARGBBands(const unsigned int *texels, int w, int h, int band);
/* a picture drawn into the game's 640x480 RGB565 frame: the rectangle x, y, rw x rh of it */
const unsigned int *__cdecl port_FsrUpscaleFrame(const unsigned short *pixels, int pitch, int w, int h, int x, int y,
                                                 int rw, int rh);

#endif
