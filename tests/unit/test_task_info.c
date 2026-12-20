/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_task_info.c
 * @brief Unit tests for the task self-description record and the info-query
 *        seam (backlog #8).
 */

#include <stdint.h>

#include "velo/config.h"
#include "velo/io.h"
#include "velo/macros.h"
#include "velo/periodic.h"
#include "velo/task.h"
#include "velo/version.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* An info-aware task (VELO_TASK_INFO + VELO_TASK_ENTRY) */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header;
    int ran; /* set when the normal (non-query) path executes */
} info_task_t;

static velo_task_status_t
info_task_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(2, 5, 9, "fib", "Fibonacci generator");
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    info_task_t *t = VELO_CONTAINER_OF(self, info_task_t, header);
    t->ran = 1;
}
    return VELO_TASK_STATUS_SUCCESS;

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_query_reports_name_and_versions(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, info_task_run);

    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    /* Own version is what VELO_TASK_INFO was given. */
    TEST_ASSERT_EQUAL_UINT16(2, info->own.major);
    TEST_ASSERT_EQUAL_UINT16(5, info->own.minor);
    TEST_ASSERT_EQUAL_UINT16(9, info->own.patch);
    /* Velo version is auto-filled from config.h. */
    TEST_ASSERT_EQUAL_UINT16(VELO_VERSION_MAJOR, info->velo.major);
    TEST_ASSERT_EQUAL_UINT16(VELO_VERSION_MINOR, info->velo.minor);
    TEST_ASSERT_EQUAL_UINT16(VELO_VERSION_PATCH, info->velo.patch);
    TEST_ASSERT_EQUAL_STRING("fib", info->name);
    TEST_ASSERT_EQUAL_STRING("Fibonacci generator", info->description);
    /* sizeof captured for forward-compat. */
    TEST_ASSERT_EQUAL_UINT16(sizeof(velo_task_info_t), info->struct_bytes);
    /* Optional fields not supplied default to zero/NULL. */
    TEST_ASSERT_EQUAL_UINT32(0, info->flags);
    TEST_ASSERT_NULL(info->deps);
    TEST_ASSERT_EQUAL_UINT16(0, info->dep_count);
    TEST_ASSERT_NULL(info->spawns);
    TEST_ASSERT_EQUAL_UINT16(0, info->spawn_count);
    TEST_ASSERT_EQUAL_UINT32(0, info->resources.heap_hint_bytes);
    TEST_ASSERT_EQUAL_UINT16(0, info->resources.mailbox_depth);
    TEST_ASSERT_EQUAL_UINT8(0, info->resources.default_priority);
    TEST_ASSERT_NULL(info->io);
    TEST_ASSERT_EQUAL_UINT16(0, info->io_count);
    TEST_ASSERT_NULL(info->provides);
    TEST_ASSERT_EQUAL_UINT16(0, info->provide_count);
    TEST_ASSERT_NULL(info->config);
    TEST_ASSERT_EQUAL_UINT16(0, info->config_count);
    TEST_ASSERT_NULL(info->tags);
    TEST_ASSERT_EQUAL_UINT16(0, info->tag_count);
    TEST_ASSERT_NULL(info->author);
    TEST_ASSERT_NULL(info->license);
    TEST_ASSERT_NULL(info->homepage);
    TEST_ASSERT_EQUAL_UINT8(VELO_STABILITY_UNSPECIFIED, info->stability);
    TEST_ASSERT_NULL(info->deprecated_msg);
    TEST_ASSERT_EQUAL_UINT32(0, info->requested_caps);
    TEST_ASSERT_EQUAL_UINT16(0, info->min_velo.major);
    TEST_ASSERT_EQUAL_UINT16(0, info->min_velo.minor);
    TEST_ASSERT_EQUAL_UINT16(0, info->min_velo.patch);
    /* A 0.0.0 floor is satisfied by any runtime. */
    TEST_ASSERT_TRUE(velo_task_abi_compatible(info));
    TEST_ASSERT_NULL(info->help);
    /* The query must NOT run the task's normal body. */
    TEST_ASSERT_EQUAL_INT(0, t.ran);
}

