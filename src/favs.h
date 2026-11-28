#ifndef BS_FAVS_H
#define BS_FAVS_H

/* Favorites (plan 5.2): a local, ordered list of starred apps.
 * One line per favorite in favorites.txt: slug, name, and the
 * version at star time. Order is starred order (append). All
 * writes go through the atomic write pattern. */

typedef struct {
    char slug[96];
    char name[160];
    char version[32];
} BsFav;

#define BS_FAVS_MAX 128

/* Load favorites. Returns the count (0 for a missing/unreadable
 * file); malformed lines are skipped. */
int bs_favs_load(const char *path, BsFav *favs, int max);
/* Save via the atomic write pattern. 0 on success. */
int bs_favs_save(const char *path, const BsFav *favs, int n);
/* Index of slug, or -1. */
int bs_favs_find(const BsFav *favs, int n, const char *slug);
/* Append a favorite. Returns 0, -1 when full, -2 when the slug
 * is already starred. */
int bs_favs_add(BsFav *favs, int *count,
                const char *slug, const char *name, const char *version);
void bs_favs_remove(BsFav *favs, int *count, int idx);

#endif
