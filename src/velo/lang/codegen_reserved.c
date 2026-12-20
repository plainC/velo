/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The C names a user identifier must not take in the emitted unit, and the
 * suffix emit_ident writes after one that would (is_c_reserved,
 * c_reserved_escape, cg_ident_escape: declared in codegen_internal.h). */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/mangle_reserved.h" /* the compiler's own names */
#include "velo/lang/meta.h"            /* velo_lang_meta_extern */
#include "velo/types.h"

/* Every name below, sorted by byte (bsearch): the C11 and C23 keywords and
 * C11's macro spellings of them; each macro the runtime's headers define
 * under -std=c11 and -std=gnu11 with glibc, macOS's libc and MinGW that no
 * family in c_reserved_prefix_family covers (`EOF`, `errno`, `stdin`,
 * `isnan`, `M_PI`, `BYTE_ORDER`, `environ`); a GNU dialect's predefined
 * `linux`, `unix` and `i386`; and the C library functions the emitter calls by
 * their bare names inside a user function's body (a local `free` would shadow
 * the spawn path's `free(velo__ch)`; the `math` rows call libm by name).
 * test_lang_codegen_reserved_names holds the table to every header macro
 * and every registry row's C name on its host. */
static const char *const k_reserved[] = {
    "ATOMIC_BOOL_LOCK_FREE",
    "ATOMIC_CHAR16_T_LOCK_FREE",
    "ATOMIC_CHAR32_T_LOCK_FREE",
    "ATOMIC_CHAR_LOCK_FREE",
    "ATOMIC_FLAG_INIT",
    "ATOMIC_INT_LOCK_FREE",
    "ATOMIC_LLONG_LOCK_FREE",
    "ATOMIC_LONG_LOCK_FREE",
    "ATOMIC_POINTER_LOCK_FREE",
    "ATOMIC_SHORT_LOCK_FREE",
    "ATOMIC_VAR_INIT",
    "ATOMIC_WCHAR_T_LOCK_FREE",
    "AT_RENAME_EXCHANGE",
    "AT_RENAME_NOREPLACE",
    "AT_RENAME_WHITEOUT",
    "BADSIG",
    "BIG_ENDIAN",
    "BUFSIZ",
    "BUS_ADRALN",
    "BUS_ADRERR",
    "BUS_NOOP",
    "BUS_OBJERR",
    "BYTE_ORDER",
    "CAST_USER_ADDR_T",
    "CHAR_BIT",
    "CHAR_MAX",
    "CHAR_MIN",
    "CLD_CONTINUED",
    "CLD_DUMPED",
    "CLD_EXITED",
    "CLD_KILLED",
    "CLD_NOOP",
    "CLD_STOPPED",
    "CLD_TRAPPED",
    "CPUMON_MAKE_FATAL",
    "DOMAIN",
    "DUMMYSTRUCTNAME",
    "DUMMYSTRUCTNAME1",
    "DUMMYSTRUCTNAME2",
    "DUMMYSTRUCTNAME3",
    "DUMMYSTRUCTNAME4",
    "DUMMYSTRUCTNAME5",
    "DUMMYUNIONNAME",
    "DUMMYUNIONNAME1",
    "DUMMYUNIONNAME2",
    "DUMMYUNIONNAME3",
    "DUMMYUNIONNAME4",
    "DUMMYUNIONNAME5",
    "DUMMYUNIONNAME6",
    "DUMMYUNIONNAME7",
    "DUMMYUNIONNAME8",
    "DUMMYUNIONNAME9",
    "E2BIG",
    "EACCES",
    "EADDRINUSE",
    "EADDRNOTAVAIL",
    "EADV",
    "EAFNOSUPPORT",
    "EAGAIN",
    "EALREADY",
    "EAUTH",
    "EBADARCH",
    "EBADE",
    "EBADEXEC",
    "EBADF",
    "EBADFD",
    "EBADMACHO",
    "EBADMSG",
    "EBADR",
    "EBADRPC",
    "EBADRQC",
    "EBADSLT",
    "EBFONT",
    "EBUSY",
    "ECANCELED",
    "ECHILD",
    "ECHRNG",
    "ECOMM",
    "ECONNABORTED",
    "ECONNREFUSED",
    "ECONNRESET",
    "EDEADLK",
    "EDEADLOCK",
    "EDESTADDRREQ",
    "EDEVERR",
    "EDOM",
    "EDOTDOT",
    "EDQUOT",
    "EEXIST",
    "EFAULT",
    "EFBIG",
    "EFSBADCRC",
    "EFSCORRUPTED",
    "EFTYPE",
    "EHOSTDOWN",
    "EHOSTUNREACH",
    "EHWPOISON",
    "EIDRM",
    "EILSEQ",
    "EINPROGRESS",
    "EINTR",
    "EINVAL",
    "EIO",
    "EISCONN",
    "EISDIR",
    "EISNAM",
    "EKEYEXPIRED",
    "EKEYREJECTED",
    "EKEYREVOKED",
    "EL2HLT",
    "EL2NSYNC",
    "EL3HLT",
    "EL3RST",
    "ELAST",
    "ELIBACC",
    "ELIBBAD",
    "ELIBEXEC",
    "ELIBMAX",
    "ELIBSCN",
    "ELNRNG",
    "ELOOP",
    "EMEDIUMTYPE",
    "EMFILE",
    "EMLINK",
    "EMSGSIZE",
    "EMULTIHOP",
    "ENAMETOOLONG",
    "ENAVAIL",
    "ENEEDAUTH",
    "ENETDOWN",
    "ENETRESET",
    "ENETUNREACH",
    "ENFILE",
    "ENOANO",
    "ENOATTR",
    "ENOBUFS",
    "ENOCSI",
    "ENODATA",
    "ENODEV",
    "ENOENT",
    "ENOEXEC",
    "ENOFILE",
    "ENOKEY",
    "ENOLCK",
    "ENOLINK",
    "ENOMEDIUM",
    "ENOMEM",
    "ENOMSG",
    "ENONET",
    "ENOPKG",
    "ENOPOLICY",
    "ENOPROTOOPT",
    "ENOSPC",
    "ENOSR",
    "ENOSTR",
    "ENOSYS",
    "ENOTBLK",
    "ENOTCAPABLE",
    "ENOTCONN",
    "ENOTDIR",
    "ENOTEMPTY",
    "ENOTNAM",
    "ENOTRECOVERABLE",
    "ENOTSOCK",
    "ENOTSUP",
    "ENOTTY",
    "ENOTUNIQ",
    "ENXIO",
    "EOF",
    "EOPNOTSUPP",
    "EOVERFLOW",
    "EOWNERDEAD",
    "EPERM",
    "EPFNOSUPPORT",
    "EPIPE",
    "EPROCLIM",
    "EPROCUNAVAIL",
    "EPROGMISMATCH",
    "EPROGUNAVAIL",
    "EPROTO",
    "EPROTONOSUPPORT",
    "EPROTOTYPE",
    "EPWROFF",
    "EQFULL",
    "ERANGE",
    "EREMCHG",
    "EREMOTE",
    "EREMOTEIO",
    "ERESTART",
    "ERFKILL",
    "EROFS",
    "ERPCMISMATCH",
    "ESHLIBVERS",
    "ESHUTDOWN",
    "ESOCKTNOSUPPORT",
    "ESPIPE",
    "ESRCH",
    "ESRMNT",
    "ESTALE",
    "ESTRPIPE",
    "ETIME",
    "ETIMEDOUT",
    "ETOOMANYREFS",
    "ETXTBSY",
    "EUCLEAN",
    "EUNATCH",
    "EUSERS",
    "EWOULDBLOCK",
    "EXDEV",
    "EXFULL",
    "EXIT_FAILURE",
    "EXIT_SUCCESS",
    "FD_CLR",
    "FD_ISSET",
    "FD_SET",
    "FD_SETSIZE",
    "FD_ZERO",
    "FILE",
    "FILENAME_MAX",
    "FOOTPRINT_INTERVAL_RESET",
    "FOPEN_MAX",
    "FPE_FLTDIV",
    "FPE_FLTINV",
    "FPE_FLTOVF",
    "FPE_FLTRES",
    "FPE_FLTSUB",
    "FPE_FLTUND",
    "FPE_INTDIV",
    "FPE_INTOVF",
    "FPE_NOOP",
    "FP_FAST_FMA",
    "FP_FAST_FMAF",
    "FP_FAST_FMAL",
    "FP_ILOGB0",
    "FP_ILOGBNAN",
    "FP_INFINITE",
    "FP_INT_DOWNWARD",
    "FP_INT_TONEAREST",
    "FP_INT_TONEARESTFROMZERO",
    "FP_INT_TOWARDZERO",
    "FP_INT_UPWARD",
    "FP_LLOGB0",
    "FP_LLOGBNAN",
    "FP_NAN",
    "FP_NDENORM",
    "FP_NINF",
    "FP_NNORM",
    "FP_NORMAL",
    "FP_NZERO",
    "FP_PDENORM",
    "FP_PINF",
    "FP_PNORM",
    "FP_PZERO",
    "FP_QNAN",
    "FP_SNAN",
    "FP_SUBNORMAL",
    "FP_SUPERNORMAL",
    "FP_ZERO",
    "HTONL",
    "HTONLL",
    "HTONS",
    "HUGE",
    "HUGE_VAL",
    "HUGE_VALF",
    "HUGE_VALL",
    "HUGE_VAL_F128",
    "HUGE_VAL_F32",
    "HUGE_VAL_F32X",
    "HUGE_VAL_F64",
    "HUGE_VAL_F64X",
    "ILL_BADSTK",
    "ILL_COPROC",
    "ILL_ILLADR",
    "ILL_ILLOPC",
    "ILL_ILLOPN",
    "ILL_ILLTRP",
    "ILL_NOOP",
    "ILL_PRVOPC",
    "ILL_PRVREG",
    "INFINITY",
    "INT16_C",
    "INT16_MAX",
    "INT16_MIN",
    "INT16_WIDTH",
    "INT32_C",
    "INT32_MAX",
    "INT32_MIN",
    "INT32_WIDTH",
    "INT64_C",
    "INT64_MAX",
    "INT64_MIN",
    "INT64_WIDTH",
    "INT8_C",
    "INT8_MAX",
    "INT8_MIN",
    "INT8_WIDTH",
    "INTMAX_C",
    "INTMAX_MAX",
    "INTMAX_MIN",
    "INTMAX_WIDTH",
    "INTPTR_MAX",
    "INTPTR_MIN",
    "INTPTR_WIDTH",
    "INT_FAST16_MAX",
    "INT_FAST16_MIN",
    "INT_FAST16_WIDTH",
    "INT_FAST32_MAX",
    "INT_FAST32_MIN",
    "INT_FAST32_WIDTH",
    "INT_FAST64_MAX",
    "INT_FAST64_MIN",
    "INT_FAST64_WIDTH",
    "INT_FAST8_MAX",
    "INT_FAST8_MIN",
    "INT_FAST8_WIDTH",
    "INT_LEAST16_MAX",
    "INT_LEAST16_MIN",
    "INT_LEAST16_WIDTH",
    "INT_LEAST32_MAX",
    "INT_LEAST32_MIN",
    "INT_LEAST32_WIDTH",
    "INT_LEAST64_MAX",
    "INT_LEAST64_MIN",
    "INT_LEAST64_WIDTH",
    "INT_LEAST8_MAX",
    "INT_LEAST8_MIN",
    "INT_LEAST8_WIDTH",
    "INT_MAX",
    "INT_MIN",
    "IOPOL_APPLICATION",
    "IOPOL_ATIME_UPDATES_DEFAULT",
    "IOPOL_ATIME_UPDATES_OFF",
    "IOPOL_DEFAULT",
    "IOPOL_IMPORTANT",
    "IOPOL_MATERIALIZE_DATALESS_FILES_BASIC_MASK",
    "IOPOL_MATERIALIZE_DATALESS_FILES_DEFAULT",
    "IOPOL_MATERIALIZE_DATALESS_FILES_OFF",
    "IOPOL_MATERIALIZE_DATALESS_FILES_ON",
    "IOPOL_MATERIALIZE_DATALESS_FILES_ORIG",
    "IOPOL_NORMAL",
    "IOPOL_PASSIVE",
    "IOPOL_SCOPE_DARWIN_BG",
    "IOPOL_SCOPE_PROCESS",
    "IOPOL_SCOPE_THREAD",
    "IOPOL_STANDARD",
    "IOPOL_THROTTLE",
    "IOPOL_TYPE_DISK",
    "IOPOL_TYPE_VFS_ALLOW_LOW_SPACE_WRITES",
    "IOPOL_TYPE_VFS_ATIME_UPDATES",
    "IOPOL_TYPE_VFS_CONTENT_PROTECTION",
    "IOPOL_TYPE_VFS_DISALLOW_RW_FOR_O_EVTONLY",
    "IOPOL_TYPE_VFS_ENTITLED_RESERVE_ACCESS",
    "IOPOL_TYPE_VFS_IGNORE_CONTENT_PROTECTION",
    "IOPOL_TYPE_VFS_IGNORE_PERMISSIONS",
    "IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES",
    "IOPOL_TYPE_VFS_SKIP_MTIME_UPDATE",
    "IOPOL_TYPE_VFS_STATFS_NO_DATA_VOLUME",
    "IOPOL_TYPE_VFS_TRIGGER_RESOLVE",
    "IOPOL_UTILITY",
    "IOPOL_VFS_ALLOW_LOW_SPACE_WRITES_OFF",
    "IOPOL_VFS_ALLOW_LOW_SPACE_WRITES_ON",
    "IOPOL_VFS_CONTENT_PROTECTION_DEFAULT",
    "IOPOL_VFS_CONTENT_PROTECTION_IGNORE",
    "IOPOL_VFS_CONTENT_PROTECTION_STRICT",
    "IOPOL_VFS_DISALLOW_RW_FOR_O_EVTONLY_DEFAULT",
    "IOPOL_VFS_DISALLOW_RW_FOR_O_EVTONLY_ON",
    "IOPOL_VFS_ENTITLED_RESERVE_ACCESS_OFF",
    "IOPOL_VFS_ENTITLED_RESERVE_ACCESS_ON",
    "IOPOL_VFS_IGNORE_PERMISSIONS_OFF",
    "IOPOL_VFS_IGNORE_PERMISSIONS_ON",
    "IOPOL_VFS_NOCACHE_WRITE_FS_BLKSIZE_DEFAULT",
    "IOPOL_VFS_NOCACHE_WRITE_FS_BLKSIZE_ON",
    "IOPOL_VFS_SKIP_MTIME_UPDATE_IGNORE",
    "IOPOL_VFS_SKIP_MTIME_UPDATE_OFF",
    "IOPOL_VFS_SKIP_MTIME_UPDATE_ON",
    "IOPOL_VFS_STATFS_FORCE_NO_DATA_VOLUME",
    "IOPOL_VFS_STATFS_NO_DATA_VOLUME_DEFAULT",
    "IOPOL_VFS_TRIGGER_RESOLVE_DEFAULT",
    "IOPOL_VFS_TRIGGER_RESOLVE_OFF",
    "LITTLE_ENDIAN",
    "LLONG_MAX",
    "LLONG_MIN",
    "LONG_LONG_MAX",
    "LONG_LONG_MIN",
    "LONG_MAX",
    "LONG_MIN",
    "L_ctermid",
    "L_cuserid",
    "L_tmpnam",
    "L_tmpnam_s",
    "MAC_OS_VERSION_11_0",
    "MAC_OS_VERSION_11_1",
    "MAC_OS_VERSION_11_3",
    "MAC_OS_VERSION_11_4",
    "MAC_OS_VERSION_11_5",
    "MAC_OS_VERSION_11_6",
    "MAC_OS_VERSION_12_0",
    "MAC_OS_VERSION_12_1",
    "MAC_OS_VERSION_12_2",
    "MAC_OS_VERSION_12_3",
    "MAC_OS_VERSION_12_4",
    "MAC_OS_VERSION_12_5",
    "MAC_OS_VERSION_12_6",
    "MAC_OS_VERSION_12_7",
    "MAC_OS_VERSION_13_0",
    "MAC_OS_VERSION_13_1",
    "MAC_OS_VERSION_13_2",
    "MAC_OS_VERSION_13_3",
    "MAC_OS_VERSION_13_4",
    "MAC_OS_VERSION_13_5",
    "MAC_OS_VERSION_13_6",
    "MAC_OS_VERSION_13_7",
    "MAC_OS_VERSION_14_0",
    "MAC_OS_VERSION_14_1",
    "MAC_OS_VERSION_14_2",
    "MAC_OS_VERSION_14_3",
    "MAC_OS_VERSION_14_4",
    "MAC_OS_VERSION_14_5",
    "MAC_OS_VERSION_14_6",
    "MAC_OS_VERSION_14_7",
    "MAC_OS_VERSION_15_0",
    "MAC_OS_VERSION_15_1",
    "MAC_OS_VERSION_15_2",
    "MAC_OS_VERSION_15_3",
    "MAC_OS_VERSION_15_4",
    "MAC_OS_VERSION_15_5",
    "MAC_OS_VERSION_15_6",
    "MAC_OS_VERSION_16_0",
    "MAC_OS_VERSION_26_0",
    "MAC_OS_VERSION_26_1",
    "MAC_OS_VERSION_26_2",
    "MAC_OS_VERSION_26_3",
    "MAC_OS_VERSION_26_4",
    "MAC_OS_VERSION_26_5",
    "MAC_OS_VERSION_26_6",
    "MAC_OS_VERSION_27_0",
    "MAC_OS_VERSION_27_2",
    "MAC_OS_X_VERSION_10_0",
    "MAC_OS_X_VERSION_10_1",
    "MAC_OS_X_VERSION_10_10",
    "MAC_OS_X_VERSION_10_10_2",
    "MAC_OS_X_VERSION_10_10_3",
    "MAC_OS_X_VERSION_10_11",
    "MAC_OS_X_VERSION_10_11_2",
    "MAC_OS_X_VERSION_10_11_3",
    "MAC_OS_X_VERSION_10_11_4",
    "MAC_OS_X_VERSION_10_12",
    "MAC_OS_X_VERSION_10_12_1",
    "MAC_OS_X_VERSION_10_12_2",
    "MAC_OS_X_VERSION_10_12_4",
    "MAC_OS_X_VERSION_10_13",
    "MAC_OS_X_VERSION_10_13_1",
    "MAC_OS_X_VERSION_10_13_2",
    "MAC_OS_X_VERSION_10_13_4",
    "MAC_OS_X_VERSION_10_14",
    "MAC_OS_X_VERSION_10_14_1",
    "MAC_OS_X_VERSION_10_14_4",
    "MAC_OS_X_VERSION_10_14_5",
    "MAC_OS_X_VERSION_10_14_6",
    "MAC_OS_X_VERSION_10_15",
    "MAC_OS_X_VERSION_10_15_1",
    "MAC_OS_X_VERSION_10_15_4",
    "MAC_OS_X_VERSION_10_16",
    "MAC_OS_X_VERSION_10_2",
    "MAC_OS_X_VERSION_10_3",
    "MAC_OS_X_VERSION_10_4",
    "MAC_OS_X_VERSION_10_5",
    "MAC_OS_X_VERSION_10_6",
    "MAC_OS_X_VERSION_10_7",
    "MAC_OS_X_VERSION_10_8",
    "MAC_OS_X_VERSION_10_9",
    "MATH_ERREXCEPT",
    "MATH_ERRNO",
    "MAXFLOAT",
    "MB_CUR_MAX",
    "MB_LEN_MAX",
    "MINGW_DDK_H",
    "MINGW_HAS_DDK_H",
    "MINGW_HAS_SECURE_API",
    "MINGW_SDK_INIT",
    "MINSIGSTKSZ",
    "M_1_PI",
    "M_1_PIf",
    "M_1_PIf128",
    "M_1_PIf32",
    "M_1_PIf32x",
    "M_1_PIf64",
    "M_1_PIf64x",
    "M_1_PIl",
    "M_2_PI",
    "M_2_PIf",
    "M_2_PIf128",
    "M_2_PIf32",
    "M_2_PIf32x",
    "M_2_PIf64",
    "M_2_PIf64x",
    "M_2_PIl",
    "M_2_SQRTPI",
    "M_2_SQRTPIf",
    "M_2_SQRTPIf128",
    "M_2_SQRTPIf32",
    "M_2_SQRTPIf32x",
    "M_2_SQRTPIf64",
    "M_2_SQRTPIf64x",
    "M_2_SQRTPIl",
    "M_E",
    "M_Ef",
    "M_Ef128",
    "M_Ef32",
    "M_Ef32x",
    "M_Ef64",
    "M_Ef64x",
    "M_El",
    "M_LN10",
    "M_LN10f",
    "M_LN10f128",
    "M_LN10f32",
    "M_LN10f32x",
    "M_LN10f64",
    "M_LN10f64x",
    "M_LN10l",
    "M_LN2",
    "M_LN2f",
    "M_LN2f128",
    "M_LN2f32",
    "M_LN2f32x",
    "M_LN2f64",
    "M_LN2f64x",
    "M_LN2l",
    "M_LOG10E",
    "M_LOG10Ef",
    "M_LOG10Ef128",
    "M_LOG10Ef32",
    "M_LOG10Ef32x",
    "M_LOG10Ef64",
    "M_LOG10Ef64x",
    "M_LOG10El",
    "M_LOG2E",
    "M_LOG2Ef",
    "M_LOG2Ef128",
    "M_LOG2Ef32",
    "M_LOG2Ef32x",
    "M_LOG2Ef64",
    "M_LOG2Ef64x",
    "M_LOG2El",
    "M_PI",
    "M_PI_2",
    "M_PI_2f",
    "M_PI_2f128",
    "M_PI_2f32",
    "M_PI_2f32x",
    "M_PI_2f64",
    "M_PI_2f64x",
    "M_PI_2l",
    "M_PI_4",
    "M_PI_4f",
    "M_PI_4f128",
    "M_PI_4f32",
    "M_PI_4f32x",
    "M_PI_4f64",
    "M_PI_4f64x",
    "M_PI_4l",
    "M_PIf",
    "M_PIf128",
    "M_PIf32",
    "M_PIf32x",
    "M_PIf64",
    "M_PIf64x",
    "M_PIl",
    "M_SQRT1_2",
    "M_SQRT1_2f",
    "M_SQRT1_2f128",
    "M_SQRT1_2f32",
    "M_SQRT1_2f32x",
    "M_SQRT1_2f64",
    "M_SQRT1_2f64x",
    "M_SQRT1_2l",
    "M_SQRT2",
    "M_SQRT2f",
    "M_SQRT2f128",
    "M_SQRT2f32",
    "M_SQRT2f32x",
    "M_SQRT2f64",
    "M_SQRT2f64x",
    "M_SQRT2l",
    "NAN",
    "NFDBITS",
    "NSIG",
    "NTOHL",
    "NTOHLL",
    "NTOHS",
    "NULL",
    "ONCE_FLAG_INIT",
    "OVERFLOW",
    "PATH_MAX",
    "PDP_ENDIAN",
    "PLOSS",
    "POLL_ERR",
    "POLL_HUP",
    "POLL_IN",
    "POLL_MSG",
    "POLL_OUT",
    "POLL_PRI",
    "PRIO_DARWIN_BG",
    "PRIO_DARWIN_NONUI",
    "PRIO_DARWIN_PROCESS",
    "PRIO_DARWIN_THREAD",
    "PRIO_MAX",
    "PRIO_MIN",
    "PRIO_PGRP",
    "PRIO_PROCESS",
    "PRIO_USER",
    "PTRDIFF_MAX",
    "PTRDIFF_MIN",
    "PTRDIFF_WIDTH",
    "P_tmpdir",
    "RAND_MAX",
    "RENAME_EXCHANGE",
    "RENAME_EXCL",
    "RENAME_NOFOLLOW_ANY",
    "RENAME_NOREPLACE",
    "RENAME_RESERVED1",
    "RENAME_RESOLVE_BENEATH",
    "RENAME_SECLUDE",
    "RENAME_SWAP",
    "RENAME_WHITEOUT",
    "RLIMIT_AS",
    "RLIMIT_CORE",
    "RLIMIT_CPU",
    "RLIMIT_CPU_USAGE_MONITOR",
    "RLIMIT_DATA",
    "RLIMIT_FOOTPRINT_INTERVAL",
    "RLIMIT_FSIZE",
    "RLIMIT_MEMLOCK",
    "RLIMIT_NOFILE",
    "RLIMIT_NPROC",
    "RLIMIT_RSS",
    "RLIMIT_STACK",
    "RLIMIT_THREAD_CPULIMITS",
    "RLIMIT_WAKEUPS_MONITOR",
    "RLIM_INFINITY",
    "RLIM_NLIMITS",
    "RLIM_SAVED_CUR",
    "RLIM_SAVED_MAX",
    "RSIZE_MAX",
    "RUSAGE_CHILDREN",
    "RUSAGE_INFO_CURRENT",
    "RUSAGE_INFO_V0",
    "RUSAGE_INFO_V1",
    "RUSAGE_INFO_V2",
    "RUSAGE_INFO_V3",
    "RUSAGE_INFO_V4",
    "RUSAGE_INFO_V5",
    "RUSAGE_INFO_V6",
    "RUSAGE_SELF",
    "RU_PROC_RUNS_RESLIDE",
    "SA_64REGSET",
    "SA_NOCLDSTOP",
    "SA_NOCLDWAIT",
    "SA_NODEFER",
    "SA_ONSTACK",
    "SA_RESETHAND",
    "SA_RESTART",
    "SA_SIGINFO",
    "SA_USERSPACE_MASK",
    "SA_USERTRAMP",
    "SCHAR_MAX",
    "SCHAR_MIN",
    "SEEK_CUR",
    "SEEK_DATA",
    "SEEK_END",
    "SEEK_HOLE",
    "SEEK_SET",
    "SEGV_ACCERR",
    "SEGV_MAPERR",
    "SEGV_NOOP",
    "SHRT_MAX",
    "SHRT_MIN",
    "SIGABRT",
    "SIGALRM",
    "SIGBUS",
    "SIGCHLD",
    "SIGCONT",
    "SIGEMT",
    "SIGEV_KEVENT",
    "SIGEV_NONE",
    "SIGEV_SIGNAL",
    "SIGEV_THREAD",
    "SIGFPE",
    "SIGHUP",
    "SIGILL",
    "SIGINFO",
    "SIGINT",
    "SIGIO",
    "SIGIOT",
    "SIGKILL",
    "SIGPIPE",
    "SIGPROF",
    "SIGQUIT",
    "SIGSEGV",
    "SIGSTKSZ",
    "SIGSTOP",
    "SIGSYS",
    "SIGTERM",
    "SIGTRAP",
    "SIGTSTP",
    "SIGTTIN",
    "SIGTTOU",
    "SIGURG",
    "SIGUSR1",
    "SIGUSR2",
    "SIGVTALRM",
    "SIGWINCH",
    "SIGXCPU",
    "SIGXFSZ",
    "SIG_ATOMIC_MAX",
    "SIG_ATOMIC_MIN",
    "SIG_ATOMIC_WIDTH",
    "SIG_BLOCK",
    "SIG_DFL",
    "SIG_ERR",
    "SIG_HOLD",
    "SIG_IGN",
    "SIG_SETMASK",
    "SIG_UNBLOCK",
    "SING",
    "SIZE_MAX",
    "SIZE_WIDTH",
    "SI_ASYNCIO",
    "SI_MESGQ",
    "SI_QUEUE",
    "SI_TIMER",
    "SI_USER",
    "SNAN",
    "SNANF",
    "SNANF128",
    "SNANF32",
    "SNANF32X",
    "SNANF64",
    "SNANF64X",
    "SNANL",
    "SSIZE_MAX",
    "SS_DISABLE",
    "SS_ONSTACK",
    "STDERR_FILENO",
    "STDIN_FILENO",
    "STDOUT_FILENO",
    "STRUNCATE",
    "SV_INTERRUPT",
    "SV_NOCLDSTOP",
    "SV_NODEFER",
    "SV_ONSTACK",
    "SV_RESETHAND",
    "SV_SIGINFO",
    "SYS_OPEN",
    "TARGET_IPHONE_SIMULATOR",
    "TARGET_OS_ARROW",
    "TARGET_OS_BRIDGE",
    "TARGET_OS_DRIVERKIT",
    "TARGET_OS_EMBEDDED",
    "TARGET_OS_FIRMWARE",
    "TARGET_OS_IOS",
    "TARGET_OS_IOSMAC",
    "TARGET_OS_IPHONE",
    "TARGET_OS_KERNELKIT",
    "TARGET_OS_LINUX",
    "TARGET_OS_MAC",
    "TARGET_OS_MACCATALYST",
    "TARGET_OS_NANO",
    "TARGET_OS_OSX",
    "TARGET_OS_SIMULATOR",
    "TARGET_OS_TV",
    "TARGET_OS_UEFI",
    "TARGET_OS_UIKITFORMAC",
    "TARGET_OS_UNIX",
    "TARGET_OS_VISION",
    "TARGET_OS_WATCH",
    "TARGET_OS_WIN32",
    "TARGET_OS_WINDOWS",
    "TARGET_OS_XR",
    "TLOSS",
    "TMP_MAX",
    "TMP_MAX_S",
    "TRAP_BRKPT",
    "TRAP_TRACE",
    "UCHAR_MAX",
    "UINT16_C",
    "UINT16_MAX",
    "UINT16_WIDTH",
    "UINT32_C",
    "UINT32_MAX",
    "UINT32_WIDTH",
    "UINT64_C",
    "UINT64_MAX",
    "UINT64_WIDTH",
    "UINT8_C",
    "UINT8_MAX",
    "UINT8_WIDTH",
    "UINTMAX_C",
    "UINTMAX_MAX",
    "UINTMAX_WIDTH",
    "UINTPTR_MAX",
    "UINTPTR_WIDTH",
    "UINT_FAST16_MAX",
    "UINT_FAST16_WIDTH",
    "UINT_FAST32_MAX",
    "UINT_FAST32_WIDTH",
    "UINT_FAST64_MAX",
    "UINT_FAST64_WIDTH",
    "UINT_FAST8_MAX",
    "UINT_FAST8_WIDTH",
    "UINT_LEAST16_MAX",
    "UINT_LEAST16_WIDTH",
    "UINT_LEAST32_MAX",
    "UINT_LEAST32_WIDTH",
    "UINT_LEAST64_MAX",
    "UINT_LEAST64_WIDTH",
    "UINT_LEAST8_MAX",
    "UINT_LEAST8_WIDTH",
    "UINT_MAX",
    "ULLONG_MAX",
    "ULONG_LONG_MAX",
    "ULONG_MAX",
    "UNALIGNED",
    "UNDERFLOW",
    "USER_ADDR_NULL",
    "USHRT_MAX",
    "WAIT_ANY",
    "WAIT_MYPGRP",
    "WAKEMON_DISABLE",
    "WAKEMON_ENABLE",
    "WAKEMON_GET_PARAMS",
    "WAKEMON_MAKE_FATAL",
    "WAKEMON_SET_DEFAULTS",
    "WCHAR_MAX",
    "WCHAR_MIN",
    "WCHAR_WIDTH",
    "WCONTINUED",
    "WCOREDUMP",
    "WCOREFLAG",
    "WEOF",
    "WEXITED",
    "WEXITSTATUS",
    "WIFCONTINUED",
    "WIFEXITED",
    "WIFSIGNALED",
    "WIFSTOPPED",
    "WIN32",
    "WIN64",
    "WINNT",
    "WINT_MAX",
    "WINT_MIN",
    "WINT_WIDTH",
    "WNOHANG",
    "WNOWAIT",
    "WSTOPPED",
    "WSTOPSIG",
    "WTERMSIG",
    "WUNTRACED",
    "W_EXITCODE",
    "W_STOPCODE",
    "X_TLOSS",
    "_alloca",
    "_amblksiz",
    "_cdecl",
    "_copysignl",
    "_countof",
    "_crt_va_arg",
    "_crt_va_copy",
    "_crt_va_end",
    "_crt_va_start",
    "_doserrno",
    "_environ",
    "_fastcall",
    "_fgetc_nolock",
    "_fmode",
    "_fputc_nolock",
    "_getc_nolock",
    "_getchar_nolock",
    "_getwchar_nolock",
    "_hypotl",
    "_inline",
    "_iob",
    "_malloca",
    "_nan",
    "_nanf",
    "_nanl",
    "_osplatform",
    "_osver",
    "_pgmptr",
    "_putc_nolock",
    "_putchar_nolock",
    "_putwchar_nolock",
    "_stdcall",
    "_sys_errlist",
    "_sys_nerr",
    "_thiscall",
    "_threadid",
    "_wP_tmpdir",
    "_wenviron",
    "_winmajor",
    "_winminor",
    "_winver",
    "_wpgmptr",
    "abort",
    "acos",
    "acosh",
    "alignas",
    "alignof",
    "alloca",
    "asin",
    "asinh",
    "assert",
    "assert_perror",
    "atan",
    "atan2",
    "atanh",
    "auto",
    "bcopy",
    "be16toh",
    "be32toh",
    "be64toh",
    "bool",
    "break",
    "bsearch",
    "bzero",
    "calloc",
    "case",
    "cbrt",
    "ceil",
    "char",
    "clBuildProgram",
    "clCreateContext",
    "clearerr_unlocked",
    "complex",
    "const",
    "constexpr",
    "continue",
    "copysign",
    "cos",
    "cosh",
    "default",
    "do",
    "double",
    "else",
    "enum",
    "environ",
    "erf",
    "erfc",
    "errno",
    "exp",
    "exp2",
    "expm1",
    "extern",
    "fabs",
    "false",
    "feof_unlocked",
    "ferror_unlocked",
    "fileno_unlocked",
    "float",
    "floor",
    "fma",
    "fmod",
    "for",
    "fpclassify",
    "free",
    "fropen",
    "fwopen",
    "fwrite",
    "getc_unlocked",
    "getchar_unlocked",
    "getwc",
    "getwchar",
    "goto",
    "htobe16",
    "htobe32",
    "htobe64",
    "htole16",
    "htole32",
    "htole64",
    "htonl",
    "htonll",
    "htons",
    "hypot",
    "i386",
    "if",
    "imaginary",
    "inline",
    "int",
    "iscanonical",
    "iseqsig",
    "isfinite",
    "isgreater",
    "isgreaterequal",
    "isinf",
    "isless",
    "islessequal",
    "islessgreater",
    "isnan",
    "isnormal",
    "issignaling",
    "issubnormal",
    "isunordered",
    "iszero",
    "kill_dependency",
    "le16toh",
    "le32toh",
    "le64toh",
    "linux",
    "log",
    "log10",
    "log1p",
    "log2",
    "long",
    "malloc",
    "math_errhandling",
    "matherr",
    "memccpy",
    "memchr",
    "memcpy",
    "memmove",
    "memset",
    "nextafter",
    "noreturn",
    "ntohl",
    "ntohll",
    "ntohs",
    "nullptr",
    "offsetof",
    "pclose",
    "popen",
    "pow",
    "putc_unlocked",
    "putchar_unlocked",
    "putwc",
    "putwchar",
    "realloc",
    "register",
    "remainder",
    "restrict",
    "return",
    "ru_first",
    "ru_last",
    "sa_handler",
    "sa_sigaction",
    "short",
    "sigmask",
    "signbit",
    "signed",
    "sin",
    "sinh",
    "sizeof",
    "snprintf",
    "sprintf",
    "sqrt",
    "static",
    "static_assert",
    "stderr",
    "stdin",
    "stdout",
    "stpcpy",
    "stpncpy",
    "strcasecmp",
    "strcat",
    "strchr",
    "strcpy",
    "strdupa",
    "strlcat",
    "strlcpy",
    "strlen",
    "strncasecmp",
    "strncat",
    "strncpy",
    "strndupa",
    "strpbrk",
    "strrchr",
    "strstr",
    "struct",
    "sv_onstack",
    "switch",
    "sys_errlist",
    "sys_nerr",
    "tan",
    "tanh",
    "tgamma",
    "thread_local",
    "true",
    "typedef",
    "typeof",
    "typeof_unqual",
    "union",
    "unix",
    "unsigned",
    "void",
    "volatile",
    "vsnprintf",
    "vsprintf",
    "w_coredump",
    "w_retcode",
    "w_stopsig",
    "w_stopval",
    "w_termsig",
    "wcswcs",
    "while",
    "wpopen",
};

