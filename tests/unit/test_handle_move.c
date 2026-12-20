/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_handle_move.c
 * @brief The holder a by-reference result's handles cross a task boundary in:
 *        who closes each handle, on every way a result can end.
 */

#include "velo/future.h"
#include "velo/lang/file.h"
#include "velo/lang/handle_move.h"
#include "velo/region.h"
#include "velo/task_stdio.h"
#include "velo/types.h"

#include "test_helpers.h"
#include "unity.h"

#if !defined(_WIN32)

#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void
setUp(void)
{
}

void
tearDown(void)
{
}

static const int g_payload = 7;

static bool
fd_open(int fd)
{
    return fcntl(fd, F_GETFD) >= 0;
}

/* A Socket and a File in fresh pools; @p peer keeps the socket's peer. */
typedef struct {
    velo_lang_socket_pool_t sockets;
    velo_lang_file_pool_t files;
    struct velo_lang_socket *s;
    struct velo_lang_file *f;
    int sfd;
    int ffd;
    int peer;
} handles_t;

static void
handles_init(handles_t *h)
{
    int sv[2];
    int fds[2];
    memset(h, 0, sizeof *h);
    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    TEST_ASSERT_EQUAL_INT(0, pipe(fds));
    (void)close(fds[0]);
    h->s = velo_lang_socket_new(&h->sockets, sv[0], false);
    h->f = velo_lang_file_new(&h->files);
    TEST_ASSERT_NOT_NULL(h->s);
    TEST_ASSERT_NOT_NULL(h->f);
    h->f->write_mode = true;
    h->f->owns_fd = true;
    h->f->writer.fd = fds[1];
    h->sfd = sv[0];
    h->ffd = fds[1];
    h->peer = sv[1];
}

static void
handles_fini(handles_t *h)
{
    velo_lang_socket_pool_free(&h->sockets);
    velo_lang_file_pool_free(&h->files);
    (void)close(h->peer);
}

/* Moves both handles and settles a future carrying a region. */
static velo_future_t *
settle_with_both(handles_t *h)
{
    velo_future_t *fut = velo_future_create();
    velo_region_t *r = velo_region_create(0);
    velo_lang_handle_holder_t *hold = velo_lang_handle_holder_create();
    TEST_ASSERT_NOT_NULL(fut);
    TEST_ASSERT_NOT_NULL(r);
    velo_lang_handle_hold_socket(hold, &h->sockets, h->s);
    velo_lang_handle_hold_file(hold, &h->files, h->f);
    velo_region_detach(r);
    velo_lang_handle_holder_fulfill(fut, &g_payload, sizeof g_payload, r, hold);
    return fut;
}

void
test_a_result_nobody_reads_closes_at_the_last_release(void)
{
    handles_t h;
    handles_init(&h);
    velo_future_t *fut = settle_with_both(&h);
    TEST_ASSERT_EQUAL_size_t(0, h.sockets.count);
    TEST_ASSERT_EQUAL_size_t(0, h.files.count);
    TEST_ASSERT_TRUE(fd_open(h.sfd));
    TEST_ASSERT_TRUE(fd_open(h.ffd));
    velo_future_release(fut);
    TEST_ASSERT_FALSE(fd_open(h.sfd));
    TEST_ASSERT_FALSE(fd_open(h.ffd));
    handles_fini(&h);
}

void
test_the_reader_adopts_and_the_release_closes_nothing(void)
{
    handles_t h;
    handles_init(&h);
    velo_lang_socket_pool_t mine = {0};
    velo_lang_file_pool_t myfiles = {0};
    velo_future_t *fut = settle_with_both(&h);
    velo_lang_handle_holder_adopt(fut, &mine, &myfiles, &g_payload,
                                  sizeof g_payload);
    TEST_ASSERT_EQUAL_PTR(&mine, h.s->owner);
    TEST_ASSERT_EQUAL_PTR(&myfiles, h.f->owner);
    velo_region_t *r = velo_future_take_region(fut);
    velo_region_adopt(r);
    velo_future_release(fut);
    TEST_ASSERT_TRUE(fd_open(h.sfd));
    TEST_ASSERT_TRUE(fd_open(h.ffd));
    velo_region_destroy(r);
    velo_lang_socket_pool_free(&mine);
    velo_lang_file_pool_free(&myfiles);
    TEST_ASSERT_FALSE(fd_open(h.sfd));
    TEST_ASSERT_FALSE(fd_open(h.ffd));
    handles_fini(&h);
}

