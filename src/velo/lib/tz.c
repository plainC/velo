/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tz.c
 * @brief Named IANA time-zone offset lookup by parsing OS TZif files (see
 * tz.h).
 *
 * A minimal TZif reader (RFC 8536): find the offset in effect at an instant by
 * binary-searching the transition table (the version-2+ 64-bit block when
 * present, so post-2038 instants resolve). Beyond the last recorded transition
 * the trailing POSIX-TZ footer rule (e.g. EST5EDT,M3.2.0,M11.1.0) is parsed and
 * applied, so far-future DST is correct rather than frozen. All historical,
 * present, and future transitions match the OS — the whole point of reading it.
 */

#include "velo/tz.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <stdatomic.h>      /* the once-loaded system ICU table */
#define WIN32_LEAN_AND_MEAN /* no legacy winsock.h (platform.h rule) */
#include <windows.h> /* GetSystemDirectoryA, MAX_PATH (the icu.dll path) */
#endif

#if defined(_WIN32) || defined(VELO_TZ_ICU_SEAM)
#include "velo/core/dynlib.h" /* the ICU arm opens icu.dll at run time */
#endif
#include "velo/file.h"   /* velo_file_stat (is the root a directory) */
#include "velo/macros.h" /* VELO_THREAD_LOCAL (the abbreviation return buffer) */
#include "velo/types.h"  /* VELO_SUCCESS */

/* The platform-default zoneinfo root (source (b) of tz_source). It is probed on
 * every platform: real Windows has no such directory (so it falls through to
 * the ICU arm), while wine maps the absolute POSIX path onto the host's tree.
 */
#define VELO_TZDIR "/usr/share/zoneinfo"
/* Bound on a zoneinfo root + "/" + zone path. A longer $TZDIR is treated as
 * invalid (falls through) rather than truncated. */
#define VELO_TZ_PATH_MAX 1024
/* Real zone files are a few KiB; cap well above that to bound a bad/huge file.
 */
#define VELO_TZ_MAX_FILE ((long)(1 << 20))

static uint32_t
tz_u32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int32_t
tz_i32(const unsigned char *p)
{
    return (int32_t)tz_u32(p);
}

static int64_t
tz_i64(const unsigned char *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v = (v << 8) | (uint64_t)p[i];
    }
    return (int64_t)v;
}

/* A zone name must be a RELATIVE sub-path of the zoneinfo root with no parent
 * escape and a sane charset — so a hostile "../../etc/shadow" cannot be read.
 */
static bool
tz_name_ok(const char *z)
{
    if (z == NULL || z[0] == '\0' || z[0] == '/') {
        return false;
    }
    size_t n = strlen(z);
    if (n > 200) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = z[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '/' || c == '_' || c == '-' ||
                  c == '+' || c == '.';
        if (!ok) {
            return false;
        }
    }
    return strstr(z, "..") == NULL; /* no parent traversal */
}

/* Read the whole zone file into a malloc'd buffer (caller frees). NULL on any
 * failure; *out_len set on success. */