static int
reserved_cmp(const void *key, const void *elem)
{
    return strcmp((const char *)key, *(const char *const *)elem);
}

/* Is @p s (@p n bytes, at most 63) one of k_reserved? */
static bool
in_reserved_table(const char *s, uint32_t n)
{
    char key[64];
    if (n >= sizeof key) {
        return false; /* no entry is this long */
    }
    memcpy(key, s, n);
    key[n] = '\0';
    return bsearch(key, (const void *)k_reserved,
                   sizeof k_reserved / sizeof k_reserved[0],
                   sizeof k_reserved[0], reserved_cmp) != NULL;
}

bool
cg_reserved_table_sorted(void)
{
    for (size_t i = 1; i < sizeof k_reserved / sizeof k_reserved[0]; i++) {
        if (strcmp(k_reserved[i - 1], k_reserved[i]) >= 0) {
            return false;
        }
    }
    return true;
}

/* Does @p s (@p n bytes) open with @p pfx? */
static bool
name_has_prefix(const char *s, uint32_t n, const char *pfx)
{
    size_t k = strlen(pfx);
    return n >= k && memcmp(s, pfx, k) == 0;
}

/* Does @p s (@p n bytes) hold @p needle anywhere? */
static bool
name_contains(const char *s, uint32_t n, const char *needle)
{
    size_t k = strlen(needle);
    for (uint32_t i = 0; i + k <= n; i++) {
        if (memcmp(s + i, needle, k) == 0) {
            return true;
        }
    }
    return false;
}

