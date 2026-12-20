/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* native_modules.inc -- the natives of the `logging`, `velo`, `bits` and
 * `datetime` modules.
 *
 * A one-TU fragment of native.c, included once at file scope; it uses
 * native.c's types and earlier statics.
 */
#ifndef VELO_NATIVE_C_FRAGMENT
#error "include only from native.c"
#endif

/* ---- the `logging` module ------------------------------------------------
 *
 * One C channel (velo/utils/log.h) both backends render and write through;
 * these rows hand it the VM's spans. */
static bool
nat_logging_enabled(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_logging_enabled(a[0].as.i));
    return true;
}

static bool
nat_logging_record(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_logging_record(a[0].as.i, velo_lang_str_bytes(a[1].as.str),
                        velo_lang_str_len(a[1].as.str),
                        velo_lang_str_bytes(a[2].as.str),
                        velo_lang_str_len(a[2].as.str));
    *out = velo_lang_none();
    return true;
}

static bool
nat_logging_enabled_for(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(
        velo_logging_enabled_for(a[0].as.i, velo_lang_str_bytes(a[1].as.str),
                                 velo_lang_str_len(a[1].as.str)));
    return true;
}

static bool
nat_logging_set_level(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    /* out of memory leaves the level unset, as the C backend's call does */
    (void)velo_logging_set_level(velo_lang_str_bytes(a[1].as.str),
                                 velo_lang_str_len(a[1].as.str), a[0].as.i);
    *out = velo_lang_none();
    return true;
}

static bool
nat_logging_level(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_logging_level(velo_lang_str_bytes(a[0].as.str),
                                            velo_lang_str_len(a[0].as.str)));
    return true;
}

static bool
logging_configure(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  velo_lang_value_t *out, bool force)
{
    char why[512];
    velo_logginglang_configure_bytes(
        a[0].as.i, velo_lang_str_bytes(a[1].as.str),
        velo_lang_str_len(a[1].as.str), velo_lang_str_bytes(a[2].as.str),
        velo_lang_str_len(a[2].as.str), velo_lang_str_bytes(a[3].as.str),
        velo_lang_str_len(a[3].as.str), velo_lang_str_bytes(a[4].as.str),
        velo_lang_str_len(a[4].as.str), a[5].as.i, force, why, sizeof why);
    struct velo_lang_string *s = nat_str_dup(ctx, why, strlen(why));
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

static bool
nat_logging_configure(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)n;
    return logging_configure(ctx, a, out, false);
}

static bool
nat_logging_configure_force(velo_lang_native_ctx_t *ctx,
                            const velo_lang_value_t *a, size_t n,
                            velo_lang_value_t *out)
{
    (void)n;
    return logging_configure(ctx, a, out, true);
}

/* ---- the `velo` module's DEFERRED-gate natives --------------
 *
 * The lang surface over velo_priority_set_deferred_enabled: the driving
 * example (electricity-price-gated bulk work) implies the PROGRAM flips
 * the gate, so the C-only API gets a stdlib binding. Both backends reach
 * the SAME C function — so a parity case cannot catch a shared wrong
 * answer here (the bits-module lesson); the pins are behavioral ordering
 * instead. */
static bool
nat_deferred_set(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_priority_set_deferred_enabled(a[0].as.b);
    *out = velo_lang_none();
    return true;
}

static bool
nat_deferred_get(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_bool(velo_priority_deferred_enabled());
    return true;
}

/* ---- the `velo` module's NUMERICAL-GUARD pair ------------
 *
 * Same shape as the DEFERRED gate above and for the same reason: the gate is
 * a debugging decision the PROGRAM makes ("guard this region of my training
 * loop"), so the C-only flag gets a stdlib binding. Both backends reach the
 * one flag in velo/lang/trap.h — a parity case therefore cannot catch a
 * shared wrong answer here either, and the pins are behavioral. */
static bool
nat_trap_numeric_set(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_lang_set_trap_numeric_enabled(a[0].as.b);
    *out = velo_lang_none();
    return true;
}

static bool
nat_trap_numeric_get(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_bool(velo_lang_trap_numeric_enabled());
    return true;
}

