/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_io_multiplexing.c
 * @brief Integration test: park a task on fd readiness via VELO_TASK_IO_WAIT
 * and have the engine wake it from its poll loop.
 *
 * Drives real tasks through the engine + scheduler. A reader task calls
 * @ref VELO_TASK_IO_WAIT on one end of a socketpair, returns BLOCKED, and is
 * resumed (at its VELO_TASK_YIELD_RESUME-style label) once the fd is readable —
 * proving:
 *  - the engine does NOT treat an fd-blocked-but-otherwise-empty scheduler as
 *    idle and exit (it stays alive on @ref velo_scheduler_has_io and polls);
 *  - a ready fd re-queues the parked task, which then read()s the bytes;
 *  - the engine exits cleanly once the read completes and nothing is pending.
 *
 * Runs on BOTH platforms (gitea #129 S1): the fixture is velo_ipc_pair
 * (socketpair on POSIX, the loopback-TCP emulation on Windows, where io.c's
 * backend is WSAPoll), and every byte moves through velo_ipc_* — a raw
 * read/write/close is undefined on a Windows SOCKET.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/sync.h"
#include "velo/core/thread.h"
#include "velo/engine.h"
#include "velo/io.h"
#include "velo/ipc.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "test_helpers.h"
#include "unity.h"

#if !defined(_WIN32)
#include <sys/ioctl.h> /* FIONREAD */
#endif

#if defined(_WIN32)
#include <iphlpapi.h>
#include <winsock2.h>
#endif

/* ========================================================================== */
/* Reader task: wait for readability, then read one buffer */
/* ========================================================================== */

VELO_TASK_STATES_2(IO_START, IO_WAITED);

typedef struct {
    velo_task_header_t header;
    int fd;
    char buf[64];
    long nread;
    int resumed; /* set once the task is woken past the wait */
} io_reader_t;

static velo_task_status_t
io_reader_run(velo_task_header_t *self)
{
    io_reader_t *task = VELO_CONTAINER_OF(self, io_reader_t, header);

    /* On wake, io poll re-queues us with sched_state == READY. */
    static const velo_task_io_t reader_io[] = {{"fd", VELO_IO_READ}};
    VELO_TASK_INFO(0, 1, 0, "io-reader", "Test reader parking on fd readiness",
                   .io = reader_io, .io_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, IO_START, IO_WAITED);

IO_START_label:
    /* Set the resume point, then park until the fd is readable. */
    self->user_state = IO_WAITED;
    return VELO_TASK_IO_WAIT(self, task->fd, VELO_IO_READ);

IO_WAITED_label:
    task->resumed = 1;
    uint32_t got = 0;
    task->nread = velo_ipc_read(task->fd, task->buf,
                                (uint32_t)(sizeof(task->buf) - 1), &got) == 0
                      ? (long)got
                      : -1;
    if (task->nread > 0)
        task->buf[task->nread] = '\0';
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Writer task: yield a few times, then write to the peer fd */
/* ========================================================================== */

typedef struct {
    velo_task_header_t header;
    int fd;
    int yields_left;
    const char *msg;
} io_writer_t;

static velo_task_status_t
io_writer_run(velo_task_header_t *self)
{
    io_writer_t *task = VELO_CONTAINER_OF(self, io_writer_t, header);

    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    if (task->yields_left > 0) {
        task->yields_left--;
        VELO_TASK_YIELD(self);
    }
    uint32_t wrote = 0;
    (void)velo_ipc_write(task->fd, task->msg, (uint32_t)strlen(task->msg),
                         &wrote);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Writer-park task: park on WRITE readiness (POLLOUT), then write */
/* ========================================================================== */

VELO_TASK_STATES_2(WP_START, WP_WAITED);

typedef struct {
    velo_task_header_t header;
    int fd;
    int resumed;
    long nwrote;
} io_wpark_t;

static velo_task_status_t
io_wpark_run(velo_task_header_t *self)
{
    io_wpark_t *task = VELO_CONTAINER_OF(self, io_wpark_t, header);
    static const velo_task_io_t wp_io[] = {{"fd", VELO_IO_WRITE}};
    VELO_TASK_INFO(0, 1, 0, "io-wpark",
                   "Test writer parking on write readiness", .io = wp_io,
                   .io_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, WP_START, WP_WAITED);

WP_START_label:
    /* Park until the fd is WRITABLE (POLLOUT), then resume and write. */
    self->user_state = WP_WAITED;
    return VELO_TASK_IO_WAIT(self, task->fd, VELO_IO_WRITE);

WP_WAITED_label:
    task->resumed = 1;
    uint32_t wrote = 0;
    task->nwrote =
        velo_ipc_write(task->fd, "ok", 2, &wrote) == 0 ? (long)wrote : -1;
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness */
/* ========================================================================== */

/* Runs reader (always) and writer (when non-NULL) to completion on a single
 * scheduler. Tasks are caller-owned; fields are readable after return (the
 * scheduler's velo_task_destroy drops a reference but does not free). */
static void
run_engine(io_reader_t *reader, int reader_fd, io_writer_t *writer,
           int writer_fd, int writer_yields)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);

    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);

    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    if (writer) {
        velo_task_header_init(&writer->header, 11, io_writer_run);
        writer->fd = writer_fd;
        writer->yields_left = writer_yields;
        writer->msg = "ping";
        writer->header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(scheduler, &writer->header);
    }

    velo_task_header_init(&reader->header, 10, io_reader_run);
    reader->fd = reader_fd;
    reader->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &reader->header);

    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
}

