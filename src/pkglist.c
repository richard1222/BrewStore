#include "pkglist.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static int has_suffix_ci(const char *s, const char *suffix) {
    size_t ns = strlen(s), nf = strlen(suffix), i;
    if (ns < nf) return 0;
    s += ns - nf;
    for (i = 0; i < nf; i++) {
        char a = s[i], b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return 0;
    }
    return 1;
}

static int cmp_pkg(const BsPkgFile *a, const BsPkgFile *b) {
    if (a->mtime != b->mtime) return a->mtime > b->mtime ? -1 : 1;
    return strcmp(a->name, b->name);
}

int bs_pkg_scan(const char *dir, BsPkgFile *out, int max,
                long long *total_out) {
    DIR *d;
    struct dirent *de;
    int n = 0, i, j;
    long long total = 0;
    if (!dir || !out || max <= 0) return -1;
    d = opendir(dir);
    if (!d) return -1;
    while ((de = readdir(d)) != NULL && n < max) {
        char path[1024];
        struct stat st;
        int is_part;
        if (de->d_name[0] == '.') continue;
        if (strlen(de->d_name) >= sizeof(out[n].name)) continue;
        if (has_suffix_ci(de->d_name, ".pkg.part")) is_part = 1;
        else if (has_suffix_ci(de->d_name, ".pkg")) is_part = 0;
        else continue;
        if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name)
                >= (int)sizeof(path))
            continue;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        memset(&out[n], 0, sizeof(out[n]));
        memcpy(out[n].name, de->d_name, strlen(de->d_name));
        out[n].size = (long long)st.st_size;
        out[n].mtime = (long)st.st_mtime;
        out[n].is_part = is_part;
        total += out[n].size;
        n++;
    }
    closedir(d);
    for (i = 1; i < n; i++) {
        BsPkgFile tmp = out[i];
        for (j = i - 1; j >= 0 && cmp_pkg(&out[j], &tmp) > 0; j--)
            out[j + 1] = out[j];
        out[j + 1] = tmp;
    }
    if (total_out) *total_out = total;
    return n;
}
