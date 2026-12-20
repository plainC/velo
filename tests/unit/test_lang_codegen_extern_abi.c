/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_extern_abi.c
 * @brief The `@extern` marshalling corpus over a REAL test library (gitea
 *        #569 S0, docs/extern-marshalling-design.md §2 / §4).
 *
 * Every case in tests/lang_cases/codegen/23_extern_abi.velo binds the fixture
 * library tests/fixtures/extern_abi/ by bare soname. CMake hands this binary
 * (and no other) a VELO_CG_LIBS that links the library into each generated
 * program, and gives the binary a RUNPATH to the library's directory so the
 * in-process VM oracle's dlopen finds the same file (standalone too, but
 * NOT under ASan: libasan's dlopen interceptor hides that RUNPATH, so a
 * by-hand ASan run needs the ctest case's LD_LIBRARY_PATH prepend -- gitea
 * #650). The first case proves the library loads and the last that every
 * agreement case ran, so the binary cannot pass with nothing measured.
 *
 * Two kinds of pin:
 *  - extern_abi_* : both backends agree, AND the stdout is an ABSOLUTE
 *    expectation -- the two backends share no marshalling code, but a
 *    shared misreading of a width would still agree with itself.
 *  - extern_layout_* : a layout the VM would mis-read (D2 / D4, gitea #628 /
 *    #630, and the member width / class twins): since #569 S3 the native C
 *    refuses it with a named _Static_assert, pinned as a compile failure
 *    carrying that text. The S0 extern_div_* divergence pins are all
 *    flipped (D1 / D5 agree, D3 is a checker refusal in typecheck.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/diag.h"      /* velo_lang_diag_list_t (D5 warning) */
#include "velo/lang/loader.h"    /* velo_lang_loaded_t */
#include "velo/lang/typecheck.h" /* velo_lang_typecheck_diags, _types */
#include "velo/lang/value.h"     /* velo_lang_eval_diag_t */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h" /* velo_case_load */
#include "unity.h"

#if !defined(_WIN32)

#include <dlfcn.h> /* dlopen: the fixture-loadable probe */

/* The VM half needs libffi; a box without it is a supported configuration
 * on which the whole @extern VM path is "unsupported". */
#if defined(VELO_LANG_HAVE_FFI)
#define EXTERN_ABI_NEED_FFI() ((void)0)
#else
#define EXTERN_ABI_NEED_FFI()                                                  \
    TEST_IGNORE_MESSAGE("no libffi: the VM cannot call an @extern")
#endif

/* ANTI-VACUOUS (gitea #650): how many AGREEMENT cases ran to the end of
 * their assertions. The last RUN_TEST compares it with
 * EXTERN_ABI_AGREEMENT_CASES, so a case that is skipped, returns early or is
 * dropped from main() fails the binary rather than passing it with nothing
 * measured. A new agreement case calls abi_agree (or, when it asserts more
 * after it, increments g_abi_agreed at its last line); bump the constant
 * with every one added. */
#define EXTERN_ABI_AGREEMENT_CASES 34u
static unsigned g_abi_agreed;

/* assert_codegen_out, counted: reached only when the assertion held. */
static void
abi_agree(const char *name, const char *want_out)
{
    assert_codegen_out(name, want_out);
    g_abi_agreed++;
}

/* The NATIVE half of a divergence pin: compile and run case @p name alone and
 * return main's int result (the DRIVER's `I <n>` marker). */
static int64_t
native_case_int(const char *name)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    char out[512];
    codegen_compile_run_driver(loaded.merged, DRIVER, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    const char *m = strstr(out, "I ");
    TEST_ASSERT_NOT_NULL_MESSAGE(m, out);
    long long v = 0;
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, sscanf(m, "I %lld", &v), out);
    return (int64_t)v;
}

/* --- agreement, absolute ------------------------------------------------ */

/* Every integer width velo -> C, via a laundered (non-constant) value so the
 * narrowing is the run-time conversion, not a constant fold (that is D5). */
static void
test_extern_abi_int_args(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_int_args",
              "44 127 -128 127\n"
              "255 0 255\n"
              "4464 32767 -32768\n"
              "65535 0 65535\n"
              "-1 -2147483648 -7\n"
              "4294967295 0 4294967295\n"
              "-9223372036854775808 9223372036854775807\n"
              "4294967295 1 -5\n");
}

static void
test_extern_abi_int_returns(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_int_returns",
              "-1 4294967295 65535 255\n"
              "-5 -32768 -2147483648 -9223372036854775808\n");
}