/* Same as run_engine, but WITHOUT a sync pair — the configuration the
 * single-core boots (vm.c, cg_engine.c, file.c) use since 2026-08-24. */
static void
run_engine_pairless(io_reader_t *reader, int reader_fd, io_writer_t *writer,
                    int writer_fd, int writer_yields)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);

    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    if (writer) {
        velo_task_header_init(&writer->header, 11, io_writer_run);
        writer->fd = writer_fd;
        writer->yields_left = writer_yields;
        writer->msg = "ping";
        writer->header.sched_state = VELO_TASK_STATUS_READY;
        velo_scheduler_queue_task(scheduler, &writer->header);
    }

    velo_task_header_init(&reader->header, 10, io_reader_run);
    reader->fd = reader_fd;
    reader->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &reader->header);

    velo_engine_run(engine);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
}

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

/* A writer task writes only after several yields, so the reader is genuinely
 * parked on fd readiness while the engine keeps running; once the writer fires,
 * the engine's poll wakes the reader and it reads the bytes. */
void
test_io_wait_wakes_when_peer_writes(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    io_reader_t *reader = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    io_writer_t *writer = (io_writer_t *)calloc(1, sizeof(io_writer_t));
    TEST_ASSERT_NOT_NULL(reader);
    TEST_ASSERT_NOT_NULL(writer);

    run_engine(reader, sv[0], writer, sv[1], /*writer_yields=*/3);

    TEST_ASSERT_EQUAL_INT(1, reader->resumed);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, reader->header.sched_state);
    TEST_ASSERT_EQUAL_INT(4, reader->nread);
    TEST_ASSERT_EQUAL_STRING("ping", reader->buf);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, writer->header.sched_state);

    free(reader);
    free(writer);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

/* The fd is already readable before the engine starts: with no other task in
 * the queue, the engine must still poll the IO registry (rather than exit IDLE
 * the moment the reader parks) and wake the reader. */
