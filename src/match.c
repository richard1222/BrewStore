#include "match.h"
#include "vercmp.h"
#include "fileio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- small helpers ---------- */

static void copy_str(char *out, size_t cap, const char *s) {
    size_t n;
    if (!out || cap == 0) return;
    if (!s) s = "";
    n = strlen(s);
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

/* Make a field safe for a tab-separated line: tabs and line
 * breaks become spaces. */
static void field_clean(char *s) {
    for (; *s; s++)
        if (*s == '\t' || *s == '\r' || *s == '\n') *s = ' ';
}

/* Split a line into tab-separated fields in place. Returns the
 * field count; fields beyond max_f are ignored. */
static int split_tabs(char *line, char **fields, int max_f) {
    int n = 0;
    char *p = line;
    while (n < max_f) {
        char *tab;
        fields[n++] = p;
        tab = strchr(p, '\t');
        if (!tab) break;
        *tab = 0;
        p = tab + 1;
    }
    return n;
}

static void strip_eol(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0;
}

/* ---------- override table ---------- */

static const struct { const char *title_id; const char *slug; } g_overrides[] = {
    { "SVIZ00001", "neon-lounge" },
    { "STRM00003", "pcstream-ps3" },
    { "THMS00001", "dreamshelf" },
    { "PADT00001", "controller-tester" },
    { "BGAL00001", "bootgallery" },
    { "SPLG00001", "saberplugins" },
    { "SUPD00001", "saberupdate" },
    { "SHLF00001", "sabershelf" },
    { "DWNL00001", "saberfetch-2" },
    { "STMP00001", "sabertemp" },
    { "STOR00001", "brewstore" },
};

const char *bs_override_slug(const char *title_id) {
    size_t i;
    if (!title_id) return NULL;
    for (i = 0; i < sizeof(g_overrides) / sizeof(g_overrides[0]); i++)
        if (strcmp(g_overrides[i].title_id, title_id) == 0)
            return g_overrides[i].slug;
    return NULL;
}

/* ---------- pins ---------- */

const BsPin *bs_pins_find(const BsPin *pins, int n, const char *title_id) {
    int i;
    if (!title_id) return NULL;
    for (i = 0; i < n; i++)
        if (strcmp(pins[i].title_id, title_id) == 0) return &pins[i];
    return NULL;
}

const char *bs_tier1_slug(const BsPin *pins, int n_pins,
                          const char *title_id) {
    const char *s = bs_override_slug(title_id);
    const BsPin *p;
    if (s) return s;
    p = bs_pins_find(pins, n_pins, title_id);
    return p ? p->slug : NULL;
}

int bs_pins_set(BsPin *pins, int *n, int max,
                const char *title_id, const char *slug, const char *name) {
    int i;
    if (!pins || !n || !title_id || !slug) return -1;
    for (i = 0; i < *n; i++) {
        if (strcmp(pins[i].title_id, title_id) == 0) {
            copy_str(pins[i].slug, sizeof(pins[i].slug), slug);
            copy_str(pins[i].name, sizeof(pins[i].name), name);
            return 0;
        }
    }
    if (*n >= max) return -1;
    memset(&pins[*n], 0, sizeof(pins[*n]));
    copy_str(pins[*n].title_id, sizeof(pins[*n].title_id), title_id);
    copy_str(pins[*n].slug, sizeof(pins[*n].slug), slug);
    copy_str(pins[*n].name, sizeof(pins[*n].name), name);
    (*n)++;
    return 0;
}

int bs_pins_load(const char *path, BsPin *pins, int max) {
    char *buf, *p;
    int n = 0;
    if (!path || !pins || max <= 0) return 0;
    buf = bs_read_file(path, 256 * 1024, NULL);
    if (!buf) return 0;
    p = buf;
    while (*p && n < max) {
        char *eol = strchr(p, '\n');
        char *fields[3];
        int nf;
        if (eol) *eol = 0;
        strip_eol(p);
        if (p[0] && p[0] != '#') {
            char line[512];
            copy_str(line, sizeof(line), p);
            nf = split_tabs(line, fields, 3);
            if (nf >= 2 && fields[0][0] && fields[1][0]) {
                memset(&pins[n], 0, sizeof(pins[n]));
                copy_str(pins[n].title_id, sizeof(pins[n].title_id), fields[0]);
                copy_str(pins[n].slug, sizeof(pins[n].slug), fields[1]);
                if (nf >= 3)
                    copy_str(pins[n].name, sizeof(pins[n].name), fields[2]);
                n++;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    free(buf);
    return n;
}

int bs_pins_save(const char *path, const BsPin *pins, int n) {
    size_t cap = 1024 + (size_t)(n > 0 ? n : 0) * 320;
    size_t len = 0;
    char *buf;
    int i, rc;
    if (!path) return -1;
    buf = (char *)malloc(cap);
    if (!buf) return -1;
    len += (size_t)snprintf(buf + len, cap - len, "# brewstore update pins v1\n");
    for (i = 0; i < n; i++) {
        char tid[16], slug[96], name[160];
        copy_str(tid, sizeof(tid), pins[i].title_id);
        copy_str(slug, sizeof(slug), pins[i].slug);
        copy_str(name, sizeof(name), pins[i].name);
        field_clean(tid); field_clean(slug); field_clean(name);
        if (len + 320 >= cap) { free(buf); return -1; }
        len += (size_t)snprintf(buf + len, cap - len, "%s\t%s\t%s\n",
                                tid, slug, name);
    }
    rc = bs_atomic_write(path, buf, len);
    free(buf);
    return rc;
}

/* ---------- store index cache ---------- */

int bs_index_save(const char *path, const BsRow *rows, int n, long now_unix) {
    char tmp[1024];
    FILE *f;
    int i;
    if (!path || !rows || n < 0) return -1;
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp))
        return -1;
    f = fopen(tmp, "wb");
    if (!f) return -1;
    if (fprintf(f, "# brewstore-index v1 %ld %d\n", now_unix, n) < 0)
        goto fail;
    for (i = 0; i < n; i++) {
        char slug[96], name[160], ver[32], author[128], cat[64], date[40], dl[32];
        copy_str(slug, sizeof(slug), rows[i].slug);
        copy_str(name, sizeof(name), rows[i].name);
        copy_str(ver, sizeof(ver), rows[i].version);
        copy_str(author, sizeof(author), rows[i].author);
        copy_str(cat, sizeof(cat), rows[i].category);
        copy_str(date, sizeof(date), rows[i].date);
        copy_str(dl, sizeof(dl), rows[i].downloads);
        field_clean(slug); field_clean(name); field_clean(ver);
        field_clean(author); field_clean(cat); field_clean(date);
        field_clean(dl);
        if (fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
                    slug, name, ver, author, cat, date, dl) < 0)
            goto fail;
    }
    if (fflush(f) != 0) goto fail;
    if (fclose(f) != 0) { remove(tmp); return -1; }
    remove(path); /* lv2 rename never replaces */
    if (rename(tmp, path) != 0) { remove(tmp); return -1; }
    return 0;
fail:
    fclose(f);
    remove(tmp);
    return -1;
}

int bs_index_load(const char *path, BsRow *rows, int max, long *stamp_out) {
    char *buf, *p;
    int n = 0;
    long stamp = 0;
    if (!path || !rows || max <= 0) return -1;
    buf = bs_read_file(path, 2 * 1024 * 1024, NULL);
    if (!buf) return -1;
    p = buf;
    /* header: "# brewstore-index v1 <unix> <count>" */
    if (strncmp(p, "# brewstore-index v1 ", 21) != 0) { free(buf); return -1; }
    {
        char *eol = strchr(p, '\n');
        if (!eol) { free(buf); return -1; }
        stamp = strtol(p + 21, NULL, 10);
        p = eol + 1;
    }
    while (*p && n < max) {
        char *eol = strchr(p, '\n');
        char *fields[7];
        int nf;
        if (eol) *eol = 0;
        strip_eol(p);
        if (p[0]) {
            char line[768];
            copy_str(line, sizeof(line), p);
            nf = split_tabs(line, fields, 7);
            if (nf >= 2 && fields[0][0] && fields[1][0]) {
                BsRow *r = &rows[n];
                memset(r, 0, sizeof(*r));
                copy_str(r->slug, sizeof(r->slug), fields[0]);
                copy_str(r->name, sizeof(r->name), fields[1]);
                if (nf >= 3) copy_str(r->version, sizeof(r->version), fields[2]);
                if (nf >= 4) copy_str(r->author, sizeof(r->author), fields[3]);
                if (nf >= 5) copy_str(r->category, sizeof(r->category), fields[4]);
                if (nf >= 6) copy_str(r->date, sizeof(r->date), fields[5]);
                if (nf >= 7) copy_str(r->downloads, sizeof(r->downloads), fields[6]);
                n++;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    free(buf);
    if (stamp_out) *stamp_out = stamp;
    return n;
}

int bs_index_find(const BsRow *rows, int n, const char *slug) {
    int i;
    if (!slug) return -1;
    for (i = 0; i < n; i++)
        if (strcmp(rows[i].slug, slug) == 0) return i;
    return -1;
}

/* ---------- classification ---------- */

static int classify_version(const BsInstalledApp *app, const BsRow *row) {
    BsVer sv, iv;
    int c;
    if (bs_ver_parse(row->version, &sv) != 0)
        return BS_CLS_UNKNOWN_VER; /* the vneon-lounge-1.19 defense */
    if (bs_ver_parse(app->app_ver, &iv) != 0)
        return BS_CLS_NO_VER;
    c = bs_ver_compare(&sv, &iv);
    if (c > 0) return BS_CLS_UPDATE;
    if (c < 0) return BS_CLS_NEWER;
    return BS_CLS_UPTODATE;
}

void bs_updates_classify(const BsInstalledApp *inst, int n_inst,
                         const BsRow *index, int n_index,
                         const BsPin *pins, int n_pins,
                         BsUpdResult *out) {
    int i, j;
    if (!inst || !out) return;
    for (i = 0; i < n_inst; i++) {
        BsUpdResult *r = &out[i];
        const char *slug;
        memset(r, 0, sizeof(*r));
        r->row = -1;
        slug = bs_tier1_slug(pins, n_pins, inst[i].title_id);
        if (slug) {
            r->tier = 1;
            r->row = bs_index_find(index, n_index, slug);
            if (r->row < 0) { r->cls = BS_CLS_NOT_IN_INDEX; continue; }
            if (!inst[i].app_ver[0]) { r->cls = BS_CLS_NO_VER; continue; }
            r->cls = classify_version(&inst[i], &index[r->row]);
            continue;
        }
        /* name tiers */
        {
            char want[192];
            int matches = 0, first = -1;
            bs_name_norm(inst[i].title, want, sizeof(want));
            if (want[0]) {
                for (j = 0; j < n_index; j++) {
                    char have[192];
                    bs_name_norm(index[j].name, have, sizeof(have));
                    if (strcmp(want, have) == 0) {
                        if (matches == 0) first = j;
                        if (r->cand_count < BS_MAX_CAND)
                            r->cand[r->cand_count++] = j;
                        matches++;
                    }
                }
            }
            if (matches == 1) {
                r->tier = 2;
                r->row = first;
                r->cand_count = 0;
                if (!inst[i].app_ver[0]) { r->cls = BS_CLS_NO_VER; continue; }
                r->cls = classify_version(&inst[i], &index[first]);
            } else if (matches >= 2) {
                r->tier = 3;
                r->cls = inst[i].app_ver[0] ? BS_CLS_NOT_IN_INDEX
                                            : BS_CLS_NO_VER;
            } else {
                r->tier = 0;
                r->cls = inst[i].app_ver[0] ? BS_CLS_NOT_IN_INDEX
                                            : BS_CLS_NO_VER;
            }
        }
    }
}

/* ---------- slug -> installed map ---------- */

int bs_slug_map_build(const BsInstalledApp *inst, int n_inst,
                      const BsRow *index, int n_index,
                      const BsPin *pins, int n_pins,
                      BsSlugInst *out, int max) {
    int n = 0, i, j;
    if (!inst || !out || max <= 0) return 0;
    for (i = 0; i < n_inst && n < max; i++) {
        const char *slug = bs_tier1_slug(pins, n_pins, inst[i].title_id);
        if (slug) {
            /* Tier 1: exact, no index needed for the badge. */
            int dup = 0;
            for (j = 0; j < n; j++)
                if (strcmp(out[j].slug, slug) == 0) dup = 1;
            if (!dup) {
                memset(&out[n], 0, sizeof(out[n]));
                copy_str(out[n].slug, sizeof(out[n].slug), slug);
                copy_str(out[n].title_id, sizeof(out[n].title_id),
                         inst[i].title_id);
                copy_str(out[n].app_ver, sizeof(out[n].app_ver),
                         inst[i].app_ver);
                n++;
            }
            continue;
        }
        if (!index || n_index <= 0) continue;
        /* Tier 2: unique normalized-name match against the index. */
        {
            char want[192];
            int matches = 0, first = -1;
            bs_name_norm(inst[i].title, want, sizeof(want));
            if (!want[0]) continue;
            for (j = 0; j < n_index; j++) {
                char have[192];
                bs_name_norm(index[j].name, have, sizeof(have));
                if (strcmp(want, have) == 0) { matches++; first = j; }
            }
            if (matches == 1 && n < max) {
                int dup = 0;
                for (j = 0; j < n; j++)
                    if (strcmp(out[j].slug, index[first].slug) == 0) dup = 1;
                if (!dup) {
                    memset(&out[n], 0, sizeof(out[n]));
                    copy_str(out[n].slug, sizeof(out[n].slug),
                             index[first].slug);
                    copy_str(out[n].title_id, sizeof(out[n].title_id),
                             inst[i].title_id);
                    copy_str(out[n].app_ver, sizeof(out[n].app_ver),
                             inst[i].app_ver);
                    n++;
                }
            }
        }
    }
    return n;
}

const BsSlugInst *bs_slug_map_find(const BsSlugInst *map, int n,
                                   const char *slug) {
    int i;
    if (!slug) return NULL;
    for (i = 0; i < n; i++)
        if (strcmp(map[i].slug, slug) == 0) return &map[i];
    return NULL;
}