static void
test_extern_abi_floats(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_floats",
              "0.10000000149011612 0.10000000149011612 inf -2.5\n"
              "0.2 3 2e+300\n");
}

static void
test_extern_abi_bool_str(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_bool_str", "True True 10 0\n"
                                     "True\n"
                                     "[] 0 hello\n"
                                     "3 0 1\n");
}

static void
test_extern_abi_out_i32(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_out_i32", "-7\n-6\n");
}

/* gitea #632: the uniform-out shape used to decline the WHOLE program even
 * when the declaration was never called. assert_codegen_out fails on a
 * decline, so this is the absolute "it lowers" pin for both backends. */
static void
test_extern_abi_out_two_uncalled(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_out_two_uncalled", "no call\n");
}

/* gitea #747: a CALLED uniform-out declaration lowers natively (the slot
 * list ctype_of_type gives the derived type). ABSOLUTE: 70000 + 255 + 3, a
 * u64 out above 2^63 (wraps into velo's int on both backends) through an
 * `unsigned long long *` slot, and a float-valued uniform result. */
static void
test_extern_abi_out_uniform(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_out_uniform", "3 70000 255\n"
                                        "70258 3\n"
                                        "42 -9223372036854775767 True\n"
                                        "-1.5 0.25 -1.25\n");
}

/* gitea #1108: a str C return beside an Out slot lowers natively (the copy at
 * tuple position 0). ABSOLUTE: a static string, NULL as "" and a free=
 * result. */
static void
test_extern_abi_out_str(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_out_str", "out-str 41 7\n"
                                    "[] 7\n"
                                    "heap!? 9\n");
}

/* gitea #426 DEC-CUDA-4 (a): an uncounted Array[T] by address. ABSOLUTE:
 * 0.25+1.25+..+5.25 = 16.5; a[2:6] = 2.25+3.25+4.25+5.25 = 15 (the offset
 * scales by 4 bytes); b written through (100..104, then b[3:5] = -7, -6);
 * c scaled in place; I16 258/1/513 = bytes 2+1 + 1+0 + 1+2 = 7, its [1:3]
 * slice 4; a U8 view. */
static void
test_extern_abi_array_ptr(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_array_ptr", "16.5 15 1.5\n"
                                      "100 104\n"
                                      "102 -7 -6\n"
                                      "3 -4 8\n"
                                      "7 4\n"
                                      "200 200\n");
}

/* gitea #426 review B1: Array[T] + an arena-taking result, ABSOLUTE. */
static void
test_extern_abi_array_ptr_arena(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_array_ptr_arena", "7 9\n"
                                            "9 -2\n"
                                            "non-negative negative\n");
}

static void
test_extern_abi_handles(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handles", "9 0 False\nTrue -1 1\n");
}

/* gitea #720: an @extern handle as a CHANNEL ELEMENT (bare, List, struct
 * field) shares by value on both backends. pr_obj_new returns ONE static
 * object, so every read sees the last v (8): 38888 = 8*1111 + 3*10000.
 * PLANT: drop the struct_is_extern_handle arm from cross_chan_elem
 * (codegen_cross.c) -> the native side declines and the compile fails. */
static void
test_extern_abi_handle_chan_elem(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handle_chan_elem", "38888\n");
}

/* gitea #752: a handle is its own bare HANDLE slot on the VM (the foreign
 * pointer, not an ANY cell). DISTINCT pointers (strchr into one string) as a
 * List element, a struct field / tuple position and a channel element /
 * awaited result; strlen through each names which arrived. PLANT: make
 * velo_lang_slot_kind_of_type answer STRUCT for a handle (slot.c) -> the
 * Debug kind walk / lane aborts the VM side. */
static void
test_extern_abi_handle_slot_list(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handle_slot_list", "50711 4 True True\n7 11 11\n");
}

static void
test_extern_abi_handle_slot_struct(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handle_slot_struct", "7 2 5\nTrue 5 9 False\n");
}

static void
test_extern_abi_handle_slot_chan(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handle_slot_chan", "5 7 11 9 3\n11\n");
}

/* gitea #801: a generator whose element is a handle (it crashed the emitter),
 * plus a lambda result, a tuple position and a dict value. */
