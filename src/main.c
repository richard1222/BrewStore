/* BrewStore - the Brewology PS3 store, on the PS3, by
 * Richard (Saber).
 *
 * Browses store.brewology.com's PS3 catalog (categories, newest,
 * search), shows each app's details and screenshots, and downloads
 * its PKG into /dev_hdd0/packages - verified against the store's
 * own published SHA-256 before it is kept - ready for Package
 * Manager.
 *
 * v1.03 adds: background downloads (a step-driven engine runs
 * one step per frame while you browse - no download screen locks
 * the app up any more), older-version downloads and a changelog
 * view fed by the app's GitHub releases (the store's versions
 * pages publish no SHA-256, so only GitHub releases with a
 * published digest are offered - verified exactly like current
 * downloads), and a search history. The XMB install-queue
 * handoff was investigated and deliberately NOT shipped: the
 * only evidence for the /dev_hdd0/vsh/game_pkg entry format is
 * strings in another app's binary, and BrewStore does not write
 * into vsh folders on a guess.
 *
 * v1.02 adds: an Updates page that checks every installed app
 * against the whole store (tiered matching - it never downloads
 * on a guessed match), a persistent download queue plus a
 * downloaded-packages manager, favorites, store-driven sorting,
 * installed badges, NEW markers on What's New, author pages,
 * port-awareness notes for the data-less source ports, and an
 * ETA on the download screen.
 *
 * Rendering: the family display stack (Neon Lounge's native RSX
 * flip of a 1280x720 SDL canvas + ui.c primitives). The look
 * follows the site itself: gray page, light panels, blue links,
 * the real Brewology logo in the header.
 *
 * Hard lessons applied (see PROJECT-BRIEF): SYS_PROCESS_PARAM
 * with a 1 MB stack + heap for every big buffer (SaberFetch),
 * netInitialize before netCtlInit (SaberTemp), NO free-space
 * query anywhere - the lv2 free-space call hung the download path on
 * Rich's console twice, with a subdirectory path and with the
 * volume root (SaberSync lesson, final form: do not call it),
 * boot checkpoints from the first line. */
#include <SDL.h>
#include <io/pad.h>
#include <sys/process.h>
#include <sys/stat.h>
#include <sysutil/sysutil.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "display.h"
#include "ui.h"
#include "runtime.h"
#include "log.h"
#include "osk.h"
#include "net.h"
#include "store.h"
#include "version.h"
#include "sfo.h"
#include "scan.h"
#include "vercmp.h"
#include "match.h"
#include "queue.h"
#include "favs.h"
#include "ports.h"
#include "pkglist.h"
#include "fileio.h"
#include "shots.h"
#include "gh.h"
#include "hist.h"

SYS_PROCESS_PARAM(1001, 0x100000);

/* Site palette (store.css :root), so the app looks like the site. */
#define COL_PAGE   0xbfbfbf
#define COL_HEAD   0xe4e4e4
#define COL_PANEL  0xf8f8f8
#define COL_INK    0x333333
#define COL_MUTE   0x666666
#define COL_FAINT  0x777777
#define COL_LINK   0x2e5cbd
#define COL_HOT    0xe53d10
#define COL_LINE   0xc0c0c0
#define COL_WHITE  0xffffff

#define B_UP     (1u << 0)
#define B_DOWN   (1u << 1)
#define B_LEFT   (1u << 2)
#define B_RIGHT  (1u << 3)
#define B_CROSS  (1u << 4)
#define B_CIRCLE (1u << 5)
#define B_TRI    (1u << 6)
#define B_SQUARE (1u << 7)
#define B_L1     (1u << 8)
#define B_R1     (1u << 9)
#define B_START  (1u << 10)
#define B_SELECT (1u << 11)

#define HTML_CAP (512 * 1024)
#define ROWS_VISIBLE 8
#define DESC_WRAP 116
#define MAX_DESC_LINES 600
#define HOME_VISIBLE 9

/* ---------- boot checkpoints (raw stdio: safe before SDL) ------ */

static void boot_cp(const char *fmt, ...) {
    char line[512];
    va_list ap;
    FILE *f;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    f = fopen(BS_LOG_PATH, "a");
    if (f) {
        fputs(line, f);
        fputc('\n', f);
        fclose(f);
    }
}

/* ---------- pad (merged ports, len==0 keeps last state) -------- */

static uint32_t g_pad_last[4];
static uint32_t g_pad_prev;

static uint32_t read_pad_mask(void) {
    uint32_t merged = 0;
    int p;
    for (p = 0; p < 4; p++) {
        padData d;
        uint32_t m = 0;
        memset(&d, 0, sizeof(d));
        if (ioPadGetData((u32)p, &d) != 0 || d.len <= 0) {
            merged |= g_pad_last[p];
            continue;
        }
        if (d.BTN_UP) m |= B_UP;
        if (d.BTN_DOWN) m |= B_DOWN;
        if (d.BTN_LEFT) m |= B_LEFT;
        if (d.BTN_RIGHT) m |= B_RIGHT;
        if (d.BTN_CROSS) m |= B_CROSS;
        if (d.BTN_CIRCLE) m |= B_CIRCLE;
        if (d.BTN_TRIANGLE) m |= B_TRI;
        if (d.BTN_SQUARE) m |= B_SQUARE;
        if (d.BTN_L1) m |= B_L1;
        if (d.BTN_R1) m |= B_R1;
        if (d.BTN_START) m |= B_START;
        if (d.BTN_SELECT) m |= B_SELECT;
        g_pad_last[p] = m;
        merged |= m;
    }
    return merged;
}

/* ---------- app state ---------- */

enum { SCR_HOME, SCR_LIST, SCR_DETAIL, SCR_UPDATES, SCR_QUEUE, SCR_PACKAGES, SCR_HIST };

typedef struct {
    char label[48];
    char slug[32];      /* category slug; "" for special entries */
    int kind;           /* 0 category, 1 newest, 2 search, 3 author,
                           4 favorites, 5 updates, 6 queue, 7 packages */
} HomeItem;

static const HomeItem g_home[] = {
    { "Newest in the store", "new", 1 },
    { "Apps", "apps", 0 },
    { "Games", "games", 0 },
    { "Emulators", "emulators", 0 },
    { "Dev", "dev", 0 },
    { "multiMan Themes", "multiman-themes", 0 },
    { "multiMan Plugins", "multiman-plugins", 0 },
    { "Search the store...", "", 2 },
    { "Updates for my apps", "", 5 },
    { "Download queue", "", 6 },
    { "Downloaded packages", "", 7 },
    { "Favorites", "", 4 },
    { "By Richard (Saber)", "", 3 },
};
#define HOME_COUNT (int)(sizeof(g_home) / sizeof(g_home[0]))

static SDL_Surface *g_screen;
static SDL_Surface *g_logo;         /* real Brewology logo, or NULL */
static int g_scr = SCR_HOME;
static int g_home_sel, g_home_top;

static char *g_html;                /* heap: fetched page */
static BsRow *g_rows;               /* heap: current list page */
static int g_row_count;
static int g_list_sel, g_list_top;
static int g_page = 1, g_has_next;
static char g_list_title[128];
static char g_list_slug[32];        /* category slug or "new" */
static int g_list_kind;             /* 0 category/newest, 1 search,
                                       2 favorites (local), 3 author (local) */
static char g_query[128];
static char g_author_name[128];     /* author view target (kind 3) */

static BsDetail *g_detail;          /* heap: open detail page */
static BsDetail *g_scratch;         /* heap: detail fetches for
                                       updates/queue paths */
static char g_detail_slug[96];
static char g_desc_disp[BS_DESC_CAP];
static int g_line_off[MAX_DESC_LINES];
static int g_line_len[MAX_DESC_LINES];
static int g_line_count, g_desc_top;
static int g_detail_mode;           /* 0 description, 1 screenshots,
                                       2 version history & changes */
static int g_shot_idx;
static SDL_Surface *g_shot_surf;    /* one live shot surface */
static int g_shot_state;            /* 0 none, 1 loaded, -1 failed */
static BsGhRelease *g_gh;           /* heap: GitHub release history
                                       for the open detail page */
static int g_gh_count;
static int g_gh_state;              /* 0 not loaded, 1 ready,
                                       -1 unavailable, 2 loading */
static char g_gh_slug[96];
static int g_gh_sel, g_gh_top, g_gh_confirm = -1;
static char g_gh_note_disp[BS_GH_NOTES_CAP];
static int g_gh_note_off[96], g_gh_note_len[96], g_gh_note_count;
static BsHistEntry *g_hist;         /* heap: recent searches */
static int g_hist_count;
static int g_hist_sel;

static char g_msg[512];             /* status/result banner, "" none */
static int g_net_state;             /* 0 untried, 1 ready, -1 failed */
static Uint32 g_exit_hold_since;

/* ---- v1.02 session state (all heap) ---- */
static BsInstalledApp *g_inst;      /* installed apps scan */
static int g_inst_count;
static int g_scan_done;
static BsPin *g_pins;
static int g_pin_count;
static BsRow *g_index;              /* store index (built or cached) */
static BsRow *g_index_build;        /* crawl target buffer */
static BsRow *g_crawl_rows;         /* one page of crawl results */
static int g_index_count;
static long g_index_stamp;          /* crawl time, 0 = none/unknown */
static int g_index_loaded;
static BsSlugInst *g_slugmap;       /* slug -> installed (badges) */
static int g_slugmap_count;
static BsUpdResult *g_upd;          /* classification per installed app */
static BsQueueItem *g_queue;
static int g_queue_count;
static BsFav *g_favs;
static int g_fav_count;
static int g_sort = BS_SORT_NEW;
static int g_last_visit_key;        /* yyyymmdd of the previous visit, 0 none */
static BsPkgFile *g_pkgs;
static int g_pkg_count;
static long long g_pkg_total;
static int g_pkg_sel, g_pkg_top, g_pkg_confirm = -1;

/* updates screen display rows */
typedef struct { int kind; int inst; } UpdDisp; /* kind 0 header, 1 app */
static UpdDisp *g_upd_disp;
static int g_upd_disp_count;
static int g_upd_sel, g_upd_top;
static int g_upd_n_update, g_upd_n_tier3;

/* candidate picker (tier 3) */
static int g_picker_active;
static int g_picker_inst;
static int g_picker_cand[BS_MAX_CAND];
static int g_picker_count, g_picker_sel;

/* pin-from-search mode: X on a search row pins it for this app */
static char g_pin_target_tid[16];
static char g_pin_target_name[160];

/* slugs downloaded OK this session (updates badging) */
static char g_dl_done[40][96];
static int g_dl_done_count;

static void set_msg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_msg, sizeof(g_msg), fmt, ap);
    va_end(ap);
}

static int ensure_net(void) {
    int rc;
    if (g_net_state == 1) return 0;
    boot_cp("net: init begin");
    rc = bs_net_init(BS_USRDIR);
    if (rc == 0) {
        g_net_state = 1;
        boot_cp("net: init ok");
        return 0;
    }
    g_net_state = -1;
    boot_cp("net: init failed rc=%d", rc);
    if (rc == -2) set_msg("Network unavailable: the CA bundle is missing, so TLS stays off.");
    else set_msg("Network unavailable - check the console's internet connection.");
    return -1;
}

/* NO free-space query, by design (v1.00 round 3): the detail
 * page used to show advisory HDD free space via
 * the lv2 free-space call. That call hung BrewStore's download path
 * on Rich's console TWICE - first with the /dev_hdd0/packages
 * subdirectory path, then with the volume-root "/dev_hdd0"
 * path that works in SaberTemp's context. The checkpoints
 * caught it both times: "query begin" printed, the answer
 * never came back, no .part file was ever created. The figure
 * was display-only decoration, so the call is GONE - not
 * replaced, not worked around. Nothing in v1.02 asks the
 * filesystem how full the drive is either: the packages screen
 * totals come from stat() on the files it lists. Do not
 * re-add a free-space query. */

/* ---------- session helpers ---------- */

static void dl_done_add(const char *slug) {
    int i;
    if (!slug || !slug[0]) return;
    for (i = 0; i < g_dl_done_count; i++)
        if (strcmp(g_dl_done[i], slug) == 0) return;
    if (g_dl_done_count < 40) {
        snprintf(g_dl_done[g_dl_done_count], 96, "%s", slug);
        g_dl_done_count++;
    }
}

static int dl_done_has(const char *slug) {
    int i;
    if (!slug) return 0;
    for (i = 0; i < g_dl_done_count; i++)
        if (strcmp(g_dl_done[i], slug) == 0) return 1;
    return 0;
}

static const BsSlugInst *badge_for(const char *slug) {
    return bs_slug_map_find(g_slugmap, g_slugmap_count, slug);
}

static const BsInstalledApp *installed_by_tid(const char *tid) {
    int i;
    if (!tid) return NULL;
    for (i = 0; i < g_inst_count; i++)
        if (strcmp(g_inst[i].title_id, tid) == 0) return &g_inst[i];
    return NULL;
}

static void rebuild_slug_map(void) {
    g_slugmap_count = bs_slug_map_build(g_inst, g_inst_count,
                                        g_index_loaded ? g_index : NULL,
                                        g_index_loaded ? g_index_count : 0,
                                        g_pins, g_pin_count,
                                        g_slugmap, BS_SCAN_MAX);
}

/* One local scan per session (plus the pins and, when present,
 * the cached store index): everything the badges, the port
 * panel and the Updates page need. Local disk only - fast, and
 * it never triggers a crawl. */
static void ensure_scan(void) {
    if (g_scan_done) return;
    g_scan_done = 1;
    g_inst_count = bs_scan_games(BS_GAME_ROOT, g_inst, BS_SCAN_MAX);
    if (g_inst_count < 0) g_inst_count = 0;
    boot_cp("scan: %d installed apps", g_inst_count);
    g_pin_count = bs_pins_load(BS_PINS_PATH, g_pins, BS_PINS_MAX);
    boot_cp("scan: %d update pins", g_pin_count);
    if (!g_index_loaded) {
        long stamp = 0;
        int n = bs_index_load(BS_INDEX_PATH, g_index, BS_INDEX_MAX, &stamp);
        if (n > 0) {
            g_index_count = n;
            g_index_stamp = stamp;
            g_index_loaded = 1;
            boot_cp("index: %d rows from cache (stamp %ld)", n, stamp);
        }
    }
    rebuild_slug_map();
}

/* ---------- settings + last visit ---------- */

static const char *sort_label(int sort) {
    switch (sort) {
    case BS_SORT_AZ: return "A-Z";
    case BS_SORT_TOP: return "Most downloaded";
    default: return "Newest";
    }
}

static void settings_load(void) {
    char *buf = bs_read_file(BS_SETTINGS_PATH, 256, NULL);
    g_sort = BS_SORT_NEW;
    if (buf) {
        if (strncmp(buf, "sort=az", 7) == 0) g_sort = BS_SORT_AZ;
        else if (strncmp(buf, "sort=top", 8) == 0) g_sort = BS_SORT_TOP;
        free(buf);
    }
    boot_cp("settings: sort=%s", sort_label(g_sort));
}

static void settings_save(void) {
    const char *v = g_sort == BS_SORT_AZ ? "sort=az\n"
                  : g_sort == BS_SORT_TOP ? "sort=top\n" : "sort=new\n";
    if (bs_atomic_write(BS_SETTINGS_PATH, v, strlen(v)) != 0)
        boot_cp("settings: save failed");
}

