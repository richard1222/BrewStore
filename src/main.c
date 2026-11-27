/* BrewStore - the Brewology PS3 store, on the PS3, by
 * Richard (Saber).
 *
 * Browses store.brewology.com's PS3 catalog (categories, newest,
 * search), shows each app's details, and downloads its PKG into
 * /dev_hdd0/packages - verified against the store's own published
 * SHA-256 before it is kept - ready for Package Manager.
 *
 * Rendering: the family display stack (Neon Lounge's native RSX
 * flip of a 1280x720 SDL canvas + ui.c primitives). The look
 * follows the site itself: gray page, light panels, blue links,
 * the real Brewology logo in the header.
 *
 * Hard lessons applied (see PROJECT-BRIEF): SYS_PROCESS_PARAM
 * with a 1 MB stack + heap for every big buffer (SaberFetch),
 * netInitialize before netCtlInit (SaberTemp), NO free-space
 * query anywhere - sysFsGetFreeSize hung the download path on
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

#include "display.h"
#include "ui.h"
#include "runtime.h"
#include "log.h"
#include "osk.h"
#include "net.h"
#include "store.h"
#include "version.h"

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

enum { SCR_HOME, SCR_LIST, SCR_DETAIL };

typedef struct {
    char label[48];
    char slug[32];      /* category slug; "" for special entries */
    int kind;           /* 0 category, 1 newest, 2 search, 3 author */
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
    { "By Richard (Saber)", "", 3 },
};
#define HOME_COUNT (int)(sizeof(g_home) / sizeof(g_home[0]))

static SDL_Surface *g_screen;
static SDL_Surface *g_logo;         /* real Brewology logo, or NULL */
static int g_scr = SCR_HOME;
static int g_home_sel;

static char *g_html;                /* heap: fetched page */
static BsRow *g_rows;               /* heap: current list page */
static int g_row_count;
static int g_list_sel, g_list_top;
static int g_page = 1, g_has_next;
static char g_list_title[128];
static char g_list_slug[32];        /* category slug or "new" */
static int g_list_kind;             /* 0 category/newest, 1 search */
static char g_query[128];

static BsDetail *g_detail;          /* heap */
static char g_detail_slug[96];
static char g_desc_disp[BS_DESC_CAP];
static int g_line_off[MAX_DESC_LINES];
static int g_line_len[MAX_DESC_LINES];
static int g_line_count, g_desc_top;

static char g_msg[512];             /* status/result banner, "" none */
static int g_net_state;             /* 0 untried, 1 ready, -1 failed */
static Uint32 g_exit_hold_since;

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
 * sysFsGetFreeSize. That call hung BrewStore's download path
 * on Rich's console TWICE - first with the /dev_hdd0/packages
 * subdirectory path, then with the volume-root "/dev_hdd0"
 * path that works in SaberTemp's context. The checkpoints
 * caught it both times: "query begin" printed, the answer
 * never came back, no .part file was ever created. The figure
 * was display-only decoration, so the call is GONE - not
 * replaced, not worked around. The detail page shows the
 * store's file size; nothing here asks the filesystem how
 * full the drive is. Do not re-add a free-space query. */

/* ---------- fetching ---------- */

/* Fetch a store page into g_html. Returns the HTTP status, or -1
 * on transport failure. Draws a loading frame first. */
static void draw_loading(const char *what);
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

static int load_list_page(void) {
    char url[768];
    long code;
    if (g_list_kind == 1)
        bs_url_search(url, sizeof(url), g_query, g_page);
    else if (strcmp(g_list_slug, "new") == 0) {
        if (g_page > 1) snprintf(url, sizeof(url), BS_STORE_HOST "/ps3/new/?page=%d", g_page);
        else snprintf(url, sizeof(url), BS_STORE_HOST "/ps3/new/");
    } else
        bs_url_category(url, sizeof(url), g_list_slug, g_page);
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
    boot_cp("detail: %s v%s by %s, %s, sha %.8s",
            g_detail->name, g_detail->version, g_detail->author,
            g_detail->size_text, g_detail->sha256);
    g_msg[0] = 0;
    g_scr = SCR_DETAIL;
    return 0;
}