static void
test_extern_abi_handle_gen(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handle_gen", "511 3 True\n14 12\n16\n11 5 3 7\n");
}

/* The handle INSIDE a cell (an error union's ok half): tagged EXTERN, narrowed
 * back to its HANDLE slot by `!` and by a match's ok capture. */
static void
test_extern_abi_handle_slot_errunion(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handle_slot_errunion", "5\nmissing 122\n7\n");
}

/* `@derive[eq]` over a handle field: identity of the pointer, equal across
 * two boxes, unequal for two handles, None against a handle unequal, two
 * Nones equal. PLANT: drop the VELO_LT_HANDLE arm of velo_cgstruct_derived_eq
 * (cgstruct.h) -> the VM prints `False False False False`. */
static void
test_extern_abi_handle_slot_derive_eq(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_handle_slot_derive_eq", "True False False True\n");
}

static void
test_extern_abi_bytes(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_bytes", "514\n0\n1 2 3 4\n");
}

/* 44270 = s (300 -> i8 44) * 1000 + (u & 0xFF) 255 + (big >> 60) 15. */
static void
test_extern_abi_struct_widths(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_struct_widths",
              "44270\n"
              "-1 4294967295 0.10000000149011612 -1\n");
}

/* gitea #657 item 4: every row class through a view, both backends from
 * the one view model. */
static void
test_extern_abi_view_widths(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_view_widths",
              "-5 4000000000 2.5 1099511627776\n3 -4 0.25\n");
}

/* gitea #649: C `long` / `unsigned long` rows at the target ABI's width. */
static void
test_extern_abi_long(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_long", "-5 4000000000 7\n-7 42\n");
}

static void
test_extern_abi_long_view(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_long_view", "-9 4\n");
}

static void
test_extern_abi_struct_ptr_and_ret(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_struct_ptr_and_ret", "30102\n2 1 6\n6 7 42\n");
}

/* D1 (gitea #627), fixed by #569 S4: an @extern / @native call's
 * arguments evaluate left to right on both backends (native used to leave
 * them in C's unspecified order: 1221). 1212 = pair 12, then log 1, 2. */
static void
test_extern_abi_arg_order(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_arg_order", "1212\n");
}

/* Every call shape the S4 sequencing admits: 3 args (an i8 among them), 6
 * args, nested extern calls, a C-side side effect as the argument, a str
 * argument through the marshalling wrapper, f64/f32 arguments (a temp typed
 * from the boundary annotation truncated them) and a counted List[u8] (an
 * int64 temp refused the list pointer). */
static void
test_extern_abi_arg_order_shapes(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_arg_order_shapes", "123 [1, 2, 3]\n"
                                             "123456 [1, 2, 3, 4, 5, 6]\n"
                                             "154 [1, 2, 3, 4]\n"
                                             "trace 3\ntrace 4\n34\n"
                                             "47 [4, 7]\n"
                                             "178 [1, 2, 3]\n"
                                             "62 [1, 2]\n");
}

/* The @native twin (bits.rotl, a registry row's C call): needs the loader
 * for its import, so parity through assert_codegen_loaded plus the VM's
 * absolute answer. 412 = rotl(1, 2) 4, then the log 1, 2. */
static void
test_extern_abi_arg_order_native(void)
{
    EXTERN_ABI_NEED_FFI();
    assert_codegen_loaded("extern_abi_arg_order_native");
    assert_case_vm_int("extern_abi_arg_order_native", 412);
    g_abi_agreed++;
}

/* D5 (gitea #631), fixed by #569 S5 (DEC-569-4): a constant outside the
 * declared width WRAPS on both backends -- native casts it to the row's C
 * type (it used to fail -Werror=overflow), the VM narrows it -- and the
 * checker WARNS once per source position, naming the value the callee sees:
 * three call arguments, a DEFAULT (once, at the declaration, though it is
 * bound twice) and a call in a GENERIC body (once, though two clones check
 * it). `echo_i8(-128)` fits and must not warn. */