void
test_a_second_adopt_is_a_no_op(void)
{
    handles_t h;
    handles_init(&h);
    velo_lang_socket_pool_t mine = {0};
    velo_lang_file_pool_t myfiles = {0};
    velo_future_t *fut = settle_with_both(&h);
    velo_lang_handle_holder_adopt(fut, &mine, &myfiles, &g_payload,
                                  sizeof g_payload);
    velo_lang_handle_holder_adopt(fut, &mine, &myfiles, &g_payload,
                                  sizeof g_payload);
    TEST_ASSERT_EQUAL_size_t(1, mine.count);
    TEST_ASSERT_EQUAL_size_t(1, myfiles.count);
    velo_future_release(fut);
    velo_lang_socket_pool_free(&mine);
    velo_lang_file_pool_free(&myfiles);
    handles_fini(&h);
}

void
test_a_handle_another_pool_owns_does_not_move(void)
{
    handles_t h;
    handles_init(&h);
    velo_lang_socket_pool_t child = {0};
    velo_lang_file_pool_t child_files = {0};
    velo_lang_handle_holder_t *hold = velo_lang_handle_holder_create();
    velo_lang_handle_hold_socket(hold, &child, h.s);
    velo_lang_handle_hold_file(hold, &child_files, h.f);
    velo_lang_handle_hold_socket(hold, &child, NULL);
    velo_lang_handle_hold_file(hold, &child_files, NULL);
    TEST_ASSERT_EQUAL_PTR(&h.sockets, h.s->owner);
    TEST_ASSERT_EQUAL_PTR(&h.files, h.f->owner);
    TEST_ASSERT_EQUAL_size_t(1, h.sockets.count);
    velo_future_t *fut = velo_future_create();
    velo_region_t *r = velo_region_create(0);
    velo_region_detach(r);
    velo_lang_handle_holder_fulfill(fut, &g_payload, sizeof g_payload, r, hold);
    velo_future_release(fut);
    TEST_ASSERT_TRUE(fd_open(h.sfd));
    handles_fini(&h);
}

/* stdout() answers one File per slot (gitea #1231): a File moved out of the
 * pool, or closed, is never answered again; the next call mints another. */
void
test_a_slot_file_moved_or_closed_is_minted_again(void)
{
    velo_lang_file_pool_t pool = {0};
    velo_lang_file_pool_t other = {0};
    velo_error_code_t rc = VELO_SUCCESS;
    struct velo_lang_file *a = velo_lang_file_slot(&pool, VELO_STDIO_OUT, &rc);
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_PTR(a, velo_lang_file_slot(&pool, VELO_STDIO_OUT, &rc));
    TEST_ASSERT_TRUE(velo_lang_file_pool_move(&pool, &other, a));
    TEST_ASSERT_NULL(pool.slot_file[VELO_STDIO_OUT]);
    struct velo_lang_file *b = velo_lang_file_slot(&pool, VELO_STDIO_OUT, &rc);
    TEST_ASSERT_NOT_NULL(b);
    TEST_ASSERT_TRUE(b != a);
    TEST_ASSERT_EQUAL_PTR(&pool, b->owner);
    velo_lang_file_close(b);
    struct velo_lang_file *c = velo_lang_file_slot(&pool, VELO_STDIO_OUT, &rc);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_TRUE(c != b);
    velo_lang_file_pool_free(&other);
    velo_lang_file_pool_free(&pool);
    TEST_ASSERT_NULL(pool.slot_file[VELO_STDIO_OUT]);
}

