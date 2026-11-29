#include "store.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- small bounded helpers ---------- */

static void copy_span(char *out, size_t cap, const char *begin, const char *end) {
    size_t n;
    if (!out || cap == 0) return;
    if (!begin || !end || end < begin) { out[0] = 0; return; }
    n = (size_t)(end - begin);
    if (n >= cap) n = cap - 1;
    memcpy(out, begin, n);
    out[n] = 0;
}

static void copy_cstr(char *out, size_t cap, const char *s) {
    if (!out || cap == 0) return;
    if (!s) { out[0] = 0; return; }
    copy_span(out, cap, s, s + strlen(s));
}

/* Find needle in the bounded region [p, limit). */
static const char *find_in(const char *p, const char *limit, const char *needle) {
    size_t nl = strlen(needle);
    if (!p || !limit || nl == 0) return NULL;
    while (p + nl <= limit) {
        if (memcmp(p, needle, nl) == 0) return p;
        p++;
    }
    return NULL;
}

static void trim(char *s) {
    size_t n = strlen(s), i = 0;
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    while (s[i] && isspace((unsigned char)s[i])) i++;
    if (i) memmove(s, s + i, strlen(s + i) + 1);
}

/* ---------- entities / text ---------- */

static int entity_value(const char *e, size_t len, char *out, size_t *used) {
    /* Named entities the store actually emits, plus numeric refs.
     * Multi-byte results are UTF-8 encoded into out (>=5 bytes). */
    static const struct { const char *name; const char *utf8; } tab[] = {
        { "amp", "&" }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" },
        { "apos", "'" }, { "nbsp", " " }, { "middot", "\xC2\xB7" },
        { "hellip", "\xE2\x80\xA6" }, { "rsquo", "\xE2\x80\x99" },
        { "lsquo", "\xE2\x80\x98" }, { "rdquo", "\xE2\x80\x9D" },
        { "ldquo", "\xE2\x80\x9C" }, { "ndash", "\xE2\x80\x93" },
        { "mdash", "\xE2\x80\x94" }, { "copy", "\xC2\xA9" },
        { "reg", "\xC2\xAE" }, { "trade", "\xE2\x84\xA2" },
        { "times", "\xC3\x97" }, { "deg", "\xC2\xB0" },
    };
    size_t i;
    if (len > 0 && e[0] == '#') {
        long v = strtol(e + 1, NULL, 10);
        if (v <= 0 || v > 0x10FFFF) return 0;
        if (v < 0x80) { out[0] = (char)v; *used = 1; }
        else if (v < 0x800) {
            out[0] = (char)(0xC0 | (v >> 6));
            out[1] = (char)(0x80 | (v & 0x3F));
            *used = 2;
        } else if (v < 0x10000) {
            out[0] = (char)(0xE0 | (v >> 12));
            out[1] = (char)(0x80 | ((v >> 6) & 0x3F));
            out[2] = (char)(0x80 | (v & 0x3F));
            *used = 3;
        } else {
            out[0] = (char)(0xF0 | (v >> 18));
            out[1] = (char)(0x80 | ((v >> 12) & 0x3F));
            out[2] = (char)(0x80 | ((v >> 6) & 0x3F));
            out[3] = (char)(0x80 | (v & 0x3F));
            *used = 4;
        }
        return 1;
    }
    for (i = 0; i < sizeof(tab) / sizeof(tab[0]); i++) {
        if (strlen(tab[i].name) == len && memcmp(e, tab[i].name, len) == 0) {
            size_t n = strlen(tab[i].utf8);
            memcpy(out, tab[i].utf8, n);
            *used = n;
            return 1;
        }
    }
    return 0;
}

