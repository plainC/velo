/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_cpu_topology.c
 * @brief The placement function over hand-built topologies (absolute CPU
 *        lists) and the sysfs reader over a fabricated tree (gitea #677).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/cpu_topology.h"

#include "unity.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

static velo_cpu_topology_t g_topo;
static int32_t g_out[VELO_CPU_TOPOLOGY_MAX];

void
setUp(void)
{
    memset(&g_topo, 0, sizeof g_topo);
    memset(g_out, 0xff, sizeof g_out);
}

void
tearDown(void)
{
}

/* Domains are numbered by their lowest CPU, from 0; CPU numbers past the
 * map are left alone. */
void
test_l3_index_map_numbers_domains_by_their_lowest_cpu(void)
{
    velo_cpu_topology_t *topo = &g_topo;
    topo->count = 5;
    topo->cpus[0] = (velo_cpu_node_t){.cpu = 0, .core = 0, .l3 = 0};
    topo->cpus[1] = (velo_cpu_node_t){.cpu = 1, .core = 1, .l3 = 8};
    topo->cpus[2] = (velo_cpu_node_t){.cpu = 16, .core = 0, .l3 = 0};
    topo->cpus[3] = (velo_cpu_node_t){.cpu = 17, .core = 1, .l3 = 8};
    topo->cpus[4] = (velo_cpu_node_t){.cpu = 40, .core = 4, .l3 = 40};
    uint8_t map[32];
    memset(map, 0xee, sizeof(map));
    TEST_ASSERT_EQUAL_UINT32(3u, velo_cpu_l3_index_map(topo, map, 32));
    TEST_ASSERT_EQUAL_UINT8(0, map[0]);
    TEST_ASSERT_EQUAL_UINT8(1, map[1]);
    TEST_ASSERT_EQUAL_UINT8(0, map[16]);
    TEST_ASSERT_EQUAL_UINT8(1, map[17]);
    TEST_ASSERT_EQUAL_UINT8(0xee, map[2]);
    /* This machine: whatever it says is a domain it counts. */
    TEST_ASSERT_TRUE(velo_cpu_l3_count() >= 1);
    TEST_ASSERT_TRUE(velo_cpu_l3_current() < velo_cpu_l3_count());
}

static void
add_cpu(uint32_t cpu, uint32_t core, uint32_t l3)
{
    g_topo.cpus[g_topo.count++] =
        (velo_cpu_node_t){.cpu = cpu, .core = core, .l3 = l3};
}

/* The 9950X: 16 cores, 32 threads, CCD0 = 0-7 + 16-23, CCD1 = 8-15 + 24-31,
 * siblings N and N+16. `keep` filters it as a process mask would. */
static void
build_9950x(bool (*keep)(uint32_t))
{
    for (uint32_t cpu = 0; cpu < 32; cpu++) {
        if (keep == NULL || keep(cpu)) {
            uint32_t core = cpu % 16;
            add_cpu(cpu, core, core < 8 ? 0 : 8);
        }
    }
}

/* Domain A: 2 cores with SMT (0,1 + 2,3). Domain B: 6 cores without (4-9).
 * Domain C: 1 core with SMT (10,11). */
static void
build_asymmetric(void)
{
    add_cpu(0, 0, 0);
    add_cpu(1, 0, 0);
    add_cpu(2, 2, 0);
    add_cpu(3, 2, 0);
    for (uint32_t cpu = 4; cpu < 10; cpu++) {
        add_cpu(cpu, cpu, 4);
    }
    add_cpu(10, 10, 10);
    add_cpu(11, 10, 10);
}

#define ASSERT_ORDER(policy, ...)                                              \
    do {                                                                       \
        static const int32_t want[] = {__VA_ARGS__};                           \
        uint32_t n = (uint32_t)(sizeof want / sizeof want[0]);                 \
        TEST_ASSERT_EQUAL_UINT32(                                              \
            n, velo_cpu_affinity_order(&g_topo, policy, n, g_out));            \
        TEST_ASSERT_EQUAL_INT32_ARRAY(want, g_out, n);                         \
    } while (0)

void
test_compact_9950x_fills_one_domain_cores_before_smt(void)
{
    build_9950x(NULL);
    ASSERT_ORDER(VELO_CPU_AFFINITY_COMPACT, 0, 1, 2, 3, 4, 5, 6, 7);
    ASSERT_ORDER(VELO_CPU_AFFINITY_COMPACT, 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18,
                 19, 20, 21, 22, 23);
    ASSERT_ORDER(VELO_CPU_AFFINITY_COMPACT, 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18,
                 19, 20, 21, 22, 23, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26,
                 27, 28, 29, 30, 31);
}

void
test_spread_9950x_takes_every_core_across_domains_then_smt(void)
{
    build_9950x(NULL);
    ASSERT_ORDER(VELO_CPU_AFFINITY_SPREAD, 0, 8, 1, 9, 2, 10, 3, 11);
    ASSERT_ORDER(VELO_CPU_AFFINITY_SPREAD, 0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5,
                 13, 6, 14, 7, 15);
    ASSERT_ORDER(VELO_CPU_AFFINITY_SPREAD, 0, 8, 1, 9, 2, 10, 3, 11, 4, 12, 5,
                 13, 6, 14, 7, 15, 16, 24, 17, 25, 18, 26, 19, 27, 20, 28, 21,
                 29, 22, 30, 23, 31);
}

void
test_asymmetric_domains(void)
{
    build_asymmetric();
    ASSERT_ORDER(VELO_CPU_AFFINITY_COMPACT, 0, 2, 1, 3, 4, 5, 6, 7, 8, 9, 10,
                 11);
    ASSERT_ORDER(VELO_CPU_AFFINITY_SPREAD, 0, 4, 10, 2, 5, 6, 7, 8, 9, 1, 11,
                 3);
}

static bool
keep_8_16_24(uint32_t cpu)
{
    return cpu == 8 || cpu == 16 || cpu == 24;
}

void
test_a_mask_makes_a_lone_sibling_the_physical_pick(void)
{
    build_9950x(keep_8_16_24);
    /* 16 is core 0's second thread, but its first is outside the mask. */
    ASSERT_ORDER(VELO_CPU_AFFINITY_COMPACT, 8, 24, 16);
    ASSERT_ORDER(VELO_CPU_AFFINITY_SPREAD, 8, 16, 24);
}

void
test_never_two_schedulers_on_one_cpu(void)
{
    build_9950x(keep_8_16_24);
    TEST_ASSERT_EQUAL_UINT32(
        3u,
        velo_cpu_affinity_order(&g_topo, VELO_CPU_AFFINITY_COMPACT, 8, g_out));
    TEST_ASSERT_EQUAL_UINT32(
        3u,
        velo_cpu_affinity_order(&g_topo, VELO_CPU_AFFINITY_SPREAD, 8, g_out));
}

void
test_off_places_nothing(void)
{
    build_9950x(NULL);
    TEST_ASSERT_EQUAL_UINT32(
        0u, velo_cpu_affinity_order(&g_topo, VELO_CPU_AFFINITY_OFF, 8, g_out));
    TEST_ASSERT_EQUAL_INT32(-1, g_out[0]);
}

void
test_policy_names_round_trip(void)
{
    static const velo_cpu_affinity_t all[] = {VELO_CPU_AFFINITY_OFF,
                                              VELO_CPU_AFFINITY_COMPACT,
                                              VELO_CPU_AFFINITY_SPREAD};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
        velo_cpu_affinity_t parsed = all[(i + 1) % 3];
        TEST_ASSERT_TRUE(
            velo_cpu_affinity_parse(velo_cpu_affinity_name(all[i]), &parsed));
        TEST_ASSERT_EQUAL_INT((int)all[i], (int)parsed);
    }
    TEST_ASSERT_FALSE(velo_cpu_affinity_parse("Compact", NULL));
    TEST_ASSERT_FALSE(velo_cpu_affinity_parse("", NULL));
}

