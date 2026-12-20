/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_connect.c
 * @brief The parkable connect (velo/connect.h) with no engine underneath:
 *        numeric addresses skip the helpers, a hung resolver holds nothing up,
 *        and an abandoned connect leaks nothing (ASan's half of the pin).
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/connect.h"
#include "velo/core/thread.h"
#include "velo/file.h"
#include "velo/io.h"
#include "velo/ipc.h"
#include "velo/timer.h"

#include "test_helpers.h"
#include "unity.h"

#if !defined(_WIN32)
#include <netinet/in.h>
#include <sys/resource.h> /* the full-queue row's descriptor budget */
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#define STEP_BUDGET_MS 5000
#define WAIT_DEADLINE_S 60.0

/* connect.c's VELO_CONNECT_HELPERS: the pool a hung dial would exhaust. */
#define VELO_TEST_CONNECT_HELPERS 8

/* connect.c's VELO_CONNECT_QUEUE_MAX: lookups that may wait for a helper. */
#define VELO_TEST_CONNECT_QUEUE_MAX 256

static atomic_int g_lookups;
static atomic_bool g_hold;
static atomic_bool g_hold_first;
static atomic_int g_lookups_returned;
/* Holds "late.invalid" after it counts as returned: a helper the counters
 * call free that is still inside the resolver. */
static atomic_bool g_hold_late;

/* Waits, on a wall-clock deadline, until every helper is parked. */
static bool
helpers_settle(void)
{
    double deadline = velo_get_monotonic_time() + WAIT_DEADLINE_S;
    while (!velo_connect_helpers_idle() &&
           velo_get_monotonic_time() < deadline) {
        velo_thread_sleep_ns(1000000u);
    }
    return velo_connect_helpers_idle();
}

void
setUp(void)
{
    atomic_store(&g_lookups, 0);
    atomic_store(&g_lookups_returned, 0);
    atomic_store(&g_hold, false);
    atomic_store(&g_hold_first, false);
    atomic_store(&g_hold_late, false);
    TEST_ASSERT_TRUE_MESSAGE(velo_connect_helpers_idle(),
                             "the last test left a connect helper busy");
}

/* The helpers outlive a test: one still inside the resolver when the next
 * test holds it again stays held there, and the pool is a helper short. */
void
tearDown(void)
{
    atomic_store(&g_hold, false);
    atomic_store(&g_hold_first, false);
    atomic_store(&g_hold_late, false);
    bool settled = helpers_settle();
    velo_connect_set_resolver(NULL);
    TEST_ASSERT_TRUE_MESSAGE(settled, "a connect helper never went idle");
}

/* Answers every name with loopback, after g_hold lets it go. */
static int
fake_resolver(const char *host, int port, bool numeric_only,
              struct velo_ipc_addrs **out)
{
    atomic_fetch_add(&g_lookups, 1);
    bool hang = strcmp(host, "hang.invalid") == 0;
    while (atomic_load(&g_hold) || (hang && atomic_load(&g_hold_first))) {
        velo_thread_sleep_ns(1000000u);
    }
    int rc = velo_ipc_addrs_resolve("127.0.0.1", port, numeric_only, out);
    atomic_fetch_add(&g_lookups_returned, 1);
    bool late = strcmp(host, "late.invalid") == 0;
    while (late && atomic_load(&g_hold_late)) {
        velo_thread_sleep_ns(1000000u);
    }
    return rc;
}

/* Steps @p c to its end the way a parked task would: wait on what it names. */
static velo_connect_step_t
step_to_end(velo_connect_t *c)
{
    for (int i = 0; i < STEP_BUDGET_MS; i++) {
        velo_connect_step_t st = velo_connect_step(c);
        if (st != VELO_CONNECT_WAIT) {
            return st;
        }
        int fd = velo_connect_wait_fd(c);
        if (velo_connect_wait_events(c) == VELO_IO_READ) {
            (void)velo_ipc_poll_in(fd, 1);
        } else {
            (void)velo_ipc_poll_out(fd, 1);
        }
    }
    return VELO_CONNECT_WAIT;
}

static void
wait_for(atomic_int *counter, int want)
{
    /* A wall-clock deadline: a count of 1 ms sleeps stretches with the load,
     * and a helper thread that starves on a busy box is not a failure. */
    double deadline = velo_get_monotonic_time() + WAIT_DEADLINE_S;
    while (atomic_load(counter) < want &&
           velo_get_monotonic_time() < deadline) {
        velo_thread_sleep_ns(1000000u);
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT(want, atomic_load(counter));
}

static void
test_numeric_address_takes_no_helper(void)
{
    velo_connect_set_resolver(fake_resolver);
    int l = velo_ipc_listen_tcp(0);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, l);
    velo_connect_t *c =
        velo_connect_create_tcp("127.0.0.1", velo_ipc_local_port(l));
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DONE, step_to_end(c));
    int fd = velo_connect_take_fd(c);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, fd);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_lookups));
    /* The fd comes back blocking, as every other Socket op assumes. */
    int a = velo_ipc_accept(l);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, a);
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_send_frame(a, "ok", 2));
    char buf[8];
    uint32_t got = 0;
    TEST_ASSERT_EQUAL_INT(1, velo_ipc_recv_frame(fd, buf, sizeof buf, &got));
    TEST_ASSERT_EQUAL_UINT32(2, got);
    velo_connect_destroy(c);
    velo_ipc_close(fd);
    velo_ipc_close(a);
    velo_ipc_close(l);
}

