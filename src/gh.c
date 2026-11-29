#include "gh.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* ---------- small JSON helpers (bounded, fail-soft) ---------- */

/* Read a JSON string starting at p (which must point at the
 * opening quote) into out, unescaping the standard escapes.
 * \uXXXX becomes the ASCII char for code points < 0x80 and '?'
 * otherwise (release notes are folded to display ASCII later
 * anyway). Returns a pointer just past the closing quote, or
 * NULL when the string is malformed/unterminated. */
static const char *json_string(const char *p, char *out, size_t cap) {
    size_t n = 0;
    if (!p || *p != '"') return NULL;
    p++;
    while (*p && *p != '"') {
        char c = *p;
        if (c == '\\') {
            p++;
            switch (*p) {
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case '/': c = '/'; break;
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case 'u': {
                int v = 0, i;
                for (i = 1; i <= 4; i++) {
                    char h = p[i];
                    int d;
                    if (h >= '0' && h <= '9') d = h - '0';
                    else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                    else return NULL;
                    v = v * 16 + d;
                }
                p += 4;
                c = (v >= 0x20 && v < 0x80) ? (char)v : '?';
                break;
            }
            default: return NULL;
            }
            p++;
        } else {
            p++;
        }
        if (n + 1 < cap) out[n++] = c;
    }
    if (*p != '"') return NULL;
    if (cap) out[n] = 0;
    return p + 1;
}

/* Find "key" inside [begin,end) and read its string value.
 * Returns 1 on success. Keys are matched with their quotes so
 * "name" never matches inside "tag_name" (the quote anchors the
 * left edge; a search for "\"name\"" cannot match "\"tag_name\""
 * because of the leading quote). */
static int json_str_field(const char *begin, const char *end,
                          const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    const char *p = begin;
    while (p && p < end) {
        const char *hit = strstr(p, key);
        const char *colon;
        if (!hit || hit >= end) return 0;
        colon = hit + klen;
        while (colon < end && (*colon == ' ' || *colon == '\t')) colon++;
        if (colon >= end || *colon != ':') { p = hit + klen; continue; }
        colon++;
        while (colon < end && (*colon == ' ' || *colon == '\t')) colon++;
        if (colon >= end || *colon != '"') { p = hit + klen; continue; }
        return json_string(colon, out, cap) != NULL;
    }
    return 0;
}

/* Last occurrence of needle in [begin,end), or NULL. */
static const char *find_last(const char *begin, const char *end,
                             const char *needle) {
    const char *last = NULL, *p = begin;
    size_t n = strlen(needle);
    while (p && p < end) {
        const char *hit = strstr(p, needle);
        if (!hit || hit + n > end) break;
        last = hit;
        p = hit + 1;
    }
    return last;
}

int bs_gh_tag_version(const char *tag, char *out, size_t cap) {
    const char *p = tag;
    size_t n = 0;
    if (!out || cap == 0) return -1;
    out[0] = 0;
    if (!tag) return -1;
    while (*p && !(*p >= '0' && *p <= '9')) p++;
    while (*p && ((*p >= '0' && *p <= '9') || *p == '.')) {
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = 0;
    return n > 0 ? 0 : -1;
}

int bs_gh_url(char *out, size_t cap, const char *repo) {
    const char *p, *slash;
    int r;
    if (!out || !repo || !repo[0]) return -1;
    /* "owner/repo": exactly one slash, both sides non-empty,
     * GitHub's charset only - anything else is not a repo the
     * store page could have linked. */
    for (p = repo; *p; p++) {
        char ch = *p;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')
              || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'
              || ch == '.' || ch == '/'))
            return -1;
    }
    slash = strchr(repo, '/');
    if (!slash || slash == repo || slash[1] == 0
        || strchr(slash + 1, '/'))
        return -1;
    r = snprintf(out, cap,
                 "https://api.github.com/repos/%s/releases?per_page=%d",
                 repo, BS_GH_MAX);
    return (r < 0 || (size_t)r >= cap) ? -1 : 0;
}

/* Parse one release block [begin,end) into rel. Returns 1 when
 * the release is downloadable (has a .pkg asset with a sha256
 * digest), 0 when it must be skipped (draft, or no verifiable
 * .pkg asset). */