/* The prefix families of names that belong to the runtime, the compiler or
 * the C library rather than to the program. One more `_` stays in the family
 * (`VELO_TASK_INFO_` is a runtime macro), so c_reserved_escape gives these
 * the joint. */
static bool
c_reserved_prefix_family(const char *s, uint32_t n)
{
    /* The runtime's functions, types, macros and thread-locals
     * (`velo_lang_str_len`, `VELO_SUCCESS`, `tl_velo_task_info`). */
    if (name_contains(s, n, "velo_") || name_contains(s, n, "VELO_")) {
        return true;
    }
    /* C reserves `_X` and `__x` everywhere (`_Atomic`, `__LINE__`). */
    if (n >= 2 && s[0] == '_' &&
        ((s[1] >= 'A' && s[1] <= 'Z') || s[1] == '_')) {
        return true;
    }
    /* The x86 intrinsics' macros, OpenCL's, <stdatomic.h>'s and
     * <stdarg.h>'s. */
    static const char *const prefixes[] = {
        "_mm_", "_m_", "CL_", "atomic_", "memory_order_", "va_",
    };
    for (size_t i = 0; i < sizeof prefixes / sizeof prefixes[0]; i++) {
        if (name_has_prefix(s, n, prefixes[i])) {
            return true;
        }
    }
    return false;
}