/* Parses `spec` as a list into g_out; the count, or -1 when refused. */
static int
list_of(const char *spec)
{
    uint32_t n = 0;
    if (!velo_cpu_list_parse(spec, g_out, VELO_CPU_TOPOLOGY_MAX, &n)) {
        return -1;
    }
    return (int)n;
}

void
test_a_list_takes_numbers_ranges_and_both(void)
{
    TEST_ASSERT_EQUAL_INT(4, list_of("5,6,7,8"));
    TEST_ASSERT_EQUAL_INT32(5, g_out[0]);
    TEST_ASSERT_EQUAL_INT32(8, g_out[3]);
    TEST_ASSERT_EQUAL_INT(4, list_of("5-8"));
    TEST_ASSERT_EQUAL_INT32(7, g_out[2]);
    TEST_ASSERT_EQUAL_INT(5, list_of("0-3,8"));
    TEST_ASSERT_EQUAL_INT32(3, g_out[3]);
    TEST_ASSERT_EQUAL_INT32(8, g_out[4]);
    /* The order written is the scheduler order, not sorted. */
    TEST_ASSERT_EQUAL_INT(3, list_of("9,2,5"));
    TEST_ASSERT_EQUAL_INT32(9, g_out[0]);
    TEST_ASSERT_EQUAL_INT(1, list_of("0"));
    TEST_ASSERT_EQUAL_INT(1, list_of("5-5"));
    TEST_ASSERT_EQUAL_INT(1, list_of("1023"));
}

