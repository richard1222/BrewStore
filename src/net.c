#include "net.h"
#include "sha256.h"
#include "version.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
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

/* ---------- capped binary fetches (screenshots) ---------- */

typedef struct {
    unsigned char *buf;
    size_t len, cap, limit;
    int over;
} GrowBuf;

static size_t grow_write(void *ptr, size_t size, size_t nmemb, void *userdata) {
    GrowBuf *m = (GrowBuf *)userdata;
    size_t n = size * nmemb;
    if (m->len + n > m->limit) { m->over = 1; return 0; }
    if (m->len + n > m->cap) {
        size_t want = m->cap ? m->cap : 65536;
        unsigned char *nb;
        while (want < m->len + n) want *= 2;
        nb = (unsigned char *)realloc(m->buf, want);
        if (!nb) { m->over = 1; return 0; }
        m->buf = nb;
        m->cap = want;
    }
    memcpy(m->buf + m->len, ptr, n);
    m->len += n;
    return n;
}

int bs_net_fetch_mem(const char *url, unsigned char **out,
                     size_t *len_out, size_t cap, long *http_code) {
    GrowBuf mem;
    CURL *c;
    CURLcode rc;
    if (!g_net_ready || !url || !out || !len_out || cap == 0) return -1;
    *out = NULL;
    *len_out = 0;
    memset(&mem, 0, sizeof(mem));
    mem.limit = cap;
    c = easy_new(url, 60L);
    if (!c) return -1;
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, grow_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &mem);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_PROGRESSFUNCTION, progress_idle);
    rc = curl_easy_perform(c);
    if (rc == CURLE_OK && http_code)
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, http_code);
    curl_easy_cleanup(c);
    if (mem.over) {
        free(mem.buf);
        return -2;
    }
    if (rc != CURLE_OK) {
        free(mem.buf);
        return -1;
    }
    if (!mem.buf) {
        mem.buf = (unsigned char *)malloc(1);
        if (!mem.buf) return -1;
    }
    *out = mem.buf;
    *len_out = mem.len;
    return 0;
}

/* ---------- PKG downloads ---------- */

#define BS_DL_HARD_CAP (1024LL * 1024LL * 1024LL) /* 1 GiB: store PKGs are homebrew-sized */