/* @p s (@p n bytes) without its trailing underscores, or 0 for a compiler's
 * own name (`velo__for0_iter`, `unpack___I___0`): no source identifier can
 * spell either reservation (mangle_reserved.h). */
static uint32_t
c_reserved_stem(const char *s, uint32_t n)
{
    if (velo_mangle_has_runtime_prefix(s, n) ||
        velo_mangle_contains_sep(s, n)) {
        return 0;
    }
    while (n > 0 && s[n - 1] == '_') {
        n--;
    }
    return n;
}

bool
is_c_reserved(const char *s, uint32_t n)
{
    n = c_reserved_stem(s, n);
    if (n == 0) {
        return false;
    }
    /* Type names (`int32_t`, `size_t`, `time_t`: POSIX reserves the
     * suffix); one more `_` leaves the family. */
    if (n >= 2 && s[n - 2] == '_' && s[n - 1] == 't') {
        return true;
    }
    return in_reserved_table(s, n) || c_reserved_prefix_family(s, n);
}

const char *
c_reserved_escape(const char *s, uint32_t n)
{
    if (!is_c_reserved(s, n)) {
        return "";
    }
    return c_reserved_prefix_family(s, c_reserved_stem(s, n)) ? VELO_MANGLE_SEP
                                                              : "_";
}

