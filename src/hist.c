#include "hist.h"
#include "fileio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Copy a query into a fixed slot, trimming leading/trailing
 * whitespace and flattening tabs/newlines to spaces (the file
 * format is one query per line, so a query may never contain
 * either). Returns 1 when anything is left. */
static int hist_clean(const char *in, char *out, size_t cap) {
    size_t n = 0;
    const char *p = in;
    int pending_space = 0;
    if (!in || !cap) return 0;
    for (; *p; p++) {
        char c = (*p == '\t' || *p == '\n' || *p == '\r') ? ' ' : *p;
        if (c == ' ') {
            if (n > 0) pending_space = 1;
            continue;
        }
        if (pending_space) {
            if (n + 1 < cap) out[n++] = ' ';
            pending_space = 0;
        }
        if (n + 1 < cap) out[n++] = c;
    }
    out[n] = 0;
    return n > 0;
}

int bs_hist_load(const char *path, BsHistEntry *items, int max) {
    char *buf, *p;
    int count = 0;
    if (!path || !items || max <= 0) return 0;
    buf = bs_read_file(path, 8192, NULL);
    if (!buf) return 0;
    p = buf;
    while (*p && count < max) {
        char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[BS_HIST_QUERY_CAP * 2];
        int i, dup = 0;
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = 0;
        if (hist_clean(line, items[count].q, BS_HIST_QUERY_CAP)) {
            for (i = 0; i < count; i++)
                if (strcmp(items[i].q, items[count].q) == 0) dup = 1;
            if (!dup) count++;
        }
        if (!nl) break;
        p = nl + 1;
    }
    free(buf);
    return count;
}

int bs_hist_save(const char *path, const BsHistEntry *items, int n) {
    char buf[BS_HIST_MAX * (BS_HIST_QUERY_CAP + 1)];
    size_t used = 0;
    int i;
    if (!path || n < 0) return -1;
    if (n > BS_HIST_MAX) n = BS_HIST_MAX;
    for (i = 0; i < n; i++) {
        int r = snprintf(buf + used, sizeof(buf) - used, "%s\n",
                         items[i].q);
        if (r < 0 || (size_t)r >= sizeof(buf) - used) return -1;
        used += (size_t)r;
    }
    return bs_atomic_write(path, buf, used);
}

int bs_hist_add(BsHistEntry *items, int count, const char *query) {
    char clean[BS_HIST_QUERY_CAP];
    int i, at = -1;
    if (!items || !hist_clean(query, clean, sizeof(clean)))
        return count < 0 ? 0 : count;
    if (count < 0) count = 0;
    if (count > BS_HIST_MAX) count = BS_HIST_MAX;
    for (i = 0; i < count; i++)
        if (strcmp(items[i].q, clean) == 0) { at = i; break; }
    if (at < 0) {
        if (count == BS_HIST_MAX) count--; /* drop the oldest */
        at = count;
        count++;
    }
    /* shift [0, at) one slot down, then put the query in front */
    memmove(&items[1], &items[0], (size_t)at * sizeof(items[0]));
    snprintf(items[0].q, sizeof(items[0].q), "%s", clean);
    return count;
}

void bs_hist_remove(BsHistEntry *items, int *count, int idx) {
    if (!items || !count || idx < 0 || idx >= *count) return;
    if (idx < *count - 1)
        memmove(&items[idx], &items[idx + 1],
                (size_t)(*count - idx - 1) * sizeof(items[0]));
    (*count)--;
}