void
test_a_list_refuses_everything_else(void)
{
    static const char *const bad[] = {
        "",     "5,",    ",5",  "5,,6",  "5 6",   "5, 6", " 5",  "5 ",
        "8-5",  "5-",    "-5",  "5--8",  "5-6-7", "a",    "5,x", "+5",
        "1024", "99999", "5,5", "5-8,6", "0-3,3", "0x5",  "5;6", "5.0"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        TEST_ASSERT_FALSE_MESSAGE(velo_cpu_list_parse(bad[i], NULL, 0, NULL),
                                  bad[i]);
        TEST_ASSERT_FALSE_MESSAGE(velo_cpu_affinity_parse(bad[i], NULL),
                                  bad[i]);
    }
    uint32_t n = 77;
    TEST_ASSERT_FALSE(velo_cpu_list_parse("0-3", g_out, 3, &n));
    TEST_ASSERT_EQUAL_UINT32(77u, n);
}

void
test_a_list_is_a_policy_spelling(void)
{
    velo_cpu_affinity_t p = VELO_CPU_AFFINITY_OFF;
    TEST_ASSERT_TRUE(velo_cpu_affinity_parse("5,6,7,8", &p));
    TEST_ASSERT_EQUAL_INT((int)VELO_CPU_AFFINITY_LIST, (int)p);
    TEST_ASSERT_TRUE(velo_cpu_affinity_parse("0-3,8", NULL));
}