/* A PAIRLESS single-core engine still wakes a parked reader on fd readiness.
 *
 * BE CLEAR ABOUT WHAT THIS PINS: it passes both before and after the slice that
 * removed the sync pair from the single-core boots, so it is NOT teeth for that
 * change — nothing here could have failed beforehand. Its value is forward.
 *
 * Every other case in this file configures a sync pair, so before this one the
 * suite had no coverage at all of a pairless engine blocking in poll() and
 * waking on fd readiness ALONE. That is exactly the path velo_file_read_all
 * takes now, and the property it leans on (the self-pipe write that used to
 * ride every enqueue is not what breaks the poll — the fd being ready is).
 *
 * A future edit that reintroduces a dependency on that self-pipe write turns
 * this case into a HANG rather than a silent regression, which is the only
 * shape a lost wakeup can be made to take.
 */
void
test_io_wait_wakes_pairless_single_core(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    io_reader_t *reader = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    io_writer_t *writer = (io_writer_t *)calloc(1, sizeof(io_writer_t));
    TEST_ASSERT_NOT_NULL(reader);
    TEST_ASSERT_NOT_NULL(writer);

    /* The writer yields several times first, so the reader is genuinely PARKED
     * on readiness rather than finding the bytes already there — without that
     * the poll is never entered and the case would prove nothing. */
    run_engine_pairless(reader, sv[0], writer, sv[1], /*writer_yields=*/3);

    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_TASK_STATUS_SUCCESS,
                                  reader->header.sched_state,
                                  "a pairless single-core engine must still "
                                  "wake a reader parked on fd readiness");
    TEST_ASSERT_EQUAL_INT(1, reader->resumed);
    TEST_ASSERT_EQUAL_INT(4, reader->nread);
    TEST_ASSERT_EQUAL_STRING("ping", reader->buf);

    free(reader);
    free(writer);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

void
test_io_wait_ready_before_run(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    uint32_t wrote = 0;
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_write(sv[1], "hi", 2, &wrote));
    TEST_ASSERT_EQUAL_UINT32(2, wrote);

    io_reader_t *reader = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    TEST_ASSERT_NOT_NULL(reader);

    run_engine(reader, sv[0], NULL, -1, 0);

    TEST_ASSERT_EQUAL_INT(1, reader->resumed);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, reader->header.sched_state);
    TEST_ASSERT_EQUAL_INT(2, reader->nread);
    TEST_ASSERT_EQUAL_STRING("hi", reader->buf);

    free(reader);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

/* A bad fd is rejected: VELO_TASK_IO_WAIT raises and the task ends in FAILURE.
 */
void
test_io_wait_bad_fd_fails(void)
{
    io_reader_t *reader = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    TEST_ASSERT_NOT_NULL(reader);

    run_engine(reader, -1, NULL, -1, 0);

    TEST_ASSERT_EQUAL_INT(0, reader->resumed);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE, reader->header.sched_state);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_task_exception(&reader->header)->error_code);

    free(reader);
}

/* A task parks on VELO_IO_WRITE (write-readiness); the engine polls POLLOUT,
 * sees the fresh socketpair end is writable, and re-queues it — proving the
 * write-readiness parking path that cooperative file writes depend on. */