/* ---------- drawing ---------- */

static void draw_header(const char *crumb) {
    SDL_Surface *s = g_screen;
    char line[192];
    ui_rect(s, 0, 0, 1280, 720, COL_PAGE);
    ui_rect(s, 0, 0, 1280, 92, COL_HEAD);
    ui_rect(s, 0, 92, 1280, 2, COL_LINE);
    if (g_logo) {
        SDL_Rect dst = { 24, 16, 310, 60 };
        SDL_BlitScaled(g_logo, NULL, s, &dst);
    } else {
        ui_text(s, 28, 22, 42, COL_LINK, "BREWOLOGY");
    }
    ui_text(s, 356, 18, 42, COL_INK, BS_APP_NAME);
    snprintf(line, sizeof(line), "by %s", BS_AUTHOR);
    ui_text(s, 358, 62, 18, COL_MUTE, line);
    if (crumb && crumb[0])
        ui_text(s, 1280 - 36 - (int)strlen(crumb) * 9, 38, 18, COL_MUTE, crumb);
    /* footer */
    ui_rect(s, 0, 664, 1280, 2, COL_LINE);
    ui_rect(s, 0, 666, 1280, 54, COL_HEAD);
}

static void draw_footer_hints(const char *hints) {
    ui_text(g_screen, 36, 684, 18, COL_MUTE, hints);
}

static void draw_msg(void) {
    if (!g_msg[0]) return;
    ui_rect(g_screen, 24, 616, 1232, 40, COL_PANEL);
    ui_rect(g_screen, 24, 616, 1232, 2, COL_HOT);
    ui_rect(g_screen, 24, 654, 1232, 2, COL_HOT);
    ui_text(g_screen, 40, 626, 18, COL_HOT, g_msg);
}

static void draw_loading(const char *what) {
    draw_header("");
    ui_rect(g_screen, 340, 280, 600, 120, COL_PANEL);
    ui_rect(g_screen, 340, 280, 600, 2, COL_LINE);
    ui_rect(g_screen, 340, 398, 600, 2, COL_LINE);
    ui_text(g_screen, 372, 306, 26, COL_INK, "Loading...");
    ui_text(g_screen, 372, 348, 18, COL_MUTE, what ? what : "");
    draw_footer_hints("Talking to store.brewology.com");
}

static void draw_home(void) {
    int i;
    draw_header("PS3 Store");
    ui_text(g_screen, 36, 116, 26, COL_INK, "Browse the Brewology PS3 store");
    for (i = 0; i < HOME_COUNT; i++) {
        int y = 164 + i * 52;
        int sel = (i == g_home_sel);
        ui_rect(g_screen, 36, y, 1208, 44, sel ? COL_LINK : COL_PANEL);
        ui_text(g_screen, 60, y + 8, 26, sel ? COL_WHITE : COL_INK, g_home[i].label);
        if (g_home[i].kind == 0 || g_home[i].kind == 1)
            ui_text(g_screen, 1080, y + 12, 18, sel ? COL_WHITE : COL_FAINT, ">");
    }
    draw_msg();
    draw_footer_hints("Up/Down: choose - X: open - hold START+SELECT: exit");
}

