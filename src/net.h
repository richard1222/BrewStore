#ifndef BS_NET_H
#define BS_NET_H
#include <stddef.h>

/* PS3 network layer (libcurl + netctl), following Neon Lounge's
 * proven pattern via SaberUpdate: netInitialize() FIRST, then
 * netCtlInit() (a bare netCtlInit hangs forever - the SaberTemp
 * lesson), a short DHCP wait, HTTPS-only with certificate
 * verification against the bundled CA file - if the bundle is
 * missing, networking refuses to start rather than falling back
 * to unverified TLS. */

/* 0 on success. Distinct failures: -1 net stack, -2 CA bundle
 * missing (fail closed), -3 curl init. Safe to call repeatedly. */
int bs_net_init(const char *assets_dir);
void bs_net_shutdown(void);

/* GET url into buf (cap includes the NUL). Returns 0 when an HTTP
 * response arrived (any status), nonzero on transport failure.
 * http_code receives the final status when non-NULL. */
int bs_net_fetch(const char *url, char *buf, unsigned long cap, long *http_code);

/* Progress callback during a PKG download: done/total are the
 * WHOLE file's numbers (a resumed transfer reports its offset
 * included). total is -1 when unknown. Return nonzero to cancel. */
typedef int (*BsProgressFn)(void *ctx, long long done, long long total);

#define BS_DL_OK 0
#define BS_DL_CANCELLED 1
#define BS_DL_ERR_TRANSPORT -1
#define BS_DL_ERR_HTTP -2
#define BS_DL_ERR_IO -3
#define BS_DL_ERR_SIZE -4    /* byte count != expected size */
#define BS_DL_ERR_RANGE -5   /* server answered a resume request wrongly;
                                caller should delete the .part and retry fresh */

/* Download url to part_path, streaming SHA-256 as bytes land.
 * If part_path already holds a strict prefix of the file (a kept
 * .part from a cancelled run), the transfer resumes with a Range
 * request and the existing bytes are rolled into the hash first.
 * On BS_DL_OK, sha_hex_out holds the digest of the whole file;
 * the caller compares it with the store's published hash and only
 * then renames .part to the final name. This function never
 * renames anything itself. */
int bs_net_download(const char *url, const char *part_path,
                    long long expected_size,
                    BsProgressFn progress, void *progress_ctx,
                    char sha_hex_out[65]);

#endif