void
test_set_spec_installs_the_list_and_formats_it(void)
{
    char buf[64];
    TEST_ASSERT_TRUE(velo_cpu_affinity_set_spec("2-4,9"));
    TEST_ASSERT_EQUAL_INT((int)VELO_CPU_AFFINITY_LIST,
                          (int)velo_cpu_affinity_get());
    velo_cpu_affinity_format(buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("2,3,4,9", buf);
    /* A refused spelling changes nothing. */
    TEST_ASSERT_FALSE(velo_cpu_affinity_set_spec("2,2"));
    velo_cpu_affinity_format(buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("2,3,4,9", buf);
    TEST_ASSERT_TRUE(velo_cpu_affinity_set_spec("spread"));
    velo_cpu_affinity_format(buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("spread", buf);
    velo_cpu_affinity_set(VELO_CPU_AFFINITY_OFF);
}

void
test_first_unusable_names_the_listed_cpu_the_machine_lacks(void)
{
    static const uint32_t usable[] = {4, 5, 6, 7};
    static const int32_t good[] = {7, 4, 5};
    static const int32_t bad[] = {5, 6, 8, 7};
    TEST_ASSERT_EQUAL_UINT32(3u,
                             velo_cpu_list_first_unusable(good, 3, usable, 4));
    TEST_ASSERT_EQUAL_UINT32(2u,
                             velo_cpu_list_first_unusable(bad, 4, usable, 4));
    TEST_ASSERT_EQUAL_UINT32(0u,
                             velo_cpu_list_first_unusable(good, 3, usable, 0));
}

#if !defined(_WIN32)
static char g_root[64];

static void
put(const char *rel, const char *text)
{
    char path[256];
    char dir[256];
    (void)snprintf(path, sizeof path, "%s/%s", g_root, rel);
    for (char *p = strchr(path + strlen(g_root) + 1, '/'); p != NULL;
         p = strchr(p + 1, '/')) {
        size_t n = (size_t)(p - path);
        memcpy(dir, path, n);
        dir[n] = '\0';
        (void)mkdir(dir, 0700);
    }
    FILE *f = fopen(path, "w");
    TEST_ASSERT_NOT_NULL(f);
    (void)fprintf(f, "%s\n", text);
    (void)fclose(f);
}

/* Two domains: CPUs 0,1 share a core and an L3 behind index2 (the index number
 * is not the level), CPU 2 and CPU 3 are their own. */
static void
fabricate_sysfs(void)
{
    (void)snprintf(g_root, sizeof g_root, "./cputopo_XXXXXX");
    TEST_ASSERT_NOT_NULL(mkdtemp(g_root));
    put("online", "0-3");
    put("cpu0/topology/thread_siblings_list", "0-1");
    put("cpu1/topology/thread_siblings_list", "0-1");
    put("cpu2/topology/thread_siblings_list", "2");
    put("cpu3/topology/thread_siblings_list", "3");
    put("cpu0/cache/index0/level", "1");
    put("cpu0/cache/index2/level", "3");
    put("cpu0/cache/index2/shared_cpu_list", "0-1");
    put("cpu1/cache/index2/level", "3");
    put("cpu1/cache/index2/shared_cpu_list", "0-1");
    put("cpu2/cache/index3/level", "3");
    put("cpu2/cache/index3/shared_cpu_list", "2,3");
    put("cpu3/cache/index3/level", "3");
    put("cpu3/cache/index3/shared_cpu_list", "2,3");
}

static void
drop_sysfs(void)
{
    char cmd[128];
    (void)snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    TEST_ASSERT_EQUAL_INT(0, system(cmd));
}

static const uint32_t g_usable[] = {0, 1, 2, 3};

void
test_sysfs_read_finds_cores_and_domains(void)
{
    fabricate_sysfs();
    TEST_ASSERT_TRUE(
        velo_cpu_topology_read_sysfs(g_root, g_usable, 4, &g_topo));
    TEST_ASSERT_EQUAL_UINT32(4u, g_topo.count);
    TEST_ASSERT_EQUAL_UINT32(0u, g_topo.cpus[1].core);
    TEST_ASSERT_EQUAL_UINT32(0u, g_topo.cpus[1].l3);
    TEST_ASSERT_EQUAL_UINT32(3u, g_topo.cpus[3].core);
    TEST_ASSERT_EQUAL_UINT32(2u, g_topo.cpus[3].l3);
    ASSERT_ORDER(VELO_CPU_AFFINITY_COMPACT, 0, 1, 2, 3);
    ASSERT_ORDER(VELO_CPU_AFFINITY_SPREAD, 0, 2, 3, 1);
    drop_sysfs();
}

void
test_sysfs_read_keeps_only_the_usable_online_cpus(void)
{
    static const uint32_t narrow[] = {1, 3};
    fabricate_sysfs();
    TEST_ASSERT_TRUE(velo_cpu_topology_read_sysfs(g_root, narrow, 2, &g_topo));
    TEST_ASSERT_EQUAL_UINT32(2u, g_topo.count);
    TEST_ASSERT_EQUAL_UINT32(1u, g_topo.cpus[0].cpu);
    TEST_ASSERT_EQUAL_UINT32(3u, g_topo.cpus[1].cpu);

    put("online", "0-1,3");
    TEST_ASSERT_TRUE(
        velo_cpu_topology_read_sysfs(g_root, g_usable, 4, &g_topo));
    TEST_ASSERT_EQUAL_UINT32(3u, g_topo.count);
    TEST_ASSERT_EQUAL_UINT32(3u, g_topo.cpus[2].cpu);
    drop_sysfs();
}

void
test_sysfs_read_refuses_a_partial_tree(void)
{
    char path[128];
    fabricate_sysfs();
    (void)snprintf(path, sizeof path, "%s/cpu2/cache/index3/shared_cpu_list",
                   g_root);
    TEST_ASSERT_EQUAL_INT(0, remove(path));
    TEST_ASSERT_FALSE(
        velo_cpu_topology_read_sysfs(g_root, g_usable, 4, &g_topo));
    TEST_ASSERT_EQUAL_UINT32(0u, g_topo.count);

    (void)snprintf(path, sizeof path, "%s/online", g_root);
    TEST_ASSERT_EQUAL_INT(0, remove(path));
    TEST_ASSERT_FALSE(
        velo_cpu_topology_read_sysfs(g_root, g_usable, 4, &g_topo));
    drop_sysfs();
}

void
test_sysfs_read_refuses_a_malformed_list(void)
{
    fabricate_sysfs();
    put("cpu1/topology/thread_siblings_list", "garbage");
    TEST_ASSERT_FALSE(
        velo_cpu_topology_read_sysfs(g_root, g_usable, 4, &g_topo));
    drop_sysfs();
}

void
test_sysfs_absent_tree(void)
{
    TEST_ASSERT_FALSE(
        velo_cpu_topology_read_sysfs("./no-such-sysfs", g_usable, 4, &g_topo));
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_compact_9950x_fills_one_domain_cores_before_smt);
    RUN_TEST(test_spread_9950x_takes_every_core_across_domains_then_smt);
    RUN_TEST(test_asymmetric_domains);
    RUN_TEST(test_a_mask_makes_a_lone_sibling_the_physical_pick);
    RUN_TEST(test_never_two_schedulers_on_one_cpu);
    RUN_TEST(test_off_places_nothing);
    RUN_TEST(test_policy_names_round_trip);
    RUN_TEST(test_a_list_takes_numbers_ranges_and_both);
    RUN_TEST(test_a_list_refuses_everything_else);
    RUN_TEST(test_a_list_is_a_policy_spelling);
    RUN_TEST(test_set_spec_installs_the_list_and_formats_it);
    RUN_TEST(test_first_unusable_names_the_listed_cpu_the_machine_lacks);
    RUN_TEST(test_l3_index_map_numbers_domains_by_their_lowest_cpu);
#if !defined(_WIN32)
    RUN_TEST(test_sysfs_read_finds_cores_and_domains);
    RUN_TEST(test_sysfs_read_keeps_only_the_usable_online_cpus);
    RUN_TEST(test_sysfs_read_refuses_a_partial_tree);
    RUN_TEST(test_sysfs_read_refuses_a_malformed_list);
    RUN_TEST(test_sysfs_absent_tree);
#endif
    return UNITY_END();
}
