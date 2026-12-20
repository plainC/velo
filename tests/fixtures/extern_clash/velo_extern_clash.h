/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Jukka-Pekka Iivonen */
#ifndef VELO_EXTERN_CLASH_H
#define VELO_EXTERN_CLASH_H

#include <stdint.h>

/** Calls every clashing name of the library on @p x; 3 gives 3041. */
int64_t clash_probe(int64_t x);

#endif /* VELO_EXTERN_CLASH_H */