void
test_io_wait_wakes_on_write_readiness(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(scheduler, mutex, cond);
    velo_worker_attach(scheduler);
    velo_engine_t *engine = velo_engine_create(scheduler, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    io_wpark_t *task = (io_wpark_t *)calloc(1, sizeof(io_wpark_t));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(&task->header, 30, io_wpark_run);
    task->fd = sv[0];
    task->header.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(scheduler, &task->header);

    velo_engine_run(engine);

    TEST_ASSERT_EQUAL_INT(1, task->resumed);
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS, task->header.sched_state);
    TEST_ASSERT_EQUAL_INT(2, task->nwrote);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(scheduler);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    free(task);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

/* ========================================================================== */
/* Phase 2: the wakeup self-pipe breaks a blocking poll */
/* ========================================================================== */

/* Signal the scheduler's wakeup pipe after a short delay (runs on its own
 * thread; the main thread blocks in io_poll until this fires). */
static void *
wakeup_signal_thread(void *arg)
{
    velo_scheduler_t *scheduler = (velo_scheduler_t *)arg;
    velo_thread_sleep_ns(50LL * 1000 * 1000); /* 50 ms */
    velo_scheduler_io_wakeup_signal(scheduler);
    return NULL;
}

/* Request global shutdown after a short delay. */
static void *
global_shutdown_thread(void *arg)
{
    (void)arg;
    velo_thread_sleep_ns(50LL * 1000 * 1000); /* 50 ms */
    velo_engine_request_global_shutdown();
    return NULL;
}

/* A task that only has to exist on a ready queue (never run). */
static velo_task_status_t
idle_task_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

typedef struct {
    velo_scheduler_t *scheduler;
    velo_task_header_t *task;
} remote_enqueue_t;

/* Queue a task onto another thread's scheduler after a short delay: the
 * cross-core enqueue a pipe-less poll has no way to hear about. */
static void *
remote_enqueue_thread(void *arg)
{
    remote_enqueue_t *job = (remote_enqueue_t *)arg;
    velo_thread_sleep_ns(20LL * 1000 * 1000); /* 20 ms */
    job->task->sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(job->scheduler, job->task);
    return NULL;
}

/* gitea #971: WITHOUT a wakeup pipe (VELO_IO_WAKEUP_FORCE_FAIL), a task
 * another thread queues to a scheduler parked in its IO poll is noticed within
 * VELO_CONFIG_IO_POLL_TIMEOUT_MS even when the poll is asked for a long FINITE
 * timeout: the engine passes its next timer's deadline (a client's 15 s read
 * bound in the nowake system row, which then lost GETs). The loop re-polls as
 * the engine's idle ladder does; an uncapped poll waits out the full 10 s. */
void
test_io_pairless_poll_caps_timer_deadline(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_IO_WAKEUP_FORCE_FAIL", "1", 1));
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_EQUAL_INT(0, unsetenv("VELO_IO_WAKEUP_FORCE_FAIL"));
    TEST_ASSERT_NOT_NULL(scheduler);
    TEST_ASSERT_TRUE_MESSAGE(scheduler->wakeup_pipe[0] < 0,
                             "the seam must leave the scheduler pipe-less");
    velo_worker_attach(scheduler);

    io_reader_t *reader = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    velo_task_header_t *queued =
        (velo_task_header_t *)calloc(1, sizeof(velo_task_header_t));
    TEST_ASSERT_NOT_NULL(reader);
    TEST_ASSERT_NOT_NULL(queued);
    velo_task_header_init(&reader->header, 22, io_reader_run);
    velo_task_header_init(queued, 23, idle_task_run);

    /* sv[0] is never written: no fd of the set can break the poll. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo__io_wait(&reader->header, sv[0], VELO_IO_READ));

    remote_enqueue_t job = {scheduler, queued};
    velo_thread_t waker;
    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn(&waker, remote_enqueue_thread, &job));

    double t0 = velo_get_monotonic_time();
    while (!velo_scheduler_has_tasks(scheduler) &&
           velo_get_monotonic_time() - t0 < 30.0) {
        TEST_ASSERT_EQUAL_INT(0, velo_scheduler_io_poll(scheduler, 10000));
    }
    double waited = velo_get_monotonic_time() - t0;
    velo_thread_join(&waker);

    TEST_ASSERT_TRUE(velo_scheduler_has_tasks(scheduler));
    TEST_ASSERT_TRUE_MESSAGE(waited < 3.0,
                             "a pipe-less IO poll waited out its finite "
                             "timeout with a remote enqueue pending");
    TEST_ASSERT_TRUE(velo_scheduler_has_io(scheduler)); /* still parked */

    velo_scheduler_destroy(scheduler); /* drains the queue, drops the park */
    free(reader);
    free(queued);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

/* Park a waiter on a never-ready fd, then prove velo_scheduler_io_wakeup_signal
 * breaks an indefinite (-1) poll. Without the wakeup pipe this would hang. */
void
test_io_wakeup_signal_breaks_blocking_poll(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler); /* sets the thread id velo__io_wait reads */

    io_reader_t *task = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(&task->header, 20, io_reader_run);

    /* sv[0] is never written, so the only thing that can break the poll below
     * is the wakeup pipe. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo__io_wait(&task->header, sv[0], VELO_IO_READ));
    TEST_ASSERT_TRUE(velo_scheduler_has_io(scheduler));

    velo_thread_t waker;
    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn(&waker, wakeup_signal_thread, scheduler));

    /* Blocks until the wakeup pipe fires; returns 0 (no fd became ready). A
     * broken wakeup pipe would hang here (ctest timeout). */
    int woke = velo_scheduler_io_poll(scheduler, -1);
    TEST_ASSERT_EQUAL_INT(0, woke);
    TEST_ASSERT_TRUE(
        velo_scheduler_has_io(scheduler)); /* waiter still parked */

    velo_thread_join(&waker);
    velo_scheduler_destroy(scheduler); /* io_fini drops the parked ref */
    free(task);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

/* Bytes waiting in the wakeup end, left unread. */
static int
wakeup_bytes_now(const velo_scheduler_t *scheduler)
{
#if defined(_WIN32)
    u_long n = 0;
    /* The unmask twin of io.c's io_sock. */
    SOCKET s = (SOCKET)(uintptr_t)(unsigned)(scheduler->wakeup_pipe[0] &
                                             ~VELO_IPC_PIPE_MARK);
    TEST_ASSERT_EQUAL_INT(0, ioctlsocket(s, FIONREAD, &n));
    return (int)n;
#else
    int n = -1;
    TEST_ASSERT_EQUAL_INT(0, ioctl(scheduler->wakeup_pipe[0], FIONREAD, &n));
    return n;
#endif
}

/* The settled count: a loopback byte (the Windows pair) may land after
 * send() returns, so wait for one up to a bound, then once more so a second
 * byte in flight is counted too. A pipe answers at once. */
static int
wakeup_bytes(const velo_scheduler_t *scheduler)
{
    double t0 = velo_get_monotonic_time();
    while (wakeup_bytes_now(scheduler) == 0 &&
           velo_get_monotonic_time() - t0 < 2.0) {
        velo_thread_sleep_ns(1000000ull);
    }
    velo_thread_sleep_ns(20000000ull);
    return wakeup_bytes_now(scheduler);
}

/* Signals coalesce on every platform: while a byte is pending a signal writes
 * none (a remote future resolve and every paired enqueue signal), and the
 * drain re-arms the flag so the next signal still breaks a blocking poll (no
 * lost wake). */
void
test_io_wakeup_signals_coalesce_until_drained(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);
    TEST_ASSERT_TRUE(scheduler->wakeup_pipe[0] >= 0);

    for (int i = 0; i < 3; i++) {
        velo_scheduler_io_wakeup_signal(scheduler);
    }
    TEST_ASSERT_EQUAL_INT(1, wakeup_bytes(scheduler));
    TEST_ASSERT_TRUE(velo_scheduler_io_wait_wakeup(scheduler, 0) > 0);
    TEST_ASSERT_EQUAL_INT(0, wakeup_bytes_now(scheduler));
    TEST_ASSERT_EQUAL_UINT32(0, atomic_load(&scheduler->wakeup_pending));

    velo_scheduler_io_wakeup_signal(scheduler);
    TEST_ASSERT_EQUAL_INT(1, wakeup_bytes(scheduler));
    /* A lost wake would block here forever (ctest timeout). */
    TEST_ASSERT_TRUE(velo_scheduler_io_wait_wakeup(scheduler, -1) > 0);
    velo_scheduler_destroy(scheduler);
}

/* The engine's IO arm (velo_scheduler_io_poll with a parked waiter, the
 * backend's n > 0 poll) drains the wakeup end AND re-arms the flag: a drain
 * that left it set would make every later signal write nothing, and the next
 * blocking poll would sleep through a real wake. */
void
test_io_poll_arm_drains_and_rearms_the_wakeup(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);
    TEST_ASSERT_TRUE(scheduler->wakeup_pipe[0] >= 0);
    io_reader_t *task = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(&task->header, 24, io_reader_run);
    /* sv[0] is never written: only the wakeup end can break the polls. */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo__io_wait(&task->header, sv[0], VELO_IO_READ));

    for (int round = 0; round < 3; round++) {
        velo_scheduler_io_wakeup_signal(scheduler);
        velo_scheduler_io_wakeup_signal(scheduler);
        TEST_ASSERT_EQUAL_INT(1, wakeup_bytes(scheduler));
        /* -1: a wakeup end the poll does not watch hangs here. */
        TEST_ASSERT_EQUAL_INT(0, velo_scheduler_io_poll(scheduler, -1));
        TEST_ASSERT_EQUAL_INT(0, wakeup_bytes_now(scheduler));
        TEST_ASSERT_EQUAL_UINT32(0, atomic_load(&scheduler->wakeup_pending));
        TEST_ASSERT_TRUE(velo_scheduler_has_io(scheduler)); /* still parked */
    }

    velo_scheduler_destroy(scheduler); /* io_fini drops the parked ref */
    free(task);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