static void draw_list(void) {
    int i;
    char line[256], disp[512];
    draw_header(g_list_title);
    snprintf(line, sizeof(line), "%s - page %d%s", g_list_title, g_page,
             g_has_next ? " (+ more)" : "");
    ui_text(g_screen, 36, 110, 26, COL_INK, line);
    if (g_row_count == 0) {
        ui_text(g_screen, 36, 180, 18, COL_MUTE, "No apps on this page.");
    }
    for (i = 0; i < ROWS_VISIBLE; i++) {
        int idx = g_list_top + i;
        int y = 152 + i * 58;
        BsRow *r;
        if (idx >= g_row_count) break;
        r = &g_rows[idx];
        {
            int sel = (idx == g_list_sel);
            ui_rect(g_screen, 36, y, 1208, 52, sel ? COL_LINK : COL_PANEL);
            bs_to_display(r->name, disp, sizeof(disp));
            if (strlen(disp) > 58) { disp[58] = '.'; disp[59] = '.'; disp[60] = '.'; disp[61] = 0; }
            ui_text(g_screen, 56, y + 4, 26, sel ? COL_WHITE : COL_INK, disp);
            snprintf(line, sizeof(line), "v%s", r->version);
            ui_text(g_screen, 1244 - (int)strlen(line) * 9 - 36, y + 8, 18,
                    sel ? COL_WHITE : COL_MUTE, line);
            bs_to_display(r->author, disp, sizeof(disp));
            snprintf(line, sizeof(line), "%s - %s - %s", disp, r->category, r->date);
            ui_text(g_screen, 56, y + 30, 18, sel ? COL_WHITE : COL_MUTE, line);
        }
    }
    draw_msg();
    draw_footer_hints("X: details - Left/Right: page - Triangle: search - Circle: back");
}

#define DESC_LINES_VISIBLE 15

static void draw_detail(void) {
    char line[512], disp[512];
    int i;
    draw_header("App details");
    bs_to_display(g_detail->name, disp, sizeof(disp));
    if (strlen(disp) > 40) { disp[40] = '.'; disp[41] = '.'; disp[42] = '.'; disp[43] = 0; }
    ui_text(g_screen, 36, 108, 42, COL_INK, disp);
    bs_to_display(g_detail->author, disp, sizeof(disp));
    snprintf(line, sizeof(line), "v%s - by %s", g_detail->version, disp);
    ui_text(g_screen, 38, 162, 18, COL_LINK, line);
    snprintf(line, sizeof(line), "Released %s - Size %s", g_detail->date,
             g_detail->size_text[0] ? g_detail->size_text : "unknown");
    ui_text(g_screen, 38, 188, 18, COL_MUTE, line);
    if (g_detail->sha256[0]) {
        snprintf(line, sizeof(line), "SHA-256 %.16s...", g_detail->sha256);
        ui_text(g_screen, 38, 212, 18, COL_FAINT, line);
    }
    ui_rect(g_screen, 36, 244, 1208, 372, COL_PANEL);
    ui_rect(g_screen, 36, 244, 1208, 2, COL_LINE);
    ui_rect(g_screen, 36, 614, 1208, 2, COL_LINE);
    if (g_line_count == 0) {
        ui_text(g_screen, 56, 262, 18, COL_MUTE, "(no description on the store page)");
    }
    for (i = 0; i < DESC_LINES_VISIBLE; i++) {
        int idx = g_desc_top + i;
        char buf[DESC_WRAP + 2];
        int n;
        if (idx >= g_line_count) break;
        n = g_line_len[idx];
        if (n > DESC_WRAP) n = DESC_WRAP;
        memcpy(buf, g_desc_disp + g_line_off[idx], (size_t)n);
        buf[n] = 0;
        ui_text(g_screen, 56, 258 + i * 24, 18, COL_INK, buf);
    }
    if (g_line_count > DESC_LINES_VISIBLE) {
        snprintf(line, sizeof(line), "lines %d-%d of %d",
                 g_desc_top + 1,
                 g_desc_top + DESC_LINES_VISIBLE > g_line_count
                     ? g_line_count : g_desc_top + DESC_LINES_VISIBLE,
                 g_line_count);
        ui_text(g_screen, 1050, 622, 18, COL_FAINT, line);
    }
    draw_msg();
    draw_footer_hints("X: download PKG - Up/Down: scroll - L1/R1: page - Circle: back");
}

/* ---------- download ---------- */

typedef struct {
    long long done, total;
    Uint32 start_ms, last_ms;
    long long last_done;
    double speed;
    int cancel;
} DlUi;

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

