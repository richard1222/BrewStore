/* store.h - Brewology Store v2 data layer (pure C, host-testable).
 *
 * The store has no JSON API; its pages are server-rendered HTML
 * with a regular structure (recon 2026-11-27, see PROJECT-BRIEF):
 *  - list/search pages repeat <div class="row row-wide"> blocks
 *  - detail pages carry a schema.org JSON-LD block (name, version,
 *    author, date, downloadUrl), an About section with the full
 *    description, and a files table with filename, human size and
 *    the full SHA-256 of the current release's PKG.
 * Every parser fails soft: missing fields come back empty, never
 * garbage, and a format change degrades the app instead of
 * crashing it. */
#ifndef BS_STORE_H
#define BS_STORE_H

#include <stddef.h>

#define BS_STORE_HOST "https://store.brewology.com"
#define BS_MAX_ROWS 64
#define BS_DESC_CAP 8192

typedef struct {
    char slug[96];
    char name[160];
    char version[32];
    char author[128];
    char category[64];
    char date[40];
} BsRow;

typedef struct {
    char name[160];
    char version[32];
    char author[128];
    char date[24];          /* ISO yyyy-mm-dd from JSON-LD */
    char dl_url[512];
    char filename[192];     /* clean display filename (no suffix) */
    char sha256[65];
    char size_text[24];     /* as printed, e.g. "32.2 MB" */
    long long size_bytes;   /* parsed from size_text, -1 if unknown.
                               DISPLAY/DIAGNOSTICS ONLY: the store's
                               label is rounded, so this must never
                               be used as a download size expectation
                               or any other pass/fail check - the
                               engine trusts the response's real
                               Content-Length and the SHA-256. */
    char desc[BS_DESC_CAP]; /* plain text, tags stripped */
} BsDetail;

/* Parse a list/search page into rows. Returns the row count
 * (0 on a page with no recognizable rows). */
int bs_parse_list(const char *html, BsRow *rows, int max_rows);

/* 1 when the page links to page cur_page+1 (a next page exists). */
int bs_list_has_next(const char *html, int cur_page);

/* Parse a detail page. Returns 0 when the JSON-LD core fields
 * (name + downloadUrl) were found, -1 otherwise. Fields that are
 * absent stay empty; desc may be empty without failing. */
int bs_parse_detail(const char *html, BsDetail *out);

/* URL builders. Return 0 on success, -1 if out is too small. */
int bs_url_category(char *out, size_t cap, const char *cat_slug, int page);
int bs_url_search(char *out, size_t cap, const char *query, int page);
int bs_url_detail(char *out, size_t cap, const char *slug);

/* Helpers (all pure, all bounded). */
void bs_url_encode(const char *in, char *out, size_t cap);
void bs_html_unescape(const char *in, char *out, size_t cap);
/* Strip tags: <br> and block ends become newlines, other tags
 * vanish; whitespace runs collapse (except newlines); result is
 * trimmed. in/out may not overlap. */
void bs_html_to_text(const char *in, char *out, size_t cap);
/* "32.2 MB" / "1.2 MB" / "900 KB" -> bytes, -1 if unparseable. */
long long bs_parse_human_size(const char *text);
/* bytes -> "32.2 MB" style text (buf >= 24). */
void bs_format_size(long long bytes, char *out, size_t cap);
/* Make a string safe as a filename: keeps [A-Za-z0-9._-], maps
 * everything else to '_', never empty, never "." or "..". */
void bs_sanitize_filename(const char *in, char *out, size_t cap);
/* Fold UTF-8 text down to the printable-ASCII the family font
 * can draw: common punctuation/accents get ASCII stand-ins,
 * anything else becomes '?'. Tabs become spaces. */
void bs_to_display(const char *in, char *out, size_t cap);

#endif