static int today_key(void) {
    time_t t = time(NULL);
    struct tm *lt;
    if (t <= 0) return 0;
    lt = localtime(&t);
    if (!lt || lt->tm_year < 120) return 0; /* clock not set: no key */
    return (lt->tm_year + 1900) * 10000 + (lt->tm_mon + 1) * 100
           + lt->tm_mday;
}

static void visit_load(void) {
    char *buf = bs_read_file(BS_VISIT_PATH, 64, NULL);
    g_last_visit_key = 0;
    if (buf) {
        int k = atoi(buf);
        if (k >= 19900101 && k <= 21001231) g_last_visit_key = k;
        free(buf);
    }
    boot_cp("visit: last key %d", g_last_visit_key);
}

static void visit_save(void) {
    char line[32];
    int k = today_key();
    if (!k) return;
    snprintf(line, sizeof(line), "%d\n", k);
    bs_atomic_write(BS_VISIT_PATH, line, strlen(line));
}

/* ---------- toast (trophy-popup style) ----------
 * A small dark panel in the top-right corner, drawn by the app
 * itself (a real VSH trophy popup is not available to homebrew).
 * Pure state + expiry: setting a toast never blocks, and every
 * frame's draw path ends with draw_toast(), so it renders over
 * the download screen and over whatever screen comes next until
 * it expires (~4 s). */
static char g_toast_title[64];
static char g_toast_msg[160];
static Uint32 g_toast_until;    /* SDL tick when it hides; 0 = none */

static void toast_show(const char *title, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_toast_msg, sizeof(g_toast_msg), fmt, ap);
    va_end(ap);
    snprintf(g_toast_title, sizeof(g_toast_title), "%s", title);
    g_toast_until = SDL_GetTicks() + 4000;
    boot_cp("toast: %s / %s", g_toast_title, g_toast_msg);
}

static void draw_toast(void) {
    char msg[64];
    int w = 408, h = 76, x, y;
    if (!g_toast_until) return;
    if ((int)(g_toast_until - SDL_GetTicks()) <= 0) {
        g_toast_until = 0;
        return;
    }
    x = 1280 - w - 24;
    y = 24;
    ui_rect(g_screen, x, y, w, h, 0x1f1f1f);
    ui_rect(g_screen, x, y, w, 2, 0x555555);
    ui_rect(g_screen, x, y + h - 2, w, 2, 0x555555);
    ui_rect(g_screen, x, y, 2, h, 0x555555);
    ui_rect(g_screen, x + w - 2, y, 2, h, 0x555555);
    ui_rect(g_screen, x, y, 4, h, COL_LINK);
    ui_text(g_screen, x + 18, y + 10, 18, COL_WHITE, g_toast_title);
    snprintf(msg, sizeof(msg), "%s", g_toast_msg);
    if (strlen(msg) > 45) { msg[42] = '.'; msg[43] = '.'; msg[44] = '.'; msg[45] = 0; }
    ui_text(g_screen, x + 18, y + 40, 18, 0xcccccc, msg);
}

/* ---------- fetching ---------- */

static void draw_header(const char *crumb);
static void draw_footer_hints(const char *hints);
static void draw_loading(const char *what);
static int build_index_interactive(void);
static void draw_detail_versions(void);
static void draw_hist(void);
static void hist_save_now(void);

/* Fetch a store page into g_html. Returns the HTTP status, or -1
 * on transport failure. Draws a loading frame first. */
static long fetch_page(const char *url, const char *what) {
    long code = 0;
    int rc;
    if (ensure_net() != 0) return -1;
    draw_loading(what);
    display_present();
    boot_cp("fetch: begin %s", url);
    rc = bs_net_fetch(url, g_html, HTML_CAP, &code);
    if (rc != 0) {
        boot_cp("fetch: transport error for %s", url);
        set_msg("Couldn't reach the store - check the connection and try again.");
        return -1;
    }
    boot_cp("fetch: done code=%ld bytes=%d", code, (int)strlen(g_html));
    if (code == 403) {
        set_msg("The store refused the request (403). Brewology's bot filter may be blocking the console.");
        return -1;
    }
    if (code != 200) {
        set_msg("The store answered HTTP %ld - try again in a moment.", code);
        return -1;
    }
    return code;
}

/* Fetch a detail page into g_scratch (updates/queue paths; the
 * detail screen keeps its own g_detail). 0 on success. */
static int fetch_detail_for(const char *slug) {
    char url[512];
    bs_url_detail(url, sizeof(url), slug);
    if (fetch_page(url, "Loading app...") < 0) return -1;
    if (bs_parse_detail(g_html, g_scratch) != 0) {
        boot_cp("detail: parse failed for %s", slug);
        set_msg("Couldn't read that app's page - the store format may have changed.");
        return -1;
    }
    return 0;
}

static int load_list_page(void) {
    char url[768];
    long code;
    if (g_list_kind == 1)
        bs_url_search(url, sizeof(url), g_query, g_page, g_sort);
    else if (strcmp(g_list_slug, "new") == 0) {
        if (g_page > 1) snprintf(url, sizeof(url), BS_STORE_HOST "/ps3/new/?page=%d", g_page);
        else snprintf(url, sizeof(url), BS_STORE_HOST "/ps3/new/");
    } else
        bs_url_category(url, sizeof(url), g_list_slug, g_page, g_sort);
    code = fetch_page(url, g_list_title);
    if (code < 0) return -1;
    g_row_count = bs_parse_list(g_html, g_rows, BS_MAX_ROWS);
    g_has_next = bs_list_has_next(g_html, g_page);
    boot_cp("list: %s page %d -> %d rows, next=%d",
            g_list_title, g_page, g_row_count, g_has_next);
    if (g_row_count == 0) {
        set_msg("Nothing found here - the store page may have changed, or the list is empty.");
        return -1;
    }
    if (g_list_sel >= g_row_count) g_list_sel = g_row_count - 1;
    if (g_list_sel < 0) g_list_sel = 0;
    g_list_top = 0;
    if (g_list_sel >= ROWS_VISIBLE) g_list_top = g_list_sel - ROWS_VISIBLE + 1;
    return 0;
}

static void open_list(int kind, const char *slug, const char *title) {
    g_list_kind = kind;
    snprintf(g_list_slug, sizeof(g_list_slug), "%s", slug ? slug : "");
    snprintf(g_list_title, sizeof(g_list_title), "%s", title ? title : "");
    g_page = 1;
    g_list_sel = 0;
    g_msg[0] = 0;
    if (load_list_page() == 0) g_scr = SCR_LIST;
}

/* Local lists (favorites / author) share the list screen but are
 * filled from memory, never from the network. */
static void fill_favorites_rows(void) {
    int i, n = 0;
    for (i = 0; i < g_fav_count && n < BS_MAX_ROWS; i++) {
        BsRow *r = &g_rows[n];
        memset(r, 0, sizeof(*r));
        snprintf(r->slug, sizeof(r->slug), "%s", g_favs[i].slug);
        snprintf(r->name, sizeof(r->name), "%s", g_favs[i].name);
        snprintf(r->version, sizeof(r->version), "%s", g_favs[i].version);
        n++;
    }
    g_row_count = n;
}

static void fill_author_rows(void) {
    char want[192];
    int i, n = 0;
    bs_name_norm(g_author_name, want, sizeof(want));
    for (i = 0; i < g_index_count; i++) {
        char have[192];
        int key = 0, j;
        bs_name_norm(g_index[i].author, have, sizeof(have));
        if (strcmp(want, have) != 0) continue;
        if (n >= BS_MAX_ROWS) break;
        bs_date_key(g_index[i].date, &key);
        /* insertion into g_rows, newest first by date key */
        j = n;
        while (j > 0) {
            int pk = 0;
            bs_date_key(g_rows[j - 1].date, &pk);
            if (pk >= key) break;
            g_rows[j] = g_rows[j - 1];
            j--;
        }
        g_rows[j] = g_index[i];
        n++;
    }
    g_row_count = n;
}

static void open_favorites(void) {
    fill_favorites_rows();
    g_list_kind = 2;
    snprintf(g_list_title, sizeof(g_list_title), "Favorites");
    g_list_slug[0] = 0;
    g_page = 1;
    g_has_next = 0;
    g_list_sel = 0;
    g_list_top = 0;
    g_msg[0] = 0;
    if (g_row_count == 0)
        set_msg("No favorites yet - press Square on any app to star it.");
    g_scr = SCR_LIST;
}

static void open_author(const char *author) {
    ensure_scan();
    if (!g_index_loaded) build_index_interactive();
    if (!g_index_loaded || g_index_count == 0) {
        set_msg("Author pages need the store index - open Updates once to build it.");
        return;
    }
    snprintf(g_author_name, sizeof(g_author_name), "%s", author);
    fill_author_rows();
    g_list_kind = 3;
    snprintf(g_list_title, sizeof(g_list_title), "More by %s", author);
    g_list_slug[0] = 0;
    g_page = 1;
    g_has_next = 0;
    g_list_sel = 0;
    g_list_top = 0;
    g_msg[0] = 0;
    if (g_row_count == 0)
        set_msg("No apps by %s in the store index.", author);
    g_scr = SCR_LIST;
}

/* Sort the rows of a local list by name (SELECT = A-Z). */
static void sort_rows_az(void) {
    int i, j;
    for (i = 1; i < g_row_count; i++) {
        BsRow tmp = g_rows[i];
        char tn[192], hn[192];
        bs_name_norm(tmp.name, tn, sizeof(tn));
        for (j = i - 1; j >= 0; j--) {
            bs_name_norm(g_rows[j].name, hn, sizeof(hn));
            if (strcmp(hn, tn) <= 0) break;
            g_rows[j + 1] = g_rows[j];
        }
        g_rows[j + 1] = tmp;
    }
}

/* ---------- store index crawl ---------- */

static void draw_crawl_progress(const char *cat, int page, int total) {
    char line[256];
    draw_header("Store index");
    ui_rect(g_screen, 340, 280, 600, 120, COL_PANEL);
    ui_rect(g_screen, 340, 280, 600, 2, COL_LINE);
    ui_rect(g_screen, 340, 398, 600, 2, COL_LINE);
    ui_text(g_screen, 372, 306, 26, COL_INK, "Reading the store index...");
    snprintf(line, sizeof(line), "%s - page %d - %d apps so far",
             cat, page, total);
    ui_text(g_screen, 372, 348, 18, COL_MUTE, line);
    draw_footer_hints("Circle: cancel - the previous index is kept");
}

/* Crawl the category indexes into the build buffer and swap it
 * in only on success, so a cancelled or failed crawl never costs
 * the user the previous index. Returns 0 on success. */
static int build_index_interactive(void) {
    static const char *const cats[7] = {
        "new", "apps", "games", "emulators", "dev",
        "multiman-themes", "multiman-plugins"
    };
    int bn = 0, partial = 0, c, page;
    if (ensure_net() != 0) return -1;
    boot_cp("index: crawl begin");
    for (c = 0; c < 7; c++) {
        for (page = 1; page <= 15; page++) {
            char url[768];
            long code = 0;
            int rc, n, i;
            if (strcmp(cats[c], "new") == 0) {
                if (page > 1) snprintf(url, sizeof(url), BS_STORE_HOST "/ps3/new/?page=%d", page);
                else snprintf(url, sizeof(url), BS_STORE_HOST "/ps3/new/");
            } else {
                bs_url_category(url, sizeof(url), cats[c], page, BS_SORT_NEW);
            }
            draw_crawl_progress(cats[c], page, bn);
            display_present();
            if ((read_pad_mask() & B_CIRCLE) || runtime_exit_requested()) {
                boot_cp("index: crawl cancelled at %s page %d", cats[c], page);
                g_pad_prev = read_pad_mask();
                set_msg("Index reading cancelled - the previous index was kept.");
                return -1;
            }
            rc = bs_net_fetch(url, g_html, HTML_CAP, &code);
            if (rc != 0) {
                boot_cp("index: crawl transport error %s", url);
                set_msg("Couldn't reach the store - check the connection and try again.");
                return -1;
            }
            if (code == 403) {
                boot_cp("index: crawl got 403");
                set_msg("The store refused the request (403). Brewology's bot filter may be blocking the console.");
                return -1;
            }
            if (code != 200) {
                boot_cp("index: crawl HTTP %ld", code);
                set_msg("The store answered HTTP %ld - try again in a moment.", code);
                return -1;
            }
            n = bs_parse_list(g_html, g_crawl_rows, BS_MAX_ROWS);
            for (i = 0; i < n; i++) {
                if (bs_index_find(g_index_build, bn, g_crawl_rows[i].slug) >= 0)
                    continue;
                if (bn >= BS_INDEX_MAX) { partial = 1; break; }
                g_index_build[bn++] = g_crawl_rows[i];
            }
            if (!bs_list_has_next(g_html, page)) break;
            if (page == 15) partial = 1;
        }
    }
    {
        BsRow *tmp = g_index;
        g_index = g_index_build;
        g_index_build = tmp;
    }
    g_index_count = bn;
    g_index_loaded = 1;
    g_index_stamp = (long)time(NULL);
    if (bs_index_save(BS_INDEX_PATH, g_index, bn, g_index_stamp) != 0)
        boot_cp("index: cache save failed");
    rebuild_slug_map();
    boot_cp("index: built %d rows%s", bn, partial ? " (partial)" : "");
    if (partial) set_msg("The store index hit its size cap and is partial.");
    return 0;
}

/* ---------- updates classification ---------- */

static void classify_updates(void) {
    int i, n = 0, n_rest = 0;
    ensure_scan();
    bs_updates_classify(g_inst, g_inst_count, g_index, g_index_count,
                        g_pins, g_pin_count, g_upd);
    rebuild_slug_map();
    g_upd_n_update = 0;
    g_upd_n_tier3 = 0;
    for (i = 0; i < g_inst_count; i++) {
        if (g_upd[i].cls == BS_CLS_UPDATE) g_upd_n_update++;
        else if (g_upd[i].tier == 3) g_upd_n_tier3++;
        else n_rest++;
    }
    if (g_upd_n_update > 0) {
        g_upd_disp[n].kind = 0; g_upd_disp[n].inst = -1; n++;
        for (i = 0; i < g_inst_count; i++)
            if (g_upd[i].cls == BS_CLS_UPDATE) {
                g_upd_disp[n].kind = 1; g_upd_disp[n].inst = i; n++;
            }
    }
    if (g_upd_n_tier3 > 0) {
        g_upd_disp[n].kind = 0; g_upd_disp[n].inst = -2; n++;
        for (i = 0; i < g_inst_count; i++)
            if (g_upd[i].tier == 3 && g_upd[i].cls != BS_CLS_UPDATE) {
                g_upd_disp[n].kind = 1; g_upd_disp[n].inst = i; n++;
            }
    }
    if (n_rest > 0) {
        g_upd_disp[n].kind = 0; g_upd_disp[n].inst = -3; n++;
        for (i = 0; i < g_inst_count; i++)
            if (g_upd[i].cls != BS_CLS_UPDATE && g_upd[i].tier != 3) {
                g_upd_disp[n].kind = 1; g_upd_disp[n].inst = i; n++;
            }
    }
    g_upd_disp_count = n;
    if (g_upd_sel >= n) g_upd_sel = n - 1;
    if (g_upd_sel < 0) g_upd_sel = 0;
    boot_cp("updates: %d apps, %d updates, %d possible, %d other",
            g_inst_count, g_upd_n_update, g_upd_n_tier3, n_rest);
}

