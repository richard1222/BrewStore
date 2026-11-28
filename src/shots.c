#include "shots.h"
#include "net.h"
#include "store.h"
#include "log.h"
#include "version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define SHOT_FETCH_CAP (4u * 1024u * 1024u)     /* per-image download cap */
#define SHOT_MAX_PIXELS (8 * 1024 * 1024)       /* decoded pixel cap */
#define SHOT_MAX_W 2048
#define SHOT_MAX_H 1152
#define CACHE_CAP_BYTES (48LL * 1024 * 1024)

static void mkdir_ignore(const char *path) {
    mkdir(path, 0777); /* exists already is the normal case */
}

static int slug_ok(const char *slug) {
    if (!slug || !slug[0]) return 0;
    for (; *slug; slug++)
        if (*slug == '/' || *slug == '\\') return 0;
    return 1;
}

static int build_paths(const char *slug, int index,
                       char *bmp, size_t bmp_cap,
                       char *dir, size_t dir_cap) {
    if (snprintf(dir, dir_cap, "%s/%s", BS_SHOTS_DIR, slug)
            >= (int)dir_cap)
        return -1;
    if (snprintf(bmp, bmp_cap, "%s/%d.bmp", dir, index)
            >= (int)bmp_cap)
        return -1;
    return 0;
}

static void ensure_dirs(const char *slug) {
    char dir[1024];
    mkdir_ignore(BS_USRDIR "cache");
    mkdir_ignore(BS_SHOTS_DIR);
    if (snprintf(dir, sizeof(dir), "%s/%s", BS_SHOTS_DIR, slug)
            < (int)sizeof(dir))
        mkdir_ignore(dir);
}

/* Insert or remove the "-t" thumbnail marker before the file
 * extension: ".../8914c5aa.png" <-> ".../8914c5aa-t.png". The
 * parser stores the full-size URL; this rebuilds the thumb. */
static void thumb_variant(const char *url, char *out, size_t cap) {
    const char *dot = strrchr(url, '.');
    const char *slash = strrchr(url, '/');
    size_t head;
    if (!dot || (slash && dot < slash)) {
        snprintf(out, cap, "%s", url);
        return;
    }
    head = (size_t)(dot - url);
    if (head >= 2 && url[head - 2] == '-' && url[head - 1] == 't') {
        snprintf(out, cap, "%s", url); /* already the thumb */
        return;
    }
    if (head + 2 + strlen(dot) + 1 > cap) {
        snprintf(out, cap, "%s", url);
        return;
    }
    memcpy(out, url, head);
    memcpy(out + head, "-t", 2);
    strcpy(out + head + 2, dot);
}

/* Fetch + decode one URL into a display-format surface. */
static SDL_Surface *fetch_decode(const char *url) {
    unsigned char *data = NULL;
    size_t len = 0;
    long code = 0;
    int w = 0, h = 0, comp = 0;
    unsigned char *px;
    SDL_Surface *raw, *conv;
    if (bs_net_fetch_mem(url, &data, &len, SHOT_FETCH_CAP, &code) != 0) {
        bs_log("shots: fetch failed %s", url);
        return NULL;
    }
    if (code != 200) {
        bs_log("shots: HTTP %ld for %s", code, url);
        free(data);
        return NULL;
    }
    /* Header-only probe first: a lying header (100 MP PNG) dies
     * here, before any big allocation. */
    if (!stbi_info_from_memory(data, (int)len, &w, &h, &comp)
        || w <= 0 || h <= 0 || w > SHOT_MAX_W || h > SHOT_MAX_H
        || (long long)w * h > SHOT_MAX_PIXELS) {
        bs_log("shots: rejected %dx%d %s", w, h, url);
        free(data);
        return NULL;
    }
    px = stbi_load_from_memory(data, (int)len, &w, &h, &comp, 4);
    free(data);
    if (!px) {
        bs_log("shots: decode failed %s", url);
        return NULL;
    }
    raw = SDL_CreateRGBSurfaceWithFormatFrom(px, w, h, 32, w * 4,
                                             SDL_PIXELFORMAT_RGBA32);
    if (!raw) {
        stbi_image_free(px);
        return NULL;
    }
    conv = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(raw);
    stbi_image_free(px);
    if (conv) bs_log("shots: decoded %dx%d %s", w, h, url);
    return conv;
}