static void draw_download(const DlUi *d) {
    static const char *const spin[4] = { "|", "/", "-", "\\" };
    SDL_Surface *s = g_screen;
    char line[256], disp[256];
    Uint32 now = SDL_GetTicks();
    unsigned elapsed = (now - d->start_ms) / 1000;
    int pct = 0;
    draw_header("Downloading");
    ui_rect(s, 190, 190, 900, 300, COL_PANEL);
    ui_rect(s, 190, 190, 900, 2, COL_LINE);
    ui_rect(s, 190, 488, 900, 2, COL_LINE);
    bs_to_display(g_detail->name, disp, sizeof(disp));
    if (strlen(disp) > 44) { disp[44] = '.'; disp[45] = '.'; disp[46] = '.'; disp[47] = 0; }
    snprintf(line, sizeof(line), "%s v%s", disp, g_detail->version);
    ui_text(s, 230, 212, 26, COL_INK, line);
    ui_text(s, 230, 252, 18, COL_MUTE,
            g_detail->filename[0] ? g_detail->filename : "package.pkg");
    ui_text(s, 230, 276, 18, COL_FAINT, "Saving to /dev_hdd0/packages");
    /* Big progress bar. With a known total it fills by percent;
     * without one, a block sweeps back and forth so the screen
     * visibly works from the first frame. */
    if (d->total > 0) pct = (int)(d->done * 100 / d->total);
    ui_rect(s, 230, 304, 820, 38, COL_HEAD);
    if (d->total > 0) {
        if (pct > 0) ui_rect(s, 230, 304, 820 * pct / 100, 38, COL_LINK);
    } else {
        int off = (int)((now / 8) % 640);
        if (off > 320) off = 640 - off;
        ui_rect(s, 230 + off, 304, 180, 38, COL_LINK);
    }
    if (d->total > 0) {
        snprintf(line, sizeof(line), "%d%%", pct);
        ui_text(s, 230, 354, 42, COL_LINK, line);
        snprintf(line, sizeof(line), "%.1f / %.1f MB - %.1f MB/s",
                 d->done / 1048576.0, d->total / 1048576.0,
                 d->speed / 1048576.0);
        ui_text(s, 420, 368, 18, COL_INK, line);
    } else {
        snprintf(line, sizeof(line), "%.1f MB downloaded", d->done / 1048576.0);
        ui_text(s, 230, 362, 18, COL_INK, line);
    }
    /* Spinner + elapsed: the screen must visibly change on every
     * repaint, even before the first byte arrives, so a working
     * download never looks like a frozen detail page again. */
    snprintf(line, sizeof(line), "%s %s - elapsed %u:%02u",
             spin[(now / 250) % 4],
             d->done > 0 ? "Downloading" : "Starting download",
             elapsed / 60, elapsed % 60);
    ui_text(s, 230, 412, 18, COL_INK, line);
    draw_toast();
    ui_text(s, 230, 448, 18, COL_MUTE,
            "The PKG is SHA-256 verified against the store's hash before it is kept.");
    draw_footer_hints("Circle: cancel - the partial file stays as .part and resumes next time");
}

static int dl_progress(void *ctx, long long done, long long total) {
    DlUi *d = (DlUi *)ctx;
    Uint32 now = SDL_GetTicks();
    d->done = done;
    d->total = total;
    if (now - d->last_ms >= 100) {
        Uint32 dt = now - d->last_ms;
        if (dt > 0) {
            double inst = (double)(done - d->last_done) * 1000.0 / (double)dt;
            d->speed = d->speed * 0.6 + inst * 0.4;
        }
        d->last_ms = now;
        d->last_done = done;
        draw_download(d);
        display_present();
    }
    if (read_pad_mask() & B_CIRCLE) d->cancel = 1;
    if (runtime_exit_requested()) d->cancel = 1;
    return d->cancel;
}