static void open_updates(void) {
    ensure_scan();
    if (!g_index_loaded) build_index_interactive();
    classify_updates();
    g_upd_sel = 0;
    g_upd_top = 0;
    g_msg[0] = 0;
    if (!g_index_loaded)
        set_msg("No store index yet - press Triangle to read the store index.");
    g_scr = SCR_UPDATES;
}

/* ---------- detail ---------- */

static void wrap_desc(void) {
    int len = (int)strlen(g_desc_disp);
    int i = 0, lines = 0;
    while (i < len && lines < MAX_DESC_LINES) {
        int j, end = -1, last_space = -1;
        if (g_desc_disp[i] == '\n') { i++; continue; }
        for (j = i; j < len && j - i < DESC_WRAP; j++) {
            if (g_desc_disp[j] == '\n') { end = j; break; }
            if (g_desc_disp[j] == ' ') last_space = j;
        }
        if (end < 0)
            end = (j >= len) ? len : (last_space > i ? last_space : j);
        g_line_off[lines] = i;
        g_line_len[lines] = end - i;
        lines++;
        i = end;
        if (i < len && (g_desc_disp[i] == ' ' || g_desc_disp[i] == '\n')) i++;
    }
    g_line_count = lines;
    g_desc_top = 0;
}

static void shot_reset(void) {
    if (g_shot_surf) {
        SDL_FreeSurface(g_shot_surf);
        g_shot_surf = NULL;
    }
    g_shot_state = 0;
    g_shot_idx = 0;
}

static int open_detail(const char *slug) {
    char url[512];
    long code;
    bs_url_detail(url, sizeof(url), slug);
    code = fetch_page(url, "Loading app...");
    if (code < 0) return -1;
    if (bs_parse_detail(g_html, g_detail) != 0) {
        boot_cp("detail: parse failed for %s", slug);
        set_msg("Couldn't read that app's page - the store format may have changed.");
        return -1;
    }
    snprintf(g_detail_slug, sizeof(g_detail_slug), "%s", slug);
    bs_to_display(g_detail->desc, g_desc_disp, sizeof(g_desc_disp));
    wrap_desc();
    ensure_scan(); /* badges + port panel presence checks */
    g_detail_mode = 0;
    shot_reset();
    boot_cp("detail: %s v%s by %s, %s, sha %.8s, %d shots",
            g_detail->name, g_detail->version, g_detail->author,
            g_detail->size_text, g_detail->sha256, g_detail->shot_count);
    g_msg[0] = 0;
    g_scr = SCR_DETAIL;
    return 0;
}

/* ---------- downloads: background engine (v1.03) ----------
 * v1.02's downloads were modal: the app sat on a progress screen
 * while the engine ran. v1.03 runs the step-driven session
 * engine (net.c) once per frame from the main loop instead, so a
 * download keeps going while Rich browses lists, reads details
 * or checks his packages. It is deliberately NOT an OS thread:
 * every step runs on the main thread, the progress snapshot is
 * written only inside a step, and no other code touches the
 * session - there is no shared state to guard. (Blocking calls
 * like a page fetch pause the transfer for their duration; it
 * resumes by itself on the next frame.)
 *
 * One transfer runs at a time. A direct download (X on a detail
 * page or the Updates page) and the queue both go through
 * bg_start; the queue batch advances itself as items finish.
 * Circle on the queue screen no longer cancels anything - the
 * batch keeps running in the background; cancelling lives on
 * the queue screen (X on the working item) and keeps the .part,
 * exactly like the modal cancel did. */

typedef struct {
    const BsDetail *det;
    const char *ctx;        /* "Queue item 2 of 5", or NULL */
    long long done, total;
    long long base;         /* bytes already on disk at first tick */
    int base_set;
    Uint32 start_ms, last_ms;
    long long last_done;
    double speed;           /* EMA bytes/sec */
    double shown_rate;      /* display rate (EMA, floored by the
                               whole-transfer average for 2 s) */
} DlUi;

/* Progress snapshot writer: the v1.02 dl_progress math, minus
 * the drawing and pad polling (input belongs to the frame loop
 * now). Runs only inside bs_dl_step, on the main thread. */
static int bg_progress(void *ctx, long long done, long long total) {
    DlUi *d = (DlUi *)ctx;
    Uint32 now = SDL_GetTicks();
    d->done = done;
    d->total = total;
    if (!d->base_set) {
        d->base_set = 1;
        d->base = done;         /* a resumed .part's head start */
        d->last_done = done;
        d->last_ms = now;
    }
    if (now - d->last_ms >= 100) {
        Uint32 dt = now - d->last_ms;
        if (dt > 0) {
            double inst = (double)(done - d->last_done) * 1000.0 / (double)dt;
            if (inst < 0) inst = 0;
            /* EMA, alpha 0.25; the first sample seeds it. */
            d->speed = (d->speed <= 0.0) ? inst
                       : d->speed * 0.75 + inst * 0.25;
            /* For the first 2 s the EMA can read low (or the
             * resume head start can make it read silly); floor
             * the shown rate at the whole-transfer average. ETA
             * itself uses remaining bytes, so a resumed download
             * still gets an honest countdown. */
            {
                Uint32 el = now - d->start_ms;
                double avg = el > 0
                    ? (double)(done - d->base) * 1000.0 / (double)el
                    : 0.0;
                d->shown_rate = (el < 2000 && avg > d->speed)
                                ? avg : d->speed;
            }
        }
        d->last_ms = now;
        d->last_done = done;
    }
    return 0;   /* cancellation goes through bs_dl_cancel */
}

/* Build the on-disk names for a download: sanitized filename
 * (with .pkg), the .part path and the final path. -1 if a path
 * would overflow. Shared by the download path and the packages
 * screen's queue cross-reference. */
static int make_pkg_paths(const BsDetail *det, char *fname, size_t fcap,
                          char *part, size_t pcap,
                          char *finalp, size_t fncap) {
    size_t n;
    bs_sanitize_filename(det->filename[0] ? det->filename : "download.pkg",
                         fname, fcap);
    n = strlen(fname);
    if (n < 4 || strcasecmp(fname + n - 4, ".pkg") != 0) {
        if (n + 5 < fcap) strcat(fname, ".pkg");
    }
    if (part && snprintf(part, pcap, "%s/%s.part", BS_PACKAGES_DIR, fname)
            >= (int)pcap)
        return -1;
    if (finalp && snprintf(finalp, fncap, "%s/%s", BS_PACKAGES_DIR, fname)
            >= (int)fncap)
        return -1;
    return 0;
}

/* The port-awareness note for a downloaded port (plan 9.1):
 * what data it still needs and where the data goes, plus the
 * PortInstaller pointer when that app is installed. */
static void port_note_for(const char *slug, char *out, size_t cap) {
    const BsPortInfo *pi = bs_port_lookup(slug);
    const char *data, *u;
    if (!pi || pi->game_count == 0) { if (cap) out[0] = 0; return; }
    data = pi->games[0].data;
    u = strstr(data, "USRDIR/");
    if (u) {
        /* keep the note to the need + the folder */
        char head[256];
        size_t hn = (size_t)(u - data) + strlen("USRDIR/");
        if (hn >= sizeof(head)) hn = sizeof(head) - 1;
        memcpy(head, data, hn);
        head[hn] = 0;
        snprintf(out, cap, "It still needs your game data: %s", head);
    } else {
        snprintf(out, cap, "It still needs your game data: %s", data);
    }
    if (bs_dir_exists(BS_PORTINSTALLER_DIR)) {
        size_t used = strlen(out);
        snprintf(out + used, cap - used,
                 " PortInstaller is installed - it can copy the data for you.");
    }
}

#define DL_HASH_FAIL (-100)     /* downloaded fine, hash disagreed */

typedef struct {
    int active;
    int batch;              /* advancing through the queue */
    int queue_idx;          /* queue item in flight, or -1 */
    int http_retried;       /* stale-URL refresh already tried */
    int batch_k, batch_n;   /* position inside a batch run */
    int batch_ok, batch_failed;
    BsDlSession *sess;
    BsDetail *det;          /* heap copy: the screens reuse
                               g_detail/g_scratch while this runs */
    char slug[96];
    char fname[224], part[1024], finalp[1024];
    char ctxbuf[96];
    DlUi ui;
} BgDl;
static BgDl g_bg;

static void queue_save_now(void);
static void bg_terminal(int rc, const char *sha);
static int bg_start_next_queue(void);

/* Start a background download. queue_idx >= 0 ties it to that
 * queue item (marked ACTIVE and saved); batch != 0 means the
 * queue batch advances when this item lands. Returns 0 when the
 * transfer started (or was handed to the terminal path), -1 when
 * another download is already running. */
static int bg_start_internal(const BsDetail *det, const char *slug,
                             int queue_idx, int batch, int retried) {
    char dispname[128];
    int rc;
    if (g_bg.active) {
        bs_to_display(g_bg.det->name, dispname, sizeof(dispname));
        set_msg("Already downloading %s in the background - Triangle queues more; the queue screen can cancel it.",
                dispname);
        return -1;
    }
    bs_to_display(det->name, dispname, sizeof(dispname));
    boot_cp("download: start registered for %s", det->name);
    if (!det->dl_url[0]) {
        set_msg("This app's page has no downloadable PKG.");
        return BS_DL_ERR_HTTP;
    }
    if (ensure_net() != 0) return BS_DL_ERR_TRANSPORT;
    if (make_pkg_paths(det, g_bg.fname, sizeof(g_bg.fname),
                       g_bg.part, sizeof(g_bg.part),
                       g_bg.finalp, sizeof(g_bg.finalp)) != 0) {
        set_msg("Download path too long.");
        return BS_DL_ERR_IO;
    }
    boot_cp("download: filename ok %s", g_bg.fname);
    boot_cp("download: paths ok part=%s", g_bg.part);
    mkdir(BS_PACKAGES_DIR, 0777); /* normally exists; harmless if so */
    boot_cp("download: mkdir ok");
    *g_bg.det = *det;
    snprintf(g_bg.slug, sizeof(g_bg.slug), "%s", slug ? slug : "");
    g_bg.queue_idx = queue_idx;
    g_bg.batch = batch;
    g_bg.http_retried = retried;
    memset(&g_bg.ui, 0, sizeof(g_bg.ui));
    g_bg.ui.det = g_bg.det;
    if (queue_idx >= 0 && batch) {
        g_bg.batch_k++;
        snprintf(g_bg.ctxbuf, sizeof(g_bg.ctxbuf), "Queue item %d of %d",
                 g_bg.batch_k, g_bg.batch_n);
        g_bg.ui.ctx = g_bg.ctxbuf;
    } else if (queue_idx >= 0) {
        snprintf(g_bg.ctxbuf, sizeof(g_bg.ctxbuf), "Queue item");
        g_bg.ui.ctx = g_bg.ctxbuf;
    } else {
        g_bg.ui.ctx = NULL;
    }
    g_bg.ui.start_ms = g_bg.ui.last_ms = SDL_GetTicks();
    g_bg.active = 1;
    if (queue_idx >= 0) {
        g_queue[queue_idx].state = Q_ACTIVE;
        queue_save_now();
    }
    toast_show("Download started", "%s", dispname);
    boot_cp("download: begin %s -> %s (store size label '%s' is "
            "display only; the size check uses the response "
            "content-length)", g_bg.det->dl_url, g_bg.part,
            g_bg.det->size_text);
    rc = bs_dl_begin(g_bg.det->dl_url, g_bg.part, bg_progress,
                     &g_bg.ui, &g_bg.sess);
    if (rc != BS_DL_OK) {
        g_bg.sess = NULL;
        bg_terminal(rc, NULL);
    }
    return 0;
}

static int bg_start(const BsDetail *det, const char *slug,
                    int queue_idx, int batch) {
    return bg_start_internal(det, slug, queue_idx, batch, 0);
}

/* After an item lands, a batch moves on to the next waiting
 * item; returns 1 when one was started. */
static int bg_start_next_queue(void) {
    int i;
    for (i = 0; i < g_queue_count; i++) {
        if (g_queue[i].state == Q_QUEUED
            || g_queue[i].state == Q_INTERRUPTED) {
            bg_start(&g_queue[i].det, g_queue[i].slug, i, 1);
            return 1;
        }
    }
    return 0;
}

static void bg_batch_end_msg(void) {
    set_msg("Queue finished: %d downloaded, %d failed.",
            g_bg.batch_ok, g_bg.batch_failed);
}

/* Terminal path for every background download: the v1.02
 * download_one outcomes (hash check, rename into place, toasts,
 * queue state, stale-URL refresh, batch advance), run from the
 * frame loop when the session finishes. */
static void bg_terminal(int rc, const char *sha) {
    const BsDetail *det = g_bg.det;
    int queue_idx = g_bg.queue_idx;
    int batch = g_bg.batch;
    char dispname[128], fname[224];
    bs_to_display(det->name, dispname, sizeof(dispname));
    snprintf(fname, sizeof(fname), "%s", g_bg.fname);
    g_bg.active = 0;
    g_bg.sess = NULL;
    boot_cp("download: engine returned rc=%d", rc);
    if (rc == BS_DL_CANCELLED) {
        boot_cp("download: cancelled at %lld bytes", g_bg.ui.done);
        if (queue_idx >= 0) {
            g_queue[queue_idx].state = Q_QUEUED; /* .part resumes */
            queue_save_now();
        }
        g_bg.batch = 0;
        set_msg("Download cancelled. The partial file stays as .part and will resume next time.");
        return;
    }
    if (rc == BS_DL_ERR_HTTP && queue_idx >= 0 && !g_bg.http_retried) {
        /* A queued /dl/ link can go stale: refresh the detail by
         * slug once and retry with the fresh URL + hash. */
        boot_cp("queue: HTTP fail for %s, refreshing detail", g_bg.slug);
        if (fetch_detail_for(g_bg.slug) == 0) {
            g_queue[queue_idx].det = *g_scratch;
            queue_save_now();
            bg_start_internal(&g_queue[queue_idx].det, g_bg.slug,
                              queue_idx, batch, 1);
            return;
        }
    }
    if (rc != BS_DL_OK) {
        boot_cp("download: failed rc=%d", rc);
        if (rc == BS_DL_ERR_SIZE || rc == BS_DL_ERR_RANGE)
            remove(g_bg.part);
        set_msg("Download failed (%s).",
                rc == BS_DL_ERR_HTTP ? "HTTP error" :
                rc == BS_DL_ERR_SIZE ? "size mismatch - partial deleted" :
                rc == BS_DL_ERR_IO ? "write error - is the HDD full?" :
                "network error");
        toast_show("Download failed", "%s - %s", dispname,
                   rc == BS_DL_ERR_HTTP ? "HTTP error" :
                   rc == BS_DL_ERR_SIZE ? "size mismatch" :
                   rc == BS_DL_ERR_IO ? "write error" :
                   "network error");
        if (queue_idx >= 0) {
            g_queue[queue_idx].state = Q_FAILED;
            g_queue[queue_idx].last_rc = rc;
            queue_save_now();
        }
        if (batch) {
            g_bg.batch_failed++;
            if (!bg_start_next_queue()) { g_bg.batch = 0; bg_batch_end_msg(); }
        }
        return;
    }
    if (det->sha256[0] && sha && strcasecmp(sha, det->sha256) != 0) {
        remove(g_bg.part);
        boot_cp("download: HASH MISMATCH expected %s got %s",
                det->sha256, sha);
        set_msg("Hash mismatch - the download was deleted for safety.");
        toast_show("Download failed", "%s - hash mismatch, deleted",
                   dispname);
        if (queue_idx >= 0) {
            g_queue[queue_idx].state = Q_FAILED;
            g_queue[queue_idx].last_rc = DL_HASH_FAIL;
            queue_save_now();
        }
        if (batch) {
            g_bg.batch_failed++;
            if (!bg_start_next_queue()) { g_bg.batch = 0; bg_batch_end_msg(); }
        }
        return;
    }
    remove(g_bg.finalp);
    if (rename(g_bg.part, g_bg.finalp) != 0) {
        boot_cp("download: rename to %s failed", g_bg.finalp);
        set_msg("Downloaded and verified, but moving it into place failed.");
        if (queue_idx >= 0) {
            g_queue[queue_idx].state = Q_FAILED;
            g_queue[queue_idx].last_rc = BS_DL_ERR_IO;
            queue_save_now();
        }
        if (batch) {
            g_bg.batch_failed++;
            if (!bg_start_next_queue()) { g_bg.batch = 0; bg_batch_end_msg(); }
        }
        return;
    }
    boot_cp("download: OK %s (sha verified: %s)", g_bg.finalp,
            det->sha256[0] ? "yes" : "no hash published");
    if (det->sha256[0])
        toast_show("Download complete", "%s - SHA-256 verified", dispname);
    else
        toast_show("Download complete", "%s", dispname);
    {
        char note[384];
        port_note_for(g_bg.slug, note, sizeof(note));
        if (note[0])
            set_msg("Saved %s to /dev_hdd0/packages. %s", fname, note);
        else
            set_msg("Saved %s to /dev_hdd0/packages - install it from Package Manager.", fname);
    }
    if (queue_idx >= 0) {
        g_queue[queue_idx].state = Q_DONE;
        g_queue[queue_idx].last_rc = 0;
        queue_save_now();
    }
    dl_done_add(g_bg.slug);
    if (batch) {
        g_bg.batch_ok++;
        if (!bg_start_next_queue()) { g_bg.batch = 0; bg_batch_end_msg(); }
    }
}