void
test_normal_dispatch_runs_body(void)
{
    /* Driven with READY (not the query state), the dispatch runs the body and
     * the INFO case costs ordinary dispatch nothing. */
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, info_task_run);
    t.header.sched_state = VELO_TASK_STATUS_READY;

    velo_task_status_t st = info_task_run(&t.header);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, st);
    TEST_ASSERT_EQUAL_INT(1, t.ran);
}

void
test_request_info_resets_to_null(void)
{
    /* A prior query result must not leak into the next. First, prime the tl
     * with a real info-aware task. */
    info_task_t aware = {0};
    velo_task_header_init(&aware.header, 1, info_task_run);
    TEST_ASSERT_NOT_NULL(velo_task_request_info(&aware.header));

    /* A query that reports nothing (here: a NULL task) returns NULL — proving
     * the driver resets the thread-local up front rather than leaking the prior
     * result. (Querying a task that is NOT info-aware is unsafe by contract —
     * it would run the task's body against the light query header — so it is
     * not exercised here.) */
    TEST_ASSERT_NULL(velo_task_request_info(NULL));
}

void
test_request_info_null_safe(void)
{
    /* NULL task -> NULL. */
    TEST_ASSERT_NULL(velo_task_request_info(NULL));

    /* Non-NULL task with a NULL run_fn -> NULL, without dereferencing it.
     * (init requires a non-NULL run_fn, so clear it after.) */
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, info_task_run);
    t.header.run_fn = NULL;
    TEST_ASSERT_NULL(velo_task_request_info(&t.header));
}

static velo_task_status_t
anon_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
flagged_run(velo_task_header_t *self)
{
    /* Optional fields via the variadic tail: adding .flags required no change
     * to VELO_TASK_INFO's signature or to any other call site. */
    VELO_TASK_INFO(1, 0, 0, "flagged", "All flag bits, for round-trip coverage",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING |
                       VELO_TASK_FLAG_IO_WAITER | VELO_TASK_FLAG_BLOCKING_IO |
                       VELO_TASK_FLAG_PERIODIC);
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_flags_reported_via_variadic_tail(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, flagged_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT32(
        VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING |
            VELO_TASK_FLAG_IO_WAITER | VELO_TASK_FLAG_BLOCKING_IO |
            VELO_TASK_FLAG_PERIODIC,
        info->flags);
    TEST_ASSERT_TRUE(info->flags & VELO_TASK_FLAG_SPAWNS_TASKS);
    TEST_ASSERT_TRUE(info->flags & VELO_TASK_FLAG_IO_WAITER);
    TEST_ASSERT_TRUE(info->flags & VELO_TASK_FLAG_BLOCKING_IO);
    TEST_ASSERT_TRUE(info->flags & VELO_TASK_FLAG_PERIODIC);
}

/* ========================================================================== */
/* A task declaring deps + a spawn manifest                                   */
/* ========================================================================== */

static const velo_task_dep_t manifest_deps[] = {
    {"timer", {0, 1, 0}},
    {"log", {0, 2, 0}},
};
static const velo_task_spawn_t manifest_spawns[] = {
    {"worker", flagged_run, {1, 2, 3}}, /* flagged_run stands in for a child */
};
static const velo_task_provide_t manifest_provides[] = {
    {"cache", {2, 0, 0}},
    {"metrics", {1, 4, 0}},
};
static const velo_task_config_t manifest_config[] = {
    {"retries", VELO_TASK_CONFIG_INT, "3"},
    {"verbose", VELO_TASK_CONFIG_BOOL, "false"},
    {"endpoint", VELO_TASK_CONFIG_STR, "localhost"},
};
static const char *const manifest_tags[] = {"net", "experimental"};

static velo_task_status_t
manifest_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "manifest",
                   "Declares deps, spawns, provides, config, and tags",
                   .deps = manifest_deps, .dep_count = 2,
                   .spawns = manifest_spawns, .spawn_count = 1,
                   .provides = manifest_provides, .provide_count = 2,
                   .config = manifest_config, .config_count = 3,
                   .tags = manifest_tags, .tag_count = 2);
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_deps_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, manifest_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT16(2, info->dep_count);
    TEST_ASSERT_EQUAL_STRING("timer", info->deps[0].name);
    TEST_ASSERT_EQUAL_UINT16(1, info->deps[0].min.minor);
    TEST_ASSERT_EQUAL_STRING("log", info->deps[1].name);
    TEST_ASSERT_EQUAL_UINT16(2, info->deps[1].min.minor);
}