/* Order @p a before @p b by length, then bytes (cg_name_slice_t). */
static int
slice_cmp(const void *a, const void *b)
{
    const cg_name_slice_t *x = a;
    const cg_name_slice_t *y = b;
    if (x->len != y->len) {
        return x->len < y->len ? -1 : 1;
    }
    return memcmp(x->text, y->text, x->len);
}

/* Is @p s (@p n bytes) one of the @p count sorted @p set? */
static bool
slice_in(const cg_name_slice_t *set, size_t count, const char *s, uint32_t n)
{
    if (count == 0) {
        return false;
    }
    cg_name_slice_t key = {.text = s, .len = n};
    return bsearch(&key, set, count, sizeof *set, slice_cmp) != NULL;
}

const char *
cg_ident_escape(const cg_t *cg, const char *s, uint32_t n)
{
    const char *esc = c_reserved_escape(s, n);
    if (*esc != '\0') {
        return esc;
    }
    uint32_t stem = c_reserved_stem(s, n);
    /* A struct field of the unit keeps its spelling, so an `@export`
     * mirror's field names never depend on the rest of the unit: a member
     * lives in its own C namespace, where no function or prefix reaches it.
     * Decided by stem, so names differing in trailing `_` stay apart. The
     * cost: a local of that stem skips the extern and prefix rules too, so
     * naming it like a C function the unit calls is a C compile error. */
    if (stem == 0 || slice_in(cg->field_stems, cg->field_stem_count, s, stem)) {
        return "";
    }
    /* The unit's own declarations' prefix (`@abi[prefix="myns"]`'s
     * `myns_helper`), when it is not already the runtime's. */
    if (cg->user_prefix != NULL && cg->user_prefix_len > 0 &&
        !name_contains(cg->user_prefix, (uint32_t)cg->user_prefix_len,
                       "velo_") &&
        name_has_prefix(s, stem, cg->user_prefix)) {
        return VELO_MANGLE_SEP;
    }
    /* A C symbol an `@extern` of the unit calls by name. */
    return slice_in(cg->extern_syms, cg->extern_sym_count, s, stem) ? "_" : "";
}