/* ---- cache eviction: total size across app folders ---- */

static long long dir_bytes(const char *dir, long *oldest_mtime) {
    DIR *d = opendir(dir);
    struct dirent *de;
    long long total = 0;
    if (oldest_mtime) *oldest_mtime = 0;
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char path[1024];
        struct stat st;
        if (de->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name)
                >= (int)sizeof(path))
            continue;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        total += (long long)st.st_size;
        if (oldest_mtime
            && (*oldest_mtime == 0 || (long)st.st_mtime < *oldest_mtime))
            *oldest_mtime = (long)st.st_mtime;
    }
    closedir(d);
    return total;
}

static void delete_app_folder(const char *slug) {
    char dir[1024];
    DIR *d;
    struct dirent *de;
    if (snprintf(dir, sizeof(dir), "%s/%s", BS_SHOTS_DIR, slug)
            >= (int)sizeof(dir))
        return;
    d = opendir(dir);
    if (d) {
        while ((de = readdir(d)) != NULL) {
            char path[1024];
            if (de->d_name[0] == '.') continue;
            if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name)
                    < (int)sizeof(path))
                remove(path);
        }
        closedir(d);
    }
    rmdir(dir);
}

static void evict_if_needed(void) {
    /* Two passes at most per call: compute the total, then drop
     * oldest-mtime app folders until under the cap. Bounded
     * work, called only after a fresh cache write. */
    int guard;
    for (guard = 0; guard < 64; guard++) {
        DIR *d = opendir(BS_SHOTS_DIR);
        struct dirent *de;
        long long total = 0;
        char oldest_slug[128];
        long oldest_mtime = 0;
        int have_oldest = 0;
        if (!d) return;
        oldest_slug[0] = 0;
        while ((de = readdir(d)) != NULL) {
            char path[1024];
            long m = 0;
            long long b;
            if (de->d_name[0] == '.') continue;
            if (snprintf(path, sizeof(path), "%s/%s", BS_SHOTS_DIR,
                         de->d_name) >= (int)sizeof(path))
                continue;
            b = dir_bytes(path, &m);
            total += b;
            if (b > 0 && (!have_oldest || m < oldest_mtime)) {
                have_oldest = 1;
                oldest_mtime = m;
                snprintf(oldest_slug, sizeof(oldest_slug), "%s",
                         de->d_name);
            }
        }
        closedir(d);
        if (total <= CACHE_CAP_BYTES || !have_oldest) return;
        bs_log("shots: cache %lld bytes over cap, evicting %s",
               total, oldest_slug);
        delete_app_folder(oldest_slug);
    }
}

void bs_shots_clear_app(const char *slug) {
    if (!slug_ok(slug)) return;
    delete_app_folder(slug);
}

SDL_Surface *bs_shot_get(const char *slug, const char *url,
                         int index, int reload) {
    char bmp[1024], dir[1024], tmp[1088];
    SDL_Surface *s;
    if (!slug_ok(slug) || !url || !url[0] || index < 0) return NULL;
    if (build_paths(slug, index, bmp, sizeof(bmp), dir, sizeof(dir)) != 0)
        return NULL;
    if (!reload) {
        s = SDL_LoadBMP(bmp);
        if (s) return s;
    }
    ensure_dirs(slug);
    s = fetch_decode(url);
    if (!s) {
        /* The full-size file is a parser derivation; if it is
         * not really there, the thumbnail the page itself
         * referenced is the honest fallback. */
        char thumb[320];
        thumb_variant(url, thumb, sizeof(thumb));
        if (strcmp(thumb, url) != 0) s = fetch_decode(thumb);
    }
    if (!s) return NULL;
    /* Cache as BMP via temp + remove + rename (never over an
     * existing file in one step). */
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", bmp) < (int)sizeof(tmp)
        && SDL_SaveBMP(s, tmp) == 0) {
        remove(bmp);
        if (rename(tmp, bmp) != 0) remove(tmp);
        else evict_if_needed();
    } else {
        remove(tmp);
    }
    return s;
}
