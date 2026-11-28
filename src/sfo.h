#ifndef BS_SFO_H
#define BS_SFO_H
#include <stddef.h>

/* Minimal read-only PARAM.SFO parser, ported from SaberUpdate
 * (same author, same family conventions). An SFO is a key/value
 * table: a header, an index of entries (key offset, data format,
 * lengths, data offset), then a key table and a data table. All
 * integers are little-endian. Every offset is bounds-checked
 * against the buffer so a corrupt or truncated SFO fails cleanly
 * instead of reading out of bounds. */

/* Copy the NUL-terminated string stored under `key` into out
 * (always NUL-terminated when out_size > 0). Returns 0 on success,
 * -1 if the buffer is not a plausible SFO, the key is absent, or
 * the entry is not a string. */
int bs_sfo_get_string(const unsigned char *buf, size_t len,
                      const char *key, char *out, size_t out_size);

/* Convenience wrapper: read a whole SFO file (capped at 256 KB)
 * and extract TITLE_ID / APP_VER / TITLE. Any field may be NULL.
 * Returns 0 when the file parsed and TITLE_ID was found. */
int bs_sfo_read_file(const char *path, char *title_id, size_t title_id_size,
                     char *app_ver, size_t app_ver_size,
                     char *title, size_t title_size);

#endif
