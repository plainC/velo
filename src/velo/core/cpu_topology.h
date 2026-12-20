/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cpu_topology.h
 * @brief Which CPU each scheduler binds to: the machine's L3 domains and SMT
 *        siblings, and a named policy that orders them.
 *
 * Three layers, each usable alone: the topology read (sysfs on Linux,
 * GetLogicalProcessorInformationEx on Windows, within processor group 0), a
 * PURE order function from topology + policy + count to a CPU list, and the
 * process-wide policy the hosts consult when they boot their engines
 * (velo_cpu_affinity_assign, then velo_engine_set_cpu per engine). The CPU
 * mask the process inherited bounds everything, so `taskset` and a cgroup
 * cpuset keep working.
 *
 * Only ORDINARY schedulers are bound. A dedicated extern scheduler keeps the
 * inherited mask, and a thread started by a bound one (a library's worker
 * pool, on POSIX) inherits that one CPU.
 *
 * @internal Private to the runtime and its hosts; not a public header.
 */
#ifndef VELO_CORE_CPU_TOPOLOGY_H
#define VELO_CORE_CPU_TOPOLOGY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct velo_thread_affinity;

/** CPUs a topology can describe (the kernel's default cpu_set_t width). */
#define VELO_CPU_TOPOLOGY_MAX 1024u

typedef enum velo_cpu_affinity {
    VELO_CPU_AFFINITY_OFF = 0, /**< bind nothing; no affinity call is made */
    VELO_CPU_AFFINITY_COMPACT, /**< fill one L3 domain, physical cores before
                                    SMT siblings, then the next domain */
    VELO_CPU_AFFINITY_SPREAD,  /**< one thread per physical core, round-robin
                                    over the L3 domains, then SMT likewise */
    VELO_CPU_AFFINITY_LIST     /**< scheduler i takes the i-th CPU of an
                                    explicit list (velo_cpu_list_parse) */
} velo_cpu_affinity_t;

/** One usable logical CPU. `core` and `l3` are any ids that are equal exactly
 * for CPUs sharing a physical core / an L3 cache. */
typedef struct velo_cpu_node {
    uint32_t cpu;
    uint32_t core;
    uint32_t l3;
} velo_cpu_node_t;

typedef struct velo_cpu_topology {
    uint32_t count;                              /**< usable CPUs */
    velo_cpu_node_t cpus[VELO_CPU_TOPOLOGY_MAX]; /**< ascending by `cpu` */
} velo_cpu_topology_t;

/**
 * @brief Parses a CPU list: `5,6,7,8`, `5-8`, `0-3,8`.
 *
 * Digits, commas and ascending ranges only, no spaces; a CPU twice, a number
 * of VELO_CPU_TOPOLOGY_MAX or more, an empty item and a trailing comma are
 * refused. Whether the CPUs exist here is NOT checked
 * (velo_cpu_list_first_unusable).
 *
 * @param spec The list.
 * @param out  Receives the CPUs in the order written; may be NULL to validate
 *             only.
 * @param max  Capacity of @p out; a longer list is refused.
 * @param n    Receives the number of CPUs; may be NULL.
 * @return true when @p spec is a list.
 */
bool velo_cpu_list_parse(const char *spec, int32_t *out, uint32_t max,
                         uint32_t *n);

/**
 * @brief The first entry of @p cpus that is not in @p usable.
 * @return Its index, or @p n when every entry is usable.
 */
uint32_t velo_cpu_list_first_unusable(const int32_t *cpus, uint32_t n,
                                      const uint32_t *usable,
                                      uint32_t n_usable);

/**
 * @brief Parses a policy spelling.
 * @param name `off`, `compact`, `spread` or a CPU list (velo_cpu_list_parse).
 * @param out  Receives the policy; may be NULL to validate only. A list
 *             answers @ref VELO_CPU_AFFINITY_LIST; the list itself is kept
 *             only by velo_cpu_affinity_set_spec.
 * @return true when @p name is a policy.
 */
bool velo_cpu_affinity_parse(const char *name, velo_cpu_affinity_t *out);

/** @brief The name velo_cpu_affinity_parse accepts for @p policy; a list
 *         answers "list" (not a spelling: velo_cpu_affinity_format). */
const char *velo_cpu_affinity_name(velo_cpu_affinity_t policy);

/** @brief Sets the process-wide policy, before any engine boots. A list
 *         policy takes its CPUs from velo_cpu_affinity_set_spec; LIST without
 *         one binds nothing. */
void velo_cpu_affinity_set(velo_cpu_affinity_t policy);

/**
 * @brief Sets the process-wide policy AND, for a list, the list, from one
 *        spelling (velo_cpu_affinity_parse's).
 * @return false, changing nothing, when @p spec is not a policy.
 */
bool velo_cpu_affinity_set_spec(const char *spec);