void
test_spawns_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, manifest_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT16(1, info->spawn_count);
    TEST_ASSERT_EQUAL_STRING("worker", info->spawns[0].name);
    TEST_ASSERT_EQUAL_PTR(flagged_run, info->spawns[0].run_fn);
    TEST_ASSERT_EQUAL_UINT16(1, info->spawns[0].version.major);
    TEST_ASSERT_EQUAL_UINT16(3, info->spawns[0].version.patch);
}

void
test_spawn_declared_membership(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, manifest_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    /* Declared target -> true; undeclared and NULL cases -> false. */
    TEST_ASSERT_TRUE(velo_task_spawn_declared(info, flagged_run));
    TEST_ASSERT_FALSE(velo_task_spawn_declared(info, info_task_run));
    TEST_ASSERT_FALSE(velo_task_spawn_declared(info, NULL));
    TEST_ASSERT_FALSE(velo_task_spawn_declared(NULL, flagged_run));
}

void
test_provides_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, manifest_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT16(2, info->provide_count);
    TEST_ASSERT_EQUAL_STRING("cache", info->provides[0].name);
    TEST_ASSERT_EQUAL_UINT16(2, info->provides[0].version.major);
    TEST_ASSERT_EQUAL_STRING("metrics", info->provides[1].name);
    TEST_ASSERT_EQUAL_UINT16(1, info->provides[1].version.major);
    TEST_ASSERT_EQUAL_UINT16(4, info->provides[1].version.minor);
}

void
test_config_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, manifest_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT16(3, info->config_count);
    TEST_ASSERT_EQUAL_STRING("retries", info->config[0].name);
    TEST_ASSERT_EQUAL_UINT8(VELO_TASK_CONFIG_INT, info->config[0].type);
    TEST_ASSERT_EQUAL_STRING("3", info->config[0].default_val);
    TEST_ASSERT_EQUAL_STRING("verbose", info->config[1].name);
    TEST_ASSERT_EQUAL_UINT8(VELO_TASK_CONFIG_BOOL, info->config[1].type);
    TEST_ASSERT_EQUAL_STRING("false", info->config[1].default_val);
    /* STR is the zero enumerator: assert it round-trips as a deliberate value,
     * not a zero-initialised field. */
    TEST_ASSERT_EQUAL_STRING("endpoint", info->config[2].name);
    TEST_ASSERT_EQUAL_UINT8(VELO_TASK_CONFIG_STR, info->config[2].type);
    TEST_ASSERT_EQUAL_STRING("localhost", info->config[2].default_val);
}

void
test_tags_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, manifest_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT16(2, info->tag_count);
    TEST_ASSERT_EQUAL_STRING("net", info->tags[0]);
    TEST_ASSERT_EQUAL_STRING("experimental", info->tags[1]);
}

/* ========================================================================== */
/* A task declaring provenance metadata (author/license/homepage)             */
/* ========================================================================== */

static velo_task_status_t
authored_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "authored", "Declares provenance metadata",
                   .author = "Jane Doe <jane@example.com>", .license = "MIT",
                   .homepage = "https://example.com/velo");
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_author_metadata_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, authored_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_STRING("Jane Doe <jane@example.com>", info->author);
    TEST_ASSERT_EQUAL_STRING("MIT", info->license);
    TEST_ASSERT_EQUAL_STRING("https://example.com/velo", info->homepage);
}

