/* Host tests for the BrewStore v1.02 modules: vercmp, sfo, scan,
 * match (tiers, pins, index cache, slug map), queue, favs, ports,
 * pkglist, and the v1.02 parser additions (screenshots, download
 * counts, sort URLs, name/date/ETA helpers). Fixtures are REAL
 * store pages recorded in recon (tests/fixtures/). */
#include "store.h"
#include "vercmp.h"
#include "sfo.h"
#include "scan.h"
#include "match.h"
#include "queue.h"
#include "favs.h"
#include "ports.h"
#include "pkglist.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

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

static void write_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) { printf("WRITE FAIL %s\n", path); exit(2); }
    if (len && fwrite(data, 1, len, f) != len) { printf("WRITE FAIL %s\n", path); exit(2); }
    fclose(f);
}

/* ---- a minimal synthetic PARAM.SFO ---- */
static void put16(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v & 0xff); p[1] = (unsigned char)((v >> 8) & 0xff);
}
static void put32(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v & 0xff); p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff); p[3] = (unsigned char)((v >> 24) & 0xff);
}
/* Keys: TITLE_ID(0) APP_VER(9) TITLE(17); data values in order. */
static size_t build_sfo(unsigned char *buf, const char *tid,
                        const char *ver, const char *title) {
    static const char keys[] = "TITLE_ID\0APP_VER\0TITLE\0";
    const char *vals[3];
    unsigned key_start = 20 + 3 * 16;
    unsigned data_start = key_start + (unsigned)sizeof(keys) - 1;
    unsigned off = 0;
    int i;
    vals[0] = tid; vals[1] = ver; vals[2] = title;
    memset(buf, 0, 1024);
    buf[1] = 'P'; buf[2] = 'S'; buf[3] = 'F';
    put32(buf + 8, key_start);
    put32(buf + 12, data_start);
    put32(buf + 16, 3);
    memcpy(buf + key_start, keys, sizeof(keys) - 1);
    {
        static const unsigned koffs[3] = { 0, 9, 17 };
        for (i = 0; i < 3; i++) {
            unsigned char *e = buf + 20 + i * 16;
            unsigned dlen = (unsigned)strlen(vals[i]) + 1;
            unsigned dmax = (dlen + 3) & ~3u;
            put16(e, koffs[i]);
            put16(e + 2, 0x0204);
            put32(e + 4, dlen);
            put32(e + 8, dmax);
            put32(e + 12, off);
            memcpy(buf + data_start + off, vals[i], dlen);
            off += dmax;
        }
    }
    return data_start + off;
}

static void test_vercmp(void) {
    BsVer v;
    CHECK(bs_ver_cmp_str("01.20", "1.20") == 0);
    CHECK(bs_ver_cmp_str("01.09", "0.1.9") == 0);   /* DreamShelf quirk */
    CHECK(bs_ver_cmp_str("01.00", "1.01") == -1);
    CHECK(bs_ver_cmp_str("1.9", "1.20") == -1);     /* string-compare trap */
    CHECK(bs_ver_cmp_str("v2.0.0", "2.0") == 0);
    CHECK(bs_ver_cmp_str("1.02", "1.02") == 0);
    CHECK(bs_ver_cmp_str("01.93", "1.93") == 0);
    CHECK(bs_ver_cmp_str("2.0", "1.99") == 1);
    CHECK(bs_ver_cmp_str("1.0", "1.0.1") == -1);
    CHECK(bs_ver_cmp_str("1.0.1", "1.0") == 1);
    CHECK(bs_ver_cmp_str("10.0", "9.9") == 1);
    CHECK(bs_ver_cmp_str("1.20-beta", "1.20") == 0);
    CHECK(bs_ver_cmp_str("0.0.65", "01.65") == -1); /* leading-zero-major rule */
    CHECK(bs_ver_parse("vneon-lounge-1.19", &v) == -1);
    CHECK(bs_ver_parse("", &v) == -1);
    CHECK(bs_ver_parse("beta", &v) == -1);
    CHECK(bs_ver_parse("v", &v) == -1);
    CHECK(bs_ver_parse("1.", &v) == -1);
    CHECK(bs_ver_cmp_str("vneon-lounge-1.19", "1.19") == -2);
    CHECK(bs_ver_cmp_str("1.19", "") == -2);
    CHECK(bs_ver_parse("01.20", &v) == 0 && v.n == 2 && v.comp[0] == 1 && v.comp[1] == 20);
}