#define WAKEUP_STRESS_PRODUCERS 3
#define WAKEUP_STRESS_PER 100000

typedef struct {
    velo_scheduler_t *scheduler;
    _Atomic uint64_t published;
} wakeup_stress_t;

/* Publish one unit of work, then signal: the order every waker keeps. */
static void *
wakeup_stress_producer(void *arg)
{
    wakeup_stress_t *st = (wakeup_stress_t *)arg;
    for (int i = 0; i < WAKEUP_STRESS_PER; i++) {
        atomic_fetch_add_explicit(&st->published, 1, memory_order_release);
        velo_scheduler_io_wakeup_signal(st->scheduler);
    }
    return NULL;
}

/* The coalescing across threads: producers publish and signal while the
 * scheduler's thread blocks on the wakeup end, drains and re-arms. Every
 * publish is seen: a wait that times out with work still unseen is a lost
 * wake (the producers signal after every publish, so a quiet end means they
 * are done). On Windows this runs the loopback pair, whose bytes may land
 * after send() returns. */
void
test_io_wakeup_coalescing_loses_no_wake_across_threads(void)
{
    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);
    TEST_ASSERT_TRUE(scheduler->wakeup_pipe[0] >= 0);
    wakeup_stress_t st = {.scheduler = scheduler};
    atomic_init(&st.published, 0);

    velo_thread_t producers[WAKEUP_STRESS_PRODUCERS];
    for (int i = 0; i < WAKEUP_STRESS_PRODUCERS; i++) {
        TEST_ASSERT_EQUAL_INT(
            0, velo_thread_spawn(&producers[i], wakeup_stress_producer, &st));
    }
    const uint64_t total =
        (uint64_t)WAKEUP_STRESS_PRODUCERS * WAKEUP_STRESS_PER;
    while (atomic_load_explicit(&st.published, memory_order_acquire) < total) {
        int woke = velo_scheduler_io_wait_wakeup(scheduler, 5000);
        if (woke == 0) {
            TEST_ASSERT_EQUAL_UINT64_MESSAGE(
                total,
                atomic_load_explicit(&st.published, memory_order_acquire),
                "a wakeup wait timed out with published work unseen");
        }
        TEST_ASSERT_TRUE(woke >= 0);
    }
    for (int i = 0; i < WAKEUP_STRESS_PRODUCERS; i++) {
        velo_thread_join(&producers[i]);
    }
    velo_scheduler_destroy(scheduler);
}