/* ========================================================================== */
/* A task declaring a stability / maturity level                              */
/* ========================================================================== */

static velo_task_status_t
deprecated_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "legacy", "Declares a deprecated stability level",
                   .stability = VELO_STABILITY_DEPRECATED,
                   .deprecated_msg = "removed in 1.0; use 'modern'");
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_status_t
stable_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "modern", "Declares a stable level, no deprecation",
                   .stability = VELO_STABILITY_STABLE);
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_stability_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, deprecated_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    /* A declared level is nonzero, so it stays distinct from the default
     * UNSPECIFIED (0) that an undeclared task reports. */
    TEST_ASSERT_EQUAL_UINT8(VELO_STABILITY_DEPRECATED, info->stability);
    TEST_ASSERT_NOT_EQUAL(VELO_STABILITY_UNSPECIFIED, info->stability);
    TEST_ASSERT_EQUAL_STRING("removed in 1.0; use 'modern'",
                             info->deprecated_msg);

    /* The two fields are independent: a STABLE task declares a level with no
     * deprecation message. */
    info_task_t s = {0};
    velo_task_header_init(&s.header, 1, stable_run);
    const velo_task_info_t *sinfo = velo_task_request_info(&s.header);

    TEST_ASSERT_NOT_NULL(sinfo);
    TEST_ASSERT_EQUAL_UINT8(VELO_STABILITY_STABLE, sinfo->stability);
    TEST_ASSERT_NULL(sinfo->deprecated_msg);
}

/* ========================================================================== */
/* A task declaring advisory capability requests (introspection only)         */
/* ========================================================================== */

static velo_task_status_t
caps_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "fetcher", "Requests fs-read + net (advisory)",
                   .requested_caps = VELO_CAP_FS_READ | VELO_CAP_NET);
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_requested_caps_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, caps_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    /* The advisory bitset round-trips verbatim — it is reported, never checked
     * (no accessor: enforcement is the separate #18 grant model). */
    TEST_ASSERT_EQUAL_UINT32(VELO_CAP_FS_READ | VELO_CAP_NET,
                             info->requested_caps);
    TEST_ASSERT_TRUE(info->requested_caps & VELO_CAP_FS_READ);
    TEST_ASSERT_TRUE(info->requested_caps & VELO_CAP_NET);
    TEST_ASSERT_FALSE(info->requested_caps & VELO_CAP_FS_WRITE);
    TEST_ASSERT_FALSE(info->requested_caps & VELO_CAP_ENV);
}

/* ========================================================================== */
/* A task declaring a minimum-Velo ABI floor (genuine, checked enforcement)   */
/* ========================================================================== */

