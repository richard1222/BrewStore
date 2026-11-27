#include "net.h"
#include "sha256.h"
#include "version.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <curl/curl.h>
#include <net/net.h>
#include <net/netctl.h>
#include <sysutil/sysutil.h>
#include <unistd.h>

static int g_net_ready;
static char g_ca_bundle[768];

/* Download-path checkpoints: raw stdio appends to the app log,
 * the same discipline as main.c's boot_cp (no mutex, no SDL -
 * nothing in the checkpoint path may itself be able to block).
 * Used to bracket every step of the press -> transfer window so
 * any hang names its step in brewstore.log. */
static void dl_cp(const char *fmt, ...) {
    char line[640];
    va_list ap;
    FILE *f;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    f = fopen(BS_LOG_PATH, "a");
    if (f) {
        fputs("dl: ", f);
        fputs(line, f);
        fputc('\n', f);
        fclose(f);
    }
}

/* The store sits behind Cloudflare bot filtering: a bare
 * app-named agent is a good way to earn a 403, so store requests
 * present as a desktop browser (the data itself is public). */
static const char *store_ua(void) {
    return "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
           "AppleWebKit/537.36 (KHTML, like Gecko) "
           "Chrome/120.0.0.0 Safari/537.36";
}

int bs_net_init(const char *assets_dir) {
    FILE *f;
    int i;
    if (g_net_ready) return 0;
    if (!assets_dir) return -2;
    if (snprintf(g_ca_bundle, sizeof(g_ca_bundle), "%scerts/cacert.pem",
                 assets_dir) >= (int)sizeof(g_ca_bundle))
        return -2;
    /* Fail closed: no CA bundle, no TLS at all. */
    f = fopen(g_ca_bundle, "rb");
    if (!f) return -2;
    fclose(f);
    if (netInitialize() != 0) return -1;
    if (netCtlInit() != 0) { netFinalizeNetwork(); return -1; }
    /* Best effort DHCP wait (Neon pattern): a just-booted console
     * may still be waiting for an address. */
    for (i = 0; i < 50; i++) {
        s32 state = 0;
        if (netCtlGetState(&state) != 0) break;
        if (state == NET_CTL_STATE_IPObtained ||
            state == NET_CTL_STATE_Disconnected) break;
        usleep(100000);
    }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        netCtlTerm();
        netFinalizeNetwork();
        return -3;
    }
    g_net_ready = 1;
    return 0;
}

void bs_net_shutdown(void) {
    if (!g_net_ready) return;
    curl_global_cleanup();
    netCtlTerm();
    netFinalizeNetwork();
    g_net_ready = 0;
}

/* TLS + protocol policy shared by every request: certificates
 * always verified, plain HTTP never used (the store is HTTPS;
 * the one http:// link pattern it emits redirects to HTTPS and
 * is never followed into plain HTTP), redirects capped. */
static CURL *easy_new(const char *url, long timeout) {
    CURL *c = curl_easy_init();
    if (!c) return NULL;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, store_ua());
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_CAINFO, g_ca_bundle);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS, (long)CURLPROTO_HTTPS);
    return c;
}

/* ---------- page fetches ---------- */

typedef struct { char *buf; size_t len, cap; } MemBuf;

static size_t mem_write(void *ptr, size_t size, size_t nmemb, void *userdata) {
    MemBuf *m = (MemBuf *)userdata;
    size_t n = size * nmemb;
    if (m->len + n >= m->cap) return 0; /* overflow: abort transfer */
    memcpy(m->buf + m->len, ptr, n);
    m->len += n;
    m->buf[m->len] = 0;
    return n;
}

static int progress_idle(void *clientp, double dltotal, double dlnow,
                         double ultotal, double ulnow) {
    (void)clientp; (void)dltotal; (void)dlnow; (void)ultotal; (void)ulnow;
    sysUtilCheckCallback(); /* keep PS-button/XMB events flowing */
    return 0;
}