void bs_html_unescape(const char *in, char *out, size_t cap) {
    size_t o = 0;
    const char *p = in;
    if (!out || cap == 0) return;
    if (!in) { out[0] = 0; return; }
    while (*p && o + 1 < cap) {
        if (*p == '&') {
            const char *semi = strchr(p, ';');
            if (semi && semi - p > 1 && semi - p <= 12) {
                char dec[8];
                size_t used = 0;
                if (entity_value(p + 1, (size_t)(semi - p - 1), dec, &used)
                    && o + used < cap) {
                    memcpy(out + o, dec, used);
                    o += used;
                    p = semi + 1;
                    continue;
                }
            }
            out[o++] = *p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = 0;
}

void bs_html_to_text(const char *in, char *out, size_t cap) {
    size_t o = 0;
    const char *p = in;
    int pending_space = 0, pending_nl = 0;
    if (!out || cap == 0) return;
    if (!in) { out[0] = 0; return; }
    while (*p && o + 1 < cap) {
        if (*p == '<') {
            const char *gt = strchr(p, '>');
            char tag[32];
            size_t tl;
            if (!gt) break;
            tl = (size_t)(gt - p - 1);
            if (tl >= sizeof(tag)) tl = sizeof(tag) - 1;
            memcpy(tag, p + 1, tl);
            tag[tl] = 0;
            if (strcmp(tag, "br") == 0 || strcmp(tag, "br/") == 0
                || strcmp(tag, "/p") == 0 || strcmp(tag, "/div") == 0
                || strcmp(tag, "/li") == 0 || strcmp(tag, "/tr") == 0)
                pending_nl = 1;
            else if (tag[0] == 'p' || tag[0] == 'd' || tag[0] == 'l')
                pending_space = 1;
            p = gt + 1;
            continue;
        }
        if (*p == '&') {
            const char *semi = strchr(p, ';');
            if (semi && semi - p > 1 && semi - p <= 12) {
                char dec[8];
                size_t used = 0;
                if (entity_value(p + 1, (size_t)(semi - p - 1), dec, &used)) {
                    if (pending_nl) { if (o > 0) out[o++] = '\n'; pending_nl = 0; pending_space = 0; }
                    else if (pending_space && o > 0 && out[o - 1] != ' ' && out[o - 1] != '\n') out[o++] = ' ';
                    pending_space = 0;
                    if (o + used >= cap) break;
                    memcpy(out + o, dec, used);
                    o += used;
                    p = semi + 1;
                    continue;
                }
            }
            if (pending_nl) { if (o > 0) out[o++] = '\n'; pending_nl = 0; pending_space = 0; }
            out[o++] = *p++;
            continue;
        }
        if (isspace((unsigned char)*p)) {
            if (*p == '\n' || *p == '\r') pending_nl = 0, pending_space = 1;
            else pending_space = 1;
            p++;
            continue;
        }
        if (pending_nl) { if (o > 0) out[o++] = '\n'; pending_nl = 0; pending_space = 0; }
        else if (pending_space && o > 0 && out[o - 1] != ' ' && out[o - 1] != '\n') out[o++] = ' ';
        pending_space = 0;
        out[o++] = *p++;
    }
    out[o] = 0;
    trim(out);
    /* collapse 3+ newlines to 2 */
    {
        char *r = out, *w = out;
        int nls = 0;
        while (*r) {
            if (*r == '\n') { nls++; if (nls > 2) { r++; continue; } }
            else nls = 0;
            *w++ = *r++;
        }
        *w = 0;
    }
}

void bs_to_display(const char *in, char *out, size_t cap) {
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)in;
    if (!out || cap == 0) return;
    if (!in) { out[0] = 0; return; }
    while (*p && o + 1 < cap) {
        unsigned char c = *p;
        if (c < 0x80) {
            out[o++] = (c == '\t') ? ' ' : (char)c;
            p++;
            continue;
        }
        /* two-byte sequences */
        if ((c & 0xE0) == 0xC0 && p[1]) {
            unsigned v = ((unsigned)(c & 0x1F) << 6) | (p[1] & 0x3F);
            char r = '?';
            switch (v) {
            case 0xB7: r = '-'; break;   /* middot */
            case 0xA9: case 0xAE: r = ' '; break; /* (c) (r): drop */
            case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC4: case 0xC5: r = 'A'; break;
            case 0xC8: case 0xC9: case 0xCA: case 0xCB: r = 'E'; break;
            case 0xCC: case 0xCD: case 0xCE: case 0xCF: r = 'I'; break;
            case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xD6: r = 'O'; break;
            case 0xD9: case 0xDA: case 0xDB: case 0xDC: r = 'U'; break;
            case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: r = 'a'; break;
            case 0xE8: case 0xE9: case 0xEA: case 0xEB: r = 'e'; break;
            case 0xEC: case 0xED: case 0xEE: case 0xEF: r = 'i'; break;
            case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6: r = 'o'; break;
            case 0xF9: case 0xFA: case 0xFB: case 0xFC: r = 'u'; break;
            case 0xF1: r = 'n'; break;
            case 0xE7: r = 'c'; break;
            case 0xD7: r = 'x'; break;
            default: break;
            }
            out[o++] = r;
            p += 2;
            continue;
        }
        /* three-byte sequences: punctuation worth keeping */
        if ((c & 0xF0) == 0xE0 && p[1] && p[2]) {
            unsigned v = ((unsigned)(c & 0x0F) << 12)
                       | ((unsigned)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            const char *r = "?";
            size_t n;
            switch (v) {
            case 0x2018: case 0x2019: r = "'"; break;
            case 0x201C: case 0x201D: r = "\""; break;
            case 0x2013: case 0x2014: r = "-"; break;
            case 0x2026: r = "..."; break;
            case 0x2022: r = "-"; break;
            default: break;
            }
            n = strlen(r);
            if (o + n >= cap) break;
            memcpy(out + o, r, n);
            o += n;
            p += 3;
            continue;
        }
        if ((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { out[o++] = '?'; p += 4; continue; }
        out[o++] = '?';
        p++;
    }
    out[o] = 0;
}

/* ---------- sizes ---------- */

long long bs_parse_human_size(const char *text) {
    double v;
    char unit[8];
    double mult = 1.0;
    unit[0] = 0;
    if (!text) return -1;
    if (sscanf(text, "%lf %7s", &v, unit) < 1) return -1;
    if (v < 0) return -1;
    if (unit[0]) {
        if (strcmp(unit, "KB") == 0) mult = 1000.0;
        else if (strcmp(unit, "MB") == 0) mult = 1000.0 * 1000.0;
        else if (strcmp(unit, "GB") == 0) mult = 1000.0 * 1000.0 * 1000.0;
        else if (strcmp(unit, "B") == 0) mult = 1.0;
        else if (strcmp(unit, "KiB") == 0) mult = 1024.0;
        else if (strcmp(unit, "MiB") == 0) mult = 1024.0 * 1024.0;
        else if (strcmp(unit, "GiB") == 0) mult = 1024.0 * 1024.0 * 1024.0;
        else return -1;
    }
    return (long long)(v * mult + 0.5);
}

void bs_format_size(long long bytes, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (bytes < 0) { copy_cstr(out, cap, "unknown size"); return; }
    if (bytes < 1000) snprintf(out, cap, "%lld B", bytes);
    else if (bytes < 1000LL * 1000)
        snprintf(out, cap, "%.1f KB", (double)bytes / 1000.0);
    else if (bytes < 1000LL * 1000 * 1000)
        snprintf(out, cap, "%.1f MB", (double)bytes / 1000000.0);
    else
        snprintf(out, cap, "%.2f GB", (double)bytes / 1000000000.0);
}

/* ---------- filenames / urls ---------- */

void bs_sanitize_filename(const char *in, char *out, size_t cap) {
    size_t o = 0;
    const char *p;
    if (!out || cap == 0) return;
    if (!in) in = "";
    for (p = in; *p && o + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')
            out[o++] = (char)c;
        else
            out[o++] = '_';
    }
    out[o] = 0;
    if (o == 0 || strcmp(out, ".") == 0 || strcmp(out, "..") == 0)
        copy_cstr(out, cap, "download.pkg");
    /* a leading dot reads as hidden on some tools; force a letter */
    if (out[0] == '.') out[0] = '_';
}

void bs_url_encode(const char *in, char *out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)in;
    if (!out || cap == 0) return;
    if (!in) { out[0] = 0; return; }
    while (*p) {
        unsigned char c = *p++;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
            || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            if (o + 1 >= cap) break;
            out[o++] = (char)c;
        } else {
            if (o + 3 >= cap) break;
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = 0;
}

static const char *sort_param(int sort) {
    switch (sort) {
    case BS_SORT_AZ: return "az";
    case BS_SORT_TOP: return "top";
    default: return NULL; /* newest: the site's default, no param */
    }
}

static int build_url(char *out, size_t cap, const char *path, int page) {
    int n;
    if (page > 1)
        n = snprintf(out, cap, BS_STORE_HOST "%s?page=%d", path, page);
    else
        n = snprintf(out, cap, BS_STORE_HOST "%s", path);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

int bs_url_category(char *out, size_t cap, const char *cat_slug, int page, int sort) {
    char path[224];
    const char *sp = sort_param(sort);
    if (!cat_slug || !cat_slug[0]) return -1;
    if (sp) {
        if (snprintf(path, sizeof(path), "/ps3/%s/?sort=%s", cat_slug, sp)
                >= (int)sizeof(path))
            return -1;
        if (page > 1) {
            /* keep ?page= first so the shape matches the site's
             * own pagination links */
            if (snprintf(path, sizeof(path), "/ps3/%s/?page=%d&sort=%s",
                         cat_slug, page, sp) >= (int)sizeof(path))
                return -1;
            return build_url(out, cap, path, 1);
        }
        return build_url(out, cap, path, 1);
    }
    if (snprintf(path, sizeof(path), "/ps3/%s/", cat_slug) >= (int)sizeof(path))
        return -1;
    return build_url(out, cap, path, page);
}

int bs_url_search(char *out, size_t cap, const char *query, int page, int sort) {
    char enc[512], path[640];
    const char *sp = sort_param(sort);
    bs_url_encode(query ? query : "", enc, sizeof(enc));
    if (snprintf(path, sizeof(path), "/ps3/search/?q=%s", enc) >= (int)sizeof(path))
        return -1;
    if (page > 1) {
        /* search pagination keeps the query: ?q=..&page=N */
        char full[704];
        if (snprintf(full, sizeof(full), "%s&page=%d", path, page) >= (int)sizeof(full))
            return -1;
        copy_cstr(path, sizeof(path), full);
    }
    if (sp) {
        char full[704];
        if (snprintf(full, sizeof(full), "%s&sort=%s", path, sp) >= (int)sizeof(full))
            return -1;
        copy_cstr(path, sizeof(path), full);
    }
    return build_url(out, cap, path, 1);
}

int bs_url_detail(char *out, size_t cap, const char *slug) {
    char path[192];
    if (!slug || !slug[0]) return -1;
    if (snprintf(path, sizeof(path), "/ps3/%s/", slug) >= (int)sizeof(path))
        return -1;
    return build_url(out, cap, path, 1);
}

/* ---------- list parsing ---------- */

int bs_parse_list(const char *html, BsRow *rows, int max_rows) {
    const char *p, *end;
    int count = 0;
    if (!html || !rows || max_rows <= 0) return 0;
    end = html + strlen(html);
    p = html;
    while (count < max_rows) {
        const char *row = find_in(p, end, "<div class=\"row");
        const char *row_end, *q;
        BsRow *r;
        if (!row) break;
        row_end = find_in(row + 10, end, "<div class=\"row");
        if (!row_end) row_end = end;
        r = &rows[count];
        memset(r, 0, sizeof(*r));

        /* slug: first href="/ps3/<slug>/" in the block */
        q = find_in(row, row_end, "href=\"/ps3/");
        if (q) {
            const char *s = q + strlen("href=\"/ps3/");
            const char *e = find_in(s, row_end, "/\"");
            if (e) copy_span(r->slug, sizeof(r->slug), s, e);
        }
        /* name: the dir="auto" anchor text */
        q = find_in(row, row_end, "dir=\"auto\">");
        if (q) {
            const char *s = q + strlen("dir=\"auto\">");
            const char *e = find_in(s, row_end, "</a>");
            if (e) {
                char raw[sizeof(r->name)];
                copy_span(raw, sizeof(raw), s, e);
                bs_html_unescape(raw, r->name, sizeof(r->name));
                trim(r->name);
            }
        }
        /* version: <span class="v">v1.02</span> */
        q = find_in(row, row_end, "<span class=\"v\">");
        if (q) {
            const char *s = q + strlen("<span class=\"v\">");
            const char *e = find_in(s, row_end, "</span>");
            if (e) {
                char raw[sizeof(r->version)];
                copy_span(raw, sizeof(raw), s, e);
                trim(raw);
                if (raw[0] == 'v' || raw[0] == 'V') memmove(raw, raw + 1, strlen(raw));
                copy_cstr(r->version, sizeof(r->version), raw);
            }
        }
        /* byline: <span class="by">Author &middot; Category<...> */
        q = find_in(row, row_end, "<span class=\"by\">");
        if (q) {
            const char *s = q + strlen("<span class=\"by\">");
            const char *e = find_in(s, row_end, "<span class=\"tag\"");
            const char *mid;
            if (!e) e = find_in(s, row_end, "</span>");
            if (e) {
                char raw[256], txt[256];
                copy_span(raw, sizeof(raw), s, e);
                bs_html_unescape(raw, txt, sizeof(txt));
                mid = strstr(txt, "\xC2\xB7"); /* middot in UTF-8 */
                if (mid) {
                    copy_span(r->author, sizeof(r->author), txt, mid);
                    copy_cstr(r->category, sizeof(r->category), mid + 2);
                } else {
                    copy_cstr(r->author, sizeof(r->author), txt);
                }
                trim(r->author);
                trim(r->category);
            }
        }
        /* date: <div class="m"><b>Nov 26, 2026</b> */
        q = find_in(row, row_end, "<div class=\"m\"><b>");
        if (q) {
            const char *s = q + strlen("<div class=\"m\"><b>");
            const char *e = find_in(s, row_end, "</b>");
            if (e) {
                copy_span(r->date, sizeof(r->date), s, e);
                trim(r->date);
            }
        }
        /* downloads (v1.02): the meta line continues after a
         * <br> with "229 downloads - 127 on GitHub" (or only a
         * GitHub count, when the here-count is absent). Keep
         * just the here-count text; anything else stays "". */
        q = find_in(row, row_end, "<div class=\"m\">");
        if (q) {
            const char *br = find_in(q, row_end, "<br>");
            if (br) {
                const char *e = find_in(br, row_end, "</div>");
                if (e && e > br) {
                    char raw[128], txt[128];
                    const char *dl;
                    copy_span(raw, sizeof(raw), br, e);
                    bs_html_to_text(raw, txt, sizeof(txt));
                    dl = strstr(txt, " download");
                    if (dl) {
                        const char *stop = dl + strlen(" download");
                        if (*stop == 's') stop++;
                        copy_span(r->downloads, sizeof(r->downloads),
                                  txt, stop);
                        trim(r->downloads);
                    }
                }
            }
        }
        if (r->slug[0] && r->name[0]) count++;
        p = row + 10;
    }
    return count;
}

int bs_list_has_next(const char *html, int cur_page) {
    char needle[40];
    if (!html) return 0;
    /* The site's pagination links put page= first (?page=2), but
     * sorted views may append it after other parameters
     * (&page=2) - accept both shapes. */
    snprintf(needle, sizeof(needle), "?page=%d", cur_page + 1);
    if (strstr(html, needle) != NULL) return 1;
    snprintf(needle, sizeof(needle), "&page=%d", cur_page + 1);
    return strstr(html, needle) != NULL;
}

/* ---------- detail parsing ---------- */

/* Extract a JSON string value for "key":"value" starting the
 * search at p. Handles the escapes the store emits. */
static int json_str(const char *p, const char *limit, const char *key,
                    char *out, size_t cap) {
    char pat[64];
    const char *q, *s;
    size_t o = 0;
    if (snprintf(pat, sizeof(pat), "\"%s\":\"", key) >= (int)sizeof(pat))
        return -1;
    q = find_in(p, limit, pat);
    if (!q) return -1;
    s = q + strlen(pat);
    if (!out || cap == 0) return -1;
    while (s < limit && *s && *s != '"') {
        char c = *s++;
        if (c == '\\' && s < limit && *s) {
            char e = *s++;
            switch (e) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'u': {
                /* \uXXXX: keep ASCII, drop the rest to '?' */
                int i;
                unsigned v = 0;
                for (i = 0; i < 4 && s < limit && isxdigit((unsigned char)*s); i++) {
                    char h = *s++;
                    v = v * 16 + (isdigit((unsigned char)h)
                                  ? (unsigned)(h - '0')
                                  : (unsigned)(tolower((unsigned char)h) - 'a' + 10));
                }
                c = (v < 0x80 && v > 0) ? (char)v : '?';
                break;
            }
            default: c = e; break;
            }
        }
        if (o + 1 < cap) out[o++] = c;
    }
    out[o] = 0;
    return 0;
}

int bs_parse_detail(const char *html, BsDetail *out) {
    const char *end, *ld, *ld_end;
    if (!html || !out) return -1;
    memset(out, 0, sizeof(*out));
    out->size_bytes = -1;
    end = html + strlen(html);

    ld = find_in(html, end, "application/ld+json");
    if (!ld) return -1;
    ld_end = find_in(ld, end, "</script>");
    if (!ld_end) ld_end = end;
    if (json_str(ld, ld_end, "name", out->name, sizeof(out->name)) != 0)
        return -1;
    json_str(ld, ld_end, "softwareVersion", out->version, sizeof(out->version));
    json_str(ld, ld_end, "datePublished", out->date, sizeof(out->date));
    if (json_str(ld, ld_end, "downloadUrl", out->dl_url, sizeof(out->dl_url)) != 0)
        return -1;
    /* author: the "name" inside the author object */
    {
        const char *a = find_in(ld, ld_end, "\"author\"");
        if (a) json_str(a, ld_end, "name", out->author, sizeof(out->author));
    }

    /* files table: filename<br><span class="hash" title="SHA-256 .." */
    {
        const char *h = find_in(html, end, "title=\"SHA-256 ");
        if (h) {
            const char *hex = h + strlen("title=\"SHA-256 ");
            if (hex + 64 <= end) copy_span(out->sha256, sizeof(out->sha256), hex, hex + 64);
            /* filename: text between the preceding <td> and <br> */
            {
                const char *td = h;
                const char *br;
                while (td > html && !(td[0] == '<' && td[1] == 't' && td[2] == 'd')) td--;
                if (td[0] == '<' && td[1] == 't' && td[2] == 'd') {
                    const char *fs = strchr(td, '>');
                    if (fs && fs < h) {
                        fs++;
                        br = find_in(fs, h, "<br>");
                        if (br) {
                            char raw[sizeof(out->filename)];
                            copy_span(raw, sizeof(raw), fs, br);
                            bs_html_unescape(raw, out->filename, sizeof(out->filename));
                            trim(out->filename);
                        }
                    }
                }
            }
            /* size: the <td> right after the hash cell closes */
            {
                const char *c = find_in(h, end, "</td>");
                if (c) {
                    const char *s = find_in(c, end, "<td>");
                    if (s) {
                        const char *e2 = find_in(s, end, "</td>");
                        if (e2) {
                            copy_span(out->size_text, sizeof(out->size_text), s + 4, e2);
                            trim(out->size_text);
                            out->size_bytes = bs_parse_human_size(out->size_text);
                        }
                    }
                }
            }
        }
    }

    /* downloads count (v1.02): the header meta reads
     * "<b>551</b> downloads here, <b>102</b> on GitHub". Keep
     * the here-count as "551 downloads". */
    {
        const char *dh = find_in(html, end, "downloads here");
        int singular = 0;
        if (!dh) { dh = find_in(html, end, "download here"); singular = 1; }
        if (dh) {
            const char *b = dh;
            /* The number sits in the <b> immediately before the
             * text (a dozen chars back in the real markup); bound
             * the walk so a "download here" in description prose
             * can never pair with a distant bold tag. */
            while (b > html && dh - b < 48
                   && !(b[0] == '<' && b[1] == 'b' && b[2] == '>'))
                b--;
            if (b[0] == '<' && b[1] == 'b' && b[2] == '>' && dh - b < 48) {
                const char *s = b + 3;
                const char *e = find_in(s, dh + 1, "</b>");
                if (e) {
                    char num[24];
                    copy_span(num, sizeof(num), s, e);
                    trim(num);
                    if (num[0])
                        snprintf(out->downloads_text,
                                 sizeof(out->downloads_text), "%s %s",
                                 num, singular ? "download" : "downloads");
                }
            }
        }
    }

    /* screenshots (v1.02): the <div class="shots"> section holds
     * one <figure> per shot with an <img src> thumbnail named
     * "<hash>-t.png"; the full-size file is the same name
     * without the "-t" (verified in recon B0.2 against the live
     * store). The empty state has no <img> at all, so it yields
     * zero shots naturally. Section bound: the next <h2. */
    {
        const char *sh = find_in(html, end, "class=\"shots\"");
        if (sh) {
            const char *sec_end = find_in(sh, end, "<h2");
            const char *p = sh;
            if (!sec_end) sec_end = end;
            while (out->shot_count < BS_MAX_SHOTS) {
                const char *im = find_in(p, sec_end, "<img src=\"");
                const char *s, *e;
                char url[256];
                if (!im) break;
                s = im + strlen("<img src=\"");
                e = find_in(s, sec_end, "\"");
                if (!e) break;
                if (s[0] == '/')
                    snprintf(url, sizeof(url), BS_STORE_HOST "%.*s",
                             (int)(e - s), s);
                else
                    copy_span(url, sizeof(url), s, e);
                /* strip the thumbnail "-t" before the extension */
                {
                    char *dot = strrchr(url, '.');
                    if (dot && dot - url >= 2
                        && dot[-2] == '-' && dot[-1] == 't')
                        memmove(dot - 2, dot, strlen(dot) + 1);
                }
                copy_cstr(out->shots[out->shot_count],
                          sizeof(out->shots[out->shot_count]), url);
                out->shot_count++;
                p = e;
            }
        }
    }

    /* description: the notes-text div's own content. Its end is
     * found by div-depth counting so trailing page sections
     * (screenshots, versions links) stay out of the text. */
    {
        const char *nt = find_in(html, end, "class=\"notes-text\"");
        if (nt) {
            const char *s = strchr(nt, '>');
            if (s) {
                const char *p = s + 1;
                const char *e = NULL;
                int depth = 1;
                while (p < end && depth > 0) {
                    const char *lt = find_in(p, end, "<");
                    const char *gt;
                    if (!lt) break;
                    gt = find_in(lt, end, ">");
                    if (!gt) break;
                    if (lt + 5 <= end && memcmp(lt, "</div", 5) == 0) {
                        depth--;
                        if (depth == 0) e = lt;
                    } else if (lt + 4 <= end && memcmp(lt, "<div", 4) == 0) {
                        depth++;
                    }
                    p = gt + 1;
                }
                if (!e) e = find_in(nt, end, "<h2 id=\"install\"");
                if (!e) e = end;
                if (e > s + 1) {
                    size_t n = (size_t)(e - (s + 1));
                    char *region = (char *)malloc(n + 1);
                    if (region) {
                        memcpy(region, s + 1, n);
                        region[n] = 0;
                        bs_html_to_text(region, out->desc, sizeof(out->desc));
                        free(region);
                    }
                }
            }
        }
    }
    /* GitHub repo (v1.03): the first github.com/<owner>/<repo>
     * link on the page. Rich's own listings and many others link
     * the source repo in the description; gh.c reads older
     * releases (with published SHA-256 digests) from it. Owner
     * and repo accept [A-Za-z0-9._-]; a trailing ".git" is cut. */
    {
        const char *g = find_in(html, end, "github.com/");
        if (g) {
            const char *p = g + strlen("github.com/");
            char owner[40], repo[48];
            size_t n = 0;
            while (p < end && ((*p >= 'A' && *p <= 'Z')
                       || (*p >= 'a' && *p <= 'z')
                       || (*p >= '0' && *p <= '9')
                       || *p == '-' || *p == '_' || *p == '.')) {
                if (n + 1 < sizeof(owner)) owner[n++] = *p;
                p++;
            }
            owner[n] = 0;
            if (p < end && *p == '/' && owner[0]) {
                p++;
                n = 0;
                while (p < end && ((*p >= 'A' && *p <= 'Z')
                           || (*p >= 'a' && *p <= 'z')
                           || (*p >= '0' && *p <= '9')
                           || *p == '-' || *p == '_' || *p == '.')) {
                    if (n + 1 < sizeof(repo)) repo[n++] = *p;
                    p++;
                }
                repo[n] = 0;
                n = strlen(repo);
                if (n > 4 && strcmp(repo + n - 4, ".git") == 0)
                    repo[n - 4] = 0;
                if (repo[0])
                    snprintf(out->gh_repo, sizeof(out->gh_repo),
                             "%s/%s", owner, repo);
            }
        }
    }
    return 0;
}

/* ---------- v1.02 helpers: matching, dates, ETA ---------- */

void bs_name_norm(const char *in, char *out, size_t cap) {
    char fold[512];
    size_t o = 0;
    int pending_sep = 0;
    const char *p;
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!in) return;
    bs_to_display(in, fold, sizeof(fold));
    for (p = fold; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (pending_sep && o > 0 && o + 1 < cap) out[o++] = ' ';
            pending_sep = 0;
            if (o + 1 < cap) out[o++] = (char)c;
        } else {
            pending_sep = 1;
        }
    }
    out[o] = 0;
}

int bs_date_key(const char *date, int *yyyymmdd) {
    static const char *const months[12] = {
        "jan", "feb", "mar", "apr", "may", "jun",
        "jul", "aug", "sep", "oct", "nov", "dec"
    };
    int y = 0, m = 0, d = 0;
    const char *p;
    if (!date || !yyyymmdd) return 0;
    p = date;
    while (*p == ' ') p++;
    /* ISO: yyyy-mm-dd */
    if (p[0] >= '0' && p[0] <= '9' && p[1] && p[2] && p[3]
        && p[4] == '-' && p[5] && p[6] && p[7] == '-') {
        y = (p[0] - '0') * 1000 + (p[1] - '0') * 100
          + (p[2] - '0') * 10 + (p[3] - '0');
        m = (p[5] - '0') * 10 + (p[6] - '0');
        d = (p[8] - '0') * 10 + (p[9] - '0');
    } else {
        /* Human: "Nov 26, 2026" (day may be 1 or 2 digits) */
        char mon[4];
        int i;
        if (!p[0] || !p[1] || !p[2]) return 0;
        for (i = 0; i < 3; i++) {
            char c = p[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
            mon[i] = c;
        }
        mon[3] = 0;
        for (i = 0; i < 12; i++)
            if (strcmp(mon, months[i]) == 0) m = i + 1;
        if (!m) return 0;
        p += 3;
        while (*p == ' ') p++;
        if (*p < '0' || *p > '9') return 0;
        while (*p >= '0' && *p <= '9') { d = d * 10 + (*p - '0'); p++; }
        if (*p != ',') return 0;
        p++;
        while (*p == ' ') p++;
        if (!p[0] || !p[1] || !p[2] || !p[3]) return 0;
        for (i = 0; i < 4; i++) {
            if (p[i] < '0' || p[i] > '9') return 0;
            y = y * 10 + (p[i] - '0');
        }
    }
    if (y < 1990 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31)
        return 0;
    *yyyymmdd = y * 10000 + m * 100 + d;
    return 1;
}

void bs_eta_text(long long done, long long total, double rate,
                 char *out, size_t cap) {
    char rbuf[24];
    if (!out || cap == 0) return;
    out[0] = 0;
    if (rate < 1024.0) return; /* too slow to quote honestly */
    bs_format_size((long long)(rate + 0.5), rbuf, sizeof(rbuf));
    if (total > 0 && done < total) {
        double remain_s = (double)(total - done) / rate;
        long long secs = (long long)(remain_s + 0.999); /* round up */
        if (secs < 1) secs = 1;
        if (secs < 60)
            snprintf(out, cap, "%s/s - ~%lld s left", rbuf, secs);
        else {
            long long mins = (secs + 59) / 60;
            snprintf(out, cap, "%s/s - ~%lld min left", rbuf, mins);
        }
    } else {
        snprintf(out, cap, "%s/s", rbuf);
    }
}