static void do_download(void) {
    char fname[224], part[1024], finalp[1024], sha[65], dispname[128];
    DlUi d;
    int rc, retried = 0;
    bs_to_display(g_detail->name, dispname, sizeof(dispname));
    boot_cp("download: press registered for %s", g_detail->name);
    if (!g_detail->dl_url[0]) {
        set_msg("This app's page has no downloadable PKG.");
        return;
    }
    if (ensure_net() != 0) return;
    bs_sanitize_filename(g_detail->filename[0] ? g_detail->filename
                                               : "download.pkg",
                         fname, sizeof(fname));
    boot_cp("download: filename ok %s", fname);
    {
        size_t n = strlen(fname);
        if (n < 4 || strcasecmp(fname + n - 4, ".pkg") != 0) {
            if (n + 5 < sizeof(fname)) strcat(fname, ".pkg");
        }
    }
    if (snprintf(part, sizeof(part), "%s/%s.part", BS_PACKAGES_DIR, fname)
            >= (int)sizeof(part)
        || snprintf(finalp, sizeof(finalp), "%s/%s", BS_PACKAGES_DIR, fname)
               >= (int)sizeof(finalp)) {
        set_msg("Download path too long.");
        return;
    }
    boot_cp("download: paths ok part=%s", part);
    mkdir(BS_PACKAGES_DIR, 0777); /* normally exists; harmless if so */
    boot_cp("download: mkdir ok");
    memset(&d, 0, sizeof(d));
    d.start_ms = d.last_ms = SDL_GetTicks();
    toast_show("Download started", "%s", dispname);
    draw_download(&d);
    display_present();
    boot_cp("download: begin %s -> %s (store size label '%s' is "
            "display only; the size check uses the response "
            "content-length)", g_detail->dl_url, part,
            g_detail->size_text);
    for (;;) {
        rc = bs_net_download(g_detail->dl_url, part,
                             dl_progress, &d, sha);
        if (rc == BS_DL_ERR_RANGE && !retried) {
            retried = 1;
            remove(part);
            d.done = 0;
            boot_cp("download: range rejected, retrying fresh");
            continue;
        }
        break;
    }
    boot_cp("download: engine returned rc=%d", rc);
    if (rc == BS_DL_CANCELLED) {
        boot_cp("download: cancelled at %lld bytes", d.done);
        set_msg("Download cancelled. The partial file stays as .part and will resume next time.");
        return;
    }
    if (rc != BS_DL_OK) {
        boot_cp("download: failed rc=%d", rc);
        if (rc == BS_DL_ERR_SIZE || rc == BS_DL_ERR_RANGE) remove(part);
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
        return;
    }
    if (g_detail->sha256[0] && strcasecmp(sha, g_detail->sha256) != 0) {
        remove(part);
        boot_cp("download: HASH MISMATCH expected %s got %s",
                g_detail->sha256, sha);
        set_msg("Hash mismatch - the download was deleted for safety.");
        toast_show("Download failed", "%s - hash mismatch, deleted",
                   dispname);
        return;
    }
    remove(finalp);
    if (rename(part, finalp) != 0) {
        boot_cp("download: rename to %s failed", finalp);
        set_msg("Downloaded and verified, but moving it into place failed.");
        return;
    }
    boot_cp("download: OK %s (sha verified: %s)", finalp,
            g_detail->sha256[0] ? "yes" : "no hash published");
    if (g_detail->sha256[0])
        toast_show("Download complete", "%s - SHA-256 verified", dispname);
    else
        toast_show("Download complete", "%s", dispname);
    set_msg("Saved %s to /dev_hdd0/packages - install it from Package Manager.", fname);
}

/* ---------- search (system OSK) ---------- */

static int g_osk_open;
static char g_osk_buf[256];

