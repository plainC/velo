/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_stop_signal.c
 * @brief The stop-signal arrangement without a program: what a host sees. The
 *        program's half, second signal and deadline included, is
 *        tools/stop_signals.sh.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#if !defined(_WIN32)
#include <signal.h>
#endif

#include "velo/chan.h"
#include "velo/config.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/stop_signal.h"

#include "unity.h"

static atomic_int g_taken;
static atomic_int g_declined;

static bool
take_it(int signo, void *ctx)
{
    (void)ctx;
    atomic_store(&g_taken, signo);
    return true;
}

static bool
decline_it(int signo, void *ctx)
{
    (void)ctx;
    atomic_store(&g_declined, signo);
    return false;
}

/* The watcher is a thread: wait for what it does, with a bound. */
static bool
wait_nonzero(atomic_int *v)
{
    for (int i = 0; i < 5000 && atomic_load(v) == 0; i++) {
        velo_thread_sleep_ns(1000000u);
    }
    return atomic_load(v) != 0;
}

static bool
wait_stop_requested(void)
{
    for (int i = 0; i < 5000 && !velo_engine_global_shutdown_requested(); i++) {
        velo_thread_sleep_ns(1000000u);
    }
    return velo_engine_global_shutdown_requested();
}

static void
install_and_watch(void)
{
    TEST_ASSERT_TRUE(velo_stop_signal_install());
    velo_stop_signal_watch();
}

void
setUp(void)
{
    atomic_store(&g_taken, 0);
    atomic_store(&g_declined, 0);
    velo_engine_clear_global_shutdown();
    velo_engine_set_shutdown_deadline_ms(0);
    velo_stop_signal_set_taker(NULL, NULL);
}

void
tearDown(void)
{
    velo_stop_signal_uninstall();
    velo_stop_signal_set_taker(NULL, NULL);
    velo_engine_set_shutdown_deadline_ms(0);
}

static void
test_never_installed_reports_nothing(void)
{
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
}

static void
test_a_quiet_run_reports_nothing(void)
{
    install_and_watch();
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
}

static void
test_before_the_watcher_nothing_changes(void)
{
    TEST_ASSERT_TRUE(velo_stop_signal_install());
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
#if !defined(_WIN32)
    struct sigaction now;
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGINT, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler == SIG_DFL);
#endif
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
}

static void
test_exit_records_the_masked_code_first_wins_and_clears(void)
{
    int code = -1;
    TEST_ASSERT_FALSE(velo_stop_signal_exit_status(&code));
    velo_stop_signal_request_exit(300); /* no install, no watcher */
    velo_stop_signal_request_exit(5);
    TEST_ASSERT_TRUE(velo_stop_signal_exit_status(&code));
    TEST_ASSERT_EQUAL_INT(44, code);
    TEST_ASSERT_TRUE(velo_engine_global_shutdown_requested());
    TEST_ASSERT_TRUE(velo_engine_shutdown_deadline_ms() != 0);
    velo_stop_signal_exit_clear();
    TEST_ASSERT_FALSE(velo_stop_signal_exit_status(&code));
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
    TEST_ASSERT_EQUAL_UINT32(0, velo_engine_shutdown_deadline_ms());
    velo_stop_signal_request_exit(0); /* status 0 is still an exit */
    TEST_ASSERT_TRUE(velo_stop_signal_exit_status(&code));
    TEST_ASSERT_EQUAL_INT(0, code);
    velo_stop_signal_exit_clear();
}

static void
test_a_signal_is_128_plus_it_and_requests_the_stop(void)
{
    static const int signals[] = {VELO_STOP_SIGNAL_HUP, VELO_STOP_SIGNAL_INT,
                                  VELO_STOP_SIGNAL_TERM};
    for (int i = 0; i < 3; i++) {
        install_and_watch();
        velo_stop_signal_deliver(signals[i]);
        TEST_ASSERT_TRUE(wait_stop_requested());
        TEST_ASSERT_EQUAL_INT(128 + signals[i], velo_stop_signal_finish());
        velo_stop_signal_uninstall();
        TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
        TEST_ASSERT_EQUAL_UINT32(0, velo_engine_shutdown_deadline_ms());
    }
}

static void
test_a_taken_signal_starts_no_stop(void)
{
    install_and_watch();
    velo_stop_signal_set_taker(take_it, NULL);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(wait_nonzero(&g_taken));
    TEST_ASSERT_EQUAL_INT(VELO_STOP_SIGNAL_INT, atomic_load(&g_taken));
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
    /* Not a first signal either: the next one is offered too. */
    atomic_store(&g_taken, 0);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_nonzero(&g_taken));
    TEST_ASSERT_EQUAL_INT(VELO_STOP_SIGNAL_TERM, atomic_load(&g_taken));
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
}

