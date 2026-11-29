/* Host tests for the v1.03 additions: the GitHub releases
 * parser (older versions + changelog, gh.c) and the search
 * history (hist.c). The GitHub fixtures are REAL API responses
 * recorded 2026-11-29 - including the digest fields the whole
 * older-versions feature depends on (BrewStore's v1.02 asset
 * digest is the shipped PKG's SHA-256, 86d2a317...).
 *
 * Build: see Makefile (host-test target). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/gh.h"
#include "../src/hist.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { failures++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_STR(got, want) do { \
    checks++; \
    if (strcmp((got), (want)) != 0) { failures++; \
        printf("FAIL %s:%d: got \"%s\" want \"%s\"\n", \
               __FILE__, __LINE__, (got), (want)); } \
} while (0)

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    long n;
    char *buf;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (char *)malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    buf[n] = 0;
    fclose(f);
    return buf;
}

static void test_gh_brewstore(void) {
    char *json = read_file("tests/fixtures/gh_brewstore.json");
    BsGhRelease rel[BS_GH_MAX];
    int n;
    CHECK(json != NULL);
    if (!json) return;
    n = bs_gh_parse_releases(json, rel, BS_GH_MAX);
    CHECK(n == 2);
    if (n >= 1) {
        CHECK_STR(rel[0].tag, "v1.02");
        CHECK_STR(rel[0].version, "1.02");
        CHECK_STR(rel[0].date, "2026-11-28");
        CHECK_STR(rel[0].asset_name, "BrewStore-v1.02.pkg");
        CHECK(rel[0].size == 2280288);
        CHECK_STR(rel[0].sha256,
            "86d2a317fe969ca909b95fdd6797361699af3f77615e7593a7fbd72a1cbf7473");
        CHECK_STR(rel[0].dl_url,
            "https://github.com/richard1222/BrewStore/releases/download/v1.02/BrewStore-v1.02.pkg");
        CHECK(strstr(rel[0].notes, "Updates for my apps page") != NULL);
    }
    if (n >= 2) {
        CHECK_STR(rel[1].tag, "v1.01");
        CHECK_STR(rel[1].version, "1.01");
        CHECK_STR(rel[1].asset_name, "BrewStore-v1.01.pkg");
        CHECK(rel[1].size == 2213984);
        CHECK_STR(rel[1].sha256,
            "6597f1516ad3106fbfd55d22266b74b2a96cd9275dfd3bae32bb7d97d61f7317");
    }
    free(json);
}

static void test_gh_neon(void) {
    char *json = read_file("tests/fixtures/gh_neon.json");
    BsGhRelease rel[BS_GH_MAX];
    int n, i, found120 = 0, found119 = 0;
    CHECK(json != NULL);
    if (!json) return;
    n = bs_gh_parse_releases(json, rel, BS_GH_MAX);
    CHECK(n >= 4);
    for (i = 0; i < n; i++) {
        /* every offered release MUST carry a verifiable digest */
        CHECK(strlen(rel[i].sha256) == 64);
        CHECK(strstr(rel[i].dl_url, "github.com") != NULL);
        if (strcmp(rel[i].tag, "neon-lounge-1.20") == 0) {
            found120 = 1;
            CHECK_STR(rel[i].version, "1.20");
            CHECK_STR(rel[i].sha256,
                "11ce76d57cdfd9ebdd214af0ca9e407ea75a7f443702545e3062b2b345769117");
            CHECK(rel[i].size == 33717744);
        }
        if (strcmp(rel[i].tag, "neon-lounge-1.19") == 0) {
            found119 = 1;
            CHECK_STR(rel[i].version, "1.19");
        }
    }
    CHECK(found120);
    CHECK(found119);
    free(json);
}

