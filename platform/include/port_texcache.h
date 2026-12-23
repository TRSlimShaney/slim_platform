/* port_texcache.h - the upscaled-texture cache on disk (platform/texcache.c): a texture's upscale
 * kept in the game folder's texcache\, read back the next time instead of upscaled again.
 *
 * Shared by both sides, so every function carries its convention.
 */
#ifndef PORT_TEXCACHE_H
#define PORT_TEXCACHE_H

/* A texture's key: a hash of its pixels and of the parameters of what was done to it. */
typedef struct TexKey {
    unsigned long long a, b;
} TexKey;

/* The key of rows of pixels (rowBytes of each, pitch apart) and n parameters. */
void __cdecl port_TexCacheKey(TexKey *key, const void *data, int rowBytes, int rows, int pitch,
                              const unsigned int *params, int n);
/* 1 and the w x h ARGB result in out if the cache has the key, else 0. */
int __cdecl port_TexCacheLoad(const TexKey *key, unsigned int *out, int w, int h);
/* Keep a result (written on a thread of the cache's own); ms is what making it took. */
void __cdecl port_TexCacheSave(const TexKey *key, const unsigned int *argb, int w, int h, double ms);
/* The folder: texcache\ in the game folder. */
void __cdecl port_TexCacheInit(const char *gameDir);

extern int g_portTexCache;  /* the tex-cache setting: 1 on (the default), 0 off */

#endif