/* Prove velo_engine_request_global_shutdown signals the wakeup pipe, so a core
 * parked indefinitely on a never-ready fd is released on shutdown. Runs LAST:
 * it sets the process-wide shutdown flag, which would make later engine runs
 * exit early. */
void
test_io_wakeup_global_shutdown_breaks_poll(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);

    io_reader_t *task = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(&task->header, 21, io_reader_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo__io_wait(&task->header, sv[0], VELO_IO_READ));

    velo_thread_t waker;
    TEST_ASSERT_EQUAL_INT(
        0, velo_thread_spawn(&waker, global_shutdown_thread, NULL));

    int woke = velo_scheduler_io_poll(scheduler, -1);
    TEST_ASSERT_EQUAL_INT(0, woke);

    velo_thread_join(&waker);
    velo_scheduler_destroy(scheduler);
    free(task);
    velo_ipc_close(sv[0]);
    velo_ipc_close(sv[1]);
}

/* A socket CLOSED UNDERNEATH a parked task wakes that task (it then fails
 * its read normally) instead of leaving the engine re-polling a dead set.
 * POSIX: poll(2) flags the slot POLLNVAL. Windows: WSAPoll fails the WHOLE
 * call with WSAENOTSOCK, and io.c's backend sweeps the dead slot into a hit
 * (DEC-129-6's belt) — the one place the two backends differ in mechanism
 * and must agree in outcome. */