typedef struct {
    FILE *f;
    BS_SHA256_CTX sha;
    long long base;        /* bytes already on disk (resume offset) */
    long long written;     /* bytes written by this transfer */
    long long cl_seen;     /* last dltotal from xferinfo: this
                              transfer's Content-Length, -1 unknown */
    int io_error;
    int range_bad;         /* resume answered without a valid 206 */
    int cap_hit;           /* known total exceeds the 1 GiB cap */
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
    /* The response's own Content-Length (dltotal on a resumed
     * transfer counts only the remaining bytes) is the one true
     * size source - never the store's rounded display label. */
    if (dltotal >= 0) d->cl_seen = (long long)dltotal;
    total = dltotal > 0 ? d->base + (long long)dltotal : -1;
    /* 1 GiB cap, judged on the real Content-Length when known
     * (dl_write also enforces it on the bytes as they land). */
    if (total > BS_DL_HARD_CAP) { d->cap_hit = 1; return 1; }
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

struct BsDlSession {
    DlState d;
    CURL *easy;
    CURLM *multi;
    int finished;
    int final_rc;
    char sha_hex[65];
};

/* Terminal path shared by the step engine and the wrapper:
 * identical checks, in the identical order, to the v1.01/v1.02
 * monolithic download (see the bs_net_download contract in
 * net.h). rc is the transfer's CURLcode. */
static void dl_finalize(BsDlSession *s, CURLcode rc) {
    DlState *d = &s->d;
    uint8_t hash[32];
    {
        double cl = -1.0;
        curl_easy_getinfo(s->easy, CURLINFO_RESPONSE_CODE, &d->http_code);
        curl_easy_getinfo(s->easy, CURLINFO_CONTENT_LENGTH_DOWNLOAD, &cl);
        if (cl >= 0.0) d->cl_seen = (long long)(cl + 0.5);
    }
    dl_cp("perform returned rc=%d http=%ld written=%lld",
          (int)rc, d->http_code, d->written);
    if (d->f) {
        if (fclose(d->f) != 0 && rc == CURLE_OK) rc = CURLE_WRITE_ERROR;
        d->f = NULL;
    }
    s->finished = 1;
    if (d->cancel) { s->final_rc = BS_DL_CANCELLED; return; }
    if (d->io_error) { s->final_rc = BS_DL_ERR_IO; return; }
    if (d->range_bad) { s->final_rc = BS_DL_ERR_RANGE; return; }
    if (d->cap_hit) { s->final_rc = BS_DL_ERR_SIZE; return; }
    if (rc != CURLE_OK) { s->final_rc = BS_DL_ERR_TRANSPORT; return; }
    /* Resume asked for bytes past the end of the file: the .part
     * already holds the whole file. Its bytes are hashed in; the
     * caller's SHA-256 check decides whether they are right. */
    if (d->base > 0 && d->http_code == 416 && d->written == 0) {
        dl_cp("resume: 416 - .part already holds the whole file");
        bs_sha256_final(&d->sha, hash);
        bs_sha256_hex(hash, s->sha_hex);
        s->final_rc = BS_DL_OK;
        return;
    }
    if (d->base > 0 && d->http_code != 206) { s->final_rc = BS_DL_ERR_RANGE; return; }
    if (d->base == 0 && d->http_code != 200) { s->final_rc = BS_DL_ERR_HTTP; return; }
    /* Size check against the response's real Content-Length only:
     * expected total = .part base + this transfer's length. No
     * Content-Length (chunked) means no expectation - curl's own
     * completeness checks plus the SHA-256 decide. The store's
     * rounded human label is never consulted here. */
    {
        long long expected_total = bs_dl_expected_total(d->base, d->cl_seen);
        if (expected_total >= 0)
            dl_cp("expect: total %lld bytes (content-length %lld + "
                  "resume base %lld); have %lld",
                  expected_total, d->cl_seen, d->base, d->base + d->written);
        else
            dl_cp("expect: none (response gave no content-length); "
                  "have %lld, hash decides", d->base + d->written);
        if (!bs_dl_size_matches(expected_total, d->base + d->written)) {
            s->final_rc = BS_DL_ERR_SIZE;
            return;
        }
    }
    bs_sha256_final(&d->sha, hash);
    bs_sha256_hex(hash, s->sha_hex);
    s->final_rc = BS_DL_OK;
}

int bs_dl_begin(const char *url, const char *part_path,
                BsProgressFn progress, void *progress_ctx,
                BsDlSession **out) {
    BsDlSession *s;
    DlState *d;
    struct stat st;
    if (!out) return BS_DL_ERR_TRANSPORT;
    *out = NULL;
    if (!g_net_ready || !url || !part_path) return BS_DL_ERR_TRANSPORT;
    s = (BsDlSession *)calloc(1, sizeof(*s));
    if (!s) return BS_DL_ERR_TRANSPORT;
    d = &s->d;
    d->progress = progress;
    d->progress_ctx = progress_ctx;
    d->cl_seen = -1;
    bs_sha256_init(&d->sha);
    dl_cp("engine enter url=%s part=%s expect=content-length "
          "(store size label is display only)", url, part_path);

    /* Resume decision: we no longer know the file's true size up
     * front (the store label is rounded and untrusted), so any
     * existing .part is treated as a prefix and resumed with a
     * Range request; the response's Content-Length then sets the
     * expectation (base + remaining). A .part that already holds
     * the whole file gets a 416 back, handled in dl_finalize -
     * its bytes are already hashed in, and the caller's SHA-256
     * check is the authority on whether they are the right bytes.
     * An unreadable .part starts over (fopen "wb" truncates it). */
    if (stat(part_path, &st) == 0 && st.st_size > 0) {
        long long have = (long long)st.st_size;
        if (hash_existing(part_path, &d->sha) == have)
            d->base = have;
        else
            bs_sha256_init(&d->sha); /* unreadable prefix: fresh */
    }

    dl_cp("resume decision done base=%lld", d->base);
    d->f = fopen(part_path, d->base > 0 ? "ab" : "wb");
    if (!d->f) {
        dl_cp("fopen failed for %s", part_path);
        free(s);
        return BS_DL_ERR_IO;
    }
    dl_cp("file created/opened %s (mode %s)", part_path,
          d->base > 0 ? "append" : "write");
    s->easy = easy_new(url, 900L);
    if (!s->easy) {
        fclose(d->f);
        d->f = NULL;
        free(s);
        dl_cp("curl init failed");
        return BS_DL_ERR_TRANSPORT;
    }
    if (d->base > 0)
        curl_easy_setopt(s->easy, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)d->base);
    curl_easy_setopt(s->easy, CURLOPT_WRITEFUNCTION, dl_write);
    curl_easy_setopt(s->easy, CURLOPT_WRITEDATA, d);
    curl_easy_setopt(s->easy, CURLOPT_HEADERFUNCTION, dl_header);
    curl_easy_setopt(s->easy, CURLOPT_HEADERDATA, d);
    curl_easy_setopt(s->easy, CURLOPT_XFERINFOFUNCTION, dl_xferinfo);
    curl_easy_setopt(s->easy, CURLOPT_XFERINFODATA, d);
    curl_easy_setopt(s->easy, CURLOPT_NOPROGRESS, 0L);
    /* Abort a stalled (not merely slow) transfer. */
    curl_easy_setopt(s->easy, CURLOPT_LOW_SPEED_LIMIT, 512L);
    curl_easy_setopt(s->easy, CURLOPT_LOW_SPEED_TIME, 30L);
    s->multi = curl_multi_init();
    if (!s->multi || curl_multi_add_handle(s->multi, s->easy) != CURLM_OK) {
        if (s->multi) curl_multi_cleanup(s->multi);
        curl_easy_cleanup(s->easy);
        fclose(d->f);
        d->f = NULL;
        free(s);
        dl_cp("curl multi init failed");
        return BS_DL_ERR_TRANSPORT;
    }
    dl_cp("perform begin (step engine; connect timeout 10s, total 900s, low-speed abort 512 B/s for 30s)");
    *out = s;
    return BS_DL_OK;
}


