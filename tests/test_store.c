/* Host tests for the BrewStore store parser, run against REAL
 * store pages recorded during recon (tests/fixtures/). */
#include "store.h"
#include "net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { failures++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_STR(got, want) do { \
    checks++; \
    if (strcmp((got), (want)) != 0) { failures++; \
        printf("FAIL %s:%d: got \"%s\", want \"%s\"\n", \
               __FILE__, __LINE__, (got), (want)); } \
} while (0)

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    long n;
    char *buf;
    if (!f) { printf("MISSING FIXTURE %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (char *)malloc((size_t)n + 1);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { printf("READ FAIL %s\n", path); exit(2); }
    buf[n] = 0;
    fclose(f);
    return buf;
}

int main(void) {
    char *html;
    BsRow rows[BS_MAX_ROWS];
    BsDetail *d = (BsDetail *)malloc(sizeof(BsDetail));
    int n, i;

    /* ---- list: Apps category page 1 ---- */
    html = read_file("tests/fixtures/list_apps.html");
    n = bs_parse_list(html, rows, BS_MAX_ROWS);
    CHECK(n >= 8);
    CHECK_STR(rows[0].slug, "sabershelf");
    CHECK_STR(rows[0].name, "SaberShelf");
    CHECK_STR(rows[0].version, "1.02");
    CHECK_STR(rows[0].author, "Richard (Saber)");
    CHECK_STR(rows[0].category, "Apps");
    CHECK_STR(rows[0].date, "Nov 26, 2026");
    for (i = 0; i < n; i++) {
        CHECK(rows[i].slug[0] != 0);
        CHECK(rows[i].name[0] != 0);
    }
    CHECK(bs_list_has_next(html, 1) == 1);
    free(html);

    /* ---- list: Newest page ---- */
    html = read_file("tests/fixtures/list_new.html");
    n = bs_parse_list(html, rows, BS_MAX_ROWS);
    CHECK(n >= 10);
    free(html);

    /* ---- search results ---- */
    html = read_file("tests/fixtures/search_saber.html");
    n = bs_parse_list(html, rows, BS_MAX_ROWS);
    CHECK(n >= 5);
    CHECK_STR(rows[0].slug, "sabershelf");
    free(html);

    /* ---- detail: SaberTemp ---- */
    html = read_file("tests/fixtures/detail_sabertemp.html");
    CHECK(bs_parse_detail(html, d) == 0);
    CHECK_STR(d->name, "SaberTemp");
    CHECK_STR(d->version, "1.00");
    CHECK_STR(d->author, "Richard (Saber)");
    CHECK_STR(d->date, "2026-11-26");
    CHECK(strstr(d->dl_url, "/dl/28457/SaberTemp-v1.00_brewology_com.pkg") != NULL);
    CHECK_STR(d->filename, "SaberTemp-v1.00.pkg");
    CHECK_STR(d->sha256, "90f420018a9b88720958954c0bb4a9eef9d5ae1ecef2757d7271d6cdde6cf7d9");
    CHECK_STR(d->size_text, "1.2 MB");
    CHECK(d->size_bytes > 1100000 && d->size_bytes < 1300000);
    CHECK(strstr(d->desc, "overclocked") != NULL);
    CHECK(strstr(d->desc, "Install on your PS3") == NULL);
    free(html);

    /* ---- detail: Neon Lounge (long description, big PKG) ---- */
    html = read_file("tests/fixtures/detail_neon.html");
    CHECK(bs_parse_detail(html, d) == 0);
    CHECK_STR(d->name, "Neon Lounge");
    CHECK_STR(d->version, "1.20");
    CHECK_STR(d->author, "Richard (Saber)");
    CHECK_STR(d->sha256, "11ce76d57cdfd9ebdd214af0ca9e407ea75a7f443702545e3062b2b345769117");
    CHECK_STR(d->size_text, "32.2 MB");
    CHECK(d->size_bytes == 32200000);
    CHECK(strstr(d->desc, "music player for the PS3") != NULL);
    CHECK(strstr(d->desc, "All versions") == NULL);
    CHECK(strstr(d->desc, "Install on your PS3") == NULL);
    /* v1.03: the page links the app's GitHub repo - the source
     * for verified older versions + changelogs. */
    CHECK_STR(d->gh_repo, "richard1222/PS3-Music-Visualizers");
    free(html);

    /* ---- malformed input fails soft ---- */
    CHECK(bs_parse_detail("<html></html>", d) == -1);
    CHECK(bs_parse_list("", rows, BS_MAX_ROWS) == 0);
    CHECK(bs_parse_list(NULL, rows, BS_MAX_ROWS) == 0);
    CHECK(bs_parse_detail(NULL, d) == -1);

    /* ---- helpers ---- */
    {
        char out[256];
        bs_html_unescape("Tom &amp; Jerry &middot; x", out, sizeof(out));
        CHECK_STR(out, "Tom & Jerry \xC2\xB7 x");
        bs_html_unescape("a &#8212; b", out, sizeof(out));
        CHECK_STR(out, "a \xE2\x80\x94 b");
        CHECK(bs_parse_human_size("32.2 MB") == 32200000);
        CHECK(bs_parse_human_size("900 KB") == 900000);
        CHECK(bs_parse_human_size("1.2 MB") == 1200000);
        CHECK(bs_parse_human_size("junk") == -1);
        CHECK(bs_parse_human_size("") == -1);
        bs_format_size(1268272, out, sizeof(out));
        CHECK_STR(out, "1.3 MB");
        bs_format_size(-5, out, sizeof(out));
        CHECK_STR(out, "unknown size");
        bs_url_encode("a b&c/d", out, sizeof(out));
        CHECK_STR(out, "a%20b%26c%2Fd");
        bs_sanitize_filename("../evil pkg!.pkg", out, sizeof(out));
        CHECK(strchr(out, '/') == NULL);
        CHECK(out[0] != '.');
        bs_sanitize_filename("", out, sizeof(out));
        CHECK_STR(out, "download.pkg");
        bs_url_search(out, sizeof(out), "a b", 2, BS_SORT_NEW);
        CHECK(strstr(out, "q=a%20b&page=2") != NULL);
        bs_url_category(out, sizeof(out), "apps", 3, BS_SORT_NEW);
        CHECK_STR(out, "https://store.brewology.com/ps3/apps/?page=3");
        bs_url_category(out, sizeof(out), "apps", 1, BS_SORT_NEW);
        CHECK_STR(out, "https://store.brewology.com/ps3/apps/");
        bs_url_detail(out, sizeof(out), "sabertemp");
        CHECK_STR(out, "https://store.brewology.com/ps3/sabertemp/");
        bs_to_display("Caf\xC3\xA9 \xE2\x80\x94 x\xE2\x80\xA6", out, sizeof(out));
        CHECK_STR(out, "Cafe - x...");
        bs_html_to_text("<p>Hello <b>world</b></p><p>Next &amp; more</p>",
                        out, sizeof(out));
        CHECK_STR(out, "Hello world\nNext & more");
    }

    /* ---- download size expectation (the qDNSm regression) ----
     * The store labels qDNSm "508 KB" (rounded, KiB-based); the
     * real file is 521,152 bytes. The old code turned the label
     * into an expected size of 508,000 and failed a perfect
     * download with "size mismatch". The expectation must come
     * from the response's Content-Length, never the label. */
    CHECK(bs_parse_human_size("508 KB") == 508000);
    CHECK(bs_dl_expected_total(0, 521152) == 521152);
    CHECK(bs_dl_size_matches(bs_dl_expected_total(0, 521152), 521152) == 1);
    CHECK(bs_dl_size_matches(508000, 521152) == 0); /* the old, wrong check */
    /* resume: expected total = .part bytes + remaining length */
    CHECK(bs_dl_expected_total(200000, 321152) == 521152);
    CHECK(bs_dl_size_matches(bs_dl_expected_total(200000, 321152), 521152) == 1);
    /* no Content-Length: no expectation, the hash alone decides */
    CHECK(bs_dl_expected_total(0, -1) == -1);
    CHECK(bs_dl_size_matches(-1, 12345) == 1);
    /* a genuine truncation still fails */
    CHECK(bs_dl_size_matches(521152, 521000) == 0);

    free(d);
    printf("test_store: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