static int parse_release(const char *begin, const char *end,
                         BsGhRelease *rel) {
    char buf[1024];
    const char *assets, *scan;
    memset(rel, 0, sizeof(*rel));
    rel->size = -1;
    if (!json_str_field(begin, end, "\"tag_name\"", rel->tag,
                        sizeof(rel->tag)))
        return 0;
    /* drafts are not public downloads */
    {
        const char *d = strstr(begin, "\"draft\"");
        if (d && d < end) {
            d += strlen("\"draft\"");
            while (d < end && (*d == ' ' || *d == ':' || *d == '\t')) d++;
            if (d + 4 <= end && strncmp(d, "true", 4) == 0) return 0;
        }
    }
    if (json_str_field(begin, end, "\"published_at\"", buf, sizeof(buf)))
        snprintf(rel->date, sizeof(rel->date), "%.10s", buf);
    bs_gh_tag_version(rel->tag, rel->version, sizeof(rel->version));
    /* changelog text: the release body (JSON string, may be
     * null). Use the LAST "body" key inside this release's
     * region: the body is the object's final key in GitHub's
     * layout, and a first-match search could pick up a "body"
     * mentioned inside an earlier field - or, worse, run past
     * the region into the next release's notes. */
    {
        const char *b = NULL, *scan = begin;
        while (scan < end) {
            const char *hit = strstr(scan, "\"body\"");
            if (!hit || hit >= end) break;
            b = hit;
            scan = hit + 6;
        }
        if (b) {
            b += strlen("\"body\"");
            while (b < end && (*b == ' ' || *b == ':' || *b == '\t')) b++;
            if (b < end && *b == '"')
                json_string(b, rel->notes, sizeof(rel->notes));
        }
    }
    /* Assets: walk each "browser_download_url"; its own asset
     * object is the region since the previous asset's URL (or the
     * "assets" key). Within one asset the key order is
     * name ... size ... digest ... browser_download_url, so the
     * LAST "name"/"digest"/"size" in the region belong to it. */
    assets = strstr(begin, "\"assets\"");
    if (!assets || assets >= end) return 0;
    scan = assets;
    while (scan < end) {
        const char *urlkey = strstr(scan, "\"browser_download_url\"");
        const char *dkey, *nkey, *skey;
        char url[512], digest[96], name[192];
        if (!urlkey || urlkey >= end) break;
        /* the URL value itself */
        {
            const char *colon = urlkey + strlen("\"browser_download_url\"");
            while (colon < end && (*colon == ' ' || *colon == ':'
                                   || *colon == '\t')) colon++;
            if (colon >= end || *colon != '"'
                || !json_string(colon, url, sizeof(url))) break;
        }
        digest[0] = 0;
        dkey = find_last(scan, urlkey, "\"digest\"");
        if (dkey) {
            const char *colon = dkey + strlen("\"digest\"");
            while (colon < end && (*colon == ' ' || *colon == ':'
                                   || *colon == '\t')) colon++;
            if (colon < end && *colon == '"')
                json_string(colon, digest, sizeof(digest));
        }
        name[0] = 0;
        nkey = find_last(scan, urlkey, "\"name\"");
        if (nkey) {
            const char *colon = nkey + strlen("\"name\"");
            while (colon < end && (*colon == ' ' || *colon == ':'
                                   || *colon == '\t')) colon++;
            if (colon < end && *colon == '"')
                json_string(colon, name, sizeof(name));
        }
        skey = find_last(scan, urlkey, "\"size\"");
        /* Is this the verifiable .pkg asset we want? */
        {
            size_t nl = strlen(name);
            int is_pkg = nl > 4
                && (strcmp(name + nl - 4, ".pkg") == 0
                    || strcmp(name + nl - 4, ".PKG") == 0);
            int has_sha = strncmp(digest, "sha256:", 7) == 0
                && strlen(digest) == 7 + 64;
            if (is_pkg && has_sha) {
                snprintf(rel->asset_name, sizeof(rel->asset_name),
                         "%s", name);
                snprintf(rel->dl_url, sizeof(rel->dl_url), "%s", url);
                snprintf(rel->sha256, sizeof(rel->sha256), "%s",
                         digest + 7);
                if (skey) {
                    const char *colon = skey + strlen("\"size\"");
                    while (colon < end && (*colon == ' ' || *colon == ':'
                                           || *colon == '\t')) colon++;
                    if (colon < end)
                        rel->size = strtoll(colon, NULL, 10);
                }
                return 1;
            }
        }
        scan = urlkey + strlen("\"browser_download_url\"");
    }
    return 0;
}

int bs_gh_parse_releases(const char *json, BsGhRelease *out, int max) {
    int count = 0;
    const char *p;
    if (!json || !out || max <= 0) return 0;
    p = json;
    while (count < max) {
        const char *tagkey = strstr(p, "\"tag_name\"");
        const char *next;
        if (!tagkey) break;
        next = strstr(tagkey + strlen("\"tag_name\""), "\"tag_name\"");
        if (parse_release(tagkey, next ? next : json + strlen(json),
                          &out[count]))
            count++;
        if (!next) break;
        p = next;
    }
    return count;
}