static void test_gh_synthetic(void) {
    /* draft release skipped; a release whose only .pkg has no
     * digest skipped; notes unescaped. */
    static const char json[] =
        "[{\"tag_name\":\"v9.99\",\"draft\":true,\"published_at\":\"2026-01-01T00:00:00Z\","
        "\"assets\":[{\"name\":\"x.pkg\",\"size\":10,\"digest\":\"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
        "\"browser_download_url\":\"https://github.com/a/b/releases/download/v9.99/x.pkg\"}],\"body\":\"draft\"},"
        "{\"tag_name\":\"v8.88\",\"draft\":false,\"published_at\":\"2026-01-02T00:00:00Z\","
        "\"assets\":[{\"name\":\"y.pkg\",\"size\":10,"
        "\"browser_download_url\":\"https://github.com/a/b/releases/download/v8.88/y.pkg\"}],\"body\":\"no digest\"},"
        "{\"tag_name\":\"v7.77\",\"draft\":false,\"published_at\":\"2026-01-03T00:00:00Z\","
        "\"body\":\"decoy - the parser must use the LAST body key\","
        "\"assets\":[{\"name\":\"z.pkg\",\"size\":12345,\"digest\":\"sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
        "\"browser_download_url\":\"https://github.com/a/b/releases/download/v7.77/z.pkg\"}],"
        "\"body\":\"line one\\nline \\\"two\\\" end\"}]";
    BsGhRelease rel[4];
    int n = bs_gh_parse_releases(json, rel, 4);
    CHECK(n == 1);
    if (n == 1) {
        CHECK_STR(rel[0].tag, "v7.77");
        CHECK_STR(rel[0].version, "7.77");
        CHECK_STR(rel[0].date, "2026-01-03");
        CHECK(rel[0].size == 12345);
        CHECK(strstr(rel[0].notes, "line one\nline \"two\" end") != NULL);
    }
    CHECK(bs_gh_parse_releases(NULL, rel, 4) == 0);
    CHECK(bs_gh_parse_releases("[]", rel, 4) == 0);
    CHECK(bs_gh_parse_releases("not json", rel, 4) == 0);
}

static void test_gh_helpers(void) {
    char v[32], url[512];
    CHECK(bs_gh_tag_version("v1.02", v, sizeof(v)) == 0);
    CHECK_STR(v, "1.02");
    CHECK(bs_gh_tag_version("neon-lounge-1.20", v, sizeof(v)) == 0);
    CHECK_STR(v, "1.20");
    CHECK(bs_gh_tag_version("1.4.3", v, sizeof(v)) == 0);
    CHECK_STR(v, "1.4.3");
    CHECK(bs_gh_tag_version("release", v, sizeof(v)) != 0);
    CHECK(bs_gh_tag_version("", v, sizeof(v)) != 0);
    CHECK(bs_gh_url(url, sizeof(url), "richard1222/BrewStore") == 0);
    CHECK_STR(url, "https://api.github.com/repos/richard1222/BrewStore/releases?per_page=16");
    CHECK(bs_gh_url(url, sizeof(url), "") != 0);
    CHECK(bs_gh_url(url, sizeof(url), "noslash") != 0);
    CHECK(bs_gh_url(url, sizeof(url), "a/b/c") != 0);
    CHECK(bs_gh_url(url, sizeof(url), "a b/c") != 0);
    CHECK(bs_gh_url(url, sizeof(url), "/b") != 0);
    CHECK(bs_gh_url(url, sizeof(url), "a/") != 0);
}

static void test_hist(void) {
    BsHistEntry h[BS_HIST_MAX];
    int n = 0, i;
    char q[32];
    const char *path = "tests/tmp_hist.txt";

    n = bs_hist_add(h, n, "duke nukem");
    CHECK(n == 1);
    n = bs_hist_add(h, n, "orbit");
    CHECK(n == 2);
    CHECK_STR(h[0].q, "orbit");            /* newest first */
    n = bs_hist_add(h, n, "duke nukem");    /* dup moves to front */
    CHECK(n == 2);
    CHECK_STR(h[0].q, "duke nukem");
    CHECK_STR(h[1].q, "orbit");
    n = bs_hist_add(h, n, "   ");           /* blank ignored */
    CHECK(n == 2);
    n = bs_hist_add(h, n, "  spaced   out\tquery ");
    CHECK(n == 3);
    CHECK_STR(h[0].q, "spaced out query");  /* cleaned */
    for (i = 0; i < 12; i++) {              /* cap at BS_HIST_MAX */
        snprintf(q, sizeof(q), "q%d", i);
        n = bs_hist_add(h, n, q);
    }
    CHECK(n == BS_HIST_MAX);
    CHECK_STR(h[0].q, "q11");

    /* save / load round-trip through the real file format */
    CHECK(bs_hist_save(path, h, n) == 0);
    {
        BsHistEntry back[BS_HIST_MAX];
        int m = bs_hist_load(path, back, BS_HIST_MAX);
        CHECK(m == n);
        if (m == n && m > 0) {
            CHECK_STR(back[0].q, h[0].q);
            CHECK_STR(back[m - 1].q, h[m - 1].q);
        }
        /* remove from the middle */
        bs_hist_remove(back, &m, 1);
        CHECK(m == n - 1);
        CHECK_STR(back[1].q, h[2].q);
        /* empty file loads as empty */
        CHECK(bs_hist_save(path, back, 0) == 0);
        CHECK(bs_hist_load(path, back, BS_HIST_MAX) == 0);
    }
    remove(path);
    CHECK(bs_hist_load("tests/definitely-missing.txt", h, BS_HIST_MAX) == 0);
}

int main(void) {
    test_gh_brewstore();
    test_gh_neon();
    test_gh_synthetic();
    test_gh_helpers();
    test_hist();
    printf("test_v103: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
