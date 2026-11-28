#ifndef BS_PKGLIST_H
#define BS_PKGLIST_H

/* Downloaded-packages listing (plan section 4): scan a directory
 * (BS_PACKAGES_DIR on the console) for .pkg and .pkg.part files
 * with their sizes and dates. Every number comes from stat() -
 * never from a free-space query, which does not exist in this
 * app. Pure directory walk, host-testable against a temp dir. */

typedef struct {
    char name[224];
    long long size;
    long mtime;             /* unix seconds */
    int is_part;            /* 1 for .pkg.part (an unfinished download) */
} BsPkgFile;

#define BS_PKG_MAX 256

/* Fill out[] with the directory's package files, newest first
 * (mtime descending; name breaks ties). Returns the count, or
 * -1 when the directory cannot be opened. total_out, when
 * non-NULL, receives the summed sizes of the listed files. */
int bs_pkg_scan(const char *dir, BsPkgFile *out, int max,
                long long *total_out);

#endif