static velo_task_status_t
min_velo_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "needs-current",
                   "Requires the current Velo as its ABI floor",
                   .min_velo = VELO_VERSION_CURRENT);
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_min_velo_abi_floor(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, min_velo_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    /* The declared floor round-trips. */
    TEST_ASSERT_EQUAL_UINT16(VELO_VERSION_MAJOR, info->min_velo.major);
    TEST_ASSERT_EQUAL_UINT16(VELO_VERSION_MINOR, info->min_velo.minor);
    TEST_ASSERT_EQUAL_UINT16(VELO_VERSION_PATCH, info->min_velo.patch);
    /* Runtime == floor satisfies it. */
    TEST_ASSERT_TRUE(velo_task_abi_compatible(info));

    /* The check is against the authoritative runtime version, so a task cannot
     * lie its way in: a floor a major ahead of the runtime is rejected, a 0.0.0
     * floor accepts any runtime, and NULL info is never compatible. */
    velo_task_info_t future = {0};
    future.min_velo.major = (uint16_t)(VELO_VERSION_MAJOR + 1);
    TEST_ASSERT_FALSE(velo_task_abi_compatible(&future));

    /* A floor a minor ahead (same major) also fails — exercises the minor
     * comparison branch, not just the major one. */
    velo_task_info_t future_minor = {0};
    future_minor.min_velo.major = VELO_VERSION_MAJOR;
    future_minor.min_velo.minor = (uint16_t)(VELO_VERSION_MINOR + 1);
    TEST_ASSERT_FALSE(velo_task_abi_compatible(&future_minor));

    /* And a floor a patch ahead (same major.minor) fails — exercises the final
     * patch comparison. */
    velo_task_info_t future_patch = {0};
    future_patch.min_velo.major = VELO_VERSION_MAJOR;
    future_patch.min_velo.minor = VELO_VERSION_MINOR;
    future_patch.min_velo.patch = (uint16_t)(VELO_VERSION_PATCH + 1);
    TEST_ASSERT_FALSE(velo_task_abi_compatible(&future_patch));

    velo_task_info_t any = {0}; /* min_velo 0.0.0 */
    TEST_ASSERT_TRUE(velo_task_abi_compatible(&any));

    TEST_ASSERT_FALSE(velo_task_abi_compatible(NULL));
}

/* ========================================================================== */
/* A task declaring long-form help text                                       */
/* ========================================================================== */

static velo_task_status_t
helped_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "helped", "Declares long-form help",
                   .help = "line one\nline two");
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_help_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, helped_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_STRING("line one\nline two", info->help);
}

/* ========================================================================== */
/* A task declaring resource hints                                            */
/* ========================================================================== */

static velo_task_status_t
resourced_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "resourced", "Declares resource hints",
                   .resources = {.heap_hint_bytes = 65536,
                                 .mailbox_depth = 32,
                                 .default_priority =
                                     VELO_TASK_PRIO_HINT(VELO_PRIORITY_HIGH)});
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_resources_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, resourced_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT32(65536, info->resources.heap_hint_bytes);
    TEST_ASSERT_EQUAL_UINT16(32, info->resources.mailbox_depth);
    /* A HIGH (band 0) hint stays distinguishable from "unspecified" (0): the
     * +1 bias makes it nonzero, and it decodes back to HIGH. */
    TEST_ASSERT_NOT_EQUAL(0, info->resources.default_priority);
    TEST_ASSERT_EQUAL_INT(
        VELO_PRIORITY_HIGH,
        VELO_TASK_PRIO_HINT_BAND(info->resources.default_priority));
}

/* ========================================================================== */
/* A task declaring an I/O capability manifest                                */
/* ========================================================================== */

static const velo_task_io_t io_manifest[] = {
    {"listen", VELO_IO_READ},
    {"outbox", VELO_IO_WRITE},
};

static velo_task_status_t
io_declared_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "io-declared", "Declares an I/O manifest",
                   .io = io_manifest, .io_count = 2);
    VELO_TASK_ENTRY_1(self, READY);
READY:
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

void
test_io_manifest_reported(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, io_declared_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT16(2, info->io_count);
    TEST_ASSERT_EQUAL_STRING("listen", info->io[0].name);
    TEST_ASSERT_EQUAL_UINT8(VELO_IO_READ, info->io[0].access);
    TEST_ASSERT_EQUAL_STRING("outbox", info->io[1].name);
    TEST_ASSERT_EQUAL_UINT8(VELO_IO_WRITE, info->io[1].access);
}

void
test_io_allowed_capability_check(void)
{
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, io_declared_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    /* Covered access (READ and WRITE are both declared, separately). */
    TEST_ASSERT_TRUE(velo_task_io_allowed(info, VELO_IO_READ));
    TEST_ASSERT_TRUE(velo_task_io_allowed(info, VELO_IO_WRITE));
    /* The union covers a combined request too. */
    TEST_ASSERT_TRUE(velo_task_io_allowed(info, VELO_IO_READ | VELO_IO_WRITE));
    /* NULL info and a NULL/empty manifest never grant access. */
    TEST_ASSERT_FALSE(velo_task_io_allowed(NULL, VELO_IO_READ));
}