static void
test_refused_port_fails(void)
{
    /* A port just closed: nothing listens there. */
    int l = velo_ipc_listen_tcp(0);
    int port = velo_ipc_local_port(l);
    velo_ipc_close(l);
    velo_connect_t *c = velo_connect_create_tcp("127.0.0.1", port);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_FAILED, step_to_end(c));
    velo_connect_destroy(c);
}

/* With no helper at all and none startable, the connect fails at once: it
 * never waits for a helper that does not exist. Runs before any test starts
 * one (the pool outlives a test). */
static void
test_no_helper_startable_fails_the_connect(void)
{
    velo_connect_set_resolver(fake_resolver);
    velo_connect_set_helper_start_failures(1);
    velo_connect_t *c = velo_connect_create_tcp("a.name.invalid", 80);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_FAILED, velo_connect_step(c));
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_lookups));
    velo_connect_destroy(c);
}

static void
test_name_goes_through_a_helper(void)
{
    velo_connect_set_resolver(fake_resolver);
    int l = velo_ipc_listen_tcp(0);
    velo_connect_t *c =
        velo_connect_create_tcp("a.name.invalid", velo_ipc_local_port(l));
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DONE, step_to_end(c));
    TEST_ASSERT_EQUAL_INT(1, atomic_load(&g_lookups));
    int fd = velo_connect_take_fd(c);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, fd);
    velo_connect_destroy(c);
    velo_ipc_close(fd);
    velo_ipc_close(l);
}

/* A helper that could not be started is started later: a job queued behind
 * the one lookup the only helper holds gets its own once a step of it asks
 * again, while the first is still held. Needs fewer helpers than the bound,
 * so it runs before the tests that fill the pool. */