static unsigned char *
tz_read(const char *root, const char *zone, size_t *out_len)
{
    char path[VELO_TZ_PATH_MAX];
    int k = snprintf(path, sizeof path, "%s/%s", root, zone);
    if (k <= 0 || (size_t)k >= sizeof path) {
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0 || sz > VELO_TZ_MAX_FILE || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    unsigned char *buf = malloc((size_t)sz);
    if (buf == NULL) {
        fclose(f);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    *out_len = (size_t)sz;
    return buf;
}

/* Advance *p past a section of @p count elements of @p elem bytes, staying
 * within @p len. The `count > (len - *p) / elem` test is OVERFLOW-SAFE
 * (division, not `count * elem`), so a hostile 32-bit count in the file cannot
 * wrap the pointer math past the bounds check even where size_t is 32-bit.
 * Requires the invariant *p <= len on entry (held after the header check and
 * preserved here). Returns false if the section would exceed the file. */
static bool
tz_adv(size_t *p, size_t len, uint32_t count, size_t elem)
{
    if (elem != 0 && (size_t)count > (len - *p) / elem) {
        return false;
    }
    *p += (size_t)count * elem;
    return true;
}

/* ========================================================================== */
/* POSIX-TZ footer (the rule governing instants beyond the last transition)   */
/* ========================================================================== */

/* Days since 1970-01-01 for the civil date y-m-d (Hinnant). C's `/` truncates,
 * so the era adjustment keeps the operands non-negative. */
static int64_t
tz_days_from_civil(int64_t y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* The civil YEAR containing days-since-epoch z (civil_from_days, year only). */
static int64_t
tz_year_from_days(int64_t z)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t m = mp < 10 ? mp + 3 : mp - 9;
    return y + (m <= 2 ? 1 : 0);
}

/* Weekday of days-since-epoch z, 0 = Sunday (1970-01-01 was a Thursday = 4). */
static int
tz_weekday(int64_t z)
{
    return (int)(z >= -4 ? (z + 4) % 7 : (z + 5) % 7 + 6);
}

/* Day-of-month of the w-th weekday `d` (0=Sun) of month m, year y — the POSIX
 * `Mm.w.d` rule (w == 5 means the LAST such weekday). */
static int
tz_mwd_day(int64_t y, int m, int w, int d)
{
    int64_t first = tz_days_from_civil(y, m, 1);
    int first_dow = tz_weekday(first);
    int day = 1 + ((d - first_dow + 7) % 7) + (w - 1) * 7;
    if (w >= 5) {
        static const int dim[] = {31, 28, 31, 30, 31, 30,
                                  31, 31, 30, 31, 30, 31};
        int md = dim[m - 1];
        if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) {
            md = 29;
        }
        while (day > md) {
            day -= 7;
        }
    }
    return day;
}

typedef struct {
    int kind;      /* 0 = Mm.w.d, 1 = Jn (no leap day), 2 = n (with leap day) */
    int m, w, day; /* Mm.w.d fields; `day` doubles as the J/n day number */
    int time;      /* local seconds into the day of the transition */
} tz_rule_t;

typedef struct {
    int32_t std_off; /* utoff seconds (east positive) */
    int32_t dst_off;
    char std_name[16];
    char dst_name[16];
    bool has_dst;
    tz_rule_t start;
    tz_rule_t end;
} tz_posix_t;

/* Parse a zone abbreviation at *pp: either a run of >=3 letters, or a quoted
 * <…> form (allowing +/-/digits). Advances *pp. */
static bool
tz_p_name(const char **pp, char *out, size_t cap)
{
    const char *s = *pp;
    size_t j = 0;
    if (*s == '<') {
        s++;
        while (*s != '\0' && *s != '>' && j + 1 < cap) {
            out[j++] = *s++;
        }
        if (*s != '>') {
            return false;
        }
        s++;
    } else {
        while (((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')) &&
               j + 1 < cap) {
            out[j++] = *s++;
        }
        if (j < 3) {
            return false; /* POSIX: an unquoted name is >= 3 letters */
        }
    }
    out[j] = '\0';
    *pp = s;
    return true;
}

/* Parse a run of digits at *pp, CLAMPED to [0, max] so it can never overflow an
 * int on a hostile long run — the whole run is consumed either way (the cursor
 * stays correct), the value just saturates. */
static int
tz_p_num(const char **pp, int max)
{
    const char *s = *pp;
    int v = 0;
    while (*s >= '0' && *s <= '9') {
        if (v < max) {
            v = v * 10 + (*s - '0');
            if (v > max) {
                v = max;
            }
        }
        s++;
    }
    *pp = s;
    return v;
}

/* Parse a POSIX offset `[+-]hh[:mm[:ss]]` at *pp into *out as a utoff in
 * seconds EAST of UTC (POSIX writes offsets WEST-positive, so the sign is
 * inverted). */
static bool
tz_p_offset(const char **pp, int32_t *out)
{
    const char *s = *pp;
    int sign = 1;
    if (*s == '+') {
        s++;
    } else if (*s == '-') {
        sign = -1;
        s++;
    }
    if (*s < '0' || *s > '9') {
        return false;
    }
    int hh =
        tz_p_num(&s, 9999); /* clamped: hh*3600 + … stays well within int */
    int mm = 0;
    int ss = 0;
    if (*s == ':') {
        s++;
        mm = tz_p_num(&s, 999);
    }
    if (*s == ':') {
        s++;
        ss = tz_p_num(&s, 999);
    }
    *out = -(sign * (hh * 3600 + mm * 60 + ss));
    *pp = s;
    return true;
}

/* Parse a `,date[/time]` transition rule at *pp (the comma already consumed).
 * Rejects an out-of-range date — an Mm.w.d with a bad month would index the
 * month-length table out of bounds, so the range checks are load-bearing, not
 * cosmetic. A rejected rule makes the footer fall back to the frozen table
 * offset. */
static bool
tz_p_rule(const char **pp, tz_rule_t *r)
{
    const char *s = *pp;
    if (*s == 'M') {
        s++;
        int mm = tz_p_num(&s, 99);
        if (*s != '.') {
            return false;
        }
        s++;
        int ww = tz_p_num(&s, 99);
        if (*s != '.') {
            return false;
        }
        s++;
        int dd = tz_p_num(&s, 99);
        if (mm < 1 || mm > 12 || ww < 1 || ww > 5 || dd < 0 || dd > 6) {
            return false; /* out of range -> tz_mwd_day must not see it */
        }
        r->kind = 0;
        r->m = mm;
        r->w = ww;
        r->day = dd;
    } else if (*s == 'J' || (*s >= '0' && *s <= '9')) {
        bool julian = *s == 'J';
        if (julian) {
            s++;
        }
        int n = tz_p_num(&s, 99999);
        if (julian ? (n < 1 || n > 365) : (n < 0 || n > 365)) {
            return false;
        }
        r->kind = julian ? 1 : 2;
        r->day = n;
    } else {
        return false;
    }
    /* Optional `/time`; default 02:00:00. POSIX allows a negative or >24h time.
     */
    r->time = 7200;
    if (*s == '/') {
        s++;
        int sign = 1;
        if (*s == '+') {
            s++;
        } else if (*s == '-') {
            sign = -1;
            s++;
        }
        int hh = tz_p_num(&s, 999);
        int mm = 0;
        int ss = 0;
        if (*s == ':') {
            s++;
            mm = tz_p_num(&s, 999);
        }
        if (*s == ':') {
            s++;
            ss = tz_p_num(&s, 999);
        }
        r->time = sign * (hh * 3600 + mm * 60 + ss);
    }
    *pp = s;
    return true;
}

/* Parse a whole POSIX TZ string (e.g. "EST5EDT,M3.2.0,M11.1.0"). */
static bool
tz_parse_posix(const char *s, tz_posix_t *z)
{
    if (!tz_p_name(&s, z->std_name, sizeof z->std_name) ||
        !tz_p_offset(&s, &z->std_off)) {
        return false;
    }
    z->has_dst = false;
    z->dst_off = z->std_off + 3600; /* default: 1h ahead of standard */
    z->dst_name[0] = '\0';
    if (*s == '\0') {
        return true; /* a fixed-offset zone, no DST (e.g. "UTC0", "<-03>3") */
    }
    if (!tz_p_name(&s, z->dst_name, sizeof z->dst_name)) {
        return false;
    }
    z->has_dst = true;
    if (*s == '+' || *s == '-' || (*s >= '0' && *s <= '9')) {
        if (!tz_p_offset(&s, &z->dst_off)) {
            return false;
        }
    }
    /* DST requires the ,start,end rules (every modern zone supplies them). */
    if (*s != ',') {
        return false;
    }
    s++;
    if (!tz_p_rule(&s, &z->start) || *s != ',') {
        return false;
    }
    s++;
    return tz_p_rule(&s, &z->end);
}

/* The UTC instant of a transition rule in a given year. @p off_before is the
 * offset in effect just before the transition (std before the DST start, dst
 * before the DST end), for turning the local wall-clock rule into UTC. */
static int64_t
tz_rule_utc(const tz_rule_t *r, int64_t year, int32_t off_before)
{
    int64_t local_days;
    if (r->kind == 0) { /* Mm.w.d */
        local_days = tz_days_from_civil(year, r->m,
                                        tz_mwd_day(year, r->m, r->w, r->day));
    } else if (r->kind == 1) { /* Jn: 1..365, Feb 29 never counted */
        static const int cum[] = {0,   31,  59,  90,  120, 151,
                                  181, 212, 243, 273, 304, 334};
        int mo = 0;
        while (mo < 11 && r->day > cum[mo + 1]) {
            mo++;
        }
        local_days = tz_days_from_civil(year, mo + 1, r->day - cum[mo]);
    } else { /* n: 0..365, Feb 29 counted */
        local_days = tz_days_from_civil(year, 1, 1) + r->day;
    }
    return local_days * 86400 + r->time - off_before;
}

/* Resolve the offset (and abbreviation) for @p utc from the POSIX-TZ footer
 * that begins at @p foot (`\n<TZ string>\n`). Governs instants beyond the last
 * recorded transition. Returns false when there is no footer or it is a form we
 * do not parse (the caller then keeps the last transition's offset). */
static bool
tz_footer(const unsigned char *buf, size_t foot, size_t len, int64_t utc,
          int64_t *offset, char *abbr, size_t abbr_cap)
{
    if (foot >= len || buf[foot] != '\n') {
        return false;
    }
    size_t s = foot + 1;
    size_t e = s;
    while (e < len && buf[e] != '\n') {
        e++;
    }
    char str[128];
    size_t n = e - s;
    if (n == 0 || n >= sizeof str) {
        return false;
    }
    memcpy(str, buf + s, n);
    str[n] = '\0';

    tz_posix_t z;
    if (!tz_parse_posix(str, &z)) {
        return false;
    }
    const char *name = z.std_name;
    if (z.has_dst) {
        /* Floor division written so INT64_MIN cannot overflow. */
        int64_t year = tz_year_from_days(
            utc >= 0 ? utc / 86400 : -((-(utc + 1)) / 86400) - 1);
        /* Keep the rule-date arithmetic (days * 86400) far from int64 overflow;
         * a year outside this range is not a meaningful civil date anyway, so
         * fall back to the frozen table offset. */
        if (year < 1 || year > 9999) {
            return false;
        }
        int64_t start = tz_rule_utc(&z.start, year, z.std_off);
        int64_t end = tz_rule_utc(&z.end, year, z.dst_off);
        bool dst = start <= end ? (utc >= start && utc < end)
                                : (utc >= start || utc < end);
        *offset = dst ? z.dst_off : z.std_off;
        name = dst ? z.dst_name : z.std_name;
    } else {
        *offset = z.std_off;
    }
    if (abbr != NULL && abbr_cap > 0) {
        size_t j = 0;
        while (name[j] != '\0' && j + 1 < abbr_cap) {
            abbr[j] = name[j];
            j++;
        }
        abbr[j] = '\0';
    }
    return true;
}

/* Parse the TZif header + data block starting at @p hdr, whose transition times
 * are @p tsz bytes (4 for the v1 block, 8 for the v2 block). On success set
 * *offset to the UTC offset (seconds) in effect at @p utc, copy the zone
 * abbreviation for that instant into @p abbr (NUL-terminated, bounded by
 * @p abbr_cap; skipped if @p abbr is NULL), *is_last = whether @p utc is at or
 * beyond the LAST recorded transition (so the POSIX footer governs), *ok =
 * true, and return the byte position just past the block (where the next header
 * / footer begins). Returns 0 on a malformed or out-of-bounds block. */
static size_t
tz_block(const unsigned char *buf, size_t len, size_t hdr, int tsz, int64_t utc,
         int64_t *offset, bool *ok, char *abbr, size_t abbr_cap, bool *is_last)
{
    *ok = false;
    if (hdr > len || len - hdr < 44 || memcmp(buf + hdr, "TZif", 4) != 0) {
        return 0;
    }
    uint32_t isutcnt = tz_u32(buf + hdr + 20);
    uint32_t isstdcnt = tz_u32(buf + hdr + 24);
    uint32_t leapcnt = tz_u32(buf + hdr + 28);
    uint32_t timecnt = tz_u32(buf + hdr + 32);
    uint32_t typecnt = tz_u32(buf + hdr + 36);
    uint32_t charcnt = tz_u32(buf + hdr + 40);
    if (typecnt == 0) {
        return 0; /* every zone has at least one local-time type */
    }
    /* Walk the sections with overflow-safe bounds checks; each records its
     * start before advancing. Order is fixed by RFC 8536. */
    size_t p = hdr + 44; /* p <= len (header check above) */
    size_t trans = p;
    if (!tz_adv(&p, len, timecnt, (size_t)tsz)) {
        return 0;
    }
    size_t idxs = p;
    if (!tz_adv(&p, len, timecnt, 1)) {
        return 0;
    }
    size_t types = p;
    if (!tz_adv(&p, len, typecnt, 6)) { /* ttinfo records */
        return 0;
    }
    size_t desig = p; /* designation (abbreviation) bytes, charcnt long */
    if (!tz_adv(&p, len, charcnt, 1) ||               /* designations */
        !tz_adv(&p, len, leapcnt, (size_t)tsz + 4) || /* leap records */
        !tz_adv(&p, len, isstdcnt, 1) ||              /* std/wall indicators */
        !tz_adv(&p, len, isutcnt, 1)) {               /* UT/local indicators */
        return 0;
    }

    /* Rightmost transition whose time is <= utc. */
    long idx = -1;
    long lo = 0;
    long hi = (long)timecnt - 1;
    while (lo <= hi) {
        long mid = lo + (hi - lo) / 2;
        int64_t tt = tsz == 8 ? tz_i64(buf + trans + (size_t)mid * 8)
                              : (int64_t)tz_i32(buf + trans + (size_t)mid * 4);
        if (tt <= utc) {
            idx = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    /* At or beyond the last recorded transition -> the POSIX footer governs. */
    *is_last = idx == (long)timecnt - 1;

    uint32_t ti;
    if (idx < 0) {
        /* Before the first transition: the first non-DST type (RFC 8536), or
         * type 0 if every type is DST. */
        ti = 0;
        for (uint32_t i = 0; i < typecnt; i++) {
            if (buf[types + (size_t)i * 6u + 4u] == 0) {
                ti = i;
                break;
            }
        }
    } else {
        ti = buf[idxs + (size_t)idx];
    }
    if (ti >= typecnt) {
        return 0; /* corrupt transition-type index */
    }
    *offset = (int64_t)tz_i32(buf + types + (size_t)ti * 6u);

    /* The abbreviation is the NUL-terminated designation at `desig[desigidx]`,
     * bounded by the designations section (charcnt) and the caller's buffer. */
    if (abbr != NULL && abbr_cap > 0) {
        abbr[0] = '\0';
        size_t di = buf[types + (size_t)ti * 6u + 5u]; /* desigidx byte */
        size_t j = 0;
        while (di + j < charcnt && j + 1 < abbr_cap &&
               buf[desig + di + j] != '\0') {
            abbr[j] = (char)buf[desig + di + j];
            j++;
        }
        abbr[j] = '\0';
    }

    *ok = true;
    return p;
}

/* The TZif arm: read + parse <root>/@p zone once, resolving both the offset
 * (seconds, into *off_out) and the abbreviation (into @p abbr, if non-NULL)
 * for @p utc. The v2 (64-bit) block supersedes v1 when present. Returns false
 * on any failure. @p zone has already passed tz_name_ok (tz_lookup checks it
 * once for every arm).
 */
static bool
tz_lookup_tzif(const char *root, const char *zone, int64_t utc,
               int64_t *off_out, char *abbr, size_t abbr_cap)
{
    size_t len = 0;
    unsigned char *buf = tz_read(root, zone, &len);
    if (buf == NULL) {
        return false;
    }
    bool result = false;
    if (len >= 44 && memcmp(buf, "TZif", 4) == 0) {
        unsigned char version = buf[4];
        int64_t off = 0;
        bool ok = false;
        bool is_last = false;
        /* Parse the v1 block; it also tells us where the v2 block begins. */
        size_t after =
            tz_block(buf, len, 0, 4, utc, &off, &ok, abbr, abbr_cap, &is_last);
        if (version >= '2' && after != 0) {
            int64_t off2 = 0;
            bool ok2 = false;
            bool is_last2 = false;
            /* The v2 block (64-bit times) supersedes v1 for post-2038 instants
             * and is otherwise identical; its own end (`foot`) is the footer.
             */
            size_t foot = tz_block(buf, len, after, 8, utc, &off2, &ok2, abbr,
                                   abbr_cap, &is_last2);
            if (foot != 0 && ok2) {
                off = off2;
                ok = true;
                /* Beyond the last table transition, the POSIX-TZ footer carries
                 * the ongoing DST rule — so a far-future instant gets the right
                 * offset/abbreviation, not a frozen last-transition one. */
                if (is_last2) {
                    int64_t foff = 0;
                    if (tz_footer(buf, foot, len, utc, &foff, abbr, abbr_cap)) {
                        off = foff;
                    }
                }
            }
        }
        if (ok) {
            *off_out = off;
            result = true;
        }
    }
    free(buf);
    return result;
}

/* ========================================================================== */
/* ICU arm (Windows' system icu.dll)                                          */
/* ========================================================================== */

/* Compiled on Windows, where it is source (c) of tz_source, and in a test that
 * defines VELO_TZ_ICU_SEAM before including this file (test_tz.c), which
 * drives it against Linux's libicu to prove it matches the TZif arm. A POSIX
 * library build carries none of it. */
#if defined(_WIN32) || defined(VELO_TZ_ICU_SEAM)

/* Windows 10 1903+ ships ICU as the system DLL `icu.dll` with the ICU C API
 * exported under its UNVERSIONED names (`ucal_open`, not `ucal_open_72`):
 * Microsoft's "International Components for Unicode (ICU)" page
 * (learn.microsoft.com/windows/win32/intl/international-components-for-unicode--icu-)
 * lists api_location icu.dll with api_name ucal_open, ucal_get,
 * ucal_getCanonicalTimeZoneID, udat_open, udat_format, … and states that only
 * the C API is exposed. The older 1703-1809 split (icuuc.dll/icuin.dll) needs
 * CoInitializeEx first per the same page, so it is deliberately NOT a
 * fallback: without icu.dll a named zone stays unknown, exactly as before.
 *
 * The ICU types are mirrored here instead of including <icu.h> / ICU unicode
 * headers (neither MinGW nor a Linux build without libicu-dev has the header,
 * and the library is opened at RUN time — there is no link-time dependency).
 * test_tz.c pins these values against the real ICU headers where they exist.
 * Linux's libicu exports VERSIONED names (`ucal_open_78`); only the test seam
 * passes a suffix — the Windows path always resolves suffix "". */
typedef uint16_t tz_uchar_t; /* UChar: one UTF-16 code unit */
typedef int tz_uerr_t;       /* UErrorCode: 0 = U_ZERO_ERROR, > 0 = failure */
typedef int8_t tz_ubool_t;   /* UBool: one byte (int8_t, or C++ `bool`) */

enum {
    TZ_UCAL_GREGORIAN = 1,    /* UCalendarType */
    TZ_UCAL_ZONE_OFFSET = 15, /* UCalendarDateFields */
    TZ_UCAL_DST_OFFSET = 16,  /* UCalendarDateFields */
    TZ_UDAT_PATTERN = -2      /* UDateFormatStyle: format by the pattern */
};

typedef void *(*tz_ucal_open_fn)(const tz_uchar_t *zone, int32_t len,
                                 const char *locale, int type, tz_uerr_t *st);
typedef void (*tz_ucal_close_fn)(void *cal);
typedef void (*tz_ucal_set_millis_fn)(void *cal, double ms, tz_uerr_t *st);
typedef int32_t (*tz_ucal_get_fn)(const void *cal, int field, tz_uerr_t *st);
typedef int32_t (*tz_ucal_canon_fn)(const tz_uchar_t *id, int32_t len,
                                    tz_uchar_t *out, int32_t cap,
                                    tz_ubool_t *is_system, tz_uerr_t *st);
typedef void *(*tz_udat_open_fn)(int time_style, int date_style,
                                 const char *locale, const tz_uchar_t *zone,
                                 int32_t zone_len, const tz_uchar_t *pattern,
                                 int32_t pattern_len, tz_uerr_t *st);
typedef int32_t (*tz_udat_format_fn)(const void *fmt, double ms,
                                     tz_uchar_t *out, int32_t cap, void *pos,
                                     tz_uerr_t *st);
typedef void (*tz_udat_close_fn)(void *fmt);

/* A loaded ICU: the library handle plus the eight entry points the arm uses.
 */
typedef struct {
    velo_dynlib_t lib;
    tz_ucal_open_fn cal_open;
    tz_ucal_close_fn cal_close;
    tz_ucal_set_millis_fn cal_set_millis;
    tz_ucal_get_fn cal_get;
    tz_ucal_canon_fn cal_canon;
    tz_udat_open_fn dat_open;
    tz_udat_format_fn dat_format;
    tz_udat_close_fn dat_close;
} tz_icu_t;

/* Resolve `<name><suffix>` in @p lib into the function pointer at @p out
 * (@p out_size bytes). The object->function pointer conversion is laundered
 * through memcpy, the POSIX idiom module_loader.c uses. */
static bool
tz_icu_sym(velo_dynlib_t lib, const char *name, const char *suffix, void *out,
           size_t out_size)
{
    char full[64];
    int k = snprintf(full, sizeof full, "%s%s", name, suffix);
    if (k <= 0 || (size_t)k >= sizeof full) {
        return false;
    }
    void *sym = velo_dynlib_symbol(lib, full);
    if (sym == NULL || out_size != sizeof sym) {
        return false;
    }
    memcpy(out, (const void *)&sym, out_size);
    return true;
}

/* Close a table from tz_icu_load. NULL-safe. */
static void
tz_icu_unload(tz_icu_t *icu)
{
    if (icu != NULL) {
        velo_dynlib_close(icu->lib);
        free(icu);
    }
}

/* Open the ICU i18n library at @p path and resolve every entry point with the
 * symbol-name @p suffix ("" on Windows; "_78"-style only from the test seam).
 * Returns a malloc'd table (tz_icu_unload frees it), or NULL when the library
 * or ANY entry point is missing — a partial ICU is no ICU. */
static tz_icu_t *
tz_icu_load(const char *path, const char *suffix)
{
    velo_dynlib_t lib = velo_dynlib_open(path);
    if (lib == NULL) {
        return NULL;
    }
    tz_icu_t *icu = calloc(1, sizeof *icu);
    if (icu == NULL) {
        velo_dynlib_close(lib);
        return NULL;
    }
    icu->lib = lib;
    bool ok = tz_icu_sym(lib, "ucal_open", suffix, &icu->cal_open,
                         sizeof icu->cal_open) &&
              tz_icu_sym(lib, "ucal_close", suffix, &icu->cal_close,
                         sizeof icu->cal_close) &&
              tz_icu_sym(lib, "ucal_setMillis", suffix, &icu->cal_set_millis,
                         sizeof icu->cal_set_millis) &&
              tz_icu_sym(lib, "ucal_get", suffix, &icu->cal_get,
                         sizeof icu->cal_get) &&
              tz_icu_sym(lib, "ucal_getCanonicalTimeZoneID", suffix,
                         &icu->cal_canon, sizeof icu->cal_canon) &&
              tz_icu_sym(lib, "udat_open", suffix, &icu->dat_open,
                         sizeof icu->dat_open) &&
              tz_icu_sym(lib, "udat_format", suffix, &icu->dat_format,
                         sizeof icu->dat_format) &&
              tz_icu_sym(lib, "udat_close", suffix, &icu->dat_close,
                         sizeof icu->dat_close);
    if (!ok) {
        tz_icu_unload(icu);
        return NULL;
    }
    return icu;
}

#if defined(_WIN32)
/* The process-wide system ICU, loaded on first use and kept for the process
 * lifetime (never closed: lookups on other threads may be using it). NULL = not
 * tried yet; &g_tz_icu_absent = tried, no usable icu.dll. Two racing first
 * callers each load; the CAS loser unloads its copy, so no lock is needed. */
static _Atomic(tz_icu_t *) g_tz_icu;
static tz_icu_t g_tz_icu_absent;

static const tz_icu_t *
tz_icu_system(void)
{
    tz_icu_t *cur = atomic_load_explicit(&g_tz_icu, memory_order_acquire);
    if (cur == NULL) {
        /* An absolute System32 path, never a bare "icu.dll": LoadLibrary's
         * search order tries the application directory first, so a planted
         * icu.dll next to velo.exe must not be able to hijack the lookup. */
        char path[MAX_PATH + 16];
        UINT n = GetSystemDirectoryA(path, MAX_PATH);
        tz_icu_t *made = NULL;
        if (n > 0 && n < MAX_PATH) {
            memcpy(path + n, "\\icu.dll", sizeof "\\icu.dll");
            made = tz_icu_load(path, "");
        }
        tz_icu_t *want = made != NULL ? made : &g_tz_icu_absent;
        tz_icu_t *expected = NULL;
        if (atomic_compare_exchange_strong_explicit(&g_tz_icu, &expected, want,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire)) {
            cur = want;
        } else {
            tz_icu_unload(made);
            cur = expected;
        }
    }
    return cur == &g_tz_icu_absent ? NULL : cur;
}
#endif

/* DEC-TZWIN-1 — the ICU arm's ABBREVIATION policy, in this one function.
 * ICU's en_US short names (udat pattern "z") are CLDR display names, not IANA
 * designations: many zones get a "GMT+1"-style string (London's summer is
 * "GMT+1", not "BST"; Kolkata is "GMT+5:30", not "IST"). Keep ICU's name only
 * when it already LOOKS like a tz abbreviation — three or more ASCII letters
 * ("EST", "GMT", "UTC"), or the IANA numeric style "+05" / "-0330" — and
 * never a "GMT"/"UTC" name for a nonzero offset; else derive the IANA numeric
 * style from the offset (what zic writes for a zone with no letters
 * abbreviation: "+hh", "+hhmm", or "+hhmmss"). @p icu_name is ICU's UTF-16
 * short name (@p n units; n == 0 when ICU gave none). */
static void
tz_icu_abbr_policy(const tz_uchar_t *icu_name, int32_t n, int64_t offset_sec,
                   char *out, size_t cap)
{
    if (cap == 0) {
        return;
    }
    char ascii[16];
    bool letters = n >= 3 && (size_t)n < sizeof ascii;
    bool numeric =
        (n == 3 || n == 5) && (icu_name[0] == '+' || icu_name[0] == '-');
    for (int32_t i = 0; (letters || numeric) && i < n; i++) {
        tz_uchar_t c = icu_name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) {
            letters = false;
        }
        if (i > 0 && !(c >= '0' && c <= '9')) {
            numeric = false;
        }
        ascii[i] = (char)c; /* i < n < sizeof ascii while either holds */
    }
    if (letters || numeric) {
        ascii[n] = '\0';
        bool zero_name = strcmp(ascii, "GMT") == 0 || strcmp(ascii, "UTC") == 0;
        if (!(zero_name && offset_sec != 0)) {
            (void)snprintf(out, cap, "%s", ascii);
            return;
        }
    }
    int64_t a = offset_sec < 0 ? -offset_sec : offset_sec;
    char sign = offset_sec < 0 ? '-' : '+';
    int hh = (int)(a / 3600);
    int mm = (int)(a / 60 % 60);
    int ss = (int)(a % 60);
    if (ss != 0) {
        (void)snprintf(out, cap, "%c%02d%02d%02d", sign, hh, mm, ss);
    } else if (mm != 0) {
        (void)snprintf(out, cap, "%c%02d%02d", sign, hh, mm);
    } else {
        (void)snprintf(out, cap, "%c%02d", sign, hh);
    }
}

/* ICU's short specific zone name ("EST", "GMT+1") for @p wzone at @p utc_ms
 * into @p out (cap @p cap units); returns its length, 0 when none. Formats the
 * pattern "z" at THAT instant: unlike ucal_getTimeZoneDisplayName, which names
 * the zone as of NOW (so 1846 London read "GMT", not its LMT offset), the
 * formatter picks the name in effect at the instant. */
static int32_t
tz_icu_short_name(const tz_icu_t *icu, const tz_uchar_t *wzone, int32_t n,
                  double utc_ms, tz_uchar_t *out, int32_t cap)
{
    static const tz_uchar_t pattern[1] = {'z'};
    tz_uerr_t st = 0;
    void *fmt = icu->dat_open(TZ_UDAT_PATTERN, TZ_UDAT_PATTERN, "en_US", wzone,
                              n, pattern, 1, &st);
    if (fmt == NULL || st > 0) {
        if (fmt != NULL) {
            icu->dat_close(fmt);
        }
        return 0;
    }
    int32_t len = icu->dat_format(fmt, utc_ms, out, cap, NULL, &st);
    icu->dat_close(fmt);
    return st > 0 || len < 0 || len >= cap ? 0 : len;
}

/* The ICU arm: the offset (and, if @p abbr is non-NULL, the abbreviation per
 * tz_icu_abbr_policy) of @p zone at @p utc. An ID ICU does not know as a
 * SYSTEM zone is rejected up front: ucal_open would otherwise silently fall
 * back to "Etc/Unknown" (GMT), turning a typo into UTC instead of unknown.
 * @p zone has already passed tz_name_ok (ASCII), so widening is a plain copy.
 */
static bool
tz_lookup_icu(const tz_icu_t *icu, const char *zone, int64_t utc,
              int64_t *off_out, char *abbr, size_t abbr_cap)
{
    tz_uchar_t wzone[256];
    size_t n = strlen(zone);
    if (n >= sizeof wzone / sizeof wzone[0]) {
        return false;
    }
    for (size_t i = 0; i <= n; i++) {
        wzone[i] = (tz_uchar_t)(unsigned char)zone[i];
    }
    tz_uerr_t st = 0;
    tz_uchar_t canon[256];
    tz_ubool_t is_system = 0;
    (void)icu->cal_canon(wzone, (int32_t)n, canon, 256, &is_system, &st);
    if (st > 0 || !is_system) {
        return false;
    }
    st = 0;
    void *cal =
        icu->cal_open(wzone, (int32_t)n, "en_US", TZ_UCAL_GREGORIAN, &st);
    if (cal == NULL || st > 0) {
        if (cal != NULL) {
            icu->cal_close(cal);
        }
        return false;
    }
    double utc_ms = (double)utc * 1000.0;
    icu->cal_set_millis(cal, utc_ms, &st);
    int32_t zone_ms = icu->cal_get(cal, TZ_UCAL_ZONE_OFFSET, &st);
    int32_t dst_ms = icu->cal_get(cal, TZ_UCAL_DST_OFFSET, &st);
    icu->cal_close(cal);
    if (st > 0) {
        return false;
    }
    int64_t off = ((int64_t)zone_ms + (int64_t)dst_ms) / 1000;
    if (abbr != NULL && abbr_cap > 0) {
        tz_uchar_t name[32];
        int32_t len =
            tz_icu_short_name(icu, wzone, (int32_t)n, utc_ms, name, 32);
        tz_icu_abbr_policy(name, len, off, abbr, abbr_cap);
    }
    *off_out = off;
    return true;
}
#endif /* _WIN32 || VELO_TZ_ICU_SEAM */

/* ========================================================================== */
/* Data-source order + the public entry points                                */
/* ========================================================================== */

typedef enum {
    TZ_SRC_NONE, /* no database: every zone is unknown */
    TZ_SRC_TZIF, /* a TZif tree; its root was copied into the caller's buffer */
    TZ_SRC_ICU   /* the system ICU (Windows only) */
} tz_source_t;

static bool
tz_is_dir(const char *path)
{
    velo_file_info_t info;
    return velo_file_stat(path, &info) == VELO_SUCCESS && info.is_dir;
}

/* THE data-source order, the one place it is decided (all platforms):
 *   (a) $TZDIR, when set, non-empty, and an existing directory — the glibc /
 *       Python convention; it then wins outright (a zone missing there is
 *       unknown, never looked up elsewhere);
 *   (b) the platform-default TZif root VELO_TZDIR, when it exists;
 *   (c) Windows only: the system ICU (icu.dll, Windows 10 1903+);
 *   else none — every zone is unknown and `in_zone` fails `TzError`.
 * An unset, empty, over-long, or non-directory $TZDIR falls through to (b).
 * For TZ_SRC_TZIF the root is copied into @p root (@p cap bytes). */
static tz_source_t
tz_source(char *root, size_t cap)
{
    const char *env = getenv("TZDIR");
    if (env != NULL && env[0] != '\0' && strlen(env) < cap && tz_is_dir(env)) {
        (void)snprintf(root, cap, "%s", env);
        return TZ_SRC_TZIF;
    }
    if (tz_is_dir(VELO_TZDIR)) {
        (void)snprintf(root, cap, "%s", VELO_TZDIR);
        return TZ_SRC_TZIF;
    }
#if defined(_WIN32)
    if (tz_icu_system() != NULL) {
        return TZ_SRC_ICU;
    }
#endif
    return TZ_SRC_NONE;
}

/* Resolve @p zone at @p utc from whichever source tz_source picks. Shared by
 * velo_tz_offset and velo_tz_abbr so both read the same source the same way.
 */
static bool
tz_lookup(const char *zone, int64_t utc, int64_t *off_out, char *abbr,
          size_t abbr_cap)
{
    if (!tz_name_ok(zone)) {
        return false;
    }
    char root[VELO_TZ_PATH_MAX];
    tz_source_t src = tz_source(root, sizeof root);
    if (src == TZ_SRC_TZIF) {
        return tz_lookup_tzif(root, zone, utc, off_out, abbr, abbr_cap);
    }
#if defined(_WIN32)
    if (src == TZ_SRC_ICU) {
        return tz_lookup_icu(tz_icu_system(), zone, utc, off_out, abbr,
                             abbr_cap);
    }
#endif
    return false; /* TZ_SRC_NONE (tz_source picks ICU only on Windows) */
}

int64_t
velo_tz_offset(const char *zone, int64_t utc_seconds)
{
    int64_t off = 0;
    return tz_lookup(zone, utc_seconds, &off, NULL, 0) ? off : VELO_TZ_UNKNOWN;
}

const char *
velo_tz_abbr(const char *zone, int64_t utc_seconds)
{
    /* A per-thread buffer (abbreviations are short — a handful of bytes); the
     * @extern str-return copies it immediately, so it needs no caller free and
     * is thread-safe. "" for an unknown zone. */
    static VELO_THREAD_LOCAL char buf[32];
    int64_t off = 0;
    buf[0] = '\0';
    if (tz_lookup(zone, utc_seconds, &off, buf, sizeof buf)) {
        return buf;
    }
    return "";
}

const char *
velo_tz_source(void)
{
    char root[VELO_TZ_PATH_MAX];
    switch (tz_source(root, sizeof root)) {
    case TZ_SRC_TZIF:
        return "tzif";
    case TZ_SRC_ICU:
        return "icu";
    case TZ_SRC_NONE:
    default:
        return "none";
    }
}