int bs_net_fetch(const char *url, char *buf, unsigned long cap, long *http_code) {
    MemBuf mem;
    CURL *c;
    CURLcode rc;
    struct curl_slist *hdr = NULL;
    if (!g_net_ready || !url || !buf || cap < 2) return -1;
    mem.buf = buf; mem.len = 0; mem.cap = cap;
    buf[0] = 0;
    c = easy_new(url, 25L);
    if (!c) return -1;
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, mem_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &mem);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_PROGRESSFUNCTION, progress_idle);
    hdr = curl_slist_append(hdr, "Accept: text/html,application/xhtml+xml,*/*;q=0.8");
    hdr = curl_slist_append(hdr, "Accept-Language: en-US,en;q=0.9");
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
    rc = curl_easy_perform(c);
    if (rc == CURLE_OK && http_code)
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, http_code);
    curl_slist_free_all(hdr);
    curl_easy_cleanup(c);
    return rc == CURLE_OK ? 0 : -1;
}

/* ---------- PKG downloads ---------- */

#define BS_DL_HARD_CAP (1024LL * 1024LL * 1024LL) /* 1 GiB: store PKGs are homebrew-sized */

typedef struct {
    FILE *f;
    BS_SHA256_CTX sha;
    long long base;        /* bytes already on disk (resume offset) */
    long long written;     /* bytes written by this transfer */
    long long total_hint;  /* expected size, -1 if unknown */
    int io_error;
    int range_bad;         /* resume answered without a valid 206 */
    long http_code;
    BsProgressFn progress;
    void *progress_ctx;
    int cancel;
    int logged_first_write;
    int logged_first_progress;
} DlState;

static size_t dl_header(void *ptr, size_t size, size_t nmemb, void *userdata) {
    DlState *d = (DlState *)userdata;
    size_t n = size * nmemb;
    /* While resuming, validate the Content-Range start matches the
     * offset we asked for (SaberFetch's H2 lesson): a 206 for the
     * wrong range would silently corrupt the file. A 200 status
     * line means the server ignored the Range entirely and is
     * sending the whole file, which is just as corrupting when
     * appended; flag it too (caller deletes .part, retries fresh). */
    if (d->base > 0 && n >= 5 && memcmp(ptr, "HTTP/", 5) == 0) {
        char line[128];
        size_t ln = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
        memcpy(line, ptr, ln);
        line[ln] = 0;
        if (strstr(line, " 200 ") != NULL || strstr(line, " 200\r") != NULL ||
            strstr(line, " 200\n") != NULL) d->range_bad = 1;
    }
    if (d->base > 0 && n > 15 && memcmp(ptr, "Content-Range:", 14) == 0) {
        char line[128];
        long long start = -1;
        size_t ln = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
        memcpy(line, ptr, ln);
        line[ln] = 0;
        if (sscanf(line + 14, " bytes %lld-", &start) == 1 && start != d->base)
            d->range_bad = 1;
    }
    return n;
}

static size_t dl_write(void *ptr, size_t size, size_t nmemb, void *userdata) {
    DlState *d = (DlState *)userdata;
    size_t n = size * nmemb;
    if (!d->logged_first_write) {
        d->logged_first_write = 1;
        dl_cp("first byte arrived (%u bytes in first chunk)", (unsigned)n);
    }
    if (d->range_bad) return 0;
    if (d->base + d->written + (long long)n > BS_DL_HARD_CAP) return 0;
    if (fwrite(ptr, 1, n, d->f) != n) { d->io_error = 1; return 0; }
    bs_sha256_update(&d->sha, (const unsigned char *)ptr, n);
    d->written += (long long)n;
    return n;
}

static int dl_xferinfo(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                       curl_off_t ultotal, curl_off_t ulnow) {
    DlState *d = (DlState *)clientp;
    long long total;
    (void)ultotal; (void)ulnow;
    if (!d->logged_first_progress) {
        d->logged_first_progress = 1;
        dl_cp("first progress tick (dlnow=%lld)", (long long)dlnow);
    }
    sysUtilCheckCallback();
    total = d->total_hint > 0 ? d->total_hint
                              : (dltotal > 0 ? d->base + (long long)dltotal : -1);
    if (d->progress &&
        d->progress(d->progress_ctx, d->base + (long long)dlnow, total))
        d->cancel = 1;
    return d->cancel ? 1 : 0;
}

/* Roll the bytes already sitting in part_path into the hash, so a
 * resumed transfer's digest covers the whole file. Returns the
 * byte count, or -1 on a read error. */