/* Millisecond wall clock for the step budget (net.c has no SDL). */
static unsigned long dl_now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (unsigned long)tv.tv_sec * 1000UL
         + (unsigned long)tv.tv_usec / 1000UL;
}

int bs_dl_step(BsDlSession *s, int budget_ms) {
    unsigned long start;
    if (!s || s->finished) return 0;
    if (budget_ms < 0) budget_ms = 0;
    start = dl_now_ms();
    for (;;) {
        int running = 0;
        CURLMcode mc;
        if (s->d.cancel) {
            curl_multi_remove_handle(s->multi, s->easy);
            dl_finalize(s, CURLE_ABORTED_BY_CALLBACK);
            return 0;
        }
        mc = curl_multi_perform(s->multi, &running);
        if (mc != CURLM_OK) {
            curl_multi_remove_handle(s->multi, s->easy);
            dl_finalize(s, CURLE_FAILED_INIT);
            return 0;
        }
        /* A finished transfer posts a DONE message. */
        {
            int queued = 0;
            CURLMsg *msg;
            int done = 0;
            while ((msg = curl_multi_info_read(s->multi, &queued)) != NULL) {
                if (msg->msg == CURLMSG_DONE && msg->easy_handle == s->easy) {
                    CURLcode rc = msg->data.result;
                    curl_multi_remove_handle(s->multi, s->easy);
                    dl_finalize(s, rc);
                    done = 1;
                }
            }
            if (done) return 0;
        }
        if (!running) {
            /* No message but nothing running: treat as complete. */
            curl_multi_remove_handle(s->multi, s->easy);
            dl_finalize(s, CURLE_OK);
            return 0;
        }
        {
            unsigned long elapsed = dl_now_ms() - start;
            int wait_ms;
            if (elapsed >= (unsigned long)budget_ms) return 1;
            wait_ms = (int)((unsigned long)budget_ms - elapsed);
            if (wait_ms > 10) wait_ms = 10;
            curl_multi_wait(s->multi, NULL, 0, wait_ms, NULL);
        }
    }
}

int bs_dl_result(BsDlSession *s, char sha_hex_out[65]) {
    if (!s) return BS_DL_ERR_TRANSPORT;
    if (sha_hex_out) snprintf(sha_hex_out, 65, "%s", s->sha_hex);
    return s->final_rc;
}

void bs_dl_cancel(BsDlSession *s) {
    if (s) s->d.cancel = 1;
}

void bs_dl_free(BsDlSession *s) {
    if (!s) return;
    if (!s->finished) {
        curl_multi_remove_handle(s->multi, s->easy);
        if (s->d.f) {
            fclose(s->d.f);
            s->d.f = NULL;
        }
    }
    if (s->easy) curl_easy_cleanup(s->easy);
    if (s->multi) curl_multi_cleanup(s->multi);
    free(s);
}

int bs_net_download(const char *url, const char *part_path,
                    BsProgressFn progress, void *progress_ctx,
                    char sha_hex_out[65]) {
    BsDlSession *s = NULL;
    int rc = bs_dl_begin(url, part_path, progress, progress_ctx, &s);
    if (rc != BS_DL_OK) return rc;
    while (bs_dl_step(s, 100)) { /* run to completion */ }
    rc = bs_dl_result(s, sha_hex_out);
    bs_dl_free(s);
    return rc;
}