static void start_search(void) {
    if (bs_osk_open(g_query) == 0) {
        g_osk_open = 1;
        runtime_osk_trace(1);
        boot_cp("search: OSK opened");
    } else {
        boot_cp("search: OSK open failed: %s", bs_osk_last_error());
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
        char title[160];
        snprintf(g_query, sizeof(g_query), "%s", g_osk_buf);
        boot_cp("search: query '%s'", g_query);
        snprintf(title, sizeof(title), "Search: %s", g_query);
        open_list(1, "", title);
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

/* ---------- input ---------- */

static Uint32 g_btn_hold_since;
static uint32_t g_btn_hold_btn;

static uint32_t pressed_edges(uint32_t mask, Uint32 now) {
    uint32_t edge = mask & ~g_pad_prev;
    /* simple auto-repeat for Up/Down only */
    uint32_t nav = mask & (B_UP | B_DOWN);
    if (nav) {
        if (nav != g_btn_hold_btn) {
            g_btn_hold_btn = nav;
            g_btn_hold_since = now;
        } else if (now - g_btn_hold_since > 380 && (now - g_btn_hold_since) % 90 < 20) {
            edge |= nav;
        }
    } else {
        g_btn_hold_btn = 0;
    }
    return edge;
}

static void handle_home(uint32_t edge) {
    if (edge & B_UP) g_home_sel = (g_home_sel + HOME_COUNT - 1) % HOME_COUNT;
    if (edge & B_DOWN) g_home_sel = (g_home_sel + 1) % HOME_COUNT;
    if (edge & B_CROSS) {
        const HomeItem *it = &g_home[g_home_sel];
        g_msg[0] = 0;
        if (it->kind == 2) { start_search(); return; }
        if (it->kind == 3) {
            snprintf(g_query, sizeof(g_query), "%s", "Richard (Saber)");
            open_list(1, "", "By Richard (Saber)");
            return;
        }
        if (it->kind == 1) { open_list(0, "new", "Newest in the store"); return; }
        open_list(0, it->slug, it->label);
    }
}

static void handle_list(uint32_t edge) {
    if (edge & B_CIRCLE) { g_scr = SCR_HOME; g_msg[0] = 0; return; }
    if (edge & B_TRI) { start_search(); return; }
    if (edge & B_UP) {
        if (g_list_sel > 0) g_list_sel--;
    }
    if (edge & B_DOWN) {
        if (g_list_sel < g_row_count - 1) g_list_sel++;
    }
    if (edge & B_RIGHT) {
        if (g_has_next) {
            g_page++;
            g_list_sel = 0;
            if (load_list_page() != 0) g_page--;
        }
    }
    if (edge & B_LEFT) {
        if (g_page > 1) {
            g_page--;
            g_list_sel = 0;
            if (load_list_page() != 0) g_page++;
        }
    }
    if (g_list_sel < g_list_top) g_list_top = g_list_sel;
    if (g_list_sel >= g_list_top + ROWS_VISIBLE)
        g_list_top = g_list_sel - ROWS_VISIBLE + 1;
    if (edge & B_CROSS) {
        if (g_row_count > 0) {
            char slug[96];
            snprintf(slug, sizeof(slug), "%s", g_rows[g_list_sel].slug);
            open_detail(slug);
        }
    }
}

static void handle_detail(uint32_t edge) {
    int max_top = g_line_count - DESC_LINES_VISIBLE;
    if (max_top < 0) max_top = 0;
    if (edge & B_CIRCLE) { g_scr = SCR_LIST; g_msg[0] = 0; return; }
    if (edge & B_UP) { if (g_desc_top > 0) g_desc_top--; }
    if (edge & B_DOWN) { if (g_desc_top < max_top) g_desc_top++; }
    if (edge & B_L1) { g_desc_top -= DESC_LINES_VISIBLE; if (g_desc_top < 0) g_desc_top = 0; }
    if (edge & B_R1) { g_desc_top += DESC_LINES_VISIBLE; if (g_desc_top > max_top) g_desc_top = max_top; }
    if (edge & B_CROSS) do_download();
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
    if (!g_html || !g_rows || !g_detail) {
        boot_cp("boot: heap alloc failed");
        return 6;
    }
    memset(g_detail, 0, sizeof(*g_detail));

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

        if (g_osk_open) {
            poll_search();
            draw_search_bg();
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
                if (g_scr == SCR_HOME) { handle_home(edge); }
                else if (g_scr == SCR_LIST) { handle_list(edge); }
                else { handle_detail(edge); }
            }

            if (g_scr == SCR_HOME) draw_home();
            else if (g_scr == SCR_LIST) draw_list();
            else draw_detail();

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
    if (g_osk_open) bs_osk_close();
    bs_osk_shutdown();
    bs_net_shutdown();
    ioPadEnd();
    if (g_logo) SDL_FreeSurface(g_logo);
    ui_font_close();
    display_close();
    runtime_shutdown();
    SDL_Quit();
    free(g_html);
    free(g_rows);
    free(g_detail);
    return 0;
}