/**
 * @brief Writes the process-wide spelling: a policy name, or the CPUs of a list
 *        joined by commas. Truncated to @p size.
 */
void velo_cpu_affinity_format(char *buf, size_t size);

/** @brief The process-wide policy (default @ref VELO_CPU_AFFINITY_OFF). */
velo_cpu_affinity_t velo_cpu_affinity_get(void);

/**
 * @brief The `VELO_CPU_AFFINITY` env contract for a host with no CLI (an
 *        emitted binary, a bench harness): unset or empty is off, an unknown
 *        name warns and is off. The CLI's own parser REFUSES an unknown name.
 *        What is read is installed (velo_cpu_affinity_set_spec), a list
 *        included, and its policy returned.
 */
velo_cpu_affinity_t velo_cpu_affinity_from_env(void);

/**
 * @brief Reads the topology of @p usable from a sysfs-shaped tree.
 *
 * All or nothing: a usable CPU that is online but lacks a sibling list or a
 * level-3 cache fails the read, so a policy never orders half a machine and a
 * machine with no L3 stays unpinned.
 *
 * @param root     Usually `/sys/devices/system/cpu`.
 * @param usable   The usable CPUs, ascending.
 * @param n_usable Number of entries in @p usable.
 * @param out      Receives the online subset of @p usable.
 * @return true when @p out holds at least one CPU.
 */
bool velo_cpu_topology_read_sysfs(const char *root, const uint32_t *usable,
                                  uint32_t n_usable, velo_cpu_topology_t *out);

/**
 * @brief Reads this machine's topology, limited to the calling thread's mask.
 * @return false when the platform or the machine does not say.
 */
bool velo_cpu_topology_read(velo_cpu_topology_t *out);

/**
 * @brief The PURE placement: the CPUs @p policy picks, in scheduler order.
 *
 * Domains are taken in order of their lowest CPU. A CPU's SMT rank counts the
 * usable CPUs of its core below it, so a mask that drops a core's first thread
 * makes its sibling the physical pick.
 *
 * @param topo   The topology, ascending by `cpu`.
 * @param policy The order; @ref VELO_CPU_AFFINITY_OFF picks nothing.
 * @param count  How many schedulers want a CPU.
 * @param out    Receives up to @p count CPUs.
 * @return The number written: below @p count when there are fewer CPUs, since
 *         two schedulers never share one.
 */
uint32_t velo_cpu_affinity_order(const velo_cpu_topology_t *topo,
                                 velo_cpu_affinity_t policy, uint32_t count,
                                 int32_t *out);

/**
 * @brief The host's boot call: the CPU of each of @p count schedulers under
 *        the process-wide policy, read from the calling thread's mask.
 *
 * Warns when the topology is unknown (nothing binds) or there are fewer CPUs
 * than schedulers (the rest hold VELO_ENGINE_CPU_NONE). A policy never fails a
 * run. An explicit list does, here at boot, by exit(): a listed CPU that is
 * offline or outside the inherited mask, or a platform that cannot bind by
 * number, prints an error and EXITS the process; a list whose length differs
 * from @p count warns (the extra schedulers stay unpinned, the extra CPUs go
 * unused).
 *
 * @return A malloc'd array of @p count entries the caller frees, or NULL
 *         when nothing binds. Under `off` it reads no topology at all.
 */
int32_t *velo_cpu_affinity_assign(uint32_t count);

/**
 * @brief Binds the calling thread to @p cpu, warning on stderr when refused
 *        (an --emit-lib host may have no log stream, so never the log).
 *        Under an explicit list a refusal is fatal: error, then exit.
 * @return true when bound; @p saved then holds the mask to restore.
 */
bool velo_cpu_affinity_bind(int32_t cpu, struct velo_thread_affinity *saved);

/**
 * @brief The PURE domain numbering: each CPU of @p topo gets its L3 domain's
 *        index, domains numbered from 0 by their lowest CPU.
 *
 * @param topo The topology, ascending by `cpu`.
 * @param out  Receives, at each of @p topo's CPU numbers below @p max, its
 *             domain's index (at most 255); other entries are left alone.
 * @param max  Entries in @p out.
 * @return The number of domains.
 */
uint32_t velo_cpu_l3_index_map(const velo_cpu_topology_t *topo, uint8_t *out,
                               uint32_t max);

/**
 * @brief The L3 domain the calling thread runs on now, by
 *        velo_cpu_l3_index_map's numbering over every online CPU (on Windows,
 *        the CPUs of the first caller's mask). A HINT: the thread may move
 *        the next instant. 0 when the platform or the machine does not say.
 */
uint32_t velo_cpu_l3_current(void);

/**
 * @brief How many L3 domains velo_cpu_l3_current numbers (at least 1; 1 when
 *        the platform or the machine does not say).
 */
uint32_t velo_cpu_l3_count(void);

#endif /* VELO_CORE_CPU_TOPOLOGY_H */