static void
test_failed_helper_start_is_retried(void)
{
    velo_connect_set_resolver(fake_resolver);
    atomic_store(&g_hold, true);
    velo_connect_t *first = velo_connect_create_tcp("a.name.invalid", 80);
    TEST_ASSERT_NOT_NULL(first);
    wait_for(&g_lookups, 1);
    velo_connect_set_helper_start_failures(1);
    velo_connect_t *second = velo_connect_create_tcp("b.name.invalid", 80);
    TEST_ASSERT_NOT_NULL(second);
    /* The failure was used: the lookup asks to be stepped again. */
    TEST_ASSERT_GREATER_THAN_UINT32(0, velo_connect_tick_ms(second));
    /* Parked as a real caller parks: on the fd, bounded by the tick. */
    for (int i = 0; i < 200 && atomic_load(&g_lookups) < 2; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(second));
        uint32_t tick = velo_connect_tick_ms(second);
        /* No tick: a real caller waits for the helper; the test, which
         * holds the lookup, only gives the new helper time to start. */
        (void)velo_ipc_poll_in(velo_connect_wait_fd(second),
                               tick != 0 ? (int)tick : 5);
    }
    TEST_ASSERT_EQUAL_INT(2, atomic_load(&g_lookups));
    velo_connect_destroy(second);
    velo_connect_destroy(first);
    atomic_store(&g_hold, false);
    velo_connect_set_helper_start_failures(0);
    wait_for(&g_lookups_returned, atomic_load(&g_lookups));
}

static void
test_failed_lookup_fails(void)
{
    velo_connect_t *c = velo_connect_create_tcp("no-such-host.invalid", 80);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_FAILED, step_to_end(c));
    velo_connect_destroy(c);
}

/* The issue's two promises: destroy does not wait on a resolver that is stuck,
 * and the result it comes back with later goes nowhere (ASan sees the free). */
static void
test_abandon_during_a_hung_lookup(void)
{
    velo_connect_set_resolver(fake_resolver);
    atomic_store(&g_hold, true);
    int l = velo_ipc_listen_tcp(0);
    velo_connect_t *c =
        velo_connect_create_tcp("a.name.invalid", velo_ipc_local_port(l));
    TEST_ASSERT_NOT_NULL(c);
    wait_for(&g_lookups, 1);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(c));
    TEST_ASSERT_EQUAL_INT(VELO_IO_READ, velo_connect_wait_events(c));
    /* If destroy waited on the helper this would never return. */
    velo_connect_destroy(c);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_lookups_returned));
    atomic_store(&g_hold, false);
    wait_for(&g_lookups_returned, 1);
    velo_ipc_close(l);
}

/* A job submitted while the idle helper is already claimed gets its own: it
 * must not sit behind the one that hangs while slots are free. */
static void
test_lookup_is_not_stranded_behind_a_hung_one(void)
{
    velo_connect_set_resolver(fake_resolver);
    int l = velo_ipc_listen_tcp(0);
    int port = velo_ipc_local_port(l);
    for (int round = 0; round < 20; round++) {
        atomic_store(&g_lookups, 0);
        atomic_store(&g_lookups_returned, 0);
        /* Leaves a helper idle. */
        velo_connect_t *warm = velo_connect_create_tcp("a.invalid", port);
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DONE, step_to_end(warm));
        int wfd = velo_connect_take_fd(warm);
        velo_connect_destroy(warm);
        velo_ipc_close(wfd);
        atomic_store(&g_hold_first, true);
        velo_connect_t *hung = velo_connect_create_tcp("hang.invalid", port);
        velo_connect_t *fast = velo_connect_create_tcp("a.invalid", port);
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DONE, step_to_end(fast));
        int fd = velo_connect_take_fd(fast);
        velo_connect_destroy(fast);
        velo_ipc_close(fd);
        velo_connect_destroy(hung);
        atomic_store(&g_hold_first, false);
        wait_for(&g_lookups_returned, 3);
    }
    velo_ipc_close(l);
}

/* A full-queue retry loop leaves nothing queued behind it. */
static void
test_abandoned_queued_jobs_leave_the_queue(void)
{
    enum { N = 200 };
    velo_connect_set_resolver(fake_resolver);
    atomic_store(&g_hold, true);
    for (int i = 0; i < N; i++) {
        velo_connect_destroy(velo_connect_create_tcp("a.invalid", 80));
    }
    atomic_store(&g_hold, false);
    /* Only what a helper had already taken ever reaches the resolver. */
    velo_thread_sleep_ns(50000000u);
    TEST_ASSERT_LESS_THAN_INT(N, atomic_load(&g_lookups));
}