static long long hash_existing(const char *part_path, BS_SHA256_CTX *sha) {
    unsigned char chunk[65536];
    long long total = 0;
    FILE *f;
    dl_cp("hashing existing .part %s", part_path);
    f = fopen(part_path, "rb");
    if (!f) { dl_cp("hash existing: open failed"); return -1; }
    for (;;) {
        size_t n = fread(chunk, 1, sizeof(chunk), f);
        if (n > 0) {
            bs_sha256_update(sha, chunk, n);
            total += (long long)n;
        }
        if (n < sizeof(chunk)) {
            if (ferror(f)) { fclose(f); dl_cp("hash existing: read error"); return -1; }
            break;
        }
    }
    fclose(f);
    dl_cp("hash existing done %lld bytes", total);
    return total;
}

int bs_net_download(const char *url, const char *part_path,
                    long long expected_size,
                    BsProgressFn progress, void *progress_ctx,
                    char sha_hex_out[65]) {
    DlState d;
    CURL *c;
    CURLcode rc;
    uint8_t hash[32];
    struct stat st;
    if (!g_net_ready || !url || !part_path || !sha_hex_out) return BS_DL_ERR_TRANSPORT;
    memset(&d, 0, sizeof(d));
    d.progress = progress;
    d.progress_ctx = progress_ctx;
    d.total_hint = expected_size;
    bs_sha256_init(&d.sha);
    dl_cp("engine enter url=%s part=%s expected=%lld", url, part_path,
          expected_size);

    /* Resume decision: a .part that is a strict prefix of the
     * expected file resumes; anything else starts over. A .part
     * that already holds the whole file just gets hashed. */
    if (expected_size > 0 && stat(part_path, &st) == 0) {
        long long have = (long long)st.st_size;
        if (have == expected_size) {
            if (hash_existing(part_path, &d.sha) == have) {
                bs_sha256_final(&d.sha, hash);
                bs_sha256_hex(hash, sha_hex_out);
                return BS_DL_OK;
            }
            /* Partial hash state must not leak into a fresh
             * transfer below, or a good download would fail its
             * own hash check. */
            bs_sha256_init(&d.sha);
        } else if (have > 0 && have < expected_size) {
            if (hash_existing(part_path, &d.sha) == have)
                d.base = have;
            else
                bs_sha256_init(&d.sha); /* unreadable prefix: fresh */
        }
    }

    dl_cp("resume decision done base=%lld", d.base);
    d.f = fopen(part_path, d.base > 0 ? "ab" : "wb");
    if (!d.f) { dl_cp("fopen failed for %s", part_path); return BS_DL_ERR_IO; }
    dl_cp("file created/opened %s (mode %s)", part_path,
          d.base > 0 ? "append" : "write");
    c = easy_new(url, 900L);
    if (!c) { fclose(d.f); dl_cp("curl init failed"); return BS_DL_ERR_TRANSPORT; }
    if (d.base > 0)
        curl_easy_setopt(c, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)d.base);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, dl_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &d);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, dl_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &d);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, dl_xferinfo);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &d);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    /* Abort a stalled (not merely slow) transfer. */
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 512L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    dl_cp("perform begin (connect timeout 10s, total 900s, low-speed abort 512 B/s for 30s)");
    rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &d.http_code);
    dl_cp("perform returned rc=%d http=%ld written=%lld",
          (int)rc, d.http_code, d.written);
    curl_easy_cleanup(c);
    if (fclose(d.f) != 0 && rc == CURLE_OK) rc = CURLE_WRITE_ERROR;
    if (d.cancel) return BS_DL_CANCELLED;
    if (d.io_error) return BS_DL_ERR_IO;
    if (d.range_bad) return BS_DL_ERR_RANGE;
    if (rc != CURLE_OK) return BS_DL_ERR_TRANSPORT;
    if (d.base > 0 && d.http_code != 206) return BS_DL_ERR_RANGE;
    if (d.base == 0 && d.http_code != 200) return BS_DL_ERR_HTTP;
    /* Chunked responses carry no Content-Length for curl to check
     * a short body against; the store's published size is the
     * authority when we have one. */
    if (expected_size > 0 && d.base + d.written != expected_size)
        return BS_DL_ERR_SIZE;
    bs_sha256_final(&d.sha, hash);
    bs_sha256_hex(hash, sha_hex_out);
    return BS_DL_OK;
}
