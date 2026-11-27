#ifndef BS_VERSION_H
#define BS_VERSION_H
/* Single source of truth for the app's display name and version.
 * The name lives here (and in the Makefile TITLE) so it can be
 * renamed in one place. Rich picked "BrewStore" on 2026-11-27. */
#define BS_VERSION "1.00"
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
#endif