static void test_norm_and_dates(void) {
    char out[256];
    int key;
    bs_name_norm("Neon Lounge", out, sizeof(out));
    CHECK_STR(out, "neon lounge");
    bs_name_norm("Neon-Lounge!", out, sizeof(out));
    CHECK_STR(out, "neon lounge");
    bs_name_norm("  webMAN   MOD ", out, sizeof(out));
    CHECK_STR(out, "webman mod");
    bs_name_norm("Caf\xC3\xA9 Racer", out, sizeof(out));
    CHECK_STR(out, "cafe racer");
    bs_name_norm("PS3 File Manager v1.00", out, sizeof(out));
    CHECK_STR(out, "ps3 file manager v1 00");
    bs_name_norm("", out, sizeof(out));
    CHECK_STR(out, "");
    bs_name_norm("---", out, sizeof(out));
    CHECK_STR(out, "");

    CHECK(bs_date_key("Nov 26, 2026", &key) == 1 && key == 20261126);
    CHECK(bs_date_key("Nov 6, 2026", &key) == 1 && key == 20261106);
    CHECK(bs_date_key("Dec 31, 2026", &key) == 1 && key == 20261231);
    CHECK(bs_date_key("Jan 1, 2027", &key) == 1 && key == 20270101);
    CHECK(bs_date_key("2026-11-26", &key) == 1 && key == 20261126);
    CHECK(bs_date_key("2026-01-05", &key) == 1 && key == 20260105);
    CHECK(bs_date_key("junk", &key) == 0);
    CHECK(bs_date_key("", &key) == 0);
    CHECK(bs_date_key("Nov 32, 2026", &key) == 0);
    CHECK(bs_date_key("Foo 1, 2026", &key) == 0);
    CHECK(bs_date_key("Nov 26 2026", &key) == 0);   /* no comma */
    CHECK(bs_date_key(NULL, &key) == 0);
}

static void test_eta(void) {
    char out[64];
    bs_eta_text(0, 1000000, 0.0, out, sizeof(out));
    CHECK_STR(out, "");
    bs_eta_text(0, 1000000, 500.0, out, sizeof(out));
    CHECK_STR(out, "");                              /* below the floor */
    bs_eta_text(0, -1, 3200000.0, out, sizeof(out));
    CHECK_STR(out, "3.2 MB/s");                      /* unknown total */
    bs_eta_text(5000000, 5000000, 2000000.0, out, sizeof(out));
    CHECK_STR(out, "2.0 MB/s");                      /* finished */
    bs_eta_text(0, 100000000, 2000000.0, out, sizeof(out));
    CHECK_STR(out, "2.0 MB/s - ~50 s left");
    bs_eta_text(90000000, 100000000, 2000000.0, out, sizeof(out));
    CHECK_STR(out, "2.0 MB/s - ~5 s left");
    bs_eta_text(0, 400000000, 2000000.0, out, sizeof(out));
    CHECK_STR(out, "2.0 MB/s - ~4 min left");        /* 200 s rounds up */
    /* resume offset: ETA uses remaining bytes, not the total */
    bs_eta_text(80000000, 100000000, 2000000.0, out, sizeof(out));
    CHECK_STR(out, "2.0 MB/s - ~10 s left");
}

