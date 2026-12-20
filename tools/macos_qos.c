/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Jukka-Pekka Iivonen
 *
 * macos_qos: run a command as a foreground application (macOS; gitea #1254).
 * macOS cannot pin a thread to a CPU; it places threads by QoS class and by
 * the task's role, and a command started from ssh or launchd has no role. A
 * thread's QoS class does not survive exec() (measured; posix_spawn only
 * lowers it), the task's role does: this sets TASK_FOREGROUND_APPLICATION and
 * execs the command. A forked child starts without the role, so it reaches
 * the command's own process only. tools/bench_report.sh runs every bench
 * binary through it on Darwin when it is built.
 *
 *   macos_qos -- <cmd> [args...]
 *
 * Exit status: the command's (it replaces this process); 2 for a usage
 * error, 126 when the role cannot be set or the exec fails.
 */

/* Built on Apple only; elsewhere the file is a stub, so a linter reading it
 * without Apple's headers still sees a whole translation unit. */
#if defined(__APPLE__)

#include <errno.h>
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <mach/task_policy.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int
main(int argc, char **argv)
{
    int first = 1;
    if (first < argc && strcmp(argv[first], "--") == 0) {
        first++;
    }
    if (first >= argc) {
        fputs("usage: macos_qos -- <cmd> [args...]\n", stderr);
        return 2;
    }
    task_category_policy_data_t policy = {.role = TASK_FOREGROUND_APPLICATION};
    kern_return_t kr =
        task_policy_set(mach_task_self(), TASK_CATEGORY_POLICY,
                        (task_policy_t)&policy, TASK_CATEGORY_POLICY_COUNT);
    if (kr != KERN_SUCCESS) {
        fprintf(stderr, "macos_qos: task_policy_set: %s\n",
                mach_error_string(kr));
        return 126;
    }
    execvp(argv[first], argv + first);
    fprintf(stderr, "macos_qos: %s: %s\n", argv[first], strerror(errno));
    return 126;
}

#else /* !__APPLE__ */

#include <stdio.h>

int
main(void)
{
    fputs("macos_qos: macOS only (use taskset to pin a bench on Linux)\n",
          stderr);
    return 2;
}

#endif /* __APPLE__ */