static void
test_extern_abi_const_narrow(void)
{
    EXTERN_ABI_NEED_FFI();
    assert_codegen_out("extern_abi_const_narrow",
                       "44 4464 4294967295 -128\n88 44 44\n");
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "extern_abi_const_narrow", &loaded, &diag),
        diag.msg);
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, NULL, &diags, NULL, NULL));
    velo_lang_loaded_free(&loaded);
    static const char i8_300[] =
        "the constant 300 does not fit '@extern' parameter 'v: i8'; it wraps "
        "to 44";
    static const struct {
        uint32_t line;
        uint32_t col;
        const char *msg;
    } want[] = {
        {9, 23, i8_300},  /* the default, at its declaration */
        {13, 20, i8_300}, /* the generic body, once for both clones */
        {20, 19, i8_300},
        {20, 34,
         "the constant 70000 does not fit '@extern' parameter 'v: u16'; it "
         "wraps to 4464"},
        {20, 51,
         "the constant -1 does not fit '@extern' parameter 'v: u32'; it "
         "wraps to 4294967295"},
    };
    size_t nwant = sizeof want / sizeof want[0];
    size_t nwarn = 0;
    for (size_t i = 0; i < diags.count; i++) {
        const velo_lang_diag_t *d = &diags.items[i];
        if (d->severity != VELO_LANG_SEVERITY_WARNING) {
            continue;
        }
        nwarn++;
        bool found = false;
        for (size_t k = 0; k < nwant && !found; k++) {
            found = want[k].line == d->line && want[k].col == d->col &&
                    strcmp(want[k].msg, d->msg) == 0;
        }
        TEST_ASSERT_TRUE_MESSAGE(found, d->msg);
    }
    TEST_ASSERT_EQUAL_size_t(nwant, nwarn);
    velo_lang_diag_list_destroy(&diags);
    g_abi_agreed++; /* last: the D5 half is part of the case */
}

/* A by-pointer PREFIX stays legal under the S3 asserts (#569 S3, DEC-569-6):
 * the unmodelled member is zero on both sides. */
static void
test_extern_abi_struct_ptr_prefix(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_struct_ptr_prefix", "0\n");
}

/* gitea #2106: a call binding two roots whose `str` field a loop replaces,
 * one field handed to C (pr_stash keeps the pointer) and read back after
 * later passes. Carrying both left the second root's field outer, and the
 * pointer C kept was poisoned by a rewind natively. */
static void
test_extern_abi_two_carried_roots(void)
{
    EXTERN_ABI_NEED_FFI();
    abi_agree("extern_abi_two_carried_roots", "17200 160 56700\n");
    abi_agree("extern_abi_two_carried_roots_second", "17200 160 56700\n");
}

/* Two modules each declare a transparent `@extern struct S` over a DIFFERENT C
 * struct (#569 S3 review): the VM resolved an extern's struct by the first
 * name in the merged program, so one module's call marshalled the OTHER
 * module's layout -- every native assert passed (each module's own layout is
 * right) while the VM read the wrong bytes. Both now resolve the struct
 * reachable from the extern's own module. 6007 = make_wh(6, 7) by value
 * through main's S (pr_wh); 30102 = sum_mix through the module's S (pr_mix),
 * which the first-by-name lookup marshalled as main's 8-byte pr_wh (102). */
static void
test_extern_abi_struct_same_name_two_modules(void)
{
    EXTERN_ABI_NEED_FFI();
    static const char *const kMod =
        "\"\"\"x569s3 module: its S is a pr_mix.\"\"\"\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_mix\"]\n"
        "struct S:\n"
        "    a: i32\n"
        "    b: i32\n"
        "    c: f64\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_sum_mix\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task sum_mix(m: S) -> int\n"
        "\n"
        "task mix_code() -> int:\n"
        "    \"\"\"sum_mix of S(1, 2, 3.0) through this module's S.\"\"\"\n"
        "    return sum_mix(S(1, 2, 3.0))\n";
    static const char *const kMain =
        "\"\"\"x569s3 main: its own S is a pr_wh.\"\"\"\n"
        "\n"
        "from x569s3_mod import mix_code\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_wh\"]\n"
        "struct S:\n"
        "    w: i32\n"
        "    h: i32\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_make_wh\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task make_wh(w: i32, h: i32) -> S\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Each module's extern marshals its own S.\"\"\"\n"
        "    r = make_wh(6, 7)\n"
        "    print(r.w * 1000 + r.h, mix_code())\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("x569s3", kMod, kMain, &loaded);
    g_cg_expect_out = "6007 30102\n";
    assert_codegen_prog(loaded.merged, "extern_abi_struct_same_name");
    velo_lang_loaded_free(&loaded);
    g_abi_agreed++;
}