/* Is @p c a byte a C identifier may hold after its first? */
static bool
ident_byte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

/* Each C identifier in `@extern` @p decl's `name=` (a symbol, or a struct's
 * type spelling such as `FILE *`), into @p out when it is not NULL; the
 * count. A coroutine's name= is its module's task-entry string, never C. */
static size_t
extern_decl_syms(const velo_ast_node_t *decl, cg_name_slice_t *out)
{
    velo_lang_meta_extern_t ext;
    if ((decl->kind != VELO_AST_TASK_DECL &&
         decl->kind != VELO_AST_STRUCT_DECL) ||
        velo_lang_meta_extern(decl, &ext, NULL) != VELO_SUCCESS ||
        ext.coroutine || ext.name == NULL || ext.name_len < 2) {
        return 0;
    }
    const char *s = ext.name + 1; /* inside the quotes */
    uint32_t n = ext.name_len - 2;
    size_t count = 0;
    for (uint32_t i = 0; i < n;) {
        if (!cg_c_ident_ok(s + i, 1)) {
            i++;
            continue;
        }
        uint32_t j = i + 1;
        while (j < n && ident_byte(s[j])) {
            j++;
        }
        if (out != NULL) {
            out[count] = (cg_name_slice_t){.text = s + i, .len = j - i};
        }
        count++;
        i = j;
    }
    return count;
}