void
test_io_closed_underneath_wakes_waiter(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);

    io_reader_t *task = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(&task->header, 22, io_reader_run);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_BLOCKED,
                          velo__io_wait(&task->header, sv[0], VELO_IO_READ));
    velo_ipc_close(sv[0]); /* closed while a task is parked on it */

    /* Bounded: a regression here is "never woken", which must fail rather
     * than hang (the first call may be a wakeup-only return, so a few). */
    int woke = 0;
    for (int i = 0; i < 5 && woke == 0; i++) {
        woke = velo_scheduler_io_poll(scheduler, 200);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, woke,
                                  "a waiter whose socket was closed "
                                  "underneath it must be woken");
    TEST_ASSERT_FALSE(velo_scheduler_has_io(scheduler));

    velo_scheduler_destroy(scheduler);
    free(task);
    velo_ipc_close(sv[1]);
}

#if defined(_WIN32)
/* Windows parks SOCKETs only (DEC-129-6): a handle that is not a socket is
 * refused AT REGISTRATION with INVALID_ARGUMENT — the path a negative fd
 * takes — because WSAPoll would otherwise fail the whole poll set for it. */
void
test_io_wait_non_socket_refused_on_windows(void)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(sv));

    velo_scheduler_t *scheduler = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(scheduler);
    velo_worker_attach(scheduler);

    io_reader_t *task = (io_reader_t *)calloc(1, sizeof(io_reader_t));
    TEST_ASSERT_NOT_NULL(task);
    velo_task_header_init(&task->header, 23, io_reader_run);

    /* Closed only NOW, after the scheduler built its wakeup pair: real
     * Windows readily reuses a freed handle value, so closing earlier could
     * let a wakeup socket take sv[0]'s number and the probe pass it. */
    velo_ipc_close(sv[0]); /* no longer a socket */
    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_FAILURE,
                          velo__io_wait(&task->header, sv[0], VELO_IO_READ));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_task_exception(&task->header)->error_code);
    TEST_ASSERT_FALSE(velo_scheduler_has_io(scheduler));

    velo_scheduler_destroy(scheduler);
    free(task);
    velo_ipc_close(sv[1]);
}

/* A scheduler's wakeup pair is a loopback TCP pair on Windows. Its teardown
 * must leave neither port in TIME_WAIT: the dynamic range holds 16384 ports
 * for minutes each, and a loop of scheduler lifetimes filled it, refusing
 * every loopback connect on the box. */