static int g_session_frees;

static void
fake_tls_hook(struct velo_lang_socket *s, velo_lang_socket_tls_event_t ev,
              velo_lang_socket_pool_t *keeper)
{
    (void)keeper;
    if (ev == VELO_LANG_SOCKET_TLS_RELEASE) {
        g_session_frees++;
        s->tls_sessions = NULL;
    }
}

/* A Socket in @p pool that a session rides, as far as the pool can tell. */
static struct velo_lang_socket *
session_socket(velo_lang_socket_pool_t *pool, int *peer)
{
    int sv[2];
    TEST_ASSERT_EQUAL_INT(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    struct velo_lang_socket *s = velo_lang_socket_new(pool, sv[0], false);
    TEST_ASSERT_NOT_NULL(s);
    s->tls_sessions = (struct velo_tls_conn *)&g_payload; /* never followed */
    s->tls_hook = fake_tls_hook;
    *peer = sv[1];
    return s;
}

void
test_a_session_crosses_a_result_with_no_holder_of_its_own(void)
{
    velo_lang_socket_pool_t child = {0};
    velo_lang_socket_pool_t caller = {0};
    int peer = -1;
    int plain = -1;
    struct velo_lang_socket *s = session_socket(&child, &peer);
    struct velo_lang_socket *p = session_socket(&child, &plain);
    p->tls_sessions = NULL;
    velo_future_t *f = velo_future_create();
    velo_lang_handle_sessions_return(f);
    velo_lang_handle_keep_sessions(f, &child);
    velo_promise_fulfill(f, &g_payload, sizeof g_payload);
    TEST_ASSERT_EQUAL_size_t(1, child.count);
    TEST_ASSERT_EQUAL_PTR(p, child.items[0]);

    g_session_frees = 0;
    velo_lang_socket_pool_free(&child); /* the callee's teardown */
    TEST_ASSERT_EQUAL_INT(0, g_session_frees);

    velo_lang_handle_holder_take(f, &caller, NULL);
    TEST_ASSERT_EQUAL_PTR(&caller, s->owner);
    int got = 0;
    velo_future_get(f, &got, sizeof got);
    TEST_ASSERT_EQUAL_INT(g_payload, got); /* the take kept the payload */
    velo_future_release(f);
    TEST_ASSERT_EQUAL_INT(0, g_session_frees);
    velo_lang_socket_pool_free(&caller);
    TEST_ASSERT_EQUAL_INT(1, g_session_frees);
    (void)close(peer);
    (void)close(plain);
}

void
test_sessions_nobody_takes_go_with_the_future(void)
{
    velo_lang_socket_pool_t child = {0};
    int peer = -1;
    (void)session_socket(&child, &peer);
    velo_future_t *f = velo_future_create();
    velo_lang_handle_sessions_return(f);
    velo_lang_handle_keep_sessions(f, &child);
    velo_promise_fulfill(f, &g_payload, sizeof g_payload);
    velo_lang_socket_pool_free(&child);
    g_session_frees = 0;
    velo_future_release(f);
    TEST_ASSERT_EQUAL_INT(1, g_session_frees);
    (void)close(peer);
}

void
test_a_spawned_childs_future_leaves_its_sessions_alone(void)
{
    velo_lang_socket_pool_t child = {0};
    int peer = -1;
    (void)session_socket(&child, &peer);
    velo_future_t *f = velo_future_create();
    velo_lang_handle_keep_sessions(f, &child);
    TEST_ASSERT_NULL(velo_future_owned_storage(f));
    TEST_ASSERT_EQUAL_size_t(1, child.count);
    velo_future_release(f);
    velo_lang_socket_pool_free(&child);
    (void)close(peer);
}

void
test_an_owned_settle_refuses_a_cell_that_owns_storage(void)
{
    velo_lang_socket_pool_t child = {0};
    int peer = -1;
    (void)session_socket(&child, &peer);
    velo_future_t *f = velo_future_create();
    velo_lang_handle_sessions_return(f);
    velo_lang_handle_keep_sessions(f, &child);
    int other = 0;
    TEST_ASSERT_FALSE(velo_promise_fulfill_owned(
        f, &g_payload, sizeof g_payload, &other, NULL));
    TEST_ASSERT_FALSE(velo_promise_fulfill_region_owned(
        f, &g_payload, sizeof g_payload, NULL, &other, NULL));
    velo_lang_socket_pool_free(&child);
    velo_future_release(f);
    (void)close(peer);
}

void
test_no_session_allocates_no_holder(void)
{
    velo_lang_socket_pool_t child = {0};
    velo_future_t *f = velo_future_create();
    velo_lang_handle_keep_sessions(f, &child);
    TEST_ASSERT_NULL(velo_future_owned_storage(f));
    velo_future_release(f);
}

void
test_a_moved_struct_holder_takes_the_sessions_too(void)
{
    velo_lang_socket_pool_t child = {0};
    velo_lang_socket_pool_t caller = {0};
    int peer = -1;
    struct velo_lang_socket *s = session_socket(&child, &peer);
    velo_lang_handle_holder_t *h = velo_lang_handle_holder_create();
    velo_future_t *f = velo_future_create();
    velo_lang_handle_sessions_return(f);
    velo_lang_handle_hold_sessions(h, f, &child);
    TEST_ASSERT_EQUAL_size_t(0, child.count);
    velo_region_t *r = velo_region_create(0);
    velo_region_detach(r);
    velo_lang_handle_holder_fulfill(f, &g_payload, sizeof g_payload, r, h);
    velo_lang_handle_holder_take(f, &caller, NULL);
    TEST_ASSERT_EQUAL_PTR(&caller, s->owner);
    velo_future_release(f);
    g_session_frees = 0;
    velo_lang_socket_pool_free(&caller);
    TEST_ASSERT_EQUAL_INT(1, g_session_frees);
    velo_lang_socket_pool_free(&child);
    (void)close(peer);
}

void
test_no_holder_fails_the_future_and_the_handle_stays(void)
{
    handles_t h;
    handles_init(&h);
    velo_future_t *fut = velo_future_create();
    velo_region_t *r = velo_region_create(0);
    velo_lang_handle_hold_socket(NULL, &h.sockets, h.s);
    velo_lang_handle_holder_fulfill(fut, &g_payload, sizeof g_payload, r, NULL);
    TEST_ASSERT_TRUE(velo_future_is_ready(fut));
    TEST_ASSERT_EQUAL_size_t(1, h.sockets.count);
    velo_future_release(fut);
    handles_fini(&h);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_result_nobody_reads_closes_at_the_last_release);
    RUN_TEST(test_the_reader_adopts_and_the_release_closes_nothing);
    RUN_TEST(test_a_second_adopt_is_a_no_op);
    RUN_TEST(test_a_handle_another_pool_owns_does_not_move);
    RUN_TEST(test_no_holder_fails_the_future_and_the_handle_stays);
    RUN_TEST(test_a_session_crosses_a_result_with_no_holder_of_its_own);
    RUN_TEST(test_sessions_nobody_takes_go_with_the_future);
    RUN_TEST(test_a_spawned_childs_future_leaves_its_sessions_alone);
    RUN_TEST(test_an_owned_settle_refuses_a_cell_that_owns_storage);
    RUN_TEST(test_no_session_allocates_no_holder);
    RUN_TEST(test_a_moved_struct_holder_takes_the_sessions_too);
    RUN_TEST(test_a_slot_file_moved_or_closed_is_minted_again);
    return UNITY_END();
}

#else

void
setUp(void)
{
}

void
tearDown(void)
{
}

int
main(void)
{
    UNITY_BEGIN();
    return UNITY_END();
}

#endif