/* One frame of background work, called from the main loop (and
 * the OSK branch) before input handling. */
static void bg_step_frame(void) {
    char sha[65];
    int rc;
    if (!g_bg.active || !g_bg.sess) return;
    if (bs_dl_step(g_bg.sess, 25) != 0) return;
    rc = bs_dl_result(g_bg.sess, sha);
    bs_dl_free(g_bg.sess);
    g_bg.sess = NULL;
    bg_terminal(rc, sha);
}

/* Cancel the in-flight download (queue screen X on the working
 * item). The terminal path runs immediately, so the queue state
 * on screen is already final when this returns. */
static void bg_cancel_current(void) {
    if (!g_bg.active || !g_bg.sess) return;
    bs_dl_cancel(g_bg.sess);
    bg_step_frame();
}

/* Start the whole queue as a background batch. */
static void bg_start_batch(void) {
    int i, total = 0;
    if (g_bg.active) {
        set_msg("A download is already running in the background.");
        return;
    }
    for (i = 0; i < g_queue_count; i++)
        if (g_queue[i].state == Q_QUEUED
            || g_queue[i].state == Q_INTERRUPTED)
            total++;
    if (total == 0) {
        set_msg("Nothing waiting in the queue.");
        return;
    }
    g_bg.batch_n = total;
    g_bg.batch_k = 0;
    g_bg.batch_ok = 0;
    g_bg.batch_failed = 0;
    if (bg_start_next_queue())
        set_msg("Downloading the queue in the background - keep browsing.");
}

/* App exit with a download in flight: cancel it; a queued item
 * goes back to QUEUED (its .part resumes next time). */
static void bg_shutdown(void) {
    if (!g_bg.active) return;
    if (g_bg.sess) {
        bs_dl_cancel(g_bg.sess);
        bs_dl_free(g_bg.sess);
        g_bg.sess = NULL;
    }
    if (g_bg.queue_idx >= 0)
        g_queue[g_bg.queue_idx].state = Q_QUEUED;
    g_bg.active = 0;
    g_bg.batch = 0;
    boot_cp("download: exit mid-download - .part kept for resume");
}

static void do_download(void) {
    bg_start(g_detail, g_detail_slug, -1, 0);
}

/* ---------- queue ---------- */

static void queue_save_now(void) {
    if (bs_queue_save(BS_QUEUE_PATH, g_queue, g_queue_count) != 0)
        boot_cp("queue: save failed");
}

/* Add the open detail (or a fetched one) to the queue, with the
 * plan's toasts. Shared by the detail screen and Updates. */
static void queue_add_detail(const BsDetail *det, const char *slug) {
    char dispname[128];
    int rc;
    bs_to_display(det->name, dispname, sizeof(dispname));
    rc = bs_queue_add(g_queue, &g_queue_count, det, slug);
    if (rc == 0) {
        queue_save_now();
        toast_show("Queued", "%s", dispname);
        boot_cp("queue: added %s (%s)", det->name, slug);
    } else if (rc == -2) {
        toast_show("Already in the queue", "%s", dispname);
    } else {
        toast_show("Queue is full (32)", "%s", dispname);
    }
}

/* ---------- drawing ---------- */

static void draw_header(const char *crumb) {
    int tx = 24, i, waiting = 0;
    char line[128];
    ui_rect(g_screen, 0, 0, 1280, 720, COL_PAGE);
    ui_rect(g_screen, 0, 0, 1280, 56, COL_HEAD);
    ui_rect(g_screen, 0, 56, 1280, 2, COL_LINE);
    if (g_logo) {
        int lw = g_logo->w, lh = g_logo->h;
        SDL_Rect dst;
        if (lw > 300) { lh = lh * 300 / lw; lw = 300; }
        if (lh > 44) { lw = lw * 44 / lh; lh = 44; }
        dst.x = 24; dst.y = (56 - lh) / 2; dst.w = lw; dst.h = lh;
        SDL_BlitScaled(g_logo, NULL, g_screen, &dst);
        tx = 24 + lw + 18;
    }
    snprintf(line, sizeof(line), "Brewology PS3 Store - %s", crumb);
    ui_text(g_screen, tx, 14, 24, COL_INK, line);
    snprintf(line, sizeof(line), "v%s by Richard (Saber)", BS_VERSION);
    ui_text(g_screen, 1010, 6, 16, COL_MUTE, line);
    for (i = 0; i < g_queue_count; i++)
        if (g_queue[i].state == Q_QUEUED || g_queue[i].state == Q_INTERRUPTED)
            waiting++;
    if (waiting > 0) {
        snprintf(line, sizeof(line), "Queue: %d waiting", waiting);
        ui_text(g_screen, 1010, 28, 16, COL_LINK, line);
    }
}

static void draw_footer_hints(const char *hints) {
    if (g_msg[0]) {
        char msg[256];
        snprintf(msg, sizeof(msg), "%s", g_msg);
        if (strlen(msg) > 118) { msg[115] = '.'; msg[116] = '.'; msg[117] = '.'; msg[118] = 0; }
        ui_rect(g_screen, 0, 632, 1280, 30, COL_HEAD);
        ui_text(g_screen, 24, 638, 18, COL_HOT, msg);
    }
    ui_rect(g_screen, 0, 664, 1280, 56, COL_HEAD);
    ui_rect(g_screen, 0, 664, 1280, 2, COL_LINE);
    ui_text(g_screen, 24, 682, 18, COL_MUTE, hints);
}

static void draw_loading(const char *what) {
    draw_header("Loading");
    ui_text(g_screen, 64, 320, 26, COL_INK, "Loading...");
    if (what && what[0]) ui_text(g_screen, 64, 356, 18, COL_MUTE, what);
    draw_footer_hints("Talking to store.brewology.com");
}

static void draw_home(void) {
    int i;
    char line[256];
    draw_header("Home");
    ui_text(g_screen, 64, 84, 30, COL_INK, "What do you want to browse?");
    ui_text(g_screen, 64, 124, 18, COL_MUTE,
            "Downloads land in /dev_hdd0/packages, SHA-256 verified against the store.");
    for (i = 0; i < HOME_VISIBLE; i++) {
        int idx = g_home_top + i;
        int y = 164 + i * 52;
        const HomeItem *it;
        if (idx >= HOME_COUNT) break;
        it = &g_home[idx];
        if (idx == g_home_sel) {
            ui_rect(g_screen, 48, y - 6, 1184, 46, COL_WHITE);
            ui_rect(g_screen, 48, y - 6, 4, 46, COL_HOT);
        }
        if (it->kind == 6) {
            int waiting = 0, q;
            for (q = 0; q < g_queue_count; q++)
                if (g_queue[q].state == Q_QUEUED || g_queue[q].state == Q_INTERRUPTED)
                    waiting++;
            snprintf(line, sizeof(line), "Download queue (%d waiting)", waiting);
        } else if (it->kind == 4) {
            snprintf(line, sizeof(line), "Favorites (%d)", g_fav_count);
        } else {
            snprintf(line, sizeof(line), "%s", it->label);
        }
        ui_text(g_screen, 72, y, 24, idx == g_home_sel ? COL_HOT : COL_LINK, line);
    }
    snprintf(line, sizeof(line),
             "X: open - list sort: %s (SELECT changes it in a list) - START+SELECT held: exit",
             sort_label(g_sort));
    draw_footer_hints(line);
}

/* One list row's right-hand info: version, download count,
 * installed badge. */
static void row_info(const BsRow *r, char *out, size_t cap) {
    const BsSlugInst *b = badge_for(r->slug);
    out[0] = 0;
    if (r->version[0])
        snprintf(out, cap, "v%s", r->version);
    if (r->downloads[0]) {
        size_t u = strlen(out);
        snprintf(out + u, cap - u, "%s%s downloads",
                 u ? "  -  " : "", r->downloads);
    }
    if (b) {
        size_t u = strlen(out);
        if (b->app_ver[0])
            snprintf(out + u, cap - u, "%s[installed v%s]",
                     u ? "  " : "", b->app_ver);
        else
            snprintf(out + u, cap - u, "%s[installed]", u ? "  " : "");
    }
    if (strlen(out) > 54) { out[51] = '.'; out[52] = '.'; out[53] = '.'; out[54] = 0; }
}

static void draw_list(void) {
    int i;
    char line[320], disp[256], info[128];
    draw_header(g_list_title);
    if (g_pin_target_tid[0]) {
        char tn[160];
        bs_to_display(g_pin_target_name, tn, sizeof(tn));
        snprintf(line, sizeof(line),
                 "Pick the store match for \"%s\" - X pins it, Circle cancels",
                 tn);
        ui_rect(g_screen, 48, 66, 1184, 30, COL_WHITE);
        ui_text(g_screen, 64, 71, 18, COL_HOT, line);
    }
    if (g_list_kind <= 1) {
        snprintf(line, sizeof(line), "%s - page %d%s - sorted: %s",
                 g_list_title, g_page, g_has_next ? "+" : "",
                 sort_label(g_sort));
    } else {
        snprintf(line, sizeof(line), "%s - %d apps", g_list_title, g_row_count);
    }
    ui_text(g_screen, 64, 76 + (g_pin_target_tid[0] ? 34 : 0), 22, COL_INK, line);
    for (i = 0; i < ROWS_VISIBLE; i++) {
        int idx = g_list_top + i;
        int y = 118 + (g_pin_target_tid[0] ? 34 : 0) + i * 64;
        const BsRow *r;
        int is_new = 0;
        if (idx >= g_row_count) break;
        r = &g_rows[idx];
        if (idx == g_list_sel) {
            ui_rect(g_screen, 48, y - 4, 1184, 58, COL_WHITE);
            ui_rect(g_screen, 48, y - 4, 4, 58, COL_HOT);
        }
        if (g_list_kind == 0 && strcmp(g_list_slug, "new") == 0
            && g_last_visit_key > 0) {
            int key = 0;
            if (bs_date_key(r->date, &key) && key > g_last_visit_key)
                is_new = 1;
        }
        bs_to_display(r->name, disp, sizeof(disp));
        if (strlen(disp) > 52) { disp[52] = '.'; disp[53] = '.'; disp[54] = '.'; disp[55] = 0; }
        if (is_new) {
            ui_rect(g_screen, 66, y + 2, 52, 22, COL_HOT);
            ui_text(g_screen, 74, y + 4, 16, COL_WHITE, "NEW");
            ui_text(g_screen, 130, y, 22, idx == g_list_sel ? COL_HOT : COL_LINK, disp);
        } else {
            ui_text(g_screen, 66, y, 22, idx == g_list_sel ? COL_HOT : COL_LINK, disp);
        }
        row_info(r, info, sizeof(info));
        ui_text(g_screen, 760, y + 2, 18, COL_MUTE, info);
        snprintf(line, sizeof(line), "by %s", r->author);
        bs_to_display(line, disp, sizeof(disp));
        if (strlen(disp) > 60) { disp[60] = '.'; disp[61] = '.'; disp[62] = '.'; disp[63] = 0; }
        ui_text(g_screen, 66, y + 32, 16, COL_FAINT, disp);
        if (r->date[0]) {
            char dd[64];
            bs_to_display(r->date, dd, sizeof(dd));
            ui_text(g_screen, 760, y + 32, 16, COL_FAINT, dd);
        }
    }
    if (g_row_count == 0)
        ui_text(g_screen, 64, 200, 22, COL_MUTE, "This list is empty.");
    if (g_list_kind == 2)
        draw_footer_hints("X: open - Square: remove favorite - SELECT: sort A-Z / as added - Circle: back");
    else if (g_list_kind == 3)
        draw_footer_hints("X: open - Square: favorite - SELECT: sort - Circle: back");
    else
        draw_footer_hints("X: open - Square: favorite - L1/R1: page - SELECT: sort - Circle: back");
}

static int detail_port_panel_h(void) {
    const BsPortInfo *pi = bs_port_lookup(g_detail_slug);
    if (!pi || pi->game_count == 0) return 0;
    return 52 + 20 * (pi->game_count < 3 ? pi->game_count : 3)
           + (pi->game_count > 3 ? 20 : 0)
           + (bs_dir_exists(BS_PORTINSTALLER_DIR) ? 22 : 0);
}

