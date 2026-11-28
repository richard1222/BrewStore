#include "favs.h"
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

int bs_favs_find(const BsFav *favs, int n, const char *slug) {
    int i;
    if (!slug) return -1;
    for (i = 0; i < n; i++)
        if (strcmp(favs[i].slug, slug) == 0) return i;
    return -1;
}

int bs_favs_add(BsFav *favs, int *count,
                const char *slug, const char *name, const char *version) {
    if (!favs || !count || !slug || !slug[0]) return -1;
    if (bs_favs_find(favs, *count, slug) >= 0) return -2;
    if (*count >= BS_FAVS_MAX) return -1;
    memset(&favs[*count], 0, sizeof(favs[*count]));
    copy_str(favs[*count].slug, sizeof(favs[*count].slug), slug);
    copy_str(favs[*count].name, sizeof(favs[*count].name), name);
    copy_str(favs[*count].version, sizeof(favs[*count].version), version);
    (*count)++;
    return 0;
}

void bs_favs_remove(BsFav *favs, int *count, int idx) {
    if (!favs || !count || idx < 0 || idx >= *count) return;
    memmove(&favs[idx], &favs[idx + 1],
            (size_t)(*count - idx - 1) * sizeof(BsFav));
    (*count)--;
}

int bs_favs_save(const char *path, const BsFav *favs, int n) {
    size_t cap = 256 + (size_t)(n > 0 ? n : 0) * 320;
    size_t len = 0;
    char *buf;
    int i, rc;
    if (!path) return -1;
    buf = (char *)malloc(cap);
    if (!buf) return -1;
    for (i = 0; i < n; i++) {
        char slug[96], name[160], ver[32];
        copy_str(slug, sizeof(slug), favs[i].slug);
        copy_str(name, sizeof(name), favs[i].name);
        copy_str(ver, sizeof(ver), favs[i].version);
        field_clean(slug); field_clean(name); field_clean(ver);
        if (len + 320 >= cap) { free(buf); return -1; }
        len += (size_t)snprintf(buf + len, cap - len, "%s\t%s\t%s\n",
                                slug, name, ver);
    }
    rc = bs_atomic_write(path, buf, len);
    free(buf);
    return rc;
}

int bs_favs_load(const char *path, BsFav *favs, int max) {
    char *buf, *p;
    int n = 0;
    if (!path || !favs || max <= 0) return 0;
    buf = bs_read_file(path, 256 * 1024, NULL);
    if (!buf) return 0;
    p = buf;
    while (*p && n < max) {
        char *eol = strchr(p, '\n');
        char line[512];
        char *fields[3];
        int nf = 0;
        char *q;
        if (eol) *eol = 0;
        strip_eol(p);
        if (p[0] && p[0] != '#') {
            copy_str(line, sizeof(line), p);
            q = line;
            while (nf < 3) {
                char *tab;
                fields[nf++] = q;
                tab = strchr(q, '\t');
                if (!tab) break;
                *tab = 0;
                q = tab + 1;
            }
            if (nf >= 1 && fields[0][0]) {
                memset(&favs[n], 0, sizeof(favs[n]));
                copy_str(favs[n].slug, sizeof(favs[n].slug), fields[0]);
                if (nf >= 2) copy_str(favs[n].name, sizeof(favs[n].name), fields[1]);
                if (nf >= 3) copy_str(favs[n].version, sizeof(favs[n].version), fields[2]);
                n++;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    free(buf);
    return n;
}