static void test_sfo_and_scan(void) {
    unsigned char buf[1024];
    size_t len = build_sfo(buf, "TEST00001", "01.20", "Test App");
    char tid[16], ver[16], title[128];
    CHECK(bs_sfo_read_file("/nonexistent/PARAM.SFO", tid, sizeof(tid),
                           ver, sizeof(ver), title, sizeof(title)) == -1);
    /* in-memory parse via a temp file */
    mkdir("build/tscan", 0777);
    mkdir("build/tscan/TEST00001", 0777);
    mkdir("build/tscan/NO SFO DIR", 0777);
    write_file("build/tscan/TEST00001/PARAM.SFO", buf, len);
    {
        unsigned char buf2[1024];
        size_t len2 = build_sfo(buf2, "TEST00002", "02.00", "Another App");
        mkdir("build/tscan/TEST00002", 0777);
        write_file("build/tscan/TEST00002/PARAM.SFO", buf2, len2);
    }
    CHECK(bs_sfo_read_file("build/tscan/TEST00001/PARAM.SFO", tid, sizeof(tid),
                           ver, sizeof(ver), title, sizeof(title)) == 0);
    CHECK_STR(tid, "TEST00001");
    CHECK_STR(ver, "01.20");
    CHECK_STR(title, "Test App");
    /* corrupt buffer fails clean */
    buf[1] = 'X';
    write_file("build/tscan/TEST00001/PARAM.SFO", buf, len);
    CHECK(bs_sfo_read_file("build/tscan/TEST00001/PARAM.SFO", tid, sizeof(tid),
                           ver, sizeof(ver), title, sizeof(title)) == -1);
    /* restore + scan */
    len = build_sfo(buf, "TEST00001", "01.20", "Test App");
    write_file("build/tscan/TEST00001/PARAM.SFO", buf, len);
    {
        BsInstalledApp apps[8];
        int n = bs_scan_games("build/tscan", apps, 8);
        CHECK(n == 2);
        CHECK_STR(apps[0].title, "Another App");   /* sorted by title */
        CHECK_STR(apps[1].title_id, "TEST00001");
        CHECK_STR(apps[1].dir_name, "TEST00001");
        CHECK(bs_scan_games("/nonexistent", apps, 8) == -1);
    }
    CHECK(bs_dir_exists("build/tscan") == 1);
    CHECK(bs_dir_exists("build/tscan/nope") == 0);
}

/* Build a row quickly. */
static BsRow mkrow(const char *slug, const char *name, const char *ver,
                   const char *author) {
    BsRow r;
    memset(&r, 0, sizeof(r));
    snprintf(r.slug, sizeof(r.slug), "%s", slug);
    snprintf(r.name, sizeof(r.name), "%s", name);
    snprintf(r.version, sizeof(r.version), "%s", ver);
    snprintf(r.author, sizeof(r.author), "%s", author);
    snprintf(r.category, sizeof(r.category), "Apps");
    snprintf(r.date, sizeof(r.date), "Nov 26, 2026");
    return r;
}
static BsInstalledApp mkinst(const char *tid, const char *ver,
                             const char *title) {
    BsInstalledApp a;
    memset(&a, 0, sizeof(a));
    snprintf(a.dir_name, sizeof(a.dir_name), "%s", tid);
    snprintf(a.title_id, sizeof(a.title_id), "%s", tid);
    snprintf(a.app_ver, sizeof(a.app_ver), "%s", ver);
    snprintf(a.title, sizeof(a.title), "%s", title);
    return a;
}

