#ifndef BS_FILEIO_H
#define BS_FILEIO_H
#include <stddef.h>

/* Small file helpers shared by every v1.02 persistence module
 * (queue, favorites, pins, store-index cache, settings).
 *
 * bs_atomic_write is THE write pattern for persisted files in
 * this app (plan section 0): write "<path>.tmp", check every
 * step, then remove() the destination and rename() the temp
 * into place. lv2 rename() refuses to replace an existing
 * destination, so the remove comes first; a crash anywhere
 * leaves either the old file or the new one, never a torn one.
 * Returns 0 on success, -1 on any failure (the temp is removed
 * on failure paths where it was created). */

/* Write len bytes to path atomically. */
int bs_atomic_write(const char *path, const void *data, size_t len);

/* Read a whole file into a fresh malloc'd, NUL-terminated buffer
 * (len_out, when non-NULL, receives the byte count excluding the
 * NUL). cap is a hard size limit; a larger file fails. Returns
 * NULL on any failure. Caller frees. */
char *bs_read_file(const char *path, size_t cap, size_t *len_out);

#endif