/* More hung lookups than helpers: the queued ones are abandoned unstarted. */
static void
test_abandon_past_the_helper_bound(void)
{
    enum { N = 12 };
    velo_connect_set_resolver(fake_resolver);
    atomic_store(&g_hold, true);
    velo_connect_t *cs[N];
    for (int i = 0; i < N; i++) {
        cs[i] = velo_connect_create_tcp("a.name.invalid", 80);
        TEST_ASSERT_NOT_NULL(cs[i]);
    }
    /* Abandoning a job no helper took unlinks it, so wait for a taken one. */
    wait_for(&g_lookups, 1);
    for (int i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(cs[i]));
        velo_connect_destroy(cs[i]);
    }
    TEST_ASSERT_LESS_OR_EQUAL_INT(N, atomic_load(&g_lookups));
    atomic_store(&g_hold, false);
    /* Every helper is free again before the next test holds the resolver. */
    wait_for(&g_lookups_returned, atomic_load(&g_lookups));
}

/* gitea #2093: a helper the counters call returned may still be inside the
 * resolver; a test that holds the resolver again then holds it too. Only an
 * idle pool proves it is free: this test ends with the helper still held, and
 * the next setUp fails unless tearDown waited for it. */
static void
test_counted_return_is_not_an_idle_helper(void)
{
    velo_connect_set_resolver(fake_resolver);
    TEST_ASSERT_TRUE(velo_connect_helpers_idle());
    atomic_store(&g_hold_late, true);
    velo_connect_t *c = velo_connect_create_tcp("late.invalid", 80);
    TEST_ASSERT_NOT_NULL(c);
    wait_for(&g_lookups, 1);
    velo_connect_destroy(c);
    /* What the counters said before: every lookup that started returned. */
    wait_for(&g_lookups_returned, atomic_load(&g_lookups));
    TEST_ASSERT_FALSE(velo_connect_helpers_idle());
}

/* Waits for @p want lookups while stepping @p cs as a parked caller would, so
 * a helper start that failed is retried (connect.c's helpers_grow). */
static void
wait_for_stepping(int want, velo_connect_t **cs, int n)
{
    double deadline = velo_get_monotonic_time() + WAIT_DEADLINE_S;
    while (atomic_load(&g_lookups) < want &&
           velo_get_monotonic_time() < deadline) {
        for (int i = 0; i < n; i++) {
            TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(cs[i]));
        }
        velo_thread_sleep_ns(1000000u);
    }
    TEST_ASSERT_GREATER_OR_EQUAL_INT(want, atomic_load(&g_lookups));
}

/* docs/dos-census.md row S7: with every helper hung and the queue full, a
 * connect to a name is BUSY at once (nothing queued, nothing dialed); a
 * queued job leaving makes room again. */
