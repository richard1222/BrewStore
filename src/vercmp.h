#ifndef BS_VERCMP_H
#define BS_VERCMP_H

/* Numeric version parsing and comparison, ported from
 * SaberUpdate. Versions are dotted numbers ("1.20", "0.1.9",
 * "v1.10"); comparison is component-wise numeric, so 1.9 < 1.20
 * (a plain string compare gets that wrong).
 *
 * Installed versions come from PARAM.SFO APP_VER, which is always
 * two components ("01.20"). Some apps version as X.Y.Z where the
 * SFO drops a leading zero major: DreamShelf 0.1.9 ships APP_VER
 * "01.09". bs_ver_compare therefore treats a 2-component version
 * and a 3-component version whose first component is 0 as directly
 * comparable (the leading 0 is dropped from the longer side). */

#define BS_VER_MAX_COMP 6

typedef struct {
    int n;
    int comp[BS_VER_MAX_COMP];
} BsVer;

/* Parse a version string. Accepts an optional leading 'v'/'V',
 * dotted numeric components (leading zeros fine), and ignores a
 * suffix starting at '-', '+' or a letter right after a component
 * (e.g. "1.20-beta"). Returns 0 on success, -1 if the string has
 * no leading numeric component or a component is absurd. */
int bs_ver_parse(const char *s, BsVer *out);

/* -1, 0, 1 as a < b, a == b, a > b. */
int bs_ver_compare(const BsVer *a, const BsVer *b);

/* Convenience: parse both and compare. Returns -2 if either side
 * fails to parse. */
int bs_ver_cmp_str(const char *a, const char *b);

#endif
