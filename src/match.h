#ifndef BS_MATCH_H
#define BS_MATCH_H
#include "store.h"
#include "scan.h"

/* Update-checker matching (plan section 2). The store publishes
 * no title IDs, so installed apps (known by TITLE_ID) are matched
 * to store listings (known by slug) in tiers:
 *   Tier 1 - a built-in override table or a learned pin says
 *            TITLE_ID -> slug directly. Exact.
 *   Tier 2 - the installed TITLE, normalized, matches exactly
 *            one listing in the store index.
 *   Tier 3 - two or more listings share the normalized name; the
 *            user picks one and the pick is pinned (becomes
 *            Tier 1). Nothing is ever downloaded on a Tier 3
 *            guess.
 * Classification is pure and host-tested; only the pins/index
 * file wrappers touch the disk. */

/* ---- pins (learned Tier 1 mappings) ---- */

typedef struct {
    char title_id[16];
    char slug[96];
    char name[160];         /* installed title snapshot, for humans */
} BsPin;

#define BS_PINS_MAX 256

/* Load pins from path. Returns the count (0 for a missing or
 * unreadable file - pins are an optimization, never a gate). */
int bs_pins_load(const char *path, BsPin *pins, int max);
/* Save pins via the atomic write pattern. 0 on success. */
int bs_pins_save(const char *path, const BsPin *pins, int n);
const BsPin *bs_pins_find(const BsPin *pins, int n, const char *title_id);
/* Add or replace a pin. Returns 0, or -1 when full. */
int bs_pins_set(BsPin *pins, int *n, int max,
                const char *title_id, const char *slug, const char *name);

/* ---- built-in override table ---- */

/* The known TITLE_ID -> slug mapping for Rich's own apps, or
 * NULL. Slugs confirmed against the live store in recon B0.3. */
const char *bs_override_slug(const char *title_id);

/* Effective Tier 1 slug for a title ID: the built-in table wins
 * over pins (pins exist for apps the table does not know). */
const char *bs_tier1_slug(const BsPin *pins, int n_pins,
                          const char *title_id);

/* ---- store index cache ---- */

#define BS_INDEX_MAX 1024

/* Persist the crawled index. Header carries the crawl time so
 * the UI can show the cache's age. 0 on success. */
int bs_index_save(const char *path, const BsRow *rows, int n, long now_unix);
/* Load a cached index. Returns the row count, or -1 when there
 * is no usable cache. stamp_out (when non-NULL) receives the
 * crawl time from the header. */
int bs_index_load(const char *path, BsRow *rows, int max, long *stamp_out);
/* Row index of slug in rows, or -1. */
int bs_index_find(const BsRow *rows, int n, const char *slug);

/* ---- classification ---- */

enum {
    BS_CLS_UPDATE = 0,      /* store version strictly newer */
    BS_CLS_UPTODATE,        /* versions equal */
    BS_CLS_NEWER,           /* installed is newer than the store
                               (displayed as up to date, worded so) */
    BS_CLS_UNKNOWN_VER,     /* store version string unparseable */
    BS_CLS_NOT_IN_INDEX,    /* no listing to compare against */
    BS_CLS_NO_VER           /* SFO carries no APP_VER: cannot check */
};

#define BS_MAX_CAND 8

typedef struct {
    int tier;               /* 1, 2, 3, or 0 (no match at all) */
    int cls;                /* BS_CLS_* */
    int row;                /* matched index row (tier 1/2), else -1 */
    int cand[BS_MAX_CAND];  /* tier 3 candidate index rows */
    int cand_count;
} BsUpdResult;

/* Classify every installed app against the index. out must hold
 * n_inst entries, one per installed app, in the same order. */
void bs_updates_classify(const BsInstalledApp *inst, int n_inst,
                         const BsRow *index, int n_index,
                         const BsPin *pins, int n_pins,
                         BsUpdResult *out);

/* ---- slug -> installed map (installed badges, plan 9.2) ---- */

typedef struct {
    char slug[96];
    char title_id[16];
    char app_ver[16];
} BsSlugInst;

/* Build the reverse map from Tier 1 mappings and Tier 2 unique
 * name matches only - Tier 3 ambiguity never produces a badge.
 * Returns the map size. */
int bs_slug_map_build(const BsInstalledApp *inst, int n_inst,
                      const BsRow *index, int n_index,
                      const BsPin *pins, int n_pins,
                      BsSlugInst *out, int max);
const BsSlugInst *bs_slug_map_find(const BsSlugInst *map, int n,
                                   const char *slug);

#endif