/* The module x569m's pr_mix `S`, shared by the dotted / aliased pins below. */
static const char *const kMixMod =
    "\"\"\"x569m: its S is a pr_mix.\"\"\"\n"
    "\n"
    "@extern[header=\"velo_extern_probe.h\", name=\"pr_mix\"]\n"
    "struct S:\n"
    "    a: i32\n"
    "    b: i32\n"
    "    c: f64\n";

/* An ALIASED import of a transparent struct beside a local same-named one
 * (#569 S3 second review): `from x569a_mod import S as T` while main declares
 * its own pr_wh `S`. The VM used to classify `T` (no struct by that name) as
 * a bare HANDLE; it now resolves the recorded type like native. */
static void
test_extern_abi_struct_aliased_import(void)
{
    EXTERN_ABI_NEED_FFI();
    static const char *const kMain =
        "\"\"\"x569a main: T is the module's pr_mix S, S is local.\"\"\"\n"
        "\n"
        "from x569a_mod import S as T\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_wh\"]\n"
        "struct S:\n"
        "    w: i32\n"
        "    h: i32\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_sum_mix\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task sum_mix(m: T) -> int\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_wh_area\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task wh_area(w: S) -> int\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Each annotation marshals the struct it names.\"\"\"\n"
        "    print(sum_mix(T(1, 2, 3.0)), wh_area(S(6, 7)))\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("x569a", kMixMod, kMain, &loaded);
    g_cg_expect_out = "30102 42\n";
    assert_codegen_prog(loaded.merged, "extern_abi_struct_aliased_import");
    velo_lang_loaded_free(&loaded);
    g_abi_agreed++;
}

/* A DOTTED opaque HANDLE (`x569h_mod.S`, a `pr_obj *`) beside a local
 * transparent `S` (a pr_wh) stays legal (#569 S3 third review): native looked
 * the struct up by NAME at six sites, found the local transparent `S`, and
 * emitted C that did not compile (a pr_wh temp for a pr_obj * call). Both
 * backends now take the recorded type. 7 = oget(onew(7)); 42 = 6 * 7. */
static void
test_extern_abi_dotted_handle_beside_local_struct(void)
{
    EXTERN_ABI_NEED_FFI();
    static const char *const kMod =
        "\"\"\"x569h module: its S is an opaque pr_obj handle.\"\"\"\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_obj *\"]\n"
        "struct S\n";
    static const char *const kMain =
        "\"\"\"x569h main: a local transparent S beside the dotted "
        "handle.\"\"\"\n"
        "\n"
        "import x569h_mod\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_wh\"]\n"
        "struct S:\n"
        "    w: i32\n"
        "    h: i32\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_obj_new\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task onew(v: int) -> x569h_mod.S\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_obj_get\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task oget(o: x569h_mod.S) -> int\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_wh_area\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task wh_area(w: S) -> int\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"The handle and the local struct each cross as "
        "themselves.\"\"\"\n"
        "    print(oget(onew(7)), wh_area(S(6, 7)))\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("x569h", kMod, kMain, &loaded);
    g_cg_expect_out = "7 42\n";
    assert_codegen_prog(loaded.merged, "extern_abi_dotted_handle_local_struct");
    velo_lang_loaded_free(&loaded);
    g_abi_agreed++;
}

/* A DOTTED transparent struct (`x569d_mod.S`) in an @extern signature is a
 * checker refusal (#569 S3 second review): with a local same-named `S` native
 * resolved part of its packing by NAME (and failed to compile) while the VM
 * marshalled the local struct (102 for 30102; a by-value return passed an
 * sret pointer the callee never expected). Parameter and return each. */
static void
assert_dotted_refused(const char *tag, const char *main_src, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files(tag, kMixMod, main_src, &loaded);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, diag.msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
}

static void
test_extern_struct_dotted_refused(void)
{
    assert_dotted_refused(
        "x569d",
        "\"\"\"x569d main.\"\"\"\n"
        "\n"
        "import x569d_mod\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_wh\"]\n"
        "struct S:\n"
        "    w: i32\n"
        "    h: i32\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_sum_mix\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task sum_mix(m: x569d_mod.S) -> int\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return sum_mix(x569d_mod.S(1, 2, 3.0))\n",
        "parameter 'm': a native '@extern' struct named through its module "
        "('x569d_mod.S') is not supported -- import it by name ('from "
        "x569d_mod import S')");
    assert_dotted_refused(
        "x569r",
        "\"\"\"x569r main.\"\"\"\n"
        "\n"
        "import x569r_mod\n"
        "\n"
        "@extern[header=\"velo_extern_probe.h\", name=\"pr_mix_make\", "
        "lib=\"libvelo_extern_probe.so\"]\n"
        "task mk() -> x569r_mod.S\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return 0\n",
        "'@extern' function 'mk' returns a native '@extern' struct named "
        "through its module ('x569r_mod.S')");
}

