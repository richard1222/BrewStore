#ifndef BS_QUEUE_H
#define BS_QUEUE_H
#include "store.h"

/* Download queue (plan section 3): a persistent, sequential
 * batch - NOT background downloading. Items are BsDetail-shaped
 * records plus the slug they came from (so a stale /dl/ URL can
 * be refreshed by re-fetching the detail). The file is rewritten
 * on every mutation through the atomic write pattern; an item
 * found ACTIVE at load time means the app closed mid-download
 * and is re-marked INTERRUPTED (its .part is still on disk and
 * resumes when the item runs again). */

enum {
    Q_QUEUED = 0,
    Q_ACTIVE,
    Q_DONE,
    Q_FAILED,
    Q_INTERRUPTED
};

typedef struct {
    char slug[96];
    BsDetail det;           /* name, version, dl_url, filename,
                               sha256, size_text are what persist */
    int state;              /* Q_* */
    int last_rc;            /* engine code when Q_FAILED */
} BsQueueItem;

#define BS_QUEUE_MAX 32

/* Load the queue from path. Returns the item count (0 when the
 * file is missing, has a bad header, or is unreadable). ACTIVE
 * items come back as INTERRUPTED; malformed lines are skipped
 * and counted into *bad_lines when non-NULL. */
int bs_queue_load(const char *path, BsQueueItem *items, int max,
                  int *bad_lines);
/* Save via the atomic write pattern. 0 on success. */
int bs_queue_save(const char *path, const BsQueueItem *items, int n);
/* Add an item. Returns 0, -1 when the queue is full, -2 when the
 * slug is already queued. */
int bs_queue_add(BsQueueItem *items, int *count,
                 const BsDetail *det, const char *slug);
/* Index of slug in the queue, or -1. */
int bs_queue_find(const BsQueueItem *items, int n, const char *slug);
void bs_queue_remove(BsQueueItem *items, int *count, int idx);
/* Drop DONE/FAILED items. Returns how many were removed. */
int bs_queue_clear_finished(BsQueueItem *items, int *count);
/* Short label for a state, for the queue screen. */
const char *bs_queue_state_text(int state);

#endif
