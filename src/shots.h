#ifndef BS_SHOTS_H
#define BS_SHOTS_H
#include <SDL.h>

/* Screenshot fetch / decode / cache (plan 5.1).
 *
 * Recon B0.1 found no SDL2_image in the PS3 portlibs, so decode
 * is stb_image (vendored, public domain) isolated in shots.c:
 * PNG + JPEG only, from memory, behind hard caps - a hostile or
 * broken image costs one screenshot, never the app.
 *
 * Decoded shots are cached as BMP (the proven SDL_LoadBMP path)
 * under BS_SHOTS_DIR/<slug>/<index>.bmp, written temp-first then
 * remove+rename. The cache is capped at ~48 MB total; when a new
 * write pushes it over, the oldest apps' folders are evicted
 * first. Cache is keyed by slug + index only: if the store swaps
 * a screenshot, the cached one stays until a reload is asked
 * for. One decoded surface alive at a time is the caller's
 * discipline (free before asking for the next). */

/* Get screenshot `index` for `slug` from `url` (the full-size
 * URL from the parser; the thumbnail variant is tried as a
 * fallback). reload != 0 bypasses and refreshes the cache entry.
 * Returns a surface the caller must SDL_FreeSurface, or NULL on
 * any failure (network, HTTP status, decode, caps). */
SDL_Surface *bs_shot_get(const char *slug, const char *url,
                         int index, int reload);

/* Delete one app's whole cache folder (the shots view's reload
 * uses it before refetching). Missing folders are fine. */
void bs_shots_clear_app(const char *slug);

#endif