static void
test_full_lookup_queue_is_busy(void)
{
    enum { QUEUED = VELO_TEST_CONNECT_QUEUE_MAX };
    static velo_connect_t *running[VELO_TEST_CONNECT_HELPERS];
    static velo_connect_t *queued[QUEUED];
#if !defined(_WIN32)
    /* Each waiting job holds a wake pair: about 530 descriptors, past
     * macOS's default soft limit of 256. */
    struct rlimit rl;
    TEST_ASSERT_EQUAL_INT(0, getrlimit(RLIMIT_NOFILE, &rl));
    if (rl.rlim_cur < 2048 && rl.rlim_max >= 2048) {
        rl.rlim_cur = 2048;
        TEST_ASSERT_EQUAL_INT(0, setrlimit(RLIMIT_NOFILE, &rl));
    }
    TEST_ASSERT_TRUE_MESSAGE(rl.rlim_cur >= 600,
                             "the full-queue row needs ~530 descriptors");
#endif
    velo_connect_set_resolver(fake_resolver);
    atomic_store(&g_hold, true);
    for (int i = 0; i < VELO_TEST_CONNECT_HELPERS; i++) {
        running[i] = velo_connect_create_tcp("a.name.invalid", 80);
        TEST_ASSERT_NOT_NULL(running[i]);
    }
    /* Every helper holds one, so what follows only queues. */
    wait_for_stepping(VELO_TEST_CONNECT_HELPERS, running,
                      VELO_TEST_CONNECT_HELPERS);
    for (int i = 0; i < QUEUED; i++) {
        queued[i] = velo_connect_create_tcp("a.name.invalid", 80);
        TEST_ASSERT_NOT_NULL(queued[i]);
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(queued[i]));
    }
    velo_connect_t *over = velo_connect_create_tcp("a.name.invalid", 80);
    TEST_ASSERT_NOT_NULL(over);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_BUSY, velo_connect_step(over));
    velo_connect_destroy(over);

    velo_connect_destroy(queued[0]);
    queued[0] = velo_connect_create_tcp("a.name.invalid", 80);
    TEST_ASSERT_NOT_NULL(queued[0]);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(queued[0]));

    for (int i = 0; i < QUEUED; i++) {
        velo_connect_destroy(queued[i]);
    }
    for (int i = 0; i < VELO_TEST_CONNECT_HELPERS; i++) {
        velo_connect_destroy(running[i]);
    }
    atomic_store(&g_hold, false);
    wait_for(&g_lookups_returned, atomic_load(&g_lookups));
}

#if !defined(_WIN32)
/* A listener whose accept queue is full: further SYNs are dropped, which is
 * what a silent peer looks like. Returns its fd; @p fill keeps the queue full.
 */
static int
full_tcp_listener(int *port, int fill[8], int *nfill)
{
    int l = socket(AF_INET, SOCK_STREAM, 0);
    if (l < 0) {
        TEST_FAIL_MESSAGE("no socket");
        return -1;
    }
    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof sa;
    TEST_ASSERT_EQUAL_INT(0, bind(l, (struct sockaddr *)&sa, sizeof sa));
    TEST_ASSERT_EQUAL_INT(0, listen(l, 0));
    TEST_ASSERT_EQUAL_INT(0, getsockname(l, (struct sockaddr *)&sa, &len));
    *port = ntohs(sa.sin_port);
    *nfill = 0;
    for (int i = 0; i < 8; i++) {
        velo_connect_t *c = velo_connect_create_tcp("127.0.0.1", *port);
        velo_connect_step_t st = VELO_CONNECT_WAIT;
        for (int k = 0; k < 50 && st == VELO_CONNECT_WAIT; k++) {
            st = velo_connect_step(c);
            velo_thread_sleep_ns(1000000u);
        }
        if (st == VELO_CONNECT_WAIT) {
            velo_connect_destroy(c);
            return l; /* this one could not get in: the queue is full */
        }
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DONE, st);
        fill[(*nfill)++] = velo_connect_take_fd(c);
        velo_connect_destroy(c);
    }
    TEST_FAIL_MESSAGE("the accept queue never filled");
    return l;
}

static void
test_silent_peer_keeps_waiting_and_abandons(void)
{
#if defined(__APPLE__)
    TEST_IGNORE_MESSAGE("macOS resets a SYN to a full accept queue instead "
                        "of dropping it, so no full queue is a silent peer");
#endif
    int port = 0;
    int fill[8];
    int nfill = 0;
    int l = full_tcp_listener(&port, fill, &nfill);
    velo_connect_t *c = velo_connect_create_tcp("127.0.0.1", port);
    TEST_ASSERT_NOT_NULL(c);
    for (int i = 0; i < 20; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(c));
        velo_thread_sleep_ns(1000000u);
    }
    TEST_ASSERT_EQUAL_INT(VELO_IO_WRITE, velo_connect_wait_events(c));
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, velo_connect_wait_fd(c));
    velo_connect_destroy(c);
    for (int i = 0; i < nfill; i++) {
        velo_ipc_close(fill[i]);
    }
    close(l);
}

