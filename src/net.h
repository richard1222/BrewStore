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

/* GET url into a fresh malloc'd buffer (binary-safe; used for
 * screenshots). The transfer aborts once it exceeds cap bytes.
 * Returns 0 when an HTTP response arrived (any status; check
 * *http_code), -1 on transport failure, -2 when the body exceeded
 * cap. On 0, *out owns the buffer (caller frees) and *len_out is
 * its length. On failure *out is NULL. */
int bs_net_fetch_mem(const char *url, unsigned char **out,
                     size_t *len_out, size_t cap, long *http_code);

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
 * If part_path already holds bytes from a kept .part (a cancelled
 * run), the transfer resumes with a Range request and the
 * existing bytes are rolled into the hash first.
 *
 * SIZE CHECK: the only byte-count expectation is the HTTP
 * response's own Content-Length for this transfer - for a
 * resumed transfer, the expected total is the .part bytes plus
 * the remaining Content-Length. When the response carries no
 * Content-Length there is no size expectation at all. The
 * store's human size label ("508 KB") is rounded display text:
 * it is NEVER an expected size and never a pass/fail input (it
 * once was, and it rejected a perfectly downloaded 521,152-byte
 * file for not being 508,000 bytes). The SHA-256 comparison
 * against the store's published hash remains the final
 * authority on whether a download is kept.
 * On BS_DL_OK, sha_hex_out holds the digest of the whole file;
 * the caller compares it with the store's published hash and only
 * then renames .part to the final name. This function never
 * renames anything itself. */
int bs_net_download(const char *url, const char *part_path,
                    BsProgressFn progress, void *progress_ctx,
                    char sha_hex_out[65]);

/* ---------- v1.03: step-driven download sessions ----------
 * The same engine as bs_net_download, but the transfer advances
 * in bounded steps (curl_multi) so the caller stays in charge of
 * the frame loop: BrewStore's background downloads run one step
 * per frame while the user keeps browsing. SINGLE-THREADED by
 * design - every step runs on the caller's thread, callbacks
 * fire only inside bs_dl_step, and no state is shared with
 * another thread, so there is nothing to lock. (libcurl/mbedTLS
 * thread-safety on this stack is unproven; a cooperative engine
 * gets the same user-visible result with none of that risk.)
 *
 * bs_dl_begin returns a BS_DL_* code (BS_DL_OK = started).
 * bs_dl_step advances the transfer for at most budget_ms and
 * returns 1 while running, 0 once finished; then bs_dl_result
 * yields the same terminal code bs_net_download would have
 * returned and, on BS_DL_OK, the whole-file SHA-256.
 * bs_dl_cancel asks the transfer to stop (the .part is kept and
 * resumes later, exactly like a modal cancel). bs_dl_free
 * releases the session in any state. */
typedef struct BsDlSession BsDlSession;
int  bs_dl_begin(const char *url, const char *part_path,
                 BsProgressFn progress, void *progress_ctx,
                 BsDlSession **out);
int  bs_dl_step(BsDlSession *s, int budget_ms);
int  bs_dl_result(BsDlSession *s, char sha_hex_out[65]);
void bs_dl_cancel(BsDlSession *s);
void bs_dl_free(BsDlSession *s);

/* Pure size-expectation arithmetic, shared by the engine and the
 * host tests. content_length is the response's Content-Length
 * for THIS transfer (the remaining bytes when resuming), or -1
 * when the response gave none. */
static inline long long bs_dl_expected_total(long long base,
                                             long long content_length) {
    return content_length >= 0 ? base + content_length : -1;
}
/* 1 when the byte counts agree, or when there is no expectation
 * (expected_total < 0) and the hash alone decides. */
static inline int bs_dl_size_matches(long long expected_total,
                                     long long total_bytes) {
    return expected_total < 0 || expected_total == total_bytes;
}

#endif