static void test_classify(void) {
    BsRow index[8];
    BsInstalledApp inst[8];
    BsUpdResult res[8];
    BsPin pins[4];
    int npins = 0;
    index[0] = mkrow("neon-lounge", "Neon Lounge", "1.20", "Richard (Saber)");
    index[1] = mkrow("brewstore", "BrewStore", "1.02", "Richard (Saber)");
    index[2] = mkrow("foo-tool", "Foo Tool", "2.0", "Alice");
    index[3] = mkrow("foo-tool-2", "Foo Tool", "2.1", "Bob");
    index[4] = mkrow("bar-app", "Bar App", "1.0", "Carol");
    index[5] = mkrow("bad-ver", "Bad Ver", "neon-lounge-1.19", "Dan");

    /* Tier 1 update (Neon 01.19 -> 1.20) */
    inst[0] = mkinst("SVIZ00001", "01.19", "Neon Lounge");
    /* Tier 1 self-update: BrewStore at 01.01 vs store 1.02 */
    inst[1] = mkinst("STOR00001", "01.01", "BrewStore");
    /* Tier 2 unique name, newer installed -> BS_CLS_NEWER */
    inst[2] = mkinst("ABCD00001", "02.00", "Bar App");
    /* Tier 3 ambiguous name */
    inst[3] = mkinst("EFGH00002", "01.00", "Foo Tool");
    /* no APP_VER */
    inst[4] = mkinst("IJKL00003", "", "Bar App");
    /* unmatched entirely */
    inst[5] = mkinst("MNOP00004", "01.00", "Ghost App");
    bs_updates_classify(inst, 6, index, 6, pins, npins, res);
    CHECK(res[0].tier == 1 && res[0].cls == BS_CLS_UPDATE && res[0].row == 0);
    CHECK(res[1].tier == 1 && res[1].cls == BS_CLS_UPDATE && res[1].row == 1);
    CHECK(res[2].tier == 2 && res[2].cls == BS_CLS_NEWER && res[2].row == 4);
    CHECK(res[3].tier == 3 && res[3].cand_count == 2);
    CHECK(res[4].cls == BS_CLS_NO_VER);
    CHECK(res[5].tier == 0 && res[5].cls == BS_CLS_NOT_IN_INDEX);

    /* self-update at the current version: up to date */
    inst[1] = mkinst("STOR00001", "01.02", "BrewStore");
    bs_updates_classify(inst, 6, index, 6, pins, npins, res);
    CHECK(res[1].tier == 1 && res[1].cls == BS_CLS_UPTODATE);

    /* a pin turns the Tier 3 app into Tier 1 and beats the
     * name collision */
    CHECK(bs_pins_set(pins, &npins, 4, "EFGH00002", "foo-tool-2", "Foo Tool") == 0);
    bs_updates_classify(inst, 6, index, 6, pins, npins, res);
    CHECK(res[3].tier == 1 && res[3].row == 3 && res[3].cls == BS_CLS_UPDATE);

    /* unparseable store version: pinned to bad-ver -> UNKNOWN,
     * never an update */
    CHECK(bs_pins_set(pins, &npins, 4, "QRST00005", "bad-ver", "Bad Ver") == 0);
    inst[6] = mkinst("QRST00005", "01.00", "Bad Ver");
    bs_updates_classify(inst, 7, index, 6, pins, npins, res);
    CHECK(res[6].tier == 1 && res[6].cls == BS_CLS_UNKNOWN_VER);

    /* pinned slug missing from the index */
    CHECK(bs_pins_set(pins, &npins, 4, "UVWX00006", "gone-app", "Gone") == 0);
    inst[7] = mkinst("UVWX00006", "01.00", "Gone App");
    {
        BsUpdResult r2[8];
        bs_updates_classify(inst, 8, index, 6, pins, npins, r2);
        CHECK(r2[7].tier == 1 && r2[7].cls == BS_CLS_NOT_IN_INDEX && r2[7].row == -1);
    }

    /* slug map: Tier 1 + Tier 2 only; the ambiguous app is
     * pinned by now (Tier 1), an unpinned twin must not badge */
    {
        BsSlugInst map[16];
        BsInstalledApp inst2[3];
        int nm;
        inst2[0] = mkinst("SVIZ00001", "01.20", "Neon Lounge");
        inst2[1] = mkinst("ABCD00001", "02.00", "Bar App");
        inst2[2] = mkinst("EFGH00002", "01.00", "Foo Tool");
        nm = bs_slug_map_build(inst2, 3, index, 6, NULL, 0, map, 16);
        CHECK(nm == 2);
        CHECK(bs_slug_map_find(map, nm, "neon-lounge") != NULL);
        CHECK_STR(bs_slug_map_find(map, nm, "neon-lounge")->app_ver, "01.20");
        CHECK(bs_slug_map_find(map, nm, "bar-app") != NULL);
        CHECK(bs_slug_map_find(map, nm, "foo-tool") == NULL);
        CHECK(bs_slug_map_find(map, nm, "foo-tool-2") == NULL);
    }

    /* pins + index persistence round-trips */
    CHECK(bs_pins_save("build/test_pins.txt", pins, npins) == 0);
    {
        BsPin back[4];
        int nb = bs_pins_load("build/test_pins.txt", back, 4);
        CHECK(nb == npins);
        CHECK(bs_pins_find(back, nb, "EFGH00002") != NULL);
        CHECK_STR(bs_pins_find(back, nb, "EFGH00002")->slug, "foo-tool-2");
        CHECK(bs_pins_load("build/no_such_pins.txt", back, 4) == 0);
    }
    CHECK(bs_index_save("build/test_index.txt", index, 6, 1764300000L) == 0);
    {
        BsRow back[8];
        long stamp = 0;
        int nb = bs_index_load("build/test_index.txt", back, 8, &stamp);
        CHECK(nb == 6);
        CHECK(stamp == 1764300000L);
        CHECK_STR(back[0].slug, "neon-lounge");
        CHECK_STR(back[3].author, "Bob");
        CHECK(bs_index_find(back, nb, "bar-app") == 4);
        CHECK(bs_index_find(back, nb, "nope") == -1);
        CHECK(bs_index_load("build/no_such_index.txt", back, 8, &stamp) == -1);
    }
}

