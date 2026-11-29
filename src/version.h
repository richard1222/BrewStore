#ifndef BS_VERSION_H
#define BS_VERSION_H
/* Single source of truth for the app's display name and version.
 * The name lives here (and in the Makefile TITLE) so it can be
 * renamed in one place. Rich picked "BrewStore" on 2026-11-27. */
#define BS_VERSION "1.03"
#define BS_APP_NAME "BrewStore"
#define BS_AUTHOR "Richard (Saber)"
#define BS_TITLE_ID "STOR00001"

/* USRDIR of the installed app (created by the package install). */
#define BS_USRDIR "/dev_hdd0/game/" BS_TITLE_ID "/USRDIR/"
#define BS_LOG_PATH BS_USRDIR "brewstore.log"
#define BS_FONT_PATH BS_USRDIR "fonts/NotoSans-Regular.ttf"
#define BS_CA_PATH BS_USRDIR "certs/cacert.pem"
#define BS_LOGO_PATH BS_USRDIR "art/logo.bmp"
#define BS_PACKAGES_DIR "/dev_hdd0/packages"

/* v1.02 state files (all inside the app's own USRDIR, all written
 * with the temp -> remove -> rename pattern, never rename-over). */
#define BS_QUEUE_PATH BS_USRDIR "queue.txt"
#define BS_FAVS_PATH BS_USRDIR "favorites.txt"
#define BS_PINS_PATH BS_USRDIR "update_pins.txt"
#define BS_INDEX_PATH BS_USRDIR "store_index.txt"
#define BS_SETTINGS_PATH BS_USRDIR "settings.txt"
#define BS_VISIT_PATH BS_USRDIR "last_visit.txt"
#define BS_HIST_PATH BS_USRDIR "search_history.txt"
#define BS_SHOTS_DIR BS_USRDIR "cache/shots"
#define BS_GAME_ROOT "/dev_hdd0/game"
#define BS_PORTINSTALLER_DIR "/dev_hdd0/game/PINS00001"
#endif