static void draw_detail_desc(void) {
    char line[512], disp[256];
    const BsPortInfo *pi;
    const BsSlugInst *b;
    int y, panel_h, desc_y, visible, i;
    bs_to_display(g_detail->name, disp, sizeof(disp));
    if (strlen(disp) > 56) { disp[56] = '.'; disp[57] = '.'; disp[58] = '.'; disp[59] = 0; }
    ui_text(g_screen, 64, 76, 30, COL_INK, disp);
    if (bs_favs_find(g_favs, g_fav_count, g_detail_slug) >= 0)
        ui_text(g_screen, 1090, 84, 18, COL_HOT, "* FAVORITE");
    snprintf(line, sizeof(line), "v%s by %s", g_detail->version,
             g_detail->author);
    bs_to_display(line, disp, sizeof(disp));
    ui_text(g_screen, 64, 116, 20, COL_MUTE, disp);
    line[0] = 0;
    if (g_detail->downloads_text[0])
        snprintf(line, sizeof(line), "%s", g_detail->downloads_text);
    b = badge_for(g_detail_slug);
    if (b) {
        size_t u = strlen(line);
        snprintf(line + u, sizeof(line) - u, "%sInstalled: v%s",
                 u ? "  -  " : "", b->app_ver[0] ? b->app_ver : "?");
    }
    if (g_detail->date[0]) {
        size_t u = strlen(line);
        snprintf(line + u, sizeof(line) - u, "%s%s",
                 u ? "  -  " : "", g_detail->date);
    }
    if (line[0]) ui_text(g_screen, 64, 142, 18, COL_FAINT, line);
    y = 170;
    panel_h = detail_port_panel_h();
    pi = bs_port_lookup(g_detail_slug);
    if (panel_h > 0 && pi) {
        int gy = y + 8, gi;
        ui_rect(g_screen, 64, y, 1152, panel_h, COL_WHITE);
        ui_rect(g_screen, 64, y, 1152, 2, COL_LINE);
        ui_rect(g_screen, 64, y + panel_h - 2, 1152, 2, COL_LINE);
        ui_text(g_screen, 84, gy, 20, COL_HOT,
                "This is a source port - the PKG ships no game data.");
        gy += 26;
        for (gi = 0; gi < pi->game_count && gi < 3; gi++) {
            const BsInstalledApp *ia =
                installed_by_tid(pi->games[gi].title_id);
            snprintf(line, sizeof(line), "%s needs: %s%s",
                     pi->games[gi].game, pi->games[gi].data,
                     ia ? "  (port installed)" : "");
            if (strlen(line) > 108) { line[105] = '.'; line[106] = '.'; line[107] = '.'; line[108] = 0; }
            ui_text(g_screen, 84, gy, 16, COL_INK, line);
            gy += 20;
        }
        if (pi->game_count > 3) {
            snprintf(line, sizeof(line), "...and %d more games - see PortInstaller's checklist",
                     pi->game_count - 3);
            ui_text(g_screen, 84, gy, 16, COL_MUTE, line);
            gy += 20;
        }
        if (bs_dir_exists(BS_PORTINSTALLER_DIR))
            ui_text(g_screen, 84, gy + 2, 16, COL_LINK,
                    "PortInstaller is installed - it can find and copy this data for you.");
        y += panel_h + 12;
    }
    desc_y = y;
    visible = (656 - desc_y) / 24;
    if (visible < 1) visible = 1;
    for (i = 0; i < visible; i++) {
        int li = g_desc_top + i;
        char seg[DESC_WRAP + 8];
        int n;
        if (li >= g_line_count) break;
        n = g_line_len[li];
        if (n > DESC_WRAP) n = DESC_WRAP;
        memcpy(seg, g_desc_disp + g_line_off[li], (size_t)n);
        seg[n] = 0;
        ui_text(g_screen, 64, desc_y + i * 24, 18, COL_INK, seg);
    }
    if (g_line_count == 0)
        ui_text(g_screen, 64, desc_y, 18, COL_MUTE, "(no description on the store page)");
    draw_footer_hints("X: download (background) - Triangle: queue - Square: favorite - SELECT: screenshots, again: versions - START: more by this author");
}

static void draw_detail_shots(void) {
    char line[256];
    ui_text(g_screen, 64, 76, 24, COL_INK, "Screenshots");
    if (g_detail->shot_count == 0) {
        ui_text(g_screen, 64, 130, 20, COL_MUTE,
                "This app has no screenshots on the store.");
    } else {
        snprintf(line, sizeof(line), "%d of %d - from the store page",
                 g_shot_idx + 1, g_detail->shot_count);
        ui_text(g_screen, 64, 108, 18, COL_MUTE, line);
        if (g_shot_state == 2) {
            ui_text(g_screen, 64, 320, 22, COL_MUTE, "Loading screenshot...");
        } else if (g_shot_state == 1 && g_shot_surf) {
            SDL_Rect dst;
            int w = g_shot_surf->w, h = g_shot_surf->h;
            if (w > 1024) { h = h * 1024 / w; w = 1024; }
            if (h > 470) { w = w * 470 / h; h = 470; }
            dst.x = (1280 - w) / 2;
            dst.y = 140 + (470 - h) / 2;
            dst.w = w;
            dst.h = h;
            SDL_BlitScaled(g_shot_surf, NULL, g_screen, &dst);
        } else {
            ui_text(g_screen, 64, 320, 22, COL_MUTE,
                    "That screenshot could not be loaded.");
            ui_text(g_screen, 64, 350, 18, COL_FAINT,
                    "Press Triangle to try again.");
        }
    }
    draw_footer_hints("Left/Right: browse - Triangle: reload - SELECT: back to description - Circle: back");
}

static void draw_detail(void) {
    draw_header(g_detail->name[0] ? g_detail->name : "App");
    if (g_detail_mode == 1) draw_detail_shots();
    else if (g_detail_mode == 2) draw_detail_versions();
    else draw_detail_desc();
}

static const char *upd_row_note(const BsUpdResult *u, const BsInstalledApp *ia,
                                char *buf, size_t cap) {
    switch (u->cls) {
    case BS_CLS_UPDATE:
        snprintf(buf, cap, "installed v%s  ->  store v%s available",
                 ia->app_ver,
                 u->row >= 0 ? g_index[u->row].version : "?");
        break;
    case BS_CLS_UPTODATE:
        snprintf(buf, cap, "installed v%s - up to date", ia->app_ver);
        break;
    case BS_CLS_NEWER:
        snprintf(buf, cap, "installed v%s - yours is newer than the store (v%s)",
                 ia->app_ver,
                 u->row >= 0 ? g_index[u->row].version : "?");
        break;
    case BS_CLS_UNKNOWN_VER:
        snprintf(buf, cap, "installed v%s - the store's version text is unreadable",
                 ia->app_ver);
        break;
    case BS_CLS_NO_VER:
        snprintf(buf, cap, "installed - no version to compare");
        break;
    default:
        if (u->tier == 3)
            snprintf(buf, cap, "installed v%s - %d possible matches - press X to pick yours",
                     ia->app_ver, u->cand_count);
        else
            snprintf(buf, cap, "installed v%s - not in the store index - press X to find it",
                     ia->app_ver);
        break;
    }
    if (u->row >= 0 && dl_done_has(g_index[u->row].slug)) {
        size_t n = strlen(buf);
        snprintf(buf + n, cap - n, "  -  downloaded this session");
    }
    return buf;
}

static void draw_updates(void) {
    int i;
    char line[384], disp[256], note[256];
    draw_header("Updates for my apps");
    if (!g_index_loaded) {
        ui_text(g_screen, 64, 120, 24, COL_INK, "No store index yet.");
        ui_text(g_screen, 64, 160, 18, COL_MUTE,
                "The update check compares your installed apps against the whole store,");
        ui_text(g_screen, 64, 184, 18, COL_MUTE,
                "so it needs the store index first. Reading it takes a few seconds.");
        draw_footer_hints("Triangle: read the store index - Circle: back");
        return;
    }
    snprintf(line, sizeof(line),
             "%d installed apps checked - %d updates, %d possible matches",
             g_inst_count, g_upd_n_update, g_upd_n_tier3);
    ui_text(g_screen, 64, 76, 20, COL_INK, line);
    for (i = 0; i < ROWS_VISIBLE; i++) {
        int idx = g_upd_top + i;
        int y = 112 + i * 64;
        const UpdDisp *drow;
        if (idx >= g_upd_disp_count) break;
        drow = &g_upd_disp[idx];
        if (drow->kind == 0) {
            ui_rect(g_screen, 48, y + 14, 1184, 30, COL_HEAD);
            if (drow->inst == -1)
                snprintf(line, sizeof(line), "UPDATES AVAILABLE (%d)", g_upd_n_update);
            else if (drow->inst == -2)
                snprintf(line, sizeof(line), "POSSIBLE MATCHES - PICK YOURS (%d)", g_upd_n_tier3);
            else
                snprintf(line, sizeof(line), "CHECKED - NO UPDATE (%d)",
                         g_inst_count - g_upd_n_update - g_upd_n_tier3);
            ui_text(g_screen, 64, y + 19, 18,
                    drow->inst == -1 ? COL_HOT : COL_MUTE, line);
            continue;
        }
        {
            const BsInstalledApp *ia = &g_inst[drow->inst];
            const BsUpdResult *u = &g_upd[drow->inst];
            if (idx == g_upd_sel) {
                ui_rect(g_screen, 48, y - 4, 1184, 58, COL_WHITE);
                ui_rect(g_screen, 48, y - 4, 4, 58, COL_HOT);
            }
            bs_to_display(ia->title, disp, sizeof(disp));
            if (strlen(disp) > 56) { disp[56] = '.'; disp[57] = '.'; disp[58] = '.'; disp[59] = 0; }
            ui_text(g_screen, 66, y, 22,
                    idx == g_upd_sel ? COL_HOT : COL_LINK, disp);
            upd_row_note(u, ia, note, sizeof(note));
            ui_text(g_screen, 66, y + 32, 16,
                    u->cls == BS_CLS_UPDATE ? COL_HOT : COL_FAINT, note);
            ui_text(g_screen, 1010, y + 2, 16, COL_FAINT, ia->title_id);
        }
    }
    if (g_picker_active) {
        int pw = 900, ph = 90 + g_picker_count * 34, px = 190, py = 150, j;
        ui_rect(g_screen, px, py, pw, ph, COL_WHITE);
        ui_rect(g_screen, px, py, pw, 2, COL_LINE);
        ui_rect(g_screen, px, py + ph - 2, pw, 2, COL_LINE);
        ui_rect(g_screen, px, py, 2, ph, COL_LINE);
        ui_rect(g_screen, px + pw - 2, py, 2, ph, COL_LINE);
        bs_to_display(g_inst[g_picker_inst].title, disp, sizeof(disp));
        snprintf(line, sizeof(line), "Which store app is \"%s\"?", disp);
        if (strlen(line) > 78) { line[75] = '.'; line[76] = '.'; line[77] = '.'; line[78] = 0; }
        ui_text(g_screen, px + 24, py + 16, 22, COL_INK, line);
        ui_text(g_screen, px + 24, py + 46, 16, COL_MUTE,
                "Your pick is remembered - BrewStore will not guess for you.");
        for (j = 0; j < g_picker_count; j++) {
            const BsRow *r = &g_index[g_picker_cand[j]];
            int ry = py + 76 + j * 34;
            if (j == g_picker_sel)
                ui_rect(g_screen, px + 12, ry - 4, pw - 24, 30, COL_HEAD);
            bs_to_display(r->name, disp, sizeof(disp));
            snprintf(line, sizeof(line), "%s  v%s  by %s", disp,
                     r->version, r->author);
            if (strlen(line) > 82) { line[79] = '.'; line[80] = '.'; line[81] = '.'; line[82] = 0; }
            ui_text(g_screen, px + 24, ry, 18,
                    j == g_picker_sel ? COL_HOT : COL_LINK, line);
        }
    }
    draw_footer_hints("X: download / pick - Square: queue it - Triangle: refresh index - START: update all - Circle: back");
}

static void draw_queue(void) {
    int i;
    char line[384], disp[256];
    draw_header("Download queue");
    ui_text(g_screen, 64, 76, 22, COL_INK, "Download queue");
    ui_text(g_screen, 64, 104, 18, COL_MUTE,
            g_bg.active
              ? "Downloading in the background - you can leave this screen and keep browsing."
              : "Press START and the queue downloads in the background, one at a time, in order.");
    if (g_queue_count == 0) {
        ui_text(g_screen, 64, 170, 20, COL_MUTE, "The queue is empty.");
        ui_text(g_screen, 64, 200, 18, COL_FAINT,
                "Press Triangle on an app's page to add it here.");
    }
    {
        int top = 0, sel = 0;
        /* selection lives in g_list_sel while on this screen */
        sel = g_list_sel;
        if (sel >= ROWS_VISIBLE) top = sel - ROWS_VISIBLE + 1;
        for (i = 0; i < ROWS_VISIBLE; i++) {
            int idx = top + i;
            int y = 150 + i * 64;
            const BsQueueItem *it;
            const char *state;
            Uint32 scol;
            if (idx >= g_queue_count) break;
            it = &g_queue[idx];
            if (idx == sel) {
                ui_rect(g_screen, 48, y - 4, 1184, 58, COL_WHITE);
                ui_rect(g_screen, 48, y - 4, 4, 58, COL_HOT);
            }
            switch (it->state) {
            case Q_DONE: state = "DONE"; scol = COL_MUTE; break;
            case Q_FAILED: state = "FAILED"; scol = COL_HOT; break;
            case Q_ACTIVE: state = "WORKING"; scol = COL_LINK; break;
            case Q_INTERRUPTED: state = "INTERRUPTED"; scol = COL_HOT; break;
            default: state = "QUEUED"; scol = COL_LINK; break;
            }
            bs_to_display(it->det.name, disp, sizeof(disp));
            if (strlen(disp) > 52) { disp[52] = '.'; disp[53] = '.'; disp[54] = '.'; disp[55] = 0; }
            ui_text(g_screen, 66, y, 22, idx == sel ? COL_HOT : COL_LINK, disp);
            ui_text(g_screen, 980, y + 2, 18, scol, state);
            if (g_bg.active && g_bg.queue_idx == idx && g_bg.ui.total > 0)
                snprintf(line, sizeof(line), "v%s  -  %s  -  %d%%",
                         it->det.version,
                         it->det.filename[0] ? it->det.filename : "package.pkg",
                         (int)(g_bg.ui.done * 100 / g_bg.ui.total));
            else
                snprintf(line, sizeof(line), "v%s  -  %s", it->det.version,
                         it->det.filename[0] ? it->det.filename : "package.pkg");
            if (strlen(line) > 100) { line[97] = '.'; line[98] = '.'; line[99] = '.'; line[100] = 0; }
            ui_text(g_screen, 66, y + 32, 16, COL_FAINT, line);
        }
    }
    draw_footer_hints("X: download now / cancel the working one - START: download all - Triangle: remove - Square: clear finished - Circle: back");
}

static void draw_packages(void) {
    int i;
    char line[384];
    draw_header("Downloaded packages");
    snprintf(line, sizeof(line),
             "%d files in /dev_hdd0/packages - %.1f MB on the HDD",
             g_pkg_count, g_pkg_total / 1048576.0);
    ui_text(g_screen, 64, 76, 22, COL_INK, line);
    ui_text(g_screen, 64, 104, 18, COL_MUTE,
            "Package Manager installs from here. Deleting here only removes the file.");
    if (g_pkg_count == 0)
        ui_text(g_screen, 64, 170, 20, COL_MUTE, "No packages on the HDD right now.");
    for (i = 0; i < ROWS_VISIBLE; i++) {
        int idx = g_pkg_top + i;
        int y = 150 + i * 64;
        const BsPkgFile *p;
        if (idx >= g_pkg_count) break;
        p = &g_pkgs[idx];
        if (idx == g_pkg_sel) {
            ui_rect(g_screen, 48, y - 4, 1184, 58, COL_WHITE);
            ui_rect(g_screen, 48, y - 4, 4, 58, COL_HOT);
        }
        if (g_pkg_confirm == idx) {
            char nm[200];
            snprintf(nm, sizeof(nm), "%s", p->name);
            if (strlen(nm) > 44) { nm[44] = '.'; nm[45] = '.'; nm[46] = '.'; nm[47] = 0; }
            ui_text(g_screen, 66, y, 22, COL_HOT, nm);
            ui_text(g_screen, 66, y + 32, 16, COL_HOT,
                    "Press X again to delete this file - any other button cancels.");
        } else {
            char nm[256];
            snprintf(nm, sizeof(nm), "%s", p->name);
            if (strlen(nm) > 62) { nm[62] = '.'; nm[63] = '.'; nm[64] = '.'; nm[65] = 0; }
            ui_text(g_screen, 66, y, 22, idx == g_pkg_sel ? COL_HOT : COL_LINK, nm);
            snprintf(line, sizeof(line), "%.1f MB", p->size / 1048576.0);
            ui_text(g_screen, 1060, y + 2, 18, COL_MUTE, line);
            if (p->is_part)
                ui_text(g_screen, 66, y + 32, 16, COL_HOT,
                        "PARTIAL download - it resumes when you download that app again.");
            else
                ui_text(g_screen, 66, y + 32, 16, COL_FAINT,
                        "Ready for Package Manager.");
        }
    }
    draw_footer_hints("X: delete (press twice) - on a partial, X finds its app - Circle: back");
}