void
test_io_allowed_rejects_undeclared(void)
{
    /* A task that declares only READ must not be granted WRITE. */
    static const velo_task_io_t read_only[] = {{"in", VELO_IO_READ}};
    velo_task_info_t info = {0};
    info.io = read_only;
    info.io_count = 1;

    TEST_ASSERT_TRUE(velo_task_io_allowed(&info, VELO_IO_READ));
    TEST_ASSERT_FALSE(velo_task_io_allowed(&info, VELO_IO_WRITE));
    TEST_ASSERT_FALSE(
        velo_task_io_allowed(&info, VELO_IO_READ | VELO_IO_WRITE));

    /* An empty manifest (io_count == 0) grants nothing. */
    velo_task_info_t empty = {0};
    TEST_ASSERT_FALSE(velo_task_io_allowed(&empty, VELO_IO_READ));
}

/* ========================================================================== */
/* A real runtime task (velo_periodic_t) reports its flag                     */
/* ========================================================================== */

static bool
periodic_test_tick(velo_periodic_t *self)
{
    (void)self;
    return false;
}

void
test_periodic_task_reports_flag(void)
{
    /* The periodic task uses a hand-written sched_state switch (not the ENTRY
     * macro); confirm its INFO case actually answers the query. Light-tier, so
     * no mailbox to tear down, and the query never runs the body. */
    velo_periodic_t ticker;
    velo_periodic_init(&ticker, 100, periodic_test_tick, NULL);
    const velo_task_info_t *info = velo_task_request_info(&ticker.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_STRING("periodic", info->name);
    TEST_ASSERT_TRUE(info->flags & VELO_TASK_FLAG_PERIODIC);
}

void
test_anon_info_is_empty(void)
{
    /* VELO_TASK_INFO_ANON reports version 0.0.0 with empty strings, but the
     * Velo version is still auto-filled. */
    info_task_t t = {0};
    velo_task_header_init(&t.header, 1, anon_run);
    const velo_task_info_t *info = velo_task_request_info(&t.header);

    TEST_ASSERT_NOT_NULL(info);
    TEST_ASSERT_EQUAL_UINT16(0, info->own.major);
    TEST_ASSERT_EQUAL_UINT16(0, info->own.minor);
    TEST_ASSERT_EQUAL_UINT16(0, info->own.patch);
    TEST_ASSERT_EQUAL_STRING("", info->name);
    TEST_ASSERT_EQUAL_STRING("", info->description);
    TEST_ASSERT_EQUAL_UINT16(VELO_VERSION_MAJOR, info->velo.major);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_query_reports_name_and_versions);
    RUN_TEST(test_normal_dispatch_runs_body);
    RUN_TEST(test_request_info_resets_to_null);
    RUN_TEST(test_request_info_null_safe);
    RUN_TEST(test_flags_reported_via_variadic_tail);
    RUN_TEST(test_deps_reported);
    RUN_TEST(test_spawns_reported);
    RUN_TEST(test_spawn_declared_membership);
    RUN_TEST(test_provides_reported);
    RUN_TEST(test_config_reported);
    RUN_TEST(test_tags_reported);
    RUN_TEST(test_author_metadata_reported);
    RUN_TEST(test_stability_reported);
    RUN_TEST(test_requested_caps_reported);
    RUN_TEST(test_min_velo_abi_floor);
    RUN_TEST(test_help_reported);
    RUN_TEST(test_resources_reported);
    RUN_TEST(test_io_manifest_reported);
    RUN_TEST(test_io_allowed_capability_check);
    RUN_TEST(test_io_allowed_rejects_undeclared);
    RUN_TEST(test_periodic_task_reports_flag);
    RUN_TEST(test_anon_info_is_empty);
    return UNITY_END();
}
