/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file unity_config.h
 * @brief Unity's configuration hook: every RUN_TEST goes through the smoke
 * filter (tests/test_smoke.c).
 *
 * The unity target defines UNITY_INCLUDE_CONFIG_H, so unity_internals.h
 * includes this file before its own RUN_TEST, which it then leaves alone.
 * With VELO_TEST_SMOKE unset a binary runs every case, as before.
 */
#ifndef VELO_TESTS_UNITY_CONFIG_H
#define VELO_TESTS_UNITY_CONFIG_H

/* Unity's own runner; unity_internals.h declares it only without RUN_TEST. */
void UnityDefaultTestRun(void (*func)(void), const char *name, int line);

/* Runs one case unless the smoke tier leaves it out (tests/test_smoke.c). */
void velo_test_run(void (*func)(void), const char *name, int line);

/* test_smoke.c is built without the hook, after Unity's own RUN_TEST. */
#ifndef RUN_TEST
#define RUN_TEST(...) VELO_RUN_TEST_AT_LINE(__VA_ARGS__, __LINE__, throwaway)
#define VELO_RUN_TEST_AT_LINE(func, line, ...) velo_test_run(func, #func, line)
#endif

#endif /* VELO_TESTS_UNITY_CONFIG_H */
