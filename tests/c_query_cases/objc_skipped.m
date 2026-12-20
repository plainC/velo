/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* An Objective-C unit: the index skips it (gcc cannot parse a block). */
#import <Foundation/Foundation.h>
void (^velo_block)(void) = ^{ };
