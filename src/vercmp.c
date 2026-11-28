#include "vercmp.h"
#include <stddef.h>

int bs_ver_parse(const char *s, BsVer *out) {
    int n = 0;
    if (!s || !out) return -1;
    out->n = 0;
    if (*s == 'v' || *s == 'V') s++;
    if (!(*s >= '0' && *s <= '9')) return -1;
    while (n < BS_VER_MAX_COMP) {
        long v = 0;
        if (!(*s >= '0' && *s <= '9')) return -1;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (*s - '0');
            if (v > 99999) return -1;
            s++;
        }
        out->comp[n++] = (int)v;
        if (*s == '.') { s++; continue; }
        break; /* suffix ('-beta', '+build', trailing letter): ignore */
    }
    if (*s == '.' ) return -1; /* ran out of component slots mid-version */
    out->n = n;
    return n > 0 ? 0 : -1;
}

int bs_ver_compare(const BsVer *a, const BsVer *b) {
    int ac[BS_VER_MAX_COMP], bc[BS_VER_MAX_COMP];
    int an = a->n, bn = b->n, i, n;
    for (i = 0; i < an; i++) ac[i] = a->comp[i];
    for (i = 0; i < bn; i++) bc[i] = b->comp[i];
    /* SFO two-component vs X.Y.Z with a zero major: drop the
     * leading zero so "01.09" and "0.1.9" compare equal. */
    if (an == 2 && bn == 3 && bc[0] == 0) {
        bc[0] = bc[1]; bc[1] = bc[2]; bn = 2;
    } else if (bn == 2 && an == 3 && ac[0] == 0) {
        ac[0] = ac[1]; ac[1] = ac[2]; an = 2;
    }
    n = an > bn ? an : bn;
    for (i = 0; i < n; i++) {
        int av = i < an ? ac[i] : 0;
        int bv = i < bn ? bc[i] : 0;
        if (av < bv) return -1;
        if (av > bv) return 1;
    }
    return 0;
}

int bs_ver_cmp_str(const char *a, const char *b) {
    BsVer va, vb;
    if (bs_ver_parse(a, &va) || bs_ver_parse(b, &vb)) return -2;
    return bs_ver_compare(&va, &vb);
}