void
test_io_wakeup_pair_leaves_no_time_wait(void)
{
    enum { ROUNDS = 16 };
    /* The control: a pair closed gracefully must show up in TIME_WAIT, or
     * this host's table cannot see the state at all (wine reports no rows). */
    int ctl[2];
    TEST_ASSERT_EQUAL_INT(0, velo_ipc_pair(ctl));
    int ctl_ports[2] = {velo_ipc_local_port(ctl[0]),
                        velo_ipc_local_port(ctl[1])};
    velo_ipc_close(ctl[0]);
    velo_ipc_close(ctl[1]);
    int ports[ROUNDS][2];
    for (int i = 0; i < ROUNDS; i++) {
        velo_scheduler_t *scheduler = velo_scheduler_create();
        TEST_ASSERT_NOT_NULL(scheduler);
        TEST_ASSERT_TRUE(scheduler->wakeup_pipe[0] >= 0);
        ports[i][0] = velo_ipc_local_port(scheduler->wakeup_pipe[0]);
        ports[i][1] = velo_ipc_local_port(scheduler->wakeup_pipe[1]);
        TEST_ASSERT_TRUE(ports[i][0] > 0 && ports[i][1] > 0);
        velo_scheduler_destroy(scheduler);
    }
    MIB_TCPTABLE *table = NULL;
    ULONG size = 0;
    DWORD rc = ERROR_INSUFFICIENT_BUFFER;
    for (int tries = 0; rc == ERROR_INSUFFICIENT_BUFFER && tries < 8; tries++) {
        free(table);
        table = size > 0 ? (MIB_TCPTABLE *)malloc(size) : NULL;
        rc = GetTcpTable(table, &size, FALSE);
    }
    if (rc != NO_ERROR || table == NULL) {
        free(table);
        TEST_FAIL_MESSAGE("GetTcpTable failed");
    }
    bool control_seen = false;
    int lingering = 0;
    for (DWORD r = 0; r < table->dwNumEntries; r++) {
        const MIB_TCPROW *row = &table->table[r];
        if (row->dwState != MIB_TCP_STATE_TIME_WAIT) {
            continue;
        }
        int local = ntohs((u_short)row->dwLocalPort);
        int remote = ntohs((u_short)row->dwRemotePort);
        if ((local == ctl_ports[0] && remote == ctl_ports[1]) ||
            (local == ctl_ports[1] && remote == ctl_ports[0])) {
            control_seen = true;
        }
        for (int i = 0; i < ROUNDS; i++) {
            if ((local == ports[i][0] && remote == ports[i][1]) ||
                (local == ports[i][1] && remote == ports[i][0])) {
                lingering++;
            }
        }
    }
    free(table);
    if (!control_seen) {
        TEST_IGNORE_MESSAGE("the TCP table reports no TIME_WAIT here (wine)");
    }
    TEST_ASSERT_EQUAL_INT(0, lingering);
}
#endif

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_io_wait_wakes_when_peer_writes);
    RUN_TEST(test_io_wait_ready_before_run);
    RUN_TEST(test_io_wait_wakes_pairless_single_core);
    RUN_TEST(test_io_wait_bad_fd_fails);
    RUN_TEST(test_io_wait_wakes_on_write_readiness);
    RUN_TEST(test_io_wakeup_signal_breaks_blocking_poll);
    RUN_TEST(test_io_wakeup_signals_coalesce_until_drained);
    RUN_TEST(test_io_poll_arm_drains_and_rearms_the_wakeup);
    RUN_TEST(test_io_wakeup_coalescing_loses_no_wake_across_threads);
    RUN_TEST(test_io_pairless_poll_caps_timer_deadline);
    RUN_TEST(test_io_closed_underneath_wakes_waiter);
#if defined(_WIN32)
    RUN_TEST(test_io_wait_non_socket_refused_on_windows);
    RUN_TEST(test_io_wakeup_pair_leaves_no_time_wait);
#endif
    /* Must run last: sets the process-wide shutdown flag. */
    RUN_TEST(test_io_wakeup_global_shutdown_breaks_poll);
    return UNITY_END();
}