/* ---- the `velo` module's version accessor -------
 *
 * The shell's `version` command is written in velo (modules/version/), and a
 * velo program cannot read a C macro — so VELO_VERSION reaches it through
 * this row. THE FIRST str-RETURNING MODULE NATIVE: the C backend calls
 * velo_velolang_version() for a velo_cgstr, and this arm copies the SAME
 * object's bytes into the VM's string pool. One object, two representations
 * (velolang.h says why), so the backends cannot report different versions —
 * and, exactly as for the deferred gate and the bits module, that is also why
 * a parity case cannot catch a wrong answer here. The pin is an absolute
 * expectation against VELO_VERSION instead. */
static bool
nat_velo_version(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    size_t len = 0;
    const char *bytes = velo_velolang_version_bytes(&len);
    /* COPIED into the pool, never aliased: the pool owns every string the VM
     * hands a program, and a value pointing at this module's static would
     * break that invariant for one string out of all of them. */
    struct velo_lang_string *s = nat_str_dup(ctx, bytes, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* ---- the `bits` module's natives ----------------------
 *
 * MODULE-SCOPED: each row carries module="bits", so it is invisible to a
 * bare-name lookup and is reached only through the `@native` declarations in
 * src/velo/lang/stdlib/bits.velo. Each forwards to velo/lang/bitlang.h — which
 * is ALSO what the C backend emits a direct call to (the row's cname), so the
 * two backends execute the same C and a difference between them is not
 * expressible.
 *
 * The boundary types are int64 in / int64 out on BOTH paths (that is what
 * bitlang.h exists for), so nothing here converts or masks: doing it in one
 * place is what keeps a negative rotate distance meaning the same thing on
 * each side. */

static bool
nat_emit_dropped(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int(velo_chan_host_emit_dropped_i64());
    return true;
}

static bool
nat_bits_popcount(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_popcount(a[0].as.i));
    return true;
}

static bool
nat_bits_clz(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_clz(a[0].as.i));
    return true;
}

static bool
nat_bits_ctz(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_ctz(a[0].as.i));
    return true;
}

static bool
nat_bits_ffs(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_ffs(a[0].as.i));
    return true;
}

static bool
nat_bits_parity(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_parity(a[0].as.i));
    return true;
}

static bool
nat_bits_bit_reverse(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_reverse(a[0].as.i));
    return true;
}

static bool
nat_bits_bswap32(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_bswap32(a[0].as.i));
    return true;
}

static bool
nat_bits_bswap64(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_bswap64(a[0].as.i));
    return true;
}

static bool
nat_bits_rotl(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_rotl(a[0].as.i, a[1].as.i));
    return true;
}

static bool
nat_bits_rotr(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
              velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(velo_bitlang_rotr(a[0].as.i, a[1].as.i));
    return true;
}

/* ---- the `datetime` module's one native ---------
 *
 * `velo_clock_realtime_ns` was an `@extern` (dlsym'd through libffi on the
 * VM) until `http.serialize_response` started calling it UNCONDITIONALLY,
 * on every response, through `datetime.now().http_date()`'s `Date` header
 * -- the first `datetime` primitive an ordinary HTTP program reaches with
 * no opt-in, which made every FFI-less VM build (no libffi installed, or
 * `-DVELO_EXTERN=OFF`; the MinGW cross build run under wine is exactly
 * this) fault on EVERY http response ("@extern is not executable: this
 * build has no libffi"). MODULE-SCOPED like `bits`'s own rows (invisible
 * to a bare-name lookup, reached only through datetime.velo's `@native`
 * declaration), and for the identical reason: no dlsym, no libffi, so the
 * VM and the C backend both run this on every build configuration. */
static bool
nat_datetime_realtime_ns(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int((int64_t)velo_clock_realtime_ns());
    return true;
}

/* `datetime.monotonic_ns`: the runtime's MONOTONIC clock
 * (velo_clock_now_ns, velo/timer.h; QueryPerformanceCounter on Windows), for
 * stdlib timeouts and deadlines. Unlike `debug.uptime_ns` it needs no
 * velo_init (no engine epoch), and unlike `now()` it never steps with the
 * wall clock. The origin is arbitrary: only differences are meaningful.
 * Module-scoped like realtime_ns above, for the same no-libffi reason. */
static bool
nat_datetime_monotonic_ns(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)ctx;
    (void)a;
    (void)n;
    *out = velo_lang_int((int64_t)velo_clock_now_ns());
    return true;
}
