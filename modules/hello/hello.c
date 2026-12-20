/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: 0BSD
 */

/**
 * @file hello.c
 * @brief Minimal example module: one task factory + init/fini hooks.
 *
 * Enable it with `-DVELO_MODULES=hello`. At startup the runtime registers this
 * manifest and runs @c hello_init (which logs), demonstrating the static-link
 * path end-to-end; @c hello_fini runs at shutdown. The single "tick" task is a
 * light coroutine a caller can mint via velo_module_spawn and own under its own
 * nursery — the module never owns it.
 */

#include "velo/module.h"
#include "velo/task.h"
#include "velo/utils/log.h"

#define HELLO_TASK_TYPE 0x68 /* 'h' */

static velo_task_status_t
hello_tick_run(velo_task_header_t *self)
{
    VELO_TASK_INFO(0, 1, 0, "hello-tick", "Hello module demo task");
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_INFO("hello module: tick");
    return VELO_TASK_STATUS_SUCCESS;

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_header_t *
hello_make_tick(const char *args)
{
    (void)args;
    return velo_task_create(HELLO_TASK_TYPE, hello_tick_run);
}

static int
hello_init(void)
{
    VELO_INFO("hello module: init");
    return 0;
}

static void
hello_fini(void)
{
    VELO_INFO("hello module: fini");
}

static const velo_module_task_t hello_tasks[] = {
    {"tick", hello_make_tick},
};

VELO_MODULE(hello, 0, 1, 0, "hello", "Minimal example module",
            .module_init = hello_init, .module_fini = hello_fini,
            .tasks = hello_tasks, .task_count = 1);
