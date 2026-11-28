#ifndef BS_SCAN_H
#define BS_SCAN_H

/* Scan a game root ("/dev_hdd0/game" on the console) for installed
 * apps: every subdirectory holding a PARAM.SFO contributes its
 * TITLE_ID, APP_VER and TITLE. Directories without a readable SFO
 * are skipped - they are not homebrew apps we can reason about.
 * Ported from SaberUpdate; the cap is raised because Rich's
 * console holds ~119 folders under /dev_hdd0/game. */

#define BS_SCAN_MAX 160

typedef struct {
    char dir_name[64];
    char title_id[16];
    char app_ver[16];
    char title[128];
} BsInstalledApp;

/* Returns the number of apps found (>= 0), sorted by title for a
 * stable display order, or -1 when the root cannot be opened. */
int bs_scan_games(const char *root, BsInstalledApp *out, int max);

/* 1 when a directory exists at path (used for presence checks
 * like "is PortInstaller installed"). */
int bs_dir_exists(const char *path);

#endif