/* The park is where --file-root is enforced for a dial. */
static void
test_unix_path_outside_the_root_is_denied(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_file_set_root("."));
    velo_connect_t *c = velo_connect_create_unix("../outside.sock");
    TEST_ASSERT_NOT_NULL(c);
    velo_connect_step_t st = velo_connect_step(c);
    velo_connect_destroy(c);
    velo_file_set_root(NULL);
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DENIED, st);
}

static int
unix_listener_smallest(const char *path)
{
    (void)unlink(path);
    int l = socket(AF_UNIX, SOCK_STREAM, 0);
    if (l < 0) {
        TEST_FAIL_MESSAGE("no socket");
        return -1;
    }
    struct sockaddr_un sa = {.sun_family = AF_UNIX};
    strncpy(sa.sun_path, path, sizeof sa.sun_path - 1);
    TEST_ASSERT_EQUAL_INT(0, bind(l, (struct sockaddr *)&sa, sizeof sa));
#if defined(__APPLE__)
    /* macOS reads a backlog of 0 as its default (128): 1 holds one. */
    TEST_ASSERT_EQUAL_INT(0, listen(l, 1));
#else
    TEST_ASSERT_EQUAL_INT(0, listen(l, 0));
#endif
    return l;
}

/* AF_UNIX reports a full queue as EAGAIN (Linux) or a refusal (macOS), with
 * nothing to poll: the connect re-dials on its tick, and connects once the
 * queue drains. */
static void
test_unix_full_queue_connects_when_it_drains(void)
{
    const char *path = "velo_test_connect.sock";
    int l = unix_listener_smallest(path);
    int held[4];
    int nheld = 0;
    velo_connect_t *c = NULL;
    /* Fill the queue with connects that complete at once. */
    for (;;) {
        TEST_ASSERT_LESS_THAN_INT(4, nheld);
        c = velo_connect_create_unix(path);
        TEST_ASSERT_NOT_NULL(c);
        if (velo_connect_step(c) == VELO_CONNECT_WAIT) {
            break;
        }
        held[nheld++] = velo_connect_take_fd(c);
        velo_connect_destroy(c);
    }
    TEST_ASSERT_EQUAL_INT(VELO_IO_READ, velo_connect_wait_events(c));
    /* The tick is all that bounds the park: nothing writes the idle pair. */
    TEST_ASSERT_GREATER_THAN_UINT32(0, velo_connect_tick_ms(c));
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, velo_connect_wait_fd(c));
    for (int i = 0; i < nheld; i++) {
        int a = velo_ipc_accept(l);
        TEST_ASSERT_GREATER_OR_EQUAL_INT(0, a);
        velo_ipc_close(a);
    }
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DONE, step_to_end(c));
    int fd = velo_connect_take_fd(c);
    TEST_ASSERT_GREATER_OR_EQUAL_INT(0, fd);
    velo_connect_destroy(c);
    velo_ipc_close(fd);
    for (int i = 0; i < nheld; i++) {
        velo_ipc_close(held[i]);
    }
    close(l);
    (void)unlink(path);
}

/* A listener that never drains: more untimed dials than the helper pool has
 * threads must not starve a name lookup (an AF_UNIX retry holds no helper). */
