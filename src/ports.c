#include "ports.h"
#include <string.h>

static const BsPortGame g_games_eduke[] = {
    { "DUKE3DPS3", "Duke Nukem 3D",
      "DUKE3D.GRP in /dev_hdd0/game/DUKE3DPS3/USRDIR/ - add-ons in "
      "USRDIR/addons/, music packs in USRDIR/music-packs/" },
    { "SHADOWPS3", "Shadow Warrior",
      "SW.GRP in /dev_hdd0/game/SHADOWPS3/USRDIR/ - add-ons in "
      "USRDIR/addons/, CD music in USRDIR/music/" },
};

static const BsPortGame g_games_nblood[] = {
    { "NBLOODPS3", "Blood",
      "BLOOD.INI, BLOOD.RFF and the rest of the Blood data set in "
      "/dev_hdd0/game/NBLOODPS3/USRDIR/" },
    { "REDNECKRM", "Redneck Rampage",
      "REDNECK.GRP plus the rest of the game folder in "
      "/dev_hdd0/game/REDNECKRM/USRDIR/" },
    { "REDNECKRA", "Redneck Rampage Rides Again",
      "Its own REDNECK.GRP set (not Rampage's) in "
      "/dev_hdd0/game/REDNECKRA/USRDIR/" },
    { "PS3XHUMED", "PowerSlave",
      "STUFF.DAT in /dev_hdd0/game/PS3XHUMED/USRDIR/" },
};

static const BsPortGame g_games_crispy[] = {
    { "CRISPDOOM", "Crispy Doom",
      "IWADs (DOOM.WAD, DOOM2.WAD, TNT.WAD...) in "
      "/dev_hdd0/game/CRISPDOOM/USRDIR/ - mods in USRDIR/mods/" },
    { "CRISPHERE", "Crispy Heretic",
      "HERETIC.WAD in /dev_hdd0/game/CRISPHERE/USRDIR/ - mods in "
      "USRDIR/mods/" },
    { "CRISPHEX1", "Crispy Hexen",
      "HEXEN.WAD in /dev_hdd0/game/CRISPHEX1/USRDIR/ - mods in "
      "USRDIR/mods/" },
    { "CRISPSTRF", "Crispy Strife",
      "STRIFE1.WAD in /dev_hdd0/game/CRISPSTRF/USRDIR/ - mods in "
      "USRDIR/mods/" },
};

static const BsPortGame g_games_iortcw[] = {
    { "IORTCWPS3", "Return to Castle Wolfenstein",
      "pak0.pk3 and sp_pak1.pk3 to sp_pak4.pk3 (lowercase names) "
      "in /dev_hdd0/game/IORTCWPS3/USRDIR/main/" },
};

static const BsPortGame g_games_mk64[] = {
    { "MK64PS300", "Mario Kart 64",
      "Mario Kart 64 (USA) ROM, any filename, in "
      "/dev_hdd0/game/MK64PS300/USRDIR/" },
};

static const BsPortGame g_games_smash[] = {
    { "SSB64PS30", "Super Smash Bros.",
      "Smash Bros. (USA) ROM, any filename, in "
      "/dev_hdd0/game/SSB64PS30/USRDIR/" },
};

static const BsPortGame g_games_re3[] = {
    { "RE3PS3000", "GTA III",
      "The PC GTA III folders (anim, audio, data, models, text, "
      "txd) copied into /dev_hdd0/game/RE3PS3000/USRDIR/" },
};

static const BsPortGame g_games_revc[] = {
    { "REVCPS300", "GTA Vice City",
      "The PC Vice City folders copied into "
      "/dev_hdd0/game/REVCPS300/USRDIR/" },
};

static const BsPortGame g_games_relcs[] = {
    { "RESPS3000", "GTA Liberty City Stories",
      "PS2 data converted on a PC with the reLCS Asset Converter, "
      "folders copied into /dev_hdd0/game/RESPS3000/USRDIR/" },
};

static const BsPortGame g_games_conker[] = {
    { "CNKR00001", "Conker's Bad Fur Day",
      "ROM at /dev_hdd0/data/conker/baserom.us.z64 (a "
      "/dev_hdd0/data/ folder, not a USRDIR)" },
};

static const BsPortInfo g_ports[] = {
    { "eduke32-ps3", g_games_eduke, 2 },
    { "nblood-ps3", g_games_nblood, 4 },
    { "crispycell", g_games_crispy, 4 },
    { "iortcw-ps3", g_games_iortcw, 1 },
    { "mk64-ps3", g_games_mk64, 1 },
    { "smashps3", g_games_smash, 1 },
    { "re3-ps3", g_games_re3, 1 },
    { "revc-ps3", g_games_revc, 1 },
    { "relcs-ps3", g_games_relcs, 1 },
    { "conker-ps3-port", g_games_conker, 1 },
};

const BsPortInfo *bs_port_lookup(const char *slug) {
    size_t i;
    if (!slug) return NULL;
    for (i = 0; i < sizeof(g_ports) / sizeof(g_ports[0]); i++)
        if (strcmp(g_ports[i].slug, slug) == 0) return &g_ports[i];
    return NULL;
}