/* Persistent background-download indicator (v1.03): drawn over
 * every screen while a transfer runs, so Rich always knows what
 * is coming down and how far along it is. */
static void draw_bg_status(void) {
    static const char *const spin[4] = { "|", "/", "-", "\\" };
    char line[384], disp[128], eta[96];
    int pct = -1, bw;
    if (!g_bg.active) return;
    bs_to_display(g_bg.det->name, disp, sizeof(disp));
    if (strlen(disp) > 30) { disp[30] = '.'; disp[31] = '.'; disp[32] = '.'; disp[33] = 0; }
    if (g_bg.ui.total > 0) pct = (int)(g_bg.ui.done * 100 / g_bg.ui.total);
    ui_rect(g_screen, 0, 598, 1280, 32, COL_WHITE);
    ui_rect(g_screen, 0, 598, 1280, 2, COL_LINE);
    ui_rect(g_screen, 0, 628, 1280, 2, COL_LINE);
    bs_eta_text(g_bg.ui.done, g_bg.ui.total, g_bg.ui.shown_rate,
                eta, sizeof(eta));
    if (pct >= 0)
        snprintf(line, sizeof(line), "%s Downloading %s v%s - %d%%%s%s%s",
                 spin[(SDL_GetTicks() / 250) % 4], disp,
                 g_bg.det->version, pct, eta[0] ? " - " : "", eta,
                 g_bg.ui.ctx ? " - " : "");
    else
        snprintf(line, sizeof(line), "%s Downloading %s v%s - %.1f MB%s%s%s",
                 spin[(SDL_GetTicks() / 250) % 4], disp,
                 g_bg.det->version, g_bg.ui.done / 1048576.0,
                 eta[0] ? " - " : "", eta, g_bg.ui.ctx ? " - " : "");
    if (g_bg.ui.ctx) {
        size_t u = strlen(line);
        snprintf(line + u, sizeof(line) - u, "%s", g_bg.ui.ctx);
    }
    ui_text(g_screen, 24, 605, 18, COL_LINK, line);
    if (pct >= 0) {
        bw = 240 * pct / 100;
        ui_rect(g_screen, 1010, 608, 240, 12, COL_HEAD);
        if (bw > 0) ui_rect(g_screen, 1010, 608, bw, 12, COL_LINK);
    }
}

static void draw_current(void) {
    switch (g_scr) {
    case SCR_LIST: draw_list(); break;
    case SCR_DETAIL: draw_detail(); break;
    case SCR_UPDATES: draw_updates(); break;
    case SCR_QUEUE: draw_queue(); break;
    case SCR_PACKAGES: draw_packages(); break;
    case SCR_HIST: draw_hist(); break;
    default: draw_home(); break;
    }
    draw_bg_status();
    draw_toast();
}

/* Load (or reload) the current screenshot. Draws a loading
 * frame first so the wait never looks frozen. */
static void shot_kick(void) {
    if (g_shot_surf) {
        SDL_FreeSurface(g_shot_surf);
        g_shot_surf = NULL;
    }
    if (g_detail->shot_count == 0) { g_shot_state = 0; return; }
    g_shot_state = 2;
    draw_current();
    display_present();
    g_shot_surf = bs_shot_get(g_detail_slug,
                              g_detail->shots[g_shot_idx],
                              g_shot_idx, 0);
    g_shot_state = g_shot_surf ? 1 : -1;
    boot_cp("shots: %s #%d state %d", g_detail_slug, g_shot_idx,
            g_shot_state);
}

/* ---------- version history & changes (v1.03) ----------
 * SELECT on the detail page cycles description -> screenshots ->
 * versions -> description. The store's own /versions/ pages
 * publish no SHA-256 (re-verified live 2026-11-29), so history
 * comes from the app's GitHub repo (linked on its store page):
 * GitHub publishes a sha256 digest for every release asset, so
 * an older version downloads - and verifies - exactly like the
 * current one. Apps with no repo, or no verifiable .pkg asset,
 * honestly say so. */

#define GH_ROWS_VISIBLE 5
#define GH_WRAP 108

static void wrap_gh_notes(void) {
    const BsGhRelease *rel;
    int len, i = 0, lines = 0;
    g_gh_note_count = 0;
    if (g_gh_state != 1 || g_gh_sel < 0 || g_gh_sel >= g_gh_count)
        return;
    rel = &g_gh[g_gh_sel];
    bs_to_display(rel->notes, g_gh_note_disp, sizeof(g_gh_note_disp));
    len = (int)strlen(g_gh_note_disp);
    while (i < len && lines < 96) {
        int j, end = -1, last_space = -1;
        if (g_gh_note_disp[i] == '\n') { i++; continue; }
        for (j = i; j < len && j - i < GH_WRAP; j++) {
            if (g_gh_note_disp[j] == '\n') { end = j; break; }
            if (g_gh_note_disp[j] == ' ') last_space = j;
        }
        if (end < 0)
            end = (j >= len) ? len : (last_space > i ? last_space : j);
        g_gh_note_off[lines] = i;
        g_gh_note_len[lines] = end - i;
        lines++;
        i = end;
        if (i < len && (g_gh_note_disp[i] == ' '
                        || g_gh_note_disp[i] == '\n')) i++;
    }
    g_gh_note_count = lines;
}

/* Fetch (once per app) the GitHub release history for the open
 * detail page. Draws a loading frame first, like shot_kick. */
static void versions_kick(void) {
    char url[512];
    long code = 0;
    int rc;
    if (g_gh_state == 1 && strcmp(g_gh_slug, g_detail_slug) == 0) {
        wrap_gh_notes();
        return;
    }
    g_gh_state = 2;
    g_gh_count = 0;
    g_gh_sel = 0;
    g_gh_top = 0;
    g_gh_confirm = -1;
    draw_current();
    display_present();
    if (!g_detail->gh_repo[0]) {
        g_gh_state = -1;
        boot_cp("versions: %s links no github repo", g_detail_slug);
        return;
    }
    if (ensure_net() != 0) { g_gh_state = -1; return; }
    if (bs_gh_url(url, sizeof(url), g_detail->gh_repo) != 0) {
        g_gh_state = -1;
        return;
    }
    boot_cp("versions: fetch %s", url);
    rc = bs_net_fetch(url, g_html, HTML_CAP, &code);
    if (rc != 0 || code != 200) {
        g_gh_state = -1;
        set_msg("Couldn't load the version history from GitHub (HTTP %ld).",
                code);
        boot_cp("versions: fetch failed rc=%d code=%ld", rc, code);
        return;
    }
    g_gh_count = bs_gh_parse_releases(g_html, g_gh, BS_GH_MAX);
    snprintf(g_gh_slug, sizeof(g_gh_slug), "%s", g_detail_slug);
    g_gh_state = g_gh_count > 0 ? 1 : -1;
    boot_cp("versions: %s -> %d verifiable releases",
            g_detail->gh_repo, g_gh_count);
    wrap_gh_notes();
}

static int gh_is_current(const BsGhRelease *rel) {
    return rel->version[0] && g_detail->version[0]
        && bs_ver_cmp_str(rel->version, g_detail->version) == 0;
}

static void draw_detail_versions(void) {
    char line[512], disp[256];
    int i;
    ui_text(g_screen, 64, 76, 24, COL_INK, "Version history & changes");
    if (g_gh_state == 2) {
        ui_text(g_screen, 64, 130, 20, COL_MUTE,
                "Loading the release history from GitHub...");
        draw_footer_hints("SELECT: description - Circle: back");
        return;
    }
    if (g_gh_state != 1) {
        if (g_detail->gh_repo[0]) {
            snprintf(line, sizeof(line),
                     "No older releases with a verified PKG on GitHub (%s).",
                     g_detail->gh_repo);
            ui_text(g_screen, 64, 130, 20, COL_MUTE, line);
        } else {
            ui_text(g_screen, 64, 130, 20, COL_MUTE,
                    "This app's store page doesn't link a GitHub repo,");
            ui_text(g_screen, 64, 156, 20, COL_MUTE,
                    "so no verified older versions are available for it.");
        }
        ui_text(g_screen, 64, 196, 18, COL_FAINT,
                "The store's own versions page publishes no SHA-256 hashes,");
        ui_text(g_screen, 64, 220, 18, COL_FAINT,
                "and BrewStore never downloads a file it cannot verify.");
        draw_footer_hints("SELECT: description - Circle: back");
        return;
    }
    snprintf(line, sizeof(line), "From GitHub: %s - newest first",
             g_detail->gh_repo);
    bs_to_display(line, disp, sizeof(disp));
    ui_text(g_screen, 64, 108, 18, COL_MUTE, disp);
    for (i = 0; i < GH_ROWS_VISIBLE; i++) {
        int idx = g_gh_top + i;
        int y = 140 + i * 46;
        const BsGhRelease *rel;
        char sz[32];
        if (idx >= g_gh_count) break;
        rel = &g_gh[idx];
        if (idx == g_gh_sel) {
            ui_rect(g_screen, 48, y - 4, 1184, 42, COL_WHITE);
            ui_rect(g_screen, 48, y - 4, 4, 42, COL_HOT);
        }
        if (rel->size > 0) bs_format_size(rel->size, sz, sizeof(sz));
        else snprintf(sz, sizeof(sz), "?");
        if (g_gh_confirm == idx) {
            snprintf(line, sizeof(line),
                     "Press X again to download %s (older build)",
                     rel->tag);
            ui_text(g_screen, 66, y, 20, COL_HOT, line);
        } else {
            snprintf(line, sizeof(line), "%s   %s   %s   %s%s",
                     rel->tag, rel->date[0] ? rel->date : "",
                     rel->asset_name, sz,
                     gh_is_current(rel) ? "   [CURRENT]" : "");
            if (strlen(line) > 104) { line[101] = '.'; line[102] = '.'; line[103] = '.'; line[104] = 0; }
            ui_text(g_screen, 66, y, 20,
                    idx == g_gh_sel ? COL_HOT : COL_LINK, line);
        }
    }
    /* the selected release's changelog text */
    {
        const BsGhRelease *rel = &g_gh[g_gh_sel];
        int ny = 140 + GH_ROWS_VISIBLE * 46 + 12, j;
        snprintf(line, sizeof(line), "Changes in %s:", rel->tag);
        ui_text(g_screen, 64, ny, 18, COL_INK, line);
        if (g_gh_note_count == 0) {
            ui_text(g_screen, 64, ny + 26, 18, COL_FAINT,
                    "(no notes on that release)");
        }
        for (j = 0; j < g_gh_note_count && j < 6; j++) {
            char seg[GH_WRAP + 8];
            int n = g_gh_note_len[j];
            if (n > GH_WRAP) n = GH_WRAP;
            memcpy(seg, g_gh_note_disp + g_gh_note_off[j], (size_t)n);
            seg[n] = 0;
            ui_text(g_screen, 64, ny + 26 + j * 22, 18, COL_INK, seg);
        }
        if (g_gh_note_count > 6)
            ui_text(g_screen, 64, ny + 26 + 6 * 22, 18, COL_FAINT, "...");
    }
    draw_footer_hints("X: download this older version - Up/Down: pick - SELECT: description - Circle: back");
}

/* ---------- input ---------- */

static uint32_t g_btn_hold_btn;
static Uint32 g_btn_hold_since;
static int g_osk_open;
static char g_osk_buf[256];

static uint32_t pressed_edges(uint32_t mask, Uint32 now) {
    uint32_t edge = mask & ~g_pad_prev;
    /* simple auto-repeat for Up/Down only */
    uint32_t nav = mask & (B_UP | B_DOWN);
    if (nav) {
        if (nav != g_btn_hold_btn) {
            g_btn_hold_btn = nav;
            g_btn_hold_since = now;
        } else if (now - g_btn_hold_since > 380
                   && (now - g_btn_hold_since) % 90 < 20) {
            edge |= nav;
        }
    } else {
        g_btn_hold_btn = 0;
    }
    return edge;
}

static void open_search(const char *q) {
    char title[160];
    snprintf(g_query, sizeof(g_query), "%s", q);
    snprintf(title, sizeof(title), "Search: %s", q);
    open_list(1, "", title);
}

static void open_search_osk(void) {
    if (bs_osk_open(g_query) == 0) {
        g_osk_open = 1;
        runtime_osk_trace(1);
    } else {
        set_msg("Couldn't open the keyboard: %s", bs_osk_last_error());
    }
}

static void poll_search(void) {
    int r;
    bs_osk_enforce_deadline();
    r = bs_osk_poll(g_osk_buf, sizeof(g_osk_buf));
    if (r == 0) return;
    g_osk_open = 0;
    runtime_osk_trace(0);
    g_pad_prev = read_pad_mask(); /* no phantom edges from OSK-time presses */
    if (r == 1) {
        boot_cp("search: query '%s'", g_osk_buf);
        g_hist_count = bs_hist_add(g_hist, g_hist_count, g_osk_buf);
        hist_save_now();
        open_search(g_osk_buf);
    } else {
        boot_cp("search: OSK closed rc=%d (%s)", r, bs_osk_last_error());
        if (r == -2) set_msg("Keyboard closed unexpectedly: %s", bs_osk_last_error());
    }
}

static void draw_search_bg(void) {
    draw_header("Search");
    ui_rect(g_screen, 340, 280, 600, 120, COL_PANEL);
    ui_rect(g_screen, 340, 280, 600, 2, COL_LINE);
    ui_rect(g_screen, 340, 398, 600, 2, COL_LINE);
    ui_text(g_screen, 372, 306, 26, COL_INK, "Search the store");
    ui_text(g_screen, 372, 348, 18, COL_MUTE, "Type a name, author or keyword...");
    draw_footer_hints("On-screen keyboard is open");
}

/* ---------- search history screen (v1.03) ---------- */

static void hist_save_now(void) {
    if (bs_hist_save(BS_HIST_PATH, g_hist, g_hist_count) != 0)
        boot_cp("hist: save failed");
}

static void open_hist(void) {
    g_hist_sel = 0;
    g_msg[0] = 0;
    g_scr = SCR_HIST;
}

static void draw_hist(void) {
    int i;
    char line[320], disp[256];
    draw_header("Search");
    ui_text(g_screen, 64, 84, 30, COL_INK, "Search the store");
    ui_text(g_screen, 64, 124, 18, COL_MUTE,
            "Recent searches are kept on the console - pick one to run it again.");
    /* row 0 is always "New search..." */
    if (g_hist_sel == 0) {
        ui_rect(g_screen, 48, 158, 1184, 46, COL_WHITE);
        ui_rect(g_screen, 48, 158, 4, 46, COL_HOT);
    }
    ui_text(g_screen, 72, 164, 24, g_hist_sel == 0 ? COL_HOT : COL_LINK,
            "New search...");
    for (i = 0; i < g_hist_count && i < 8; i++) {
        int y = 216 + i * 52;
        int sel = (g_hist_sel == i + 1);
        if (sel) {
            ui_rect(g_screen, 48, y - 6, 1184, 46, COL_WHITE);
            ui_rect(g_screen, 48, y - 6, 4, 46, COL_HOT);
        }
        bs_to_display(g_hist[i].q, disp, sizeof(disp));
        if (strlen(disp) > 60) { disp[60] = '.'; disp[61] = '.'; disp[62] = '.'; disp[63] = 0; }
        snprintf(line, sizeof(line), "%s", disp);
        ui_text(g_screen, 72, y, 24, sel ? COL_HOT : COL_LINK, line);
    }
    if (g_hist_count == 0)
        ui_text(g_screen, 72, 226, 20, COL_MUTE, "No recent searches yet.");
    draw_footer_hints("X: search - Square: remove entry - Triangle: clear history - Circle: back");
}