static void
test_a_declined_signal_stops(void)
{
    install_and_watch();
    velo_stop_signal_set_taker(decline_it, NULL);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(wait_nonzero(&g_declined));
    TEST_ASSERT_TRUE(wait_stop_requested());
    TEST_ASSERT_EQUAL_INT(130, velo_stop_signal_finish());
}

static void
test_a_stop_bounds_an_unbounded_run_only_when_it_stops(void)
{
    install_and_watch();
    TEST_ASSERT_EQUAL_UINT32(0, velo_engine_shutdown_deadline_ms());
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_stop_requested());
    TEST_ASSERT_EQUAL_UINT32(VELO_CONFIG_STOP_SIGNAL_DRAIN_MS -
                                 VELO_CONFIG_STOP_DRAIN_GRACE_MS,
                             velo_engine_shutdown_deadline_ms());
}

static void
test_a_stop_keeps_the_deadline_the_run_set(void)
{
    velo_engine_set_shutdown_deadline_ms(70);
    install_and_watch();
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_stop_requested());
    TEST_ASSERT_EQUAL_UINT32(70, velo_engine_shutdown_deadline_ms());
}

static void
test_after_the_engines_went_a_signal_only_sets_the_status(void)
{
    install_and_watch();
    velo_stop_signal_engines_gone();
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    /* The disarm joins the watcher, so the signal has been handled. */
    TEST_ASSERT_EQUAL_INT(143, velo_stop_signal_finish());
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
}

/* A shell's `dbg` boots a cluster inside the shell's run. */
static void
test_a_cluster_inside_a_run_leaves_it_stoppable(void)
{
    install_and_watch();
    velo_stop_signal_watch();
    velo_stop_signal_engines_gone();
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_EQUAL_INT(143, velo_stop_signal_finish());
    TEST_ASSERT_TRUE(velo_engine_global_shutdown_requested());
}

/* What the `signals` module stands on: a listening channel hears Ctrl-C. */
static bool
wait_len(struct velo_chan *chan, size_t n)
{
    for (int i = 0; i < 5000 && velo_chan_len(chan) != n; i++) {
        velo_thread_sleep_ns(1000000u);
    }
    return velo_chan_len(chan) == n;
}

static void
test_listening_needs_an_arrangement(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *chan = velo_chan_new(&pool);
    TEST_ASSERT_NOT_NULL(chan);
    TEST_ASSERT_FALSE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_INT));
    TEST_ASSERT_FALSE(velo_stop_signal_listening());
    velo_chan_pool_free(&pool);
}

static void
test_a_listening_channel_takes_ctrl_c_before_the_taker(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *chan = velo_chan_new(&pool);
    install_and_watch();
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_INT));
    TEST_ASSERT_TRUE(
        velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_INT)); /* idempotent */
    TEST_ASSERT_TRUE(velo_stop_signal_listening());
    velo_stop_signal_set_taker(take_it, NULL);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    int64_t got = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(chan, &got));
    TEST_ASSERT_EQUAL_INT64(VELO_STOP_SIGNAL_INT, got);
    TEST_ASSERT_EQUAL_INT(0, atomic_load(&g_taken));
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
    /* Received, so the next one is heard too; a SIGTERM the channel does not
     * take is not the channel's. */
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_nonzero(&g_taken));
    TEST_ASSERT_EQUAL_INT(VELO_STOP_SIGNAL_TERM, atomic_load(&g_taken));
    TEST_ASSERT_EQUAL_INT(1, (int)velo_chan_len(chan));
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
    velo_chan_pool_free(&pool);
}

static void
test_a_freed_channel_listens_no_more(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *chan = velo_chan_new(&pool);
    install_and_watch();
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_INT));
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_TERM));
    velo_chan_pool_free(&pool);
    TEST_ASSERT_FALSE(velo_stop_signal_listening());
    velo_stop_signal_set_taker(decline_it, NULL);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(wait_nonzero(&g_declined));
    TEST_ASSERT_TRUE(wait_stop_requested());
    TEST_ASSERT_EQUAL_INT(130, velo_stop_signal_finish());
}

