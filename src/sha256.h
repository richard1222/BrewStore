#ifndef BS_SHA256_H
#define BS_SHA256_H
#include <stddef.h>
#include <stdint.h>

/* SHA-256 (FIPS 180-4), dependency-free so the integrity check is
 * host-testable and does not depend on the TLS library. Same proven
 * implementation lineage as Neon Lounge's updater and Boot Gallery. */
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    uint32_t datalen;
} BS_SHA256_CTX;

void bs_sha256_init(BS_SHA256_CTX *ctx);
void bs_sha256_update(BS_SHA256_CTX *ctx, const uint8_t data[], size_t len);
void bs_sha256_final(BS_SHA256_CTX *ctx, uint8_t hash[32]);
void bs_sha256_hex(const uint8_t hash[32], char out[65]);
/* Hash a whole file; 0 on success, hex_out receives 64 lowercase
 * hex chars + NUL. */
int bs_sha256_file(const char *path, char hex_out[65]);

#endif