static void handle_hist(uint32_t pressed) {
    int rows = g_hist_count + 1;
    if (pressed & B_UP) { if (g_hist_sel > 0) g_hist_sel--; }
    if (pressed & B_DOWN) { if (g_hist_sel < rows - 1) g_hist_sel++; }
    if (pressed & B_TRI) {
        if (g_hist_count > 0) {
            g_hist_count = 0;
            hist_save_now();
            g_hist_sel = 0;
            set_msg("Search history cleared.");
        } else {
            set_msg("Search history is already empty.");
        }
        return;
    }
    if ((pressed & B_SQUARE) && g_hist_sel > 0) {
        bs_hist_remove(g_hist, &g_hist_count, g_hist_sel - 1);
        hist_save_now();
        if (g_hist_sel > g_hist_count) g_hist_sel = g_hist_count;
        set_msg("Removed from search history.");
        return;
    }
    if (pressed & B_CROSS) {
        if (g_hist_sel == 0) open_search_osk();
        else open_search(g_hist[g_hist_sel - 1].q);
        return;
    }
    if (pressed & B_CIRCLE) g_scr = SCR_HOME;
}

static void fav_toggle(const char *slug, const char *name,
                       const char *version) {
    char disp[160];
    int fi;
    bs_to_display(name, disp, sizeof(disp));
    fi = bs_favs_find(g_favs, g_fav_count, slug);
    if (fi >= 0) {
        bs_favs_remove(g_favs, &g_fav_count, fi);
        if (bs_favs_save(BS_FAVS_PATH, g_favs, g_fav_count) != 0)
            boot_cp("favs: save failed");
        set_msg("Removed %s from favorites.", disp);
    } else if (bs_favs_add(g_favs, &g_fav_count, slug, name, version) == 0) {
        if (bs_favs_save(BS_FAVS_PATH, g_favs, g_fav_count) != 0)
            boot_cp("favs: save failed");
        toast_show("Added to favorites", "%s", disp);
    } else {
        set_msg("Favorites list is full (128).");
    }
}

static void pins_save_now(void) {
    if (bs_pins_save(BS_PINS_PATH, g_pins, g_pin_count) != 0)
        boot_cp("pins: save failed");
}

static void open_packages(void) {
    g_pkg_count = bs_pkg_scan(BS_PACKAGES_DIR, g_pkgs, BS_PKG_MAX,
                              &g_pkg_total);
    if (g_pkg_count < 0) g_pkg_count = 0;
    g_pkg_sel = 0;
    g_pkg_top = 0;
    g_pkg_confirm = -1;
    g_msg[0] = 0;
    g_scr = SCR_PACKAGES;
    boot_cp("packages: %d files, %lld bytes", g_pkg_count, g_pkg_total);
}

static void handle_home(uint32_t pressed) {
    const HomeItem *it;
    if (pressed & B_UP) { if (g_home_sel > 0) g_home_sel--; }
    if (pressed & B_DOWN) { if (g_home_sel < HOME_COUNT - 1) g_home_sel++; }
    if (g_home_sel < g_home_top) g_home_top = g_home_sel;
    if (g_home_sel >= g_home_top + HOME_VISIBLE)
        g_home_top = g_home_sel - HOME_VISIBLE + 1;
    if (!(pressed & B_CROSS)) return;
    it = &g_home[g_home_sel];
    switch (it->kind) {
    case 0:
    case 1:
        open_list(0, it->slug, it->label);
        break;
    case 2:
        open_hist();
        break;
    case 3:
        open_author("Richard (Saber)");
        break;
    case 4:
        open_favorites();
        break;
    case 5:
        open_updates();
        break;
    case 6:
        g_list_sel = 0;
        g_msg[0] = 0;
        g_scr = SCR_QUEUE;
        break;
    case 7:
        open_packages();
        break;
    }
}

static void list_move(int dir) {
    g_list_sel += dir;
    if (g_list_sel < 0) g_list_sel = 0;
    if (g_list_sel >= g_row_count) g_list_sel = g_row_count - 1;
    if (g_list_sel < 0) g_list_sel = 0;
    if (g_list_sel < g_list_top) g_list_top = g_list_sel;
    if (g_list_sel >= g_list_top + ROWS_VISIBLE)
        g_list_top = g_list_sel - ROWS_VISIBLE + 1;
}

static void handle_list(uint32_t pressed) {
    /* Pin mode: this search list exists to pick one app's match. */
    if (g_pin_target_tid[0]) {
        if (pressed & B_CIRCLE) {
            g_pin_target_tid[0] = 0;
            set_msg("Pin cancelled - that app stays unmatched.");
            g_scr = SCR_UPDATES;
            return;
        }
        if (pressed & B_UP) list_move(-1);
        if (pressed & B_DOWN) list_move(1);
        if ((pressed & B_L1) && g_page > 1) { g_page--; load_list_page(); }
        if ((pressed & B_R1) && g_has_next) { g_page++; load_list_page(); }
        if ((pressed & B_CROSS) && g_row_count > 0) {
            const BsRow *r = &g_rows[g_list_sel];
            char tn[160];
            bs_pins_set(g_pins, &g_pin_count, BS_PINS_MAX,
                        g_pin_target_tid, r->slug, g_pin_target_name);
            pins_save_now();
            bs_to_display(g_pin_target_name, tn, sizeof(tn));
            boot_cp("pins: %s -> %s", g_pin_target_tid, r->slug);
            g_pin_target_tid[0] = 0;
            classify_updates();
            set_msg("Pinned: %s is checked against \"%s\" from now on.",
                    tn, r->slug);
            g_scr = SCR_UPDATES;
        }
        return;
    }
    if (pressed & B_UP) list_move(-1);
    if (pressed & B_DOWN) list_move(1);
    if (g_list_kind <= 1) {
        if ((pressed & B_L1) && g_page > 1) { g_page--; load_list_page(); }
        if ((pressed & B_R1) && g_has_next) { g_page++; load_list_page(); }
    }
    if (pressed & B_SELECT) {
        if (g_list_kind <= 1) {
            int old_page = g_page;
            g_sort = (g_sort + 1) % 3;
            settings_save();
            g_page = 1;
            if (load_list_page() != 0) g_page = old_page;
            else set_msg("Sorted: %s.", sort_label(g_sort));
        } else if (g_sort == BS_SORT_AZ) {
            g_sort = BS_SORT_NEW;
            settings_save();
            if (g_list_kind == 2) fill_favorites_rows();
            else fill_author_rows();
            g_list_sel = 0;
            g_list_top = 0;
            set_msg("Sorted: as added / newest.");
        } else {
            g_sort = BS_SORT_AZ;
            settings_save();
            sort_rows_az();
            g_list_sel = 0;
            g_list_top = 0;
            set_msg("Sorted: A-Z.");
        }
    }
    if ((pressed & B_SQUARE) && g_row_count > 0) {
        const BsRow *r = &g_rows[g_list_sel];
        fav_toggle(r->slug, r->name, r->version);
        if (g_list_kind == 2) {
            fill_favorites_rows();
            if (g_list_sel >= g_row_count) g_list_sel = g_row_count - 1;
            if (g_list_sel < 0) g_list_sel = 0;
        }
    }
    if ((pressed & B_CROSS) && g_row_count > 0)
        open_detail(g_rows[g_list_sel].slug);
    if (pressed & B_CIRCLE) g_scr = SCR_HOME;
}

static int desc_visible_lines(void) {
    int ph = detail_port_panel_h();
    int desc_y = 170 + (ph > 0 ? ph + 12 : 0);
    int v = (656 - desc_y) / 24;
    return v < 1 ? 1 : v;
}

static void handle_detail(uint32_t pressed) {
    if (g_detail_mode == 1) {
        if (pressed & B_SELECT) {
            g_detail_mode = 2;
            versions_kick();
            return;
        }
        if (pressed & B_CIRCLE) { g_detail_mode = 0; return; }
        if (g_detail->shot_count > 0) {
            if (pressed & B_LEFT) {
                g_shot_idx = (g_shot_idx + g_detail->shot_count - 1)
                             % g_detail->shot_count;
                shot_kick();
            }
            if (pressed & B_RIGHT) {
                g_shot_idx = (g_shot_idx + 1) % g_detail->shot_count;
                shot_kick();
            }
            if (pressed & B_TRI) {
                bs_shots_clear_app(g_detail_slug);
                shot_kick();
            }
        }
        return;
    }
    if (g_detail_mode == 2) {
        if (pressed & (B_SELECT | B_CIRCLE)) { g_detail_mode = 0; return; }
        if (g_gh_state == 1) {
            if (pressed & B_UP) {
                if (g_gh_sel > 0) g_gh_sel--;
                g_gh_confirm = -1;
                wrap_gh_notes();
            }
            if (pressed & B_DOWN) {
                if (g_gh_sel < g_gh_count - 1) g_gh_sel++;
                g_gh_confirm = -1;
                wrap_gh_notes();
            }
            if (g_gh_sel < g_gh_top) g_gh_top = g_gh_sel;
            if (g_gh_sel >= g_gh_top + GH_ROWS_VISIBLE)
                g_gh_top = g_gh_sel - GH_ROWS_VISIBLE + 1;
            if (pressed & B_CROSS) {
                const BsGhRelease *rel = &g_gh[g_gh_sel];
                if (gh_is_current(rel)) {
                    set_msg("That is the version already on the store page.");
                } else if (g_gh_confirm != g_gh_sel) {
                    g_gh_confirm = g_gh_sel;
                    set_msg("Press X again to download %s - installing it replaces the current version.",
                            rel->tag);
                } else {
                    BsDetail det;
                    memset(&det, 0, sizeof(det));
                    snprintf(det.name, sizeof(det.name), "%s",
                             g_detail->name);
                    snprintf(det.version, sizeof(det.version), "%s",
                             rel->version[0] ? rel->version : rel->tag);
                    snprintf(det.author, sizeof(det.author), "%s",
                             g_detail->author);
                    snprintf(det.filename, sizeof(det.filename), "%s",
                             rel->asset_name);
                    snprintf(det.dl_url, sizeof(det.dl_url), "%s",
                             rel->dl_url);
                    snprintf(det.sha256, sizeof(det.sha256), "%s",
                             rel->sha256);
                    if (rel->size > 0)
                        bs_format_size(rel->size, det.size_text,
                                       sizeof(det.size_text));
                    g_gh_confirm = -1;
                    bg_start(&det, g_detail_slug, -1, 0);
                }
            }
        }
        return;
    }
    if (pressed & B_UP) {
        g_desc_top -= 3;
        if (g_desc_top < 0) g_desc_top = 0;
    }
    if (pressed & B_DOWN) {
        int max_top = g_line_count - desc_visible_lines();
        if (max_top < 0) max_top = 0;
        g_desc_top += 3;
        if (g_desc_top > max_top) g_desc_top = max_top;
    }
    if (pressed & B_L1) {
        g_desc_top -= desc_visible_lines();
        if (g_desc_top < 0) g_desc_top = 0;
    }
    if (pressed & B_R1) {
        int max_top = g_line_count - desc_visible_lines();
        if (max_top < 0) max_top = 0;
        g_desc_top += desc_visible_lines();
        if (g_desc_top > max_top) g_desc_top = max_top;
    }
    if (pressed & B_SELECT) {
        g_detail_mode = 1;
        g_shot_idx = 0;
        shot_kick();
        return;
    }
    if (pressed & B_SQUARE)
        fav_toggle(g_detail_slug, g_detail->name, g_detail->version);
    if (pressed & B_TRI)
        queue_add_detail(g_detail, g_detail_slug);
    if ((pressed & B_START) && !(read_pad_mask() & B_SELECT)
        && g_detail->author[0])
        open_author(g_detail->author);
    if (pressed & B_CROSS) do_download();
    if (pressed & B_CIRCLE) g_scr = SCR_LIST;
}

static void upd_fix_sel(void) {
    int s;
    if (g_upd_disp_count == 0) { g_upd_sel = 0; g_upd_top = 0; return; }
    if (g_upd_sel >= g_upd_disp_count) g_upd_sel = g_upd_disp_count - 1;
    if (g_upd_sel < 0) g_upd_sel = 0;
    if (g_upd_disp[g_upd_sel].kind == 1) return;
    for (s = g_upd_sel + 1; s < g_upd_disp_count; s++)
        if (g_upd_disp[s].kind == 1) { g_upd_sel = s; return; }
    for (s = g_upd_sel - 1; s >= 0; s--)
        if (g_upd_disp[s].kind == 1) { g_upd_sel = s; return; }
}

static void upd_move(int dir) {
    int s = g_upd_sel;
    for (;;) {
        s += dir;
        if (s < 0 || s >= g_upd_disp_count) return;
        if (g_upd_disp[s].kind == 1) { g_upd_sel = s; break; }
    }
    if (g_upd_sel < g_upd_top) g_upd_top = g_upd_sel;
    if (g_upd_sel >= g_upd_top + ROWS_VISIBLE)
        g_upd_top = g_upd_sel - ROWS_VISIBLE + 1;
}

static void update_all(void) {
    int i, total = 0, queued = 0, failed = 0;
    for (i = 0; i < g_inst_count; i++)
        if (g_upd[i].cls == BS_CLS_UPDATE && g_upd[i].row >= 0)
            total++;
    if (total == 0) {
        set_msg("No updates to download.");
        return;
    }
    boot_cp("updates: update-all begin, %d updates", total);
    for (i = 0; i < g_inst_count; i++) {
        const char *slug;
        int before;
        if (g_upd[i].cls != BS_CLS_UPDATE || g_upd[i].row < 0)
            continue;
        slug = g_index[g_upd[i].row].slug;
        if (bs_queue_find(g_queue, g_queue_count, slug) >= 0) {
            queued++;   /* already lined up counts as handled */
            continue;
        }
        if (fetch_detail_for(slug) != 0) { failed++; continue; }
        before = g_queue_count;
        queue_add_detail(g_scratch, slug);
        if (g_queue_count > before) queued++;
        else failed++;
    }
    if (queued > 0 && !g_bg.active) bg_start_batch();
    set_msg("Update All: %d update(s) queued%s, %d skipped.",
            queued, g_bg.active ? " - downloading in the background" : "",
            failed);
}

