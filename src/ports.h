#ifndef BS_PORTS_H
#define BS_PORTS_H

/* Port awareness (plan 9.1): the store's source ports ship with
 * no game data. This table maps a store slug to the games its
 * listing covers and the data each one needs, condensed from
 * the PortInstaller project brief (~/workspace/portinstaller/
 * PROJECT-BRIEF.md section 1) - that brief is the source of
 * truth if the two ever disagree. Pure data + lookup; fails
 * soft (NULL) for any slug not in the table. */

typedef struct {
    char title_id[16];      /* the port's own PS3 title ID */
    char game[72];          /* display name of the game */
    char data[224];         /* what data it needs and where it goes */
} BsPortGame;

typedef struct {
    const char *slug;
    const BsPortGame *games;
    int game_count;
} BsPortInfo;

/* The port info for a store slug, or NULL when the listing is
 * not a known data-less port. */
const BsPortInfo *bs_port_lookup(const char *slug);

#endif
