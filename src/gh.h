#ifndef BS_GH_H
#define BS_GH_H
#include <stddef.h>

/* gh.h - GitHub releases data layer (pure C, host-testable).
 *
 * v1.03's older-version downloads and changelog view. The
 * Brewology store's /versions/ pages list older PKGs but publish
 * NO SHA-256 for them (re-verified live 2026-11-29: zero hash
 * strings on the page), and BrewStore never downloads what it
 * cannot verify. Apps whose store page links a GitHub repo get
 * their history from the GitHub API instead: every release asset
 * there carries a "digest": "sha256:..." field published by
 * GitHub itself, so an older PKG can be verified exactly like a
 * current one.
 *
 * Only releases with a .pkg asset that HAS a sha256 digest are
 * returned as downloadable rows. Drafts are skipped. A release
 * with no verifiable .pkg asset is omitted entirely - the
 * Versions screen never shows a row it cannot stand behind. */

#define BS_GH_MAX 16
#define BS_GH_NOTES_CAP 2048

typedef struct {
    char tag[64];           /* release tag, e.g. "neon-lounge-1.19" */
    char version[32];       /* dotted version extracted from the
                               tag ("1.19"), "" when none found */
    char date[24];          /* yyyy-mm-dd from published_at */
    char asset_name[192];   /* the .pkg asset's filename */
    char dl_url[512];       /* browser_download_url */
    char sha256[65];        /* hex digest from the asset digest */
    long long size;         /* asset size in bytes, -1 unknown */
    char notes[BS_GH_NOTES_CAP]; /* release body (changelog text),
                               JSON-unescaped, truncated */
} BsGhRelease;

/* Parse a GitHub API releases response (JSON array). Returns the
 * number of downloadable releases written to out (<= max). */
int bs_gh_parse_releases(const char *json, BsGhRelease *out, int max);

/* Extract the dotted version from a release tag: the first digit
 * starts it ("v1.02" -> "1.02", "neon-lounge-1.20" -> "1.20").
 * Returns 0 on success, -1 when the tag carries no digits
 * (out is then empty). */
int bs_gh_tag_version(const char *tag, char *out, size_t cap);

/* Build the API URL for a repo's releases (bounded page). */
int bs_gh_url(char *out, size_t cap, const char *repo);

#endif