/* The stems (trailing `_` dropped) of struct @p decl's field names, into
 * @p out when it is not NULL; the count. */
static size_t
struct_field_stems(const velo_ast_node_t *decl, cg_name_slice_t *out)
{
    if (decl->kind != VELO_AST_STRUCT_DECL) {
        return 0;
    }
    size_t count = 0;
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *f = decl->items.items[i];
        if (f->kind != VELO_AST_FIELD) {
            continue;
        }
        uint32_t stem = c_reserved_stem(f->text, f->text_len);
        if (stem == 0) {
            continue;
        }
        if (out != NULL) {
            out[count] = (cg_name_slice_t){.text = f->text, .len = stem};
        }
        count++;
    }
    return count;
}

/* Fill @p *set / @p *count with what @p each finds in @p unit's items,
 * sorted for slice_in; false (the unit failed) when out of memory. */
static bool
collect_slices(cg_t *cg, const velo_ast_node_t *unit,
               size_t (*each)(const velo_ast_node_t *, cg_name_slice_t *),
               cg_name_slice_t **set, size_t *count)
{
    size_t total = 0;
    for (size_t i = 0; i < unit->items.count; i++) {
        total += each(unit->items.items[i], NULL);
    }
    if (total == 0) {
        return true;
    }
    *set = velo_arena_alloc(&cg->cx_arena, total * sizeof **set);
    if (*set == NULL) {
        cg_fail(cg, unit, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory collecting the unit's C names");
        return false;
    }
    for (size_t i = 0; i < unit->items.count; i++) {
        *count += each(unit->items.items[i], *set + *count);
    }
    qsort(*set, *count, sizeof **set, slice_cmp);
    return true;
}

void
cg_collect_extern_syms(cg_t *cg, const velo_ast_node_t *unit)
{
    if (collect_slices(cg, unit, extern_decl_syms, &cg->extern_syms,
                       &cg->extern_sym_count)) {
        (void)collect_slices(cg, unit, struct_field_stems, &cg->field_stems,
                             &cg->field_stem_count);
    }
}