static void
test_unix_full_queue_dials_do_not_starve_lookups(void)
{
    const char *path = "velo_test_connect2.sock";
    int l = unix_listener_smallest(path);
    int held[4];
    int nheld = 0;
    velo_connect_t *busy[VELO_TEST_CONNECT_HELPERS + 2];
    int nbusy = 0;
    for (;;) {
        TEST_ASSERT_LESS_THAN_INT(4, nheld);
        velo_connect_t *c = velo_connect_create_unix(path);
        TEST_ASSERT_NOT_NULL(c);
        if (velo_connect_step(c) == VELO_CONNECT_WAIT) {
            busy[nbusy++] = c;
            break;
        }
        held[nheld++] = velo_connect_take_fd(c);
        velo_connect_destroy(c);
    }
    while (nbusy < VELO_TEST_CONNECT_HELPERS + 2) {
        velo_connect_t *c = velo_connect_create_unix(path);
        TEST_ASSERT_NOT_NULL(c);
        TEST_ASSERT_EQUAL_INT(VELO_CONNECT_WAIT, velo_connect_step(c));
        TEST_ASSERT_GREATER_THAN_UINT32(0, velo_connect_tick_ms(c));
        busy[nbusy++] = c;
    }
    velo_connect_set_resolver(fake_resolver);
    int t = velo_ipc_listen_tcp(0);
    velo_connect_t *d =
        velo_connect_create_tcp("a.name.invalid", velo_ipc_local_port(t));
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_DONE, step_to_end(d));
    int fd = velo_connect_take_fd(d);
    velo_connect_destroy(d);
    velo_ipc_close(fd);
    velo_ipc_close(t);
#if defined(__APPLE__)
    /* macOS refuses a full queue outright, so a dial to one is re-dialed only
     * for its bounded window, then refused (DEC-1240); the stale-socket row
     * times that window. */
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_FAILED, step_to_end(busy[0]));
#endif
    for (int i = 0; i < nbusy; i++) {
        velo_connect_destroy(busy[i]);
    }
    for (int i = 0; i < nheld; i++) {
        velo_ipc_close(held[i]);
    }
    close(l);
    (void)unlink(path);
}

/* A socket file whose listener is gone: refused at once where a full queue is
 * EAGAIN (Linux), after the re-dial window where it is refused too (macOS). */
static void
test_unix_stale_socket_is_refused(void)
{
    const char *path = "velo_test_connect3.sock";
    int l = unix_listener_smallest(path);
    close(l); /* the file stays */
    velo_connect_t *c = velo_connect_create_unix(path);
    TEST_ASSERT_NOT_NULL(c);
    uint64_t t0 = velo_clock_now_ns();
    TEST_ASSERT_EQUAL_INT(VELO_CONNECT_FAILED, step_to_end(c));
    uint64_t took = velo_clock_now_ns() - t0;
#if defined(__APPLE__)
    TEST_ASSERT_GREATER_OR_EQUAL_UINT64(1000000000u, took);
#else
    TEST_ASSERT_LESS_THAN_UINT64(1000000000u, took);
#endif
    velo_connect_destroy(c);
    (void)unlink(path);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_numeric_address_takes_no_helper);
    RUN_TEST(test_refused_port_fails);
    RUN_TEST(test_no_helper_startable_fails_the_connect);
    RUN_TEST(test_name_goes_through_a_helper);
    RUN_TEST(test_failed_lookup_fails);
    RUN_TEST(test_failed_helper_start_is_retried);
    RUN_TEST(test_abandon_during_a_hung_lookup);
    RUN_TEST(test_lookup_is_not_stranded_behind_a_hung_one);
    RUN_TEST(test_abandoned_queued_jobs_leave_the_queue);
    RUN_TEST(test_abandon_past_the_helper_bound);
    RUN_TEST(test_counted_return_is_not_an_idle_helper);
    RUN_TEST(test_full_lookup_queue_is_busy);
#if !defined(_WIN32)
    RUN_TEST(test_silent_peer_keeps_waiting_and_abandons);
    RUN_TEST(test_unix_path_outside_the_root_is_denied);
    RUN_TEST(test_unix_full_queue_connects_when_it_drains);
    RUN_TEST(test_unix_full_queue_dials_do_not_starve_lookups);
    RUN_TEST(test_unix_stale_socket_is_refused);
#endif
    return UNITY_END();
}