/* --- layouts the VM would mis-read: a native compile error (#569 S3) --- */

/* Case @p name's emitted C must FAIL to compile, its compiler output naming
 * the `_Static_assert` text @p want -- and @p forbid (when non-NULL) must NOT
 * appear, so each pin proves ITS assert fired, not merely some assert. */
static void
assert_layout_refused(const char *name, const char *want, const char *forbid)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    static char out[16384];
    codegen_compile_expect_fail(loaded.merged, DRIVER, out, sizeof out);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, want), out);
    if (forbid != NULL) {
        TEST_ASSERT_NULL_MESSAGE(strstr(out, forbid), out);
    }
}

/* D2 (gitea #628), DEC-569-6 (a): a by-value return modelled by a prefix is
 * illegal. Native compiled it and read the real struct (4041); the VM half is
 * a SIGSEGV inside the callee (libffi never passes the sret pointer for the
 * smaller modelled struct) and is never run here. Now the sizeof assert. */
static void
test_extern_layout_d2_prefix_ret(void)
{
    assert_layout_refused(
        "extern_layout_d2_prefix_ret",
        "@extern struct Big3 is returned by value, so its fields must be EVERY "
        "C member: they model 16 bytes and the C struct size differs (a "
        "prefix is legal by pointer only)",
        "the C member is not");
}

/* D4 (gitea #630): native marshalled by member NAME (30102), the VM by OFFSET
 * (30201). Now the offsetof assert natively; the VM-only answer is the
 * documented-contract residue, pinned so a change to it is seen. */
static void
test_extern_layout_d4_field_order(void)
{
    assert_layout_refused("extern_layout_d4_field_order",
                          "@extern struct MixRev, field b: the C member is "
                          "not at the modelled offset 0 -- declare the "
                          "leading C members, in order",
                          NULL);
    EXTERN_ABI_NEED_FFI();
    assert_case_vm_int("extern_layout_d4_field_order", 30201);
}

/* The member-WIDTH assert alone: `h: i16` over an int32_t at the right
 * offset. */
static void
test_extern_layout_member_width(void)
{
    assert_layout_refused("extern_layout_member_width",
                          "@extern struct WH16, field h: the C member is not "
                          "2 bytes (i16) -- declare its C width",
                          "modelled offset");
}

/* The member-CLASS assert alone: `h: f32` over an int32_t, same offset and
 * size. */
static void
test_extern_layout_member_class(void)
{
    assert_layout_refused("extern_layout_member_class",
                          "@extern struct WHF, field h: the C member is not "
                          "a floating type (f32)",
                          "bytes (");
}

/* --- handle VIEWS get the same asserts (gitea #648) --- */

static void
test_extern_layout_view_offset(void)
{
    assert_layout_refused("extern_layout_view_offset",
                          "@extern view VOff, field u: the C member is not at "
                          "the modelled offset 0 -- declare the leading C "
                          "members, in order",
                          "bytes (");
}

static void
test_extern_layout_view_width(void)
{
    assert_layout_refused("extern_layout_view_width",
                          "@extern view VWid, field s: the C member is not 2 "
                          "bytes (i16) -- declare its C width",
                          "modelled offset");
}

static void
test_extern_layout_view_class(void)
{
    assert_layout_refused("extern_layout_view_class",
                          "@extern view VCls, field f: the C member is not an "
                          "integer type (u32)",
                          "bytes (");
}

static void
test_extern_layout_view_str_class(void)
{
    assert_layout_refused("extern_layout_view_str_class",
                          "@extern view VStr, field x: the C member is not a "
                          "char / void pointer (str)",
                          "bytes (");
}

/* --- the run is not vacuous (gitea #650) -------------------------------- */

/* FIRST: the fixture library resolves by its bare soname from THIS process,
 * the way the VM half's dlopen will look for it. Under ASan, libasan
 * intercepts dlopen, so glibc consults libasan's RUNPATH rather than this
 * binary's: a by-hand run of the instrumented binary needs the ctest case's
 * LD_LIBRARY_PATH prepend (tests/unit/CMakeLists.txt). Without it every VM
 * half used to report only an EMPTY output ("Was ''") -- a failure, but one
 * that read like a marshalling bug; this names the cause. */
