#include "fileio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int bs_atomic_write(const char *path, const void *data, size_t len) {
    char tmp[1024];
    FILE *f;
    if (!path || (!data && len > 0)) return -1;
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp))
        return -1;
    f = fopen(tmp, "wb");
    if (!f) return -1;
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        remove(tmp);
        return -1;
    }
    if (fflush(f) != 0) {
        fclose(f);
        remove(tmp);
        return -1;
    }
    if (fclose(f) != 0) {
        remove(tmp);
        return -1;
    }
    /* lv2 rename() never replaces: clear the destination first.
     * remove() failing because the file does not exist yet is
     * the normal first-write case, not an error. */
    remove(path);
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return -1;
    }
    return 0;
}

char *bs_read_file(const char *path, size_t cap, size_t *len_out) {
    FILE *f;
    long size;
    char *buf;
    if (!path || cap == 0) return NULL;
    f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    size = ftell(f);
    if (size < 0 || (size_t)size > cap) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    buf = (char *)malloc((size_t)size + 1);
    if (!buf) { fclose(f); return NULL; }
    if (size > 0 && fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    buf[size] = 0;
    if (len_out) *len_out = (size_t)size;
    return buf;
}