static void test_queue(void) {
    BsQueueItem items[BS_QUEUE_MAX];
    BsDetail det;
    int n = 0, i;
    memset(&det, 0, sizeof(det));
    snprintf(det.name, sizeof(det.name), "Queue App");
    snprintf(det.version, sizeof(det.version), "1.00");
    snprintf(det.filename, sizeof(det.filename), "QueueApp-v1.00.pkg");
    snprintf(det.sha256, sizeof(det.sha256), "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    snprintf(det.size_text, sizeof(det.size_text), "1.2 MB");
    snprintf(det.dl_url, sizeof(det.dl_url), "https://store.brewology.com/dl/123/QueueApp_brewology_com.pkg");
    CHECK(bs_queue_add(items, &n, &det, "queue-app") == 0);
    CHECK(bs_queue_add(items, &n, &det, "queue-app") == -2);  /* dup */
    snprintf(det.name, sizeof(det.name), "Second App");
    CHECK(bs_queue_add(items, &n, &det, "second-app") == 0);
    CHECK(n == 2);
    /* fill to the cap */
    for (i = 2; i < BS_QUEUE_MAX; i++) {
        char slug[32];
        snprintf(slug, sizeof(slug), "app-%d", i);
        CHECK(bs_queue_add(items, &n, &det, slug) == 0);
    }
    CHECK(bs_queue_add(items, &n, &det, "one-too-many") == -1); /* full */
    /* round-trip */
    CHECK(bs_queue_save("build/test_queue.txt", items, n) == 0);
    {
        BsQueueItem back[BS_QUEUE_MAX];
        int bad = -1;
        int nb = bs_queue_load("build/test_queue.txt", back, BS_QUEUE_MAX, &bad);
        CHECK(nb == BS_QUEUE_MAX);
        CHECK(bad == 0);
        CHECK_STR(back[0].slug, "queue-app");
        CHECK_STR(back[0].det.sha256, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        CHECK_STR(back[1].det.name, "Second App");
        CHECK(back[0].state == Q_QUEUED);
    }
    /* ACTIVE on disk loads as INTERRUPTED */
    items[0].state = Q_ACTIVE;
    CHECK(bs_queue_save("build/test_queue.txt", items, n) == 0);
    items[0].state = Q_QUEUED;
    {
        BsQueueItem back[BS_QUEUE_MAX];
        int nb = bs_queue_load("build/test_queue.txt", back, BS_QUEUE_MAX, NULL);
        CHECK(nb == BS_QUEUE_MAX);
        CHECK(back[0].state == Q_INTERRUPTED);
    }
    /* truncated last line tolerated */
    {
        FILE *f = fopen("build/test_queue.txt", "ab");
        BsQueueItem back[BS_QUEUE_MAX];
        int bad = 0, nb;
        fputs("0\tbroken-line-without-enough-fields", f);
        fclose(f);
        nb = bs_queue_load("build/test_queue.txt", back, BS_QUEUE_MAX, &bad);
        CHECK(nb == BS_QUEUE_MAX);
        CHECK(bad == 1);
    }
    /* bad header -> empty queue */
    {
        const char *bad = "nonsense\n0\tx\n";
        write_file("build/test_queue_bad.txt", bad, strlen(bad));
    }
    {
        BsQueueItem back[BS_QUEUE_MAX];
        CHECK(bs_queue_load("build/test_queue_bad.txt", back, BS_QUEUE_MAX, NULL) == 0);
        CHECK(bs_queue_load("build/no_such_queue.txt", back, BS_QUEUE_MAX, NULL) == 0);
    }
    /* clear finished keeps queued/interrupted */
    items[0].state = Q_DONE;
    items[1].state = Q_FAILED;
    items[2].state = Q_INTERRUPTED;
    {
        int before = n;
        int removed = bs_queue_clear_finished(items, &n);
        CHECK(removed == 2);
        CHECK(n == before - 2);
        CHECK(bs_queue_find(items, n, "app-2") >= 0);
    }
}

static void test_favs(void) {
    BsFav favs[BS_FAVS_MAX];
    int n = 0;
    CHECK(bs_favs_add(favs, &n, "alpha", "Alpha", "1.00") == 0);
    CHECK(bs_favs_add(favs, &n, "beta", "Beta", "2.00") == 0);
    CHECK(bs_favs_add(favs, &n, "gamma", "Gamma", "3.00") == 0);
    CHECK(bs_favs_add(favs, &n, "beta", "Beta", "2.00") == -2);
    CHECK(n == 3);
    bs_favs_remove(favs, &n, 1);            /* remove the middle */
    CHECK(n == 2);
    CHECK_STR(favs[0].slug, "alpha");       /* order preserved */
    CHECK_STR(favs[1].slug, "gamma");
    CHECK(bs_favs_save("build/test_favs.txt", favs, n) == 0);
    {
        BsFav back[BS_FAVS_MAX];
        int nb = bs_favs_load("build/test_favs.txt", back, BS_FAVS_MAX);
        CHECK(nb == 2);
        CHECK_STR(back[1].name, "Gamma");
        CHECK_STR(back[1].version, "3.00");
        CHECK(bs_favs_load("build/no_such_favs.txt", back, BS_FAVS_MAX) == 0);
    }
    /* a hand-edited bad line is skipped, good lines survive */
    {
        const char *bad = "\n# comment\nonlyslug\nok\tOkay\t1.0\n";
        write_file("build/test_favs_bad.txt", bad, strlen(bad));
    }
    {
        BsFav back[BS_FAVS_MAX];
        int nb = bs_favs_load("build/test_favs_bad.txt", back, BS_FAVS_MAX);
        CHECK(nb == 2);
        CHECK_STR(back[1].slug, "ok");
    }
}

static void test_ports(void) {
    const BsPortInfo *p = bs_port_lookup("eduke32-ps3");
    CHECK(p != NULL && p->game_count == 2);
    CHECK_STR(p->games[0].title_id, "DUKE3DPS3");
    CHECK(strstr(p->games[0].data, "DUKE3D.GRP") != NULL);
    p = bs_port_lookup("nblood-ps3");
    CHECK(p != NULL && p->game_count == 4);
    CHECK_STR(p->games[3].title_id, "PS3XHUMED");
    p = bs_port_lookup("crispycell");
    CHECK(p != NULL && p->game_count == 4);
    p = bs_port_lookup("conker-ps3-port");
    CHECK(p != NULL && strstr(p->games[0].data, "/dev_hdd0/data/conker/") != NULL);
    CHECK(bs_port_lookup("neon-lounge") == NULL);
    CHECK(bs_port_lookup(NULL) == NULL);
}

static void test_pkglist(void) {
    mkdir("build/tpkgs", 0777);
    write_file("build/tpkgs/Old.pkg", "12345", 5);
    write_file("build/tpkgs/New.pkg", "1234567", 7);
    write_file("build/tpkgs/Half.pkg.part", "123", 3);
    write_file("build/tpkgs/notes.txt", "ignore me", 9);
    /* stagger mtimes: Old < Half < New */
    {
        struct utimbuf ut;
        ut.actime = 1000000; ut.modtime = 1000000;
        utime("build/tpkgs/Old.pkg", &ut);
        ut.actime = 2000000; ut.modtime = 2000000;
        utime("build/tpkgs/Half.pkg.part", &ut);
        ut.actime = 3000000; ut.modtime = 3000000;
        utime("build/tpkgs/New.pkg", &ut);
    }
    {
        BsPkgFile files[8];
        long long total = 0;
        int n = bs_pkg_scan("build/tpkgs", files, 8, &total);
        CHECK(n == 3);
        CHECK(total == 15);
        CHECK_STR(files[0].name, "New.pkg");       /* newest first */
        CHECK_STR(files[1].name, "Half.pkg.part");
        CHECK(files[1].is_part == 1);
        CHECK(files[0].is_part == 0);
        CHECK_STR(files[2].name, "Old.pkg");
        CHECK(bs_pkg_scan("/nonexistent", files, 8, &total) == -1);
    }
}

static void test_parser_v102(void) {
    char *html;
    BsRow rows[BS_MAX_ROWS];
    BsDetail *d = (BsDetail *)malloc(sizeof(BsDetail));
    char url[768];
    int n, i, found;

    /* screenshots + counts from the real ORBIT page */
    html = read_file("tests/fixtures/detail_shots_orbit.html");
    CHECK(bs_parse_detail(html, d) == 0);
    CHECK_STR(d->name, "ORBIT");
    CHECK(d->shot_count == 6);
    CHECK_STR(d->shots[0], "https://store.brewology.com/v2/shots/ps3/5047/8914c5aa6f503c70.png");
    CHECK_STR(d->shots[5], "https://store.brewology.com/v2/shots/ps3/5047/a8cbf1053896c065.png");
    CHECK_STR(d->downloads_text, "229 downloads");
    free(html);

    /* no screenshots + counts from the recorded Neon page */
    html = read_file("tests/fixtures/detail_neon.html");
    CHECK(bs_parse_detail(html, d) == 0);
    CHECK(d->shot_count == 0);
    CHECK_STR(d->downloads_text, "520 downloads");
    free(html);

    /* list rows carry the here-count on current pages */
    html = read_file("tests/fixtures/list_apps_live.html");
    n = bs_parse_list(html, rows, BS_MAX_ROWS);
    CHECK(n >= 8);
    found = -1;
    for (i = 0; i < n; i++)
        if (strcmp(rows[i].slug, "orbit") == 0) found = i;
    CHECK(found >= 0);
    if (found >= 0) CHECK_STR(rows[found].downloads, "229 downloads");
    found = -1;
    for (i = 0; i < n; i++)
        if (strcmp(rows[i].slug, "ps3mio") == 0) found = i;
    CHECK(found >= 0);
    if (found >= 0) CHECK_STR(rows[found].downloads, ""); /* GitHub-only count */
    CHECK(bs_list_has_next(html, 1) == 1);
    free(html);

    /* the recorded fixture rows carry no counts: parser agrees */
    html = read_file("tests/fixtures/list_apps.html");
    n = bs_parse_list(html, rows, BS_MAX_ROWS);
    CHECK(n >= 8);
    CHECK_STR(rows[0].downloads, "");
    free(html);

    /* regression: a span starting with <br> must not gain a
     * newline after its first character (the row-count parse
     * feeds bs_html_to_text exactly such a span) */
    {
        char txt[64];
        bs_html_to_text("<br>229 downloads", txt, sizeof(txt));
        CHECK_STR(txt, "229 downloads");
        bs_html_to_text("<p>lead</p><p>next</p>", txt, sizeof(txt));
        CHECK_STR(txt, "lead\nnext");
    }

    /* sort URLs */
    bs_url_category(url, sizeof(url), "apps", 1, BS_SORT_AZ);
    CHECK_STR(url, "https://store.brewology.com/ps3/apps/?sort=az");
    bs_url_category(url, sizeof(url), "apps", 3, BS_SORT_AZ);
    CHECK_STR(url, "https://store.brewology.com/ps3/apps/?page=3&sort=az");
    bs_url_category(url, sizeof(url), "games", 1, BS_SORT_TOP);
    CHECK_STR(url, "https://store.brewology.com/ps3/games/?sort=top");
    bs_url_category(url, sizeof(url), "apps", 2, BS_SORT_NEW);
    CHECK_STR(url, "https://store.brewology.com/ps3/apps/?page=2");
    bs_url_search(url, sizeof(url), "orbit", 1, BS_SORT_TOP);
    CHECK(strstr(url, "q=orbit") != NULL && strstr(url, "sort=top") != NULL);
    bs_url_search(url, sizeof(url), "orbit", 2, BS_SORT_AZ);
    CHECK(strstr(url, "page=2") != NULL && strstr(url, "sort=az") != NULL);
    free(d);
}

int main(void) {
    test_vercmp();
    test_norm_and_dates();
    test_eta();
    test_sfo_and_scan();
    test_classify();
    test_queue();
    test_favs();
    test_ports();
    test_pkglist();
    test_parser_v102();
    printf("test_v102: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
