#ifndef BS_HIST_H
#define BS_HIST_H

/* hist.h - search history (v1.03). The last BS_HIST_MAX store
 * searches, most recent first, persisted as one query per line
 * in a USRDIR text file through the app's atomic write pattern
 * (temp -> remove -> rename). Adding a query that is already in
 * the list moves it to the front instead of duplicating it. */

#define BS_HIST_MAX 10
#define BS_HIST_QUERY_CAP 128

typedef struct {
    char q[BS_HIST_QUERY_CAP];
} BsHistEntry;

/* Load from path. Returns the entry count (0 when the file is
 * missing or unreadable). Blank and overlong lines are skipped;
 * duplicates collapse to their first (most recent) position. */
int bs_hist_load(const char *path, BsHistEntry *items, int max);
/* Save via the atomic write pattern. 0 on success. */
int bs_hist_save(const char *path, const BsHistEntry *items, int n);
/* Add a query at the front (dedupe + move-to-front, cap BS_HIST_MAX).
 * Empty/whitespace-only queries are ignored. Returns the new count. */
int bs_hist_add(BsHistEntry *items, int count, const char *query);
void bs_hist_remove(BsHistEntry *items, int *count, int idx);

#endif