static void handle_updates(uint32_t pressed) {
    const BsUpdResult *u;
    const BsInstalledApp *ia;
    int inst;
    upd_fix_sel();
    if (g_picker_active) {
        if (pressed & B_UP) { if (g_picker_sel > 0) g_picker_sel--; }
        if (pressed & B_DOWN) { if (g_picker_sel < g_picker_count - 1) g_picker_sel++; }
        if (pressed & B_CIRCLE) g_picker_active = 0;
        if (pressed & B_CROSS) {
            const BsRow *r = &g_index[g_picker_cand[g_picker_sel]];
            bs_pins_set(g_pins, &g_pin_count, BS_PINS_MAX,
                        g_inst[g_picker_inst].title_id, r->slug,
                        g_inst[g_picker_inst].title);
            pins_save_now();
            boot_cp("pins: %s -> %s (picked)",
                    g_inst[g_picker_inst].title_id, r->slug);
            g_picker_active = 0;
            classify_updates();
            upd_fix_sel();
            set_msg("Pinned - that app is checked against \"%s\" from now on.",
                    r->slug);
        }
        return;
    }
    if (pressed & B_UP) upd_move(-1);
    if (pressed & B_DOWN) upd_move(1);
    if (pressed & B_TRI) {
        if (build_index_interactive() == 0) {
            classify_updates();
            upd_fix_sel();
            set_msg("Store index refreshed - %d apps.", g_index_count);
        }
        return;
    }
    if (pressed & B_CIRCLE) { g_scr = SCR_HOME; return; }
    if (g_upd_disp_count == 0 || g_upd_disp[g_upd_sel].kind != 1) return;
    inst = g_upd_disp[g_upd_sel].inst;
    u = &g_upd[inst];
    ia = &g_inst[inst];
    if ((pressed & B_START) && !(read_pad_mask() & B_SELECT)) {
        update_all();
        return;
    }
    if (pressed & B_SQUARE) {
        if (u->tier == 3) {
            set_msg("Pick its match first (X) - BrewStore will not guess.");
        } else if (u->row < 0) {
            set_msg("That app is not in the store index - press X to find it.");
        } else if (fetch_detail_for(g_index[u->row].slug) == 0) {
            queue_add_detail(g_scratch, g_index[u->row].slug);
        }
        return;
    }
    if (!(pressed & B_CROSS)) return;
    if (u->cls == BS_CLS_UPDATE && u->row >= 0) {
        const char *slug = g_index[u->row].slug;
        if (fetch_detail_for(slug) == 0)
            bg_start(g_scratch, slug, -1, 0);
    } else if (u->tier == 3) {
        int i;
        g_picker_inst = inst;
        g_picker_count = u->cand_count;
        if (g_picker_count > BS_MAX_CAND) g_picker_count = BS_MAX_CAND;
        for (i = 0; i < g_picker_count; i++)
            g_picker_cand[i] = u->cand[i];
        g_picker_sel = 0;
        g_picker_active = 1;
    } else if (u->row < 0) {
        /* Not in the index: search the store live for its name
         * and let the user pin the right result. */
        snprintf(g_pin_target_tid, sizeof(g_pin_target_tid), "%s",
                 ia->title_id);
        snprintf(g_pin_target_name, sizeof(g_pin_target_name), "%s",
                 ia->title);
        open_search(ia->title);
        if (g_scr != SCR_LIST) {
            g_pin_target_tid[0] = 0;
            set_msg("No store results for \"%s\".", ia->title);
        }
    } else if (u->cls == BS_CLS_UNKNOWN_VER) {
        set_msg("The store's version text for this app is unreadable, so no update can be offered safely.");
    } else {
        set_msg("No update for this one.");
    }
}

static void handle_queue(uint32_t pressed) {
    if (pressed & B_UP) { if (g_list_sel > 0) g_list_sel--; }
    if (pressed & B_DOWN) { if (g_list_sel < g_queue_count - 1) g_list_sel++; }
    if ((pressed & B_START) && !(read_pad_mask() & B_SELECT)) {
        bg_start_batch();
        return;
    }
    if ((pressed & B_CROSS) && g_queue_count > 0) {
        if (g_bg.active && g_bg.queue_idx == g_list_sel) {
            bg_cancel_current();
        } else if (g_queue[g_list_sel].state == Q_DONE) {
            set_msg("Already downloaded - Triangle removes it from the list.");
        } else {
            bg_start(&g_queue[g_list_sel].det, g_queue[g_list_sel].slug,
                     g_list_sel, 0);
        }
    }
    if ((pressed & B_TRI) && g_queue_count > 0) {
        if (g_bg.active && g_bg.queue_idx == g_list_sel) {
            set_msg("That one is downloading - X on it cancels before it can be removed.");
        } else {
            bs_queue_remove(g_queue, &g_queue_count, g_list_sel);
            queue_save_now();
            if (g_list_sel >= g_queue_count) g_list_sel = g_queue_count - 1;
            if (g_list_sel < 0) g_list_sel = 0;
            set_msg("Removed from the queue.");
        }
    }
    if (pressed & B_SQUARE) {
        int removed = bs_queue_clear_finished(g_queue, &g_queue_count);
        if (removed > 0) {
            queue_save_now();
            if (g_list_sel >= g_queue_count) g_list_sel = g_queue_count - 1;
            if (g_list_sel < 0) g_list_sel = 0;
            set_msg("Cleared %d finished item(s).", removed);
        } else {
            set_msg("Nothing finished to clear.");
        }
    }
    if (pressed & B_CIRCLE) g_scr = SCR_HOME;
}

static void pkg_find_query(const char *name, char *out, size_t cap) {
    size_t n;
    char *p;
    snprintf(out, cap, "%s", name);
    n = strlen(out);
    if (n > 5 && strcasecmp(out + n - 5, ".part") == 0) out[n - 5] = 0;
    n = strlen(out);
    if (n > 4 && strcasecmp(out + n - 4, ".pkg") == 0) out[n - 4] = 0;
    n = strlen(out);
    if (n > 14 && strcasecmp(out + n - 14, "_brewology_com") == 0)
        out[n - 14] = 0;
    p = strrchr(out, '-');
    if (p && (p[1] == 'v' || p[1] == 'V')
        && p[2] >= '0' && p[2] <= '9')
        *p = 0;
}

static void pkg_delete_selected(void) {
    char name[256], path[1200];
    int is_part;
    const BsPkgFile *p = &g_pkgs[g_pkg_sel];
    if (g_bg.active) {
        char active[1200];
        snprintf(active, sizeof(active), "%s", g_bg.part);
        snprintf(path, sizeof(path), "%s/%s", BS_PACKAGES_DIR, p->name);
        if (strcmp(active, path) == 0) {
            set_msg("That partial belongs to the download running right now - cancel it from the queue screen first.");
            return;
        }
    }
    snprintf(name, sizeof(name), "%s", p->name);
    is_part = p->is_part;
    snprintf(path, sizeof(path), "%s/%s", BS_PACKAGES_DIR, name);
    if (remove(path) != 0) {
        set_msg("Could not delete %s.", name);
        return;
    }
    boot_cp("packages: deleted %s", name);
    if (is_part) {
        /* A queue entry that owns this .part goes with it. */
        int i = 0, dropped = 0;
        while (i < g_queue_count) {
            char fname[224], part[1024];
            if (make_pkg_paths(&g_queue[i].det, fname, sizeof(fname),
                               part, sizeof(part), NULL, 0) == 0) {
                const char *base = strrchr(part, '/');
                base = base ? base + 1 : part;
                if (strcmp(base, name) == 0) {
                    bs_queue_remove(g_queue, &g_queue_count, i);
                    dropped++;
                    continue;
                }
            }
            i++;
        }
        if (dropped) queue_save_now();
    }
    set_msg("Deleted %s.", name);
    g_pkg_count = bs_pkg_scan(BS_PACKAGES_DIR, g_pkgs, BS_PKG_MAX,
                              &g_pkg_total);
    if (g_pkg_count < 0) g_pkg_count = 0;
    if (g_pkg_sel >= g_pkg_count) g_pkg_sel = g_pkg_count - 1;
    if (g_pkg_sel < 0) g_pkg_sel = 0;
    g_pkg_confirm = -1;
}

static void handle_packages(uint32_t pressed) {
    if (g_pkg_confirm >= 0 && !(pressed & B_CROSS)) g_pkg_confirm = -1;
    if (pressed & B_UP) { if (g_pkg_sel > 0) g_pkg_sel--; }
    if (pressed & B_DOWN) { if (g_pkg_sel < g_pkg_count - 1) g_pkg_sel++; }
    if (g_pkg_sel < g_pkg_top) g_pkg_top = g_pkg_sel;
    if (g_pkg_sel >= g_pkg_top + ROWS_VISIBLE)
        g_pkg_top = g_pkg_sel - ROWS_VISIBLE + 1;
    if ((pressed & B_TRI) && g_pkg_count > 0) {
        char q[256];
        pkg_find_query(g_pkgs[g_pkg_sel].name, q, sizeof(q));
        if (q[0]) open_search(q);
    }
    if ((pressed & B_CROSS) && g_pkg_count > 0) {
        if (g_pkg_confirm == g_pkg_sel) pkg_delete_selected();
        else g_pkg_confirm = g_pkg_sel;
    }
    if (pressed & B_CIRCLE) g_scr = SCR_HOME;
}

/* ---------- main ---------- */

int main(int argc, char **argv) {
    SDL_Surface *screen;
    int running = 1, first_frame = 1;
    (void)argc; (void)argv;

    boot_cp("--- %s v%s start ---", BS_APP_NAME, BS_VERSION);
    boot_cp("boot: main entered");
    if (SDL_Init(display_init_flags() | SDL_INIT_TIMER)) return 1;
    boot_cp("boot: sdl ok");
    bs_log_init(BS_LOG_PATH);
    bs_log_rotate();
    if (runtime_init()) { SDL_Quit(); return 4; }
    boot_cp("boot: runtime ok");

    g_html = (char *)malloc(HTML_CAP);
    g_rows = (BsRow *)malloc(sizeof(BsRow) * BS_MAX_ROWS);
    g_detail = (BsDetail *)malloc(sizeof(BsDetail));
    g_scratch = (BsDetail *)malloc(sizeof(BsDetail));
    g_inst = (BsInstalledApp *)malloc(sizeof(BsInstalledApp) * BS_SCAN_MAX);
    g_pins = (BsPin *)malloc(sizeof(BsPin) * BS_PINS_MAX);
    g_index = (BsRow *)malloc(sizeof(BsRow) * BS_INDEX_MAX);
    g_index_build = (BsRow *)malloc(sizeof(BsRow) * BS_INDEX_MAX);
    g_crawl_rows = (BsRow *)malloc(sizeof(BsRow) * BS_MAX_ROWS);
    g_slugmap = (BsSlugInst *)malloc(sizeof(BsSlugInst) * BS_SCAN_MAX);
    g_upd = (BsUpdResult *)malloc(sizeof(BsUpdResult) * BS_SCAN_MAX);
    g_upd_disp = (UpdDisp *)malloc(sizeof(UpdDisp) * (BS_SCAN_MAX + 4));
    g_queue = (BsQueueItem *)malloc(sizeof(BsQueueItem) * BS_QUEUE_MAX);
    g_favs = (BsFav *)malloc(sizeof(BsFav) * BS_FAVS_MAX);
    g_pkgs = (BsPkgFile *)malloc(sizeof(BsPkgFile) * BS_PKG_MAX);
    g_gh = (BsGhRelease *)malloc(sizeof(BsGhRelease) * BS_GH_MAX);
    g_hist = (BsHistEntry *)malloc(sizeof(BsHistEntry) * BS_HIST_MAX);
    g_bg.det = (BsDetail *)malloc(sizeof(BsDetail));
    if (!g_html || !g_rows || !g_detail || !g_scratch || !g_inst
        || !g_pins || !g_index || !g_index_build || !g_crawl_rows
        || !g_slugmap || !g_upd || !g_upd_disp || !g_queue || !g_favs
        || !g_pkgs || !g_gh || !g_hist || !g_bg.det) {
        boot_cp("boot: heap alloc failed");
        return 6;
    }
    memset(g_detail, 0, sizeof(*g_detail));
    memset(g_scratch, 0, sizeof(*g_scratch));
    boot_cp("boot: heap ok");

    mkdir(BS_USRDIR, 0777);
    g_queue_count = bs_queue_load(BS_QUEUE_PATH, g_queue, BS_QUEUE_MAX,
                                  NULL);
    if (g_queue_count < 0) g_queue_count = 0;
    g_fav_count = bs_favs_load(BS_FAVS_PATH, g_favs, BS_FAVS_MAX);
    if (g_fav_count < 0) g_fav_count = 0;
    g_hist_count = bs_hist_load(BS_HIST_PATH, g_hist, BS_HIST_MAX);
    if (g_hist_count < 0) g_hist_count = 0;
    settings_load();
    visit_load();
    boot_cp("boot: queue %d items, %d favorites, %d searches",
            g_queue_count, g_fav_count, g_hist_count);

    screen = display_open();
    if (!screen) {
        boot_cp("boot: display_open failed");
        display_close(); runtime_shutdown(); SDL_Quit();
        return 2;
    }
    g_screen = screen;
    boot_cp("boot: display ok");
    if (ui_font_open(BS_FONT_PATH)) {
        boot_cp("boot: font open failed");
        display_close(); runtime_shutdown(); SDL_Quit();
        return 3;
    }
    boot_cp("boot: font ok");
    if (ioPadInit(7) != 0) {
        boot_cp("boot: ioPadInit failed");
        ui_font_close(); display_close(); runtime_shutdown(); SDL_Quit();
        return 5;
    }
    boot_cp("boot: pad ok");

    g_logo = SDL_LoadBMP(BS_LOGO_PATH);
    if (g_logo) boot_cp("boot: logo loaded");
    else boot_cp("boot: logo missing (text fallback)");

    while (running) {
        Uint32 frame_start = SDL_GetTicks();
        Uint32 elapsed;
        uint32_t mask, edge;
        sysUtilCheckCallback();
        if (runtime_exit_requested()) break;
        bg_step_frame();

        if (g_osk_open) {
            poll_search();
            draw_search_bg();
            draw_bg_status();
        } else {
            mask = read_pad_mask();
            edge = pressed_edges(mask, frame_start);
            g_pad_prev = mask;

            /* exit gesture: hold START+SELECT 1.5 s */
            if ((mask & (B_START | B_SELECT)) == (B_START | B_SELECT)) {
                if (!g_exit_hold_since) g_exit_hold_since = frame_start;
                if (frame_start - g_exit_hold_since >= 1500) running = 0;
            } else {
                g_exit_hold_since = 0;
            }

            if (running) {
                switch (g_scr) {
                case SCR_LIST: handle_list(edge); break;
                case SCR_DETAIL: handle_detail(edge); break;
                case SCR_UPDATES: handle_updates(edge); break;
                case SCR_QUEUE: handle_queue(edge); break;
                case SCR_PACKAGES: handle_packages(edge); break;
                case SCR_HIST: handle_hist(edge); break;
                default: handle_home(edge); break;
                }
            }

            draw_current();

            if (g_exit_hold_since) {
                ui_text(g_screen, 470, 622, 18, COL_HOT,
                        "Keep holding START+SELECT to exit");
            }
        }

        draw_toast();
        if (display_present()) break;
        if (first_frame) {
            first_frame = 0;
            boot_cp("boot: first frame presented");
        }
        elapsed = SDL_GetTicks() - frame_start;
        if (elapsed < 16) SDL_Delay(16 - (Uint32)elapsed);
    }

    boot_cp("exit");
    bg_shutdown();
    visit_save();
    queue_save_now();
    if (g_osk_open) bs_osk_close();
    bs_osk_shutdown();
    bs_net_shutdown();
    ioPadEnd();
    if (g_shot_surf) SDL_FreeSurface(g_shot_surf);
    if (g_logo) SDL_FreeSurface(g_logo);
    ui_font_close();
    display_close();
    runtime_shutdown();
    SDL_Quit();
    return 0;
}