static void
test_a_released_or_closed_channel_listens_no_more(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *released = velo_chan_new(&pool);
    struct velo_chan *closed = velo_chan_new(&pool);
    install_and_watch();
    TEST_ASSERT_TRUE(velo_stop_signal_listen(released, VELO_STOP_SIGNAL_INT));
    TEST_ASSERT_TRUE(velo_stop_signal_listen(closed, VELO_STOP_SIGNAL_INT));
    velo_stop_signal_unlisten(released, VELO_STOP_SIGNAL_INT);
    /* A no-op the second time */
    velo_stop_signal_unlisten(released, VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(velo_chan_close(closed));
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(wait_stop_requested());
    TEST_ASSERT_EQUAL_INT(130, velo_stop_signal_finish());
    TEST_ASSERT_EQUAL_INT(0, (int)velo_chan_len(released));
    TEST_ASSERT_EQUAL_INT(0, (int)velo_chan_len(closed));
    velo_chan_pool_free(&pool);
}

/* A taken SIGTERM goes to its channel and stops nothing; one channel takes two
 * signals, each by its own number; only the catchable ones are taken. */
static void
test_a_channel_takes_sigterm_by_its_number(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *chan = velo_chan_new(&pool);
    install_and_watch();
    TEST_ASSERT_FALSE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_HUP));
    TEST_ASSERT_FALSE(velo_stop_signal_listening());
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_TERM));
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_INT));
    velo_stop_signal_set_taker(take_it, NULL);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    int64_t got = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(chan, &got));
    TEST_ASSERT_EQUAL_INT64(VELO_STOP_SIGNAL_TERM, got);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_INT);
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(chan, &got));
    TEST_ASSERT_EQUAL_INT64(VELO_STOP_SIGNAL_INT, got);
    /* Released for TERM alone: TERM is the taker's again, INT still the
     * channel's. */
    velo_stop_signal_unlisten(chan, VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(velo_stop_signal_listening());
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_nonzero(&g_taken));
    TEST_ASSERT_EQUAL_INT(VELO_STOP_SIGNAL_TERM, atomic_load(&g_taken));
    TEST_ASSERT_EQUAL_INT(0, (int)velo_chan_len(chan));
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
    /* Its INT entry is left: the free must still withdraw it. */
    velo_chan_pool_free(&pool);
    TEST_ASSERT_FALSE(velo_stop_signal_listening());
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
}

/* An unread SIGTERM is the default stop, not Ctrl-C's instant exit: the stop is
 * requested and the status is 143. */
static void
test_an_unread_sigterm_is_the_default_stop(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *chan = velo_chan_new(&pool);
    install_and_watch();
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_TERM));
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    TEST_ASSERT_FALSE(velo_engine_global_shutdown_requested());
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_stop_requested());
    TEST_ASSERT_EQUAL_INT(143, velo_stop_signal_finish());
    TEST_ASSERT_EQUAL_INT(1, (int)velo_chan_len(chan));
    velo_chan_pool_free(&pool);
}

/* SIGUSR1 is never a stop: heard by a channel, else dropped, the taker never
 * asked; during a stop it is not a second signal. Windows has none. */
static void
test_a_sigusr1_is_never_a_stop(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *chan = velo_chan_new(&pool);
    install_and_watch();
    velo_stop_signal_set_taker(decline_it, NULL);
#if defined(_WIN32)
    TEST_ASSERT_FALSE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_USR1));
    TEST_ASSERT_FALSE(velo_stop_signal_listening());
#else
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_USR1));
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_USR1);
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    int64_t got = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(chan, &got));
    TEST_ASSERT_EQUAL_INT64(VELO_STOP_SIGNAL_USR1, got);
    /* Unread, the next is dropped; released, the next is nobody's. */
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_USR1);
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_USR1);
    velo_stop_signal_unlisten(chan, VELO_STOP_SIGNAL_USR1);
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_USR1);
#endif
    /* The watcher handles its pipe in order: a TERM after the SIGUSR1s is the
     * first thing the taker sees. */
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_nonzero(&g_declined));
    TEST_ASSERT_EQUAL_INT(VELO_STOP_SIGNAL_TERM, atomic_load(&g_declined));
    TEST_ASSERT_TRUE(wait_stop_requested());
    /* During the stop a SIGUSR1 is no second signal: the process goes on. */
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_USR1);
    TEST_ASSERT_EQUAL_INT(143, velo_stop_signal_finish());
    velo_chan_pool_free(&pool);
}

#if !defined(_WIN32)

/* SIGUSR1's handler is in only while a channel takes it: an untaken one keeps
 * its default action, and a real one reaches the channel as 10 whatever the
 * platform numbers it. */
