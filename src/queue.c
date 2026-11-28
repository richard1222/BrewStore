#include "queue.h"
#include "fileio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void copy_str(char *out, size_t cap, const char *s) {
    size_t n;
    if (!out || cap == 0) return;
    if (!s) s = "";
    n = strlen(s);
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

static void field_clean(char *s) {
    for (; *s; s++)
        if (*s == '\t' || *s == '\r' || *s == '\n') *s = ' ';
}

static void strip_eol(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0;
}

const char *bs_queue_state_text(int state) {
    switch (state) {
    case Q_ACTIVE: return "DOWNLOADING";
    case Q_DONE: return "DONE";
    case Q_FAILED: return "FAILED";
    case Q_INTERRUPTED: return "INTERRUPTED";
    default: return "QUEUED";
    }
}

int bs_queue_find(const BsQueueItem *items, int n, const char *slug) {
    int i;
    if (!slug) return -1;
    for (i = 0; i < n; i++)
        if (strcmp(items[i].slug, slug) == 0) return i;
    return -1;
}

int bs_queue_add(BsQueueItem *items, int *count,
                 const BsDetail *det, const char *slug) {
    BsQueueItem *it;
    if (!items || !count || !det || !slug) return -1;
    if (bs_queue_find(items, *count, slug) >= 0) return -2;
    if (*count >= BS_QUEUE_MAX) return -1;
    it = &items[*count];
    memset(it, 0, sizeof(*it));
    copy_str(it->slug, sizeof(it->slug), slug);
    it->det = *det;
    it->state = Q_QUEUED;
    it->last_rc = 0;
    (*count)++;
    return 0;
}

void bs_queue_remove(BsQueueItem *items, int *count, int idx) {
    if (!items || !count || idx < 0 || idx >= *count) return;
    memmove(&items[idx], &items[idx + 1],
            (size_t)(*count - idx - 1) * sizeof(BsQueueItem));
    (*count)--;
}

int bs_queue_clear_finished(BsQueueItem *items, int *count) {
    int i = 0, removed = 0;
    if (!items || !count) return 0;
    while (i < *count) {
        if (items[i].state == Q_DONE || items[i].state == Q_FAILED) {
            bs_queue_remove(items, count, i);
            removed++;
        } else {
            i++;
        }
    }
    return removed;
}

int bs_queue_save(const char *path, const BsQueueItem *items, int n) {
    size_t cap = 1024 + (size_t)(n > 0 ? n : 0) * 1200;
    size_t len = 0;
    char *buf;
    int i, rc;
    if (!path) return -1;
    buf = (char *)malloc(cap);
    if (!buf) return -1;
    len += (size_t)snprintf(buf + len, cap - len, "# brewstore-queue v1\n");
    for (i = 0; i < n; i++) {
        const BsQueueItem *it = &items[i];
        char slug[96], name[160], ver[32], fname[192], sha[65],
             size[24], url[512];
        copy_str(slug, sizeof(slug), it->slug);
        copy_str(name, sizeof(name), it->det.name);
        bs_to_display(name, name, sizeof(name)); /* names are display text */
        copy_str(ver, sizeof(ver), it->det.version);
        copy_str(fname, sizeof(fname), it->det.filename);
        copy_str(sha, sizeof(sha), it->det.sha256);
        copy_str(size, sizeof(size), it->det.size_text);
        copy_str(url, sizeof(url), it->det.dl_url);
        field_clean(slug); field_clean(name); field_clean(ver);
        field_clean(fname); field_clean(sha); field_clean(size);
        field_clean(url);
        if (len + 1200 >= cap) { free(buf); return -1; }
        len += (size_t)snprintf(buf + len, cap - len,
                                "%d\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%d\n",
                                it->state, slug, name, ver, fname, sha,
                                size, url, it->last_rc);
    }
    rc = bs_atomic_write(path, buf, len);
    free(buf);
    return rc;
}

int bs_queue_load(const char *path, BsQueueItem *items, int max,
                  int *bad_lines) {
    char *buf, *p;
    int n = 0, bad = 0, header_ok = 0;
    if (!path || !items || max <= 0) return 0;
    buf = bs_read_file(path, 512 * 1024, NULL);
    if (!buf) return 0;
    p = buf;
    while (*p) {
        char *eol = strchr(p, '\n');
        if (eol) *eol = 0;
        strip_eol(p);
        if (!header_ok) {
            if (strcmp(p, "# brewstore-queue v1") == 0) header_ok = 1;
            else { free(buf); if (bad_lines) *bad_lines = 0; return 0; }
        } else if (p[0]) {
            /* state slug name version filename sha256 size url rc */
            char *fields[9];
            int nf = 0;
            char *q = p;
            char line[1400];
            copy_str(line, sizeof(line), p);
            q = line;
            while (nf < 9) {
                char *tab;
                fields[nf++] = q;
                tab = strchr(q, '\t');
                if (!tab) break;
                *tab = 0;
                q = tab + 1;
            }
            if (nf >= 8 && n < max) {
                BsQueueItem *it = &items[n];
                memset(it, 0, sizeof(*it));
                it->state = atoi(fields[0]);
                if (it->state < Q_QUEUED || it->state > Q_INTERRUPTED)
                    it->state = Q_QUEUED;
                if (it->state == Q_ACTIVE) it->state = Q_INTERRUPTED;
                copy_str(it->slug, sizeof(it->slug), fields[1]);
                copy_str(it->det.name, sizeof(it->det.name), fields[2]);
                copy_str(it->det.version, sizeof(it->det.version), fields[3]);
                copy_str(it->det.filename, sizeof(it->det.filename), fields[4]);
                copy_str(it->det.sha256, sizeof(it->det.sha256), fields[5]);
                copy_str(it->det.size_text, sizeof(it->det.size_text), fields[6]);
                it->det.size_bytes = bs_parse_human_size(it->det.size_text);
                copy_str(it->det.dl_url, sizeof(it->det.dl_url), fields[7]);
                it->last_rc = (nf >= 9) ? atoi(fields[8]) : 0;
                if (it->slug[0] && it->det.dl_url[0]) n++;
                else bad++;
            } else if (nf < 8) {
                bad++; /* malformed or truncated line: skip, count */
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    free(buf);
    if (bad_lines) *bad_lines = bad;
    return n;
}
