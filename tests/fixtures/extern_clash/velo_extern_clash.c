/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Jukka-Pekka Iivonen */
#include "velo_extern_clash.h"

/* Names of the compiler's own seams. Exported and interposable on purpose: the
 * library's calls below must resolve to these and not to velo's. */
int64_t fail(int64_t a);
int64_t expect(int64_t a);
int64_t intern(int64_t a);
int64_t unify(int64_t a, int64_t b);
int64_t subst(int64_t a);
int64_t scalar(int64_t a);
int64_t tn(int64_t a);
int64_t annotate(int64_t a);
int64_t assignable(int64_t a);
int64_t binding_for(int64_t a);

int64_t
fail(int64_t a)
{
    return a + 1;
}

int64_t
expect(int64_t a)
{
    return a;
}

int64_t
intern(int64_t a)
{
    return a;
}

int64_t
unify(int64_t a, int64_t b)
{
    return a * 1000 + b;
}

int64_t
subst(int64_t a)
{
    return a + 7;
}

int64_t
scalar(int64_t a)
{
    return a;
}

int64_t
tn(int64_t a)
{
    return a;
}

int64_t
annotate(int64_t a)
{
    return a + 1;
}

int64_t
assignable(int64_t a)
{
    return a + 3;
}

int64_t
binding_for(int64_t a)
{
    return a;
}

int64_t
clash_probe(int64_t x)
{
    return fail(x) + expect(x) + intern(x) + unify(x, 2) + subst(x) +
           scalar(x) + tn(x) + annotate(x) + assignable(x) + binding_for(x);
}