static void
test_sigusr1_is_handled_only_while_taken(void)
{
    velo_chan_pool_t pool = {0};
    struct velo_chan *chan = velo_chan_new(&pool);
    struct sigaction now;
    install_and_watch();
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGUSR1, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler == SIG_DFL);
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_USR1));
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGUSR1, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler != SIG_DFL);
    TEST_ASSERT_EQUAL_INT(0, raise(SIGUSR1));
    TEST_ASSERT_TRUE(wait_len(chan, 1));
    int64_t got = 0;
    TEST_ASSERT_TRUE(velo_chan_try_recv_raw(chan, &got));
    TEST_ASSERT_EQUAL_INT64(VELO_STOP_SIGNAL_USR1, got);
    velo_stop_signal_unlisten(chan, VELO_STOP_SIGNAL_USR1);
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGUSR1, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler == SIG_DFL);
    /* Taken when a stop begins, it stays handled through the drain even once
     * its channel goes: a late SIGUSR1 must not end the process. The end of
     * the run gives the default action back. */
    velo_stop_signal_set_taker(decline_it, NULL);
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_USR1));
    velo_stop_signal_deliver(VELO_STOP_SIGNAL_TERM);
    TEST_ASSERT_TRUE(wait_stop_requested());
    velo_stop_signal_unlisten(chan, VELO_STOP_SIGNAL_USR1);
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGUSR1, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler != SIG_DFL);
    TEST_ASSERT_EQUAL_INT(0, raise(SIGUSR1));
    TEST_ASSERT_EQUAL_INT(143, velo_stop_signal_finish());
    velo_stop_signal_uninstall();
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGUSR1, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler == SIG_DFL);
    /* Taken again, the end of the run gives the default action back. */
    install_and_watch();
    velo_stop_signal_set_taker(NULL, NULL);
    TEST_ASSERT_TRUE(velo_stop_signal_listen(chan, VELO_STOP_SIGNAL_USR1));
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGUSR1, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler == SIG_DFL);
    velo_chan_pool_free(&pool);
}

static void
test_a_real_signal_reaches_the_taker(void)
{
    install_and_watch();
    velo_stop_signal_set_taker(take_it, NULL);
    TEST_ASSERT_EQUAL_INT(0, raise(SIGTERM));
    TEST_ASSERT_TRUE(wait_nonzero(&g_taken));
    TEST_ASSERT_EQUAL_INT(VELO_STOP_SIGNAL_TERM, atomic_load(&g_taken));
}

static void
test_an_ignored_signal_and_a_hosts_handler_stay(void)
{
    struct sigaction ignore = {0};
    struct sigaction was;
    ignore.sa_handler = SIG_IGN;
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGHUP, &ignore, &was));
    install_and_watch();
    struct sigaction during;
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGHUP, NULL, &during));
    TEST_ASSERT_TRUE(during.sa_handler == SIG_IGN);
    velo_stop_signal_uninstall();
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGHUP, &was, NULL));
}

static void
test_the_end_restores_the_default_action(void)
{
    struct sigaction now;
    install_and_watch();
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGINT, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler != SIG_DFL);
    TEST_ASSERT_EQUAL_INT(0, velo_stop_signal_finish());
    TEST_ASSERT_EQUAL_INT(0, sigaction(SIGINT, NULL, &now));
    TEST_ASSERT_TRUE(now.sa_handler == SIG_DFL);
}

#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_never_installed_reports_nothing);
    RUN_TEST(test_a_quiet_run_reports_nothing);
    RUN_TEST(test_exit_records_the_masked_code_first_wins_and_clears);
    RUN_TEST(test_before_the_watcher_nothing_changes);
    RUN_TEST(test_a_signal_is_128_plus_it_and_requests_the_stop);
    RUN_TEST(test_a_taken_signal_starts_no_stop);
    RUN_TEST(test_listening_needs_an_arrangement);
    RUN_TEST(test_a_listening_channel_takes_ctrl_c_before_the_taker);
    RUN_TEST(test_a_freed_channel_listens_no_more);
    RUN_TEST(test_a_released_or_closed_channel_listens_no_more);
    RUN_TEST(test_a_channel_takes_sigterm_by_its_number);
    RUN_TEST(test_an_unread_sigterm_is_the_default_stop);
    RUN_TEST(test_a_sigusr1_is_never_a_stop);
    RUN_TEST(test_a_declined_signal_stops);
    RUN_TEST(test_a_stop_bounds_an_unbounded_run_only_when_it_stops);
    RUN_TEST(test_a_stop_keeps_the_deadline_the_run_set);
    RUN_TEST(test_after_the_engines_went_a_signal_only_sets_the_status);
    RUN_TEST(test_a_cluster_inside_a_run_leaves_it_stoppable);
#if !defined(_WIN32)
    RUN_TEST(test_sigusr1_is_handled_only_while_taken);
    RUN_TEST(test_a_real_signal_reaches_the_taker);
    RUN_TEST(test_an_ignored_signal_and_a_hosts_handler_stay);
    RUN_TEST(test_the_end_restores_the_default_action);
#endif
    return UNITY_END();
}