static void
test_extern_abi_fixture_loadable(void)
{
    void *h = dlopen("libvelo_extern_probe.so", RTLD_NOW | RTLD_LOCAL);
    const char *why = h == NULL ? dlerror() : NULL;
    char msg[512];
    snprintf(msg, sizeof msg,
             "the fixture library does not load by bare soname (%s); under "
             "ASan run with LD_LIBRARY_PATH=<build>/tests/fixtures/extern_abi",
             why != NULL ? why : "?");
    TEST_ASSERT_NOT_NULL_MESSAGE(h, msg);
    TEST_ASSERT_EQUAL_INT(0, dlclose(h));
}

/* LAST: every agreement case ran to its end (EXTERN_ABI_AGREEMENT_CASES).
 * Meaningful only when this process ran the whole list: a VELO_CG_SHARD
 * run (not used for this binary) splits it on purpose. */
static void
test_extern_abi_all_agreements_ran(void)
{
    EXTERN_ABI_NEED_FFI();
    if (g_cg_shard_n != 1) {
        TEST_IGNORE_MESSAGE("sharded run: the count covers the whole list");
    }
    TEST_ASSERT_EQUAL_UINT_MESSAGE(EXTERN_ABI_AGREEMENT_CASES, g_abi_agreed,
                                   "an extern_abi agreement case did not run "
                                   "to its end");
}

#endif /* !_WIN32 */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if !defined(_WIN32)
    RUN_TEST(test_extern_abi_fixture_loadable);
    RUN_TEST(test_extern_abi_int_args);
    RUN_TEST(test_extern_abi_int_returns);
    RUN_TEST(test_extern_abi_floats);
    RUN_TEST(test_extern_abi_bool_str);
    RUN_TEST(test_extern_abi_out_i32);
    RUN_TEST(test_extern_abi_out_uniform);
    RUN_TEST(test_extern_abi_out_str);
    RUN_TEST(test_extern_abi_array_ptr);
    RUN_TEST(test_extern_abi_array_ptr_arena);
    RUN_TEST(test_extern_abi_out_two_uncalled);
    RUN_TEST(test_extern_abi_handles);
    RUN_TEST(test_extern_abi_handle_chan_elem);
    RUN_TEST(test_extern_abi_handle_slot_list);
    RUN_TEST(test_extern_abi_handle_slot_struct);
    RUN_TEST(test_extern_abi_handle_slot_chan);
    RUN_TEST(test_extern_abi_handle_gen);
    RUN_TEST(test_extern_abi_handle_slot_errunion);
    RUN_TEST(test_extern_abi_handle_slot_derive_eq);
    RUN_TEST(test_extern_abi_bytes);
    RUN_TEST(test_extern_abi_struct_widths);
    RUN_TEST(test_extern_abi_view_widths);
    RUN_TEST(test_extern_abi_struct_ptr_and_ret);
    RUN_TEST(test_extern_abi_long);
    RUN_TEST(test_extern_abi_long_view);
    RUN_TEST(test_extern_abi_arg_order);
    RUN_TEST(test_extern_abi_arg_order_shapes);
    RUN_TEST(test_extern_abi_arg_order_native);
    RUN_TEST(test_extern_abi_const_narrow);
    RUN_TEST(test_extern_abi_struct_ptr_prefix);
    RUN_TEST(test_extern_abi_two_carried_roots);
    RUN_TEST(test_extern_abi_struct_same_name_two_modules);
    RUN_TEST(test_extern_abi_struct_aliased_import);
    RUN_TEST(test_extern_struct_dotted_refused);
    RUN_TEST(test_extern_abi_dotted_handle_beside_local_struct);
    RUN_TEST(test_extern_layout_d2_prefix_ret);
    RUN_TEST(test_extern_layout_d4_field_order);
    RUN_TEST(test_extern_layout_member_width);
    RUN_TEST(test_extern_layout_member_class);
    RUN_TEST(test_extern_layout_view_offset);
    RUN_TEST(test_extern_layout_view_width);
    RUN_TEST(test_extern_layout_view_class);
    RUN_TEST(test_extern_layout_view_str_class);
    RUN_TEST(test_extern_abi_all_agreements_ran);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
