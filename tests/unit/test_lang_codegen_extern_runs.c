/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_extern_runs.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * @extern programs compiled and run end to end (native and VM, with a C
 * fixture built beside the generated C) and the VM coroutine fixtures.
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <unistd.h> /* mkdtemp/unlink */
#endif

#include "velo/chan.h" /* velo_chan (vm coroutine fixture) */
#include "velo/lang/codegen.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/macros.h"    /* VELO_CONTAINER_OF (vm coroutine fixture) */
#include "velo/module.h"    /* VELO_MODULE (vm coroutine fixture) */
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */
#include "velo/task.h"      /* velo_task_header (vm coroutine fixture) */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

#if VELO_CG_RUNS

#if !defined(_WIN32) /* a C fixture built with a POSIX compiler line */
/* The C backend LOWERS an `@extern` program: it emits `#include "<header>"`,
 * spells the opaque handle as its C `name=` type (no struct typedef), and
 * lowers an extern call to a direct C-symbol call with only the user arguments.
 * Pinned end to end: a tiny C fixture provides the handle type + two functions;
 * the generated C is compiled and linked against it and RUN, and must print the
 * area 6*7 = 42. (No VM oracle — the VM does not run extern until Slice 4.) */
void
test_codegen_extern_runs(void)
{
    /* A tiny C fixture (an opaque handle + two functions) in a temp dir. */
    char dir[] = "/tmp/velo_extern_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/fix.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/fix.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#include <stdint.h>\n"
          "typedef struct velo_test_meta *MetaHandle;\n"
          "MetaHandle make_meta(int64_t w, int64_t h);\n"
          "int64_t meta_area(MetaHandle m);\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"fix.h\"\n"
          "#include <stdlib.h>\n"
          "struct velo_test_meta {\n"
          "    int64_t w;\n"
          "    int64_t h;\n"
          "};\n"
          "MetaHandle make_meta(int64_t w, int64_t h) {\n"
          "    struct velo_test_meta *m = malloc(sizeof *m);\n"
          "    m->w = w;\n"
          "    m->h = h;\n"
          "    return m;\n"
          "}\n"
          /* meta_area CONSUMES the handle: the velo program has no way to
           * free C-fixture memory, and the emitted program links ASan (the
           * VELO_CG_SAN splice), so a leaked handle fails the case. */
          "int64_t meta_area(MetaHandle m) {\n"
          "    int64_t a = m->w * m->h;\n"
          "    free(m);\n"
          "    return a;\n"
          "}\n",
          ff);
    fclose(ff);

    const char *src =
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"fix.h\", name=\"MetaHandle\"]\n"
        "struct Meta\n"
        "@extern[header=\"fix.h\", name=\"make_meta\", lib=\"x\"]\n"
        "task make_meta(w: int, h: int) -> Meta\n"
        "@extern[header=\"fix.h\", name=\"meta_area\", lib=\"x\"]\n"
        "task meta_area(m: Meta) -> int\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    m: Meta = make_meta(6, 7)\n"
        "    return meta_area(m)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgext_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, crc,
                                  "generated extern C failed to compile/link");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    /* main returns meta_area(make_meta(6, 7)) = 42; the driver marks an int
     * result as "I <n>". */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 42"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The TEETH for the emitted handle-pointer guard: an opaque `@extern` handle
 * whose `name=` is a complete NON-pointer type must fail to compile, and must
 * do so at a place that NAMES the handle.
 *
 * `-Werror=int-conversion` is NAMED because that is the class the teeth
 * actually rest on: `-pedantic-errors` does not promote it, so on gcc <= 13 /
 * clang <= 14 the compile would exit 0 and this case would report an emitter
 * defect that does not exist — the same discipline as the pointer-sign case
 * below. It rides ON TOP of cg_cflags() (the shared file, which this harness
 * reads since H1) rather than instead of it: `-Werror` already makes the class
 * fatal today, so the named flag's remaining job is to survive a future
 * DEMOTION of it in that file — the one edit that could silently un-tooth this
 * case. Naming one class is not a second copy of the file; transcribing the
 * set would be, which is what its header warns against.
 *
 * `int64_t` is the case worth a test rather than an argument: it is the one
 * that used to compile CLEAN. velo hands a handle to libffi as a pointer, so
 * the VM and the emitted C disagree about what crossed the boundary, and the
 * only thing that caught it on x86-64 was that both happen to travel in the
 * same return register. MEASURED with the guard stripped from this exact
 * emission: `cc -std=c11 -pedantic-errors -Wall -Wextra` exits 0.
 *
 * Asserts the guard's own function name is in the compiler's output, not merely
 * that the compile failed — the wrapper below it fails too on a handle that is
 * an INCOMPLETE type, and a test satisfied by that failure would pass with the
 * guard deleted. */
void
test_codegen_extern_handle_nonpointer_rejected(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"<stdint.h>\", name=\"int64_t\"]\n"
                      "struct Tok\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cghandle_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    /* The EMITTER accepts it: velo cannot know what a C type name means, which
     * is exactly why the check is emitted rather than made a decline. */
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        (void)unlink(cpath);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fclose(cf);

    char cmd[1024];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -Werror=int-conversion "
                        "-I \"%s\" -c -o /dev/null \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), VELO_CG_INCLUDE, cpath);
    CG_CMD_FITS(cmdn, cmd);
    FILE *p = cg_popen(cmd);
    TEST_ASSERT_NOT_NULL(p);
    char out[2048] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    int st = pclose(p);
    (void)unlink(cpath);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    TEST_ASSERT_NOT_EQUAL_MESSAGE(
        0, st, "a non-pointer '@extern' handle compiled clean");
    /* gcc names the enclosing function; clang quotes the check's line. */
    TEST_ASSERT_TRUE_MESSAGE(strstr(out, "velo_cghandle_ptr_Tok") != NULL ||
                                 strstr(out, "velo__p = velo__h") != NULL,
                             out);
}
#endif /* !_WIN32 */

/* The handle's type guard is a C99 `inline` definition, never `static`: an
 * uncalled static function (even `static inline`) fails clang
 * -Wunused-function in every unit that binds a handle. */
void
test_codegen_extern_handle_pin_is_no_function(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"<stdio.h>\", name=\"FILE *\"]\n"
                      "struct Tok\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "\ninline void\nvelo_cghandle_ptr_Tok(FILE * velo__h);"),
        buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "static inline void\nvelo_cghandle"),
                             buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "static void\nvelo_cghandle"), buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A coroutine @extern spawn terminates its `str` argument with the CHECKED
 * copy and skips the spawn when the copy ran out of arena: the module is
 * never handed an empty string it would act on. The OOM has no VM twin, so
 * the pin reads the emitted spawn. */
void
test_codegen_coroutine_spawn_str_arg_is_checked(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[module=\"m\", name=\"w\", coroutine=True]\n"
                      "task w(name: str) -> None\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    with Domain() as g:\n"
                      "        spawn w(\"x\") inside g\n"
                      "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag), diag.msg);
    velo_close_memstream(mem, &buf, &len);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "VELO_MODULE_ARG_STR, (int64_t)(intptr_t)"
                    "velo_cgstr_cstr_checked(velo__arena, "),
        buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "if (*velo__err != VELO_SUCCESS || velo_module_spawn_v("),
        buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

#if !defined(_WIN32) /* a C fixture built with a POSIX compiler line */
/* TWO outs in ONE call, which no portable libc symbol provides — so a fixture
 * does. This is the >=2 path through both multi-value assemblies (native's
 * `velo__t.velo__pN` fill and the VM's `vals[]`), and through both two-cursor
 * walks with `nouts > 1`; every other pin has exactly one out per call, where
 * a cursor that never advances twice looks identical to a correct one.
 *
 * `split3` writes two outs of DIFFERENT types (an int32 and a pointer) so the
 * derived tuple is heterogeneous and lowers as CT_TUPLE — a homogeneous one
 * declines natively by design, which is itself why this shape needed a fixture
 * rather than `sincos`.
 *
 * BOTH backends run it, from ONE source: the fixture is built twice, as an
 * object the generated C links against and as a shared library the VM
 * `dlopen`s through `lib=`. The first version of this test asserted only the
 * native result while its comment claimed it covered the VM's `vals[]`
 * assembly too — and measured, capping that assembly at two values left the
 * entire suite green. A claim in a comment is still a claim. */
void
test_codegen_extern_two_outs(void)
{
    char dir[] = "/tmp/velo_twoout_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/two.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/two.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#ifndef TWO_H\n"
          "#define TWO_H\n"
          "#include <stdint.h>\n"
          /* A TYPEDEF, because `name=` is emitted verbatim as the C type —
           * a bare `struct pair` tag would emit `pair velo__c2`. */
          "typedef struct {\n"
          "    int64_t a;\n"
          "    int64_t b;\n"
          "} pair;\n"
          /* A native struct-ptr param sits BETWEEN the two outs: that is the
           * shape that exercises the VM's struct-ptr write-back cursor
           * (`int mine = ua++`), which maps a C parameter back to the velo
           * argument it came from. Measured: `int mine = i;` left every unit
           * and system test green before this. */
          "int64_t split3(int64_t n, int32_t *half, pair *p,\n"
          "              const char **tag);\n"
          "#endif\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"two.h\"\n"
          "int64_t split3(int64_t n, int32_t *half, pair *p,\n"
          "              const char **tag) {\n"
          "    *half = (int32_t)(n / 2);\n"
          "    *tag = \"ok\";\n"
          "    p->b = p->a * 2;\n" /* the callee WRITES the struct temp */
          "    return n + 1;\n"
          "}\n",
          ff);
    fclose(ff);

    /* The fixture ALSO as a shared library, so the VM half can dlopen it. */
    char sopath[160];
    snprintf(sopath, sizeof sopath, "%s/libtwoout.so", dir);
    char socmd[600];
    snprintf(socmd, sizeof socmd,
             "\"%s\" -shared -fPIC -I \"%s\" \"%s\" -o \"%s\" 2>&1", VELO_CC,
             dir, fixpath, sopath);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, cg_system(socmd),
                                  "two-out fixture .so failed to build");

    /* ONE source for both backends: `lib=` names the .so the VM opens, and the
     * C backend ignores lib= entirely (it emits a direct call and leaves the
     * symbol to the linker, which gets the object below). */
    char src[700];
    snprintf(
        src, sizeof src,
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"two.h\", name=\"const char *\"]\n"
        "struct Tag\n"
        "@extern[header=\"two.h\", name=\"pair\"]\n"
        "struct Pair:\n"
        "    \"\"\"a native struct, passed BY POINTER between two outs\"\"\"\n"
        "    a: i64\n"
        "    b: i64\n"
        "@extern[header=\"two.h\", name=\"split3\", lib=\"%s\"]\n"
        "task split3(n: int, half: Out[i32], p: Pair, tag: Out[Tag])"
        " -> i64\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut q: Pair = Pair(3, 0)\n"
        "    r, h, t = split3(10, q)\n"
        "    if t == None:\n"
        "        return -1\n"
        "    return int(r) + int(h) + q.b\n",
        sopath);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_twoout2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, crc,
                                  "two-out extern C failed to compile/link");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    /* split3(10, {a=3}) -> returns 11, writes half=5, a non-NULL tag, and
     * q.b = 6 through the struct pointer: 11 + 5 + 6. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 22"), out);

    /* …and the VM, through libffi, assembling the SAME three values. */
#if defined(VELO_LANG_HAVE_FFI)
    velo_scheduler_reset_ids();
    velo_lang_cell_t vmv = velo_lang_cell_none();
    velo_lang_eval_diag_t vmd = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(prog, "main", &vmv, NULL, &vmd),
        vmd.msg);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, vmv.tag);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(22, vmv.as.i,
                                    "the VM disagreed with native C");
#endif
    (void)unlink(sopath);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* T-CAP c (gitea #35, review Blocker): a native `@extern` struct parameter
 * placed AFTER a counted `List[u8]` array — the shape that crashed the VM's
 * writeback cursor (`extern_unmarshal`'s `int mine = ua++`, the same two-
 * cursor walk `test_codegen_extern_two_outs` right above already pins for
 * Out[T]/struct-ptr). VELO_EXTERN_ARRAY_LEN consumes no velo argument
 * (mirroring EMIT_ENV/out_mask), and the writeback loop originally advanced
 * `ua` for it anyway — so `p`'s struct-ptr writeback read `args[]` one past
 * the last real argument and dereferenced garbage. Reproduced under ASan
 * (SEGV inside extern_unmarshal) before the fix landed; this pin is the
 * teeth for it. */
void
test_codegen_extern_u8_array_then_struct(void)
{
    char dir[] = "/tmp/velo_u8thens_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/u8s.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/u8s.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#ifndef U8S_H\n"
          "#define U8S_H\n"
          "#include <stdint.h>\n"
          "typedef struct {\n"
          "    int64_t a;\n"
          "    int64_t b;\n"
          "} pair;\n"
          /* The counted array FIRST, the struct-ptr param AFTER it — the
           * exact position the writeback cursor got wrong. */
          "int64_t u8sum(const uint8_t *d, uint64_t n, pair *p);\n"
          "#endif\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"u8s.h\"\n"
          "int64_t u8sum(const uint8_t *d, uint64_t n, pair *p) {\n"
          "    int64_t sum = 0;\n"
          "    for (uint64_t i = 0; i < n; i++) {\n"
          "        sum += d[i];\n"
          "    }\n"
          "    p->b = p->a * 2;\n" /* the callee WRITES the struct temp */
          "    return sum;\n"
          "}\n",
          ff);
    fclose(ff);

    /* The fixture ALSO as a shared library, so the VM half can dlopen it. */
    char sopath[160];
    snprintf(sopath, sizeof sopath, "%s/libu8s.so", dir);
    char socmd[600];
    snprintf(socmd, sizeof socmd,
             "\"%s\" -shared -fPIC -I \"%s\" \"%s\" -o \"%s\" 2>&1", VELO_CC,
             dir, fixpath, sopath);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, cg_system(socmd),
                                  "u8-array-then-struct fixture .so failed "
                                  "to build");

    char src[700];
    snprintf(src, sizeof src,
             "\"\"\"m\"\"\"\n"
             "@extern[header=\"u8s.h\", name=\"pair\"]\n"
             "struct Pair:\n"
             "    \"\"\"a native struct, passed BY POINTER AFTER the "
             "counted array\"\"\"\n"
             "    a: i64\n"
             "    b: i64\n"
             "@extern[header=\"u8s.h\", name=\"u8sum\", lib=\"%s\", "
             "array_len=\"n\"]\n"
             "task u8sum(d: List[u8], p: Pair) -> i64\n"
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    mut q: Pair = Pair(3, 0)\n"
             "    r: int = int(u8sum([1, 2, 3, 4], q))\n"
             "    return r + int(q.b)\n",
             sopath);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_u8thens2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, crc, "u8-array-then-struct extern C failed to compile/link");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    /* u8sum([1,2,3,4], {a=3}) -> sum 10, writes q.b = 6 through the struct
     * pointer AFTER the counted array: 10 + 6 = 16. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 16"), out);

    /* …and the VM, through libffi: the SAME writeback cursor this pin
     * exists for. Before the fix, this segfaulted inside
     * extern_unmarshal (args[] read one past argc); now it agrees. */
#if defined(VELO_LANG_HAVE_FFI)
    velo_scheduler_reset_ids();
    velo_lang_cell_t vmv = velo_lang_cell_none();
    velo_lang_eval_diag_t vmd = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(prog, "main", &vmv, NULL, &vmd),
        vmd.msg);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, vmv.tag);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(16, vmv.as.i,
                                    "the VM disagreed with native C");
#endif
    (void)unlink(sopath);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The C backend lowers a native `@extern` struct passed BY POINTER through a
 * marshalling wrapper: velo constructs a zeroed struct, the wrapper packs its
 * fields into a header-typed C temp, calls the real symbol with `&temp`, and
 * copies the callee's writes back. The generated C is compiled against a real
 * fixture whose `populate(ImageInfo *)` fills the struct; main returns
 * width + height = 3000. */
void
test_codegen_extern_struct_ptr(void)
{
    char dir[] = "/tmp/velo_cgsp_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/img.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/img.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#include <stdint.h>\n"
          "typedef struct {\n"
          "    uint32_t width;\n"
          "    uint32_t height;\n"
          "    float scale;\n"
          "} ImageInfo;\n"
          "void populate(ImageInfo *info);\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"img.h\"\n"
          "void populate(ImageInfo *info) {\n"
          "    info->width = 1920;\n"
          "    info->height = 1080;\n"
          "    info->scale = 2;\n"
          "}\n",
          ff);
    fclose(ff);

    const char *src =
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"img.h\", name=\"ImageInfo\"]\n"
        "struct ImageInfo:\n"
        "    width: u32\n    height: u32\n    scale: f32\n"
        "@extern[header=\"img.h\", name=\"populate\", lib=\"x\"]\n"
        "task populate(info: ImageInfo) -> None\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut info: ImageInfo = ImageInfo(0, 0, 0.0)\n"
        "    populate(info)\n"
        "    return info.width + info.height\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgsp2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, crc,
                                  "generated struct-ptr C failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 3000"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The C backend lowers a native `@extern` struct RETURNED BY VALUE through the
 * wrapper: the C symbol returns the header struct by value, and the wrapper
 * rebuilds it as a velo struct field by field via its arena constructor. The
 * generated C is compiled against a fixture whose `make_box(i32,i32)` returns a
 * Box; main reads back w + h = 3 + 4 = 7. */
void
test_codegen_extern_struct_return_runs(void)
{
    char dir[] = "/tmp/velo_cgsr_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/img.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/img.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#ifndef IMG_H\n"
          "#define IMG_H\n"
          "#include <stdint.h>\n"
          "typedef struct {\n"
          "    uint32_t w;\n"
          "    uint32_t h;\n"
          "} Box;\n"
          "Box make_box(int32_t w, int32_t h);\n"
          "#endif\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"img.h\"\n"
          "Box make_box(int32_t w, int32_t h) {\n"
          "    Box b;\n"
          "    b.w = (uint32_t)w;\n"
          "    b.h = (uint32_t)h;\n"
          "    return b;\n"
          "}\n",
          ff);
    fclose(ff);

    const char *src =
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"img.h\", name=\"Box\"]\n"
        "struct Box:\n    w: u32\n    h: u32\n"
        "@extern[header=\"img.h\", name=\"make_box\", lib=\"x\"]\n"
        "task make_box(w: i32, h: i32) -> Box\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    b: Box = make_box(3, 4)\n"
        "    return b.w + b.h\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgsr2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, crc, "generated struct-return C failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 7"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The riskiest wrapper shape, pinned end to end: a MIXED param list (velo int
 * scalar, native struct BY POINTER, opaque handle) and a NON-void fixed-width
 * return. Exercises every cast direction the single struct_ptr fixture cannot:
 * scalar/handle pass-through, i32 return widened to velo int64, and copy-back
 * alongside a value return. `combine(100, box, tag)` returns
 * 100 + 10 + 20 + 5 = 135 and writes box.w=10; main returns 135 + 10 = 145. */
void
test_codegen_extern_mixed(void)
{
    char dir[] = "/tmp/velo_cgmix_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/mix.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/mix.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#include <stdint.h>\n"
          "typedef struct {\n"
          "    uint32_t w;\n"
          "    uint32_t h;\n"
          "} Box;\n"
          "typedef struct Tag *TagH;\n"
          "TagH make_tag(int32_t seed);\n"
          "int32_t combine(int64_t base, Box *b, TagH t);\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"mix.h\"\n"
          "struct Tag {\n"
          "    int32_t v;\n"
          "};\n"
          "static struct Tag g_tag;\n"
          "TagH make_tag(int32_t seed) {\n"
          "    g_tag.v = seed;\n"
          "    return &g_tag;\n"
          "}\n"
          "int32_t combine(int64_t base, Box *b, TagH t) {\n"
          "    b->w = 10;\n"
          "    b->h = 20;\n"
          "    return (int32_t)(base + b->w + b->h + t->v);\n"
          "}\n",
          ff);
    fclose(ff);

    const char *src =
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"mix.h\", name=\"TagH\"]\n"
        "struct Tag\n"
        "@extern[header=\"mix.h\", name=\"Box\"]\n"
        "struct Box:\n"
        "    w: u32\n    h: u32\n"
        "@extern[header=\"mix.h\", name=\"make_tag\", lib=\"x\"]\n"
        "task make_tag(seed: i32) -> Tag\n"
        "@extern[header=\"mix.h\", name=\"combine\", lib=\"x\"]\n"
        "task combine(base: int, b: Box, t: Tag) -> i32\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut box: Box = Box(0, 0)\n"
        "    t: Tag = make_tag(5)\n"
        "    r: int = combine(100, box, t)\n"
        "    return r + box.w\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgmix2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, crc,
                                  "generated mixed-extern C failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 145"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Pins the DIVERGENT-header branch: a native `@extern` struct whose header
 * (box.h) differs from the consuming fn's header (api.h). Both headers are
 * self-contained + include-guarded (the required `@extern` header contract,
 * since the generated C's includes are clang-format-sorted, not
 * order-preserved) — api.h includes box.h. The backend emits BOTH `#include
 * "box.h"` and
 * `#include "api.h"`; the guards make the resulting double-inclusion of box.h
 * safe, and the wrapper's `Box velo__c0;` sees the full definition. A
 * regression that emitted a bare struct type with no available definition, or
 * that broke the dedup so a header double-defined an unguarded type, would fail
 * to compile. */
void
test_codegen_extern_divergent_header(void)
{
    char dir[] = "/tmp/velo_cgdh_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char boxpath[128];
    char apipath[128];
    char fixpath[128];
    snprintf(boxpath, sizeof boxpath, "%s/box.h", dir);
    snprintf(apipath, sizeof apipath, "%s/api.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/api.c", dir);
    FILE *bf = fopen(boxpath, "w");
    TEST_ASSERT_NOT_NULL(bf);
    fputs("#ifndef BOX_H\n"
          "#define BOX_H\n"
          "#include <stdint.h>\n"
          "typedef struct {\n"
          "    uint32_t w;\n"
          "    uint32_t h;\n"
          "} Box;\n"
          "#endif\n",
          bf);
    fclose(bf);
    FILE *af = fopen(apipath, "w");
    TEST_ASSERT_NOT_NULL(af);
    fputs("#ifndef API_H\n"
          "#define API_H\n"
          "#include \"box.h\"\n"
          "void fill(Box *b);\n"
          "#endif\n",
          af);
    fclose(af);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"box.h\"\n"
          "#include \"api.h\"\n"
          "void fill(Box *b) {\n"
          "    b->w = 7;\n"
          "    b->h = 8;\n"
          "}\n",
          ff);
    fclose(ff);

    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"box.h\", name=\"Box\"]\n"
                      "struct Box:\n"
                      "    w: u32\n    h: u32\n"
                      "@extern[header=\"api.h\", name=\"fill\", lib=\"x\"]\n"
                      "task fill(b: Box) -> None\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut b: Box = Box(0, 0)\n"
                      "    fill(b)\n"
                      "    return b.w + b.h\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgdh2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, crc, "generated divergent-header C failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 15"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(boxpath);
    (void)unlink(apipath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
#endif /* !_WIN32 */

#ifdef VELO_LANG_HAVE_FFI
/* Lex + parse + run @p src on the VM; assert it succeeds with an int result and
 * return that int. */
static int64_t
vm_extern_run_int(const char *src)
{
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_run_vm(prog, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    return v.as.i;
}

#if !defined(_WIN32) /* a C fixture built with a POSIX compiler line */
/* The definitive Slice-4 pin: the bytecode VM RUNS an `@extern` program by
 * calling the C symbol through libffi — restoring parity (the C backend already
 * lowers one). A tiny fixture is compiled to a real shared library; the velo
 * program's lib= points at it; the VM dlopens it, marshals the args, and
 * ffi_calls. Three programs, each yielding 42, cover the paths that touch an
 * opaque handle differently: a plain local (the base call), storing a handle
 * into a struct field (the copy-on-write privatise path), and a spawned child
 * returning a handle (the cross-task-boundary deep-copy path). The last two are
 * where a handle — statically a struct, at runtime a bare foreign pointer —
 * must NOT be walked as a velo_lang_struct. */
void
test_vm_extern_runs(void)
{
    char dir[] = "/tmp/velo_vmext_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char srcpath[128];
    char sopath[128];
    snprintf(srcpath, sizeof srcpath, "%s/fix.c", dir);
    snprintf(sopath, sizeof sopath, "%s/libfix.so", dir);
    FILE *ff = fopen(srcpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include <stdint.h>\n"
          "#include <string.h>\n"
          "struct velo_test_meta {\n"
          "    int64_t w;\n"
          "    int64_t h;\n"
          "};\n"
          /* Handles come from a static pool, not malloc: program (2) below
           * DROPS a handle (overwritten before meta_area sees it), so no
           * consume-side free can balance a heap allocation, and the test
           * binary runs under the ASan tier. What the programs exercise is
           * only that a handle is a foreign POINTER velo must not walk —
           * a pool pointer is exactly as foreign. The `% 8` is safe because
           * the three programs make FOUR make_meta calls total with at most
           * TWO live at once; a future program that loops make_meta past 8
           * would silently alias a live handle — count before reusing. */
          "static struct velo_test_meta pool[8];\n"
          "static unsigned pool_next;\n"
          "void *make_meta(int64_t w, int64_t h) {\n"
          "    struct velo_test_meta *m = &pool[pool_next++ % 8];\n"
          "    m->w = w;\n"
          "    m->h = h;\n"
          "    return m;\n"
          "}\n"
          "int64_t meta_area(void *p) {\n"
          "    struct velo_test_meta *m = p;\n"
          "    return m->w * m->h;\n"
          "}\n"
          "int32_t addw(int32_t a, uint16_t b) { return a + b; }\n"
          "struct velo_wh {\n"
          "    uint32_t w;\n"
          "    uint32_t h;\n"
          "    float s;\n"
          "};\n"
          "void fill_wh(struct velo_wh *p) {\n"
          "    p->w = 1920;\n"
          "    p->h = 1080;\n"
          "    p->s = 2;\n"
          "}\n"
          "struct velo_wh make_wh(uint32_t w, uint32_t h, float s) {\n"
          "    struct velo_wh r;\n"
          "    r.w = w;\n"
          "    r.h = h;\n"
          "    r.s = s;\n"
          "    return r;\n"
          "}\n"
          "int64_t slen(const char *s) { return (int64_t)strlen(s); }\n"
          "const char *tag(void) { return \"velo\"; }\n",
          ff);
    fclose(ff);
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "\"%s\" -shared -fPIC \"%s\" -o \"%s\" 2>&1",
             VELO_CC, srcpath, sopath);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, cg_system(cmd),
                                  "fixture .so failed to build");

    /* The shared extern preamble: a handle type + two functions over it. */
    char pre[640];
    snprintf(pre, sizeof pre,
             "\"\"\"m\"\"\"\n"
             "@extern[header=\"fix.h\", name=\"make_meta\", lib=\"%s\"]\n"
             "task make_meta(w: int, h: int) -> Meta\n"
             "@extern[header=\"fix.h\", name=\"C_H\"]\n"
             "struct Meta\n"
             "@extern[header=\"fix.h\", name=\"meta_area\", lib=\"%s\"]\n"
             "task meta_area(m: Meta) -> int\n",
             sopath, sopath);

    char src[1536];
    /* (1) Base call: a plain local, consumed immediately. */
    snprintf(src, sizeof src, "%s%s", pre,
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    m: Meta = make_meta(6, 7)\n"
             "    return meta_area(m)\n");
    TEST_ASSERT_EQUAL_INT64(42, vm_extern_run_int(src));

    /* (2) Copy-on-write: store a handle into a mutable struct's field (the
     * privatise path — a handle must not be walked as a velo_lang_struct). */
    snprintf(src, sizeof src, "%sstruct Box:\n    m: Meta\n%s", pre,
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    mut b: Box = Box(make_meta(2, 3))\n"
             "    b.m = make_meta(6, 7)\n"
             "    return meta_area(b.m)\n");
    TEST_ASSERT_EQUAL_INT64(42, vm_extern_run_int(src));

    /* (3) Deep copy across a task boundary: a spawned child returns a handle,
     * which the parent's `await` deep-copies. */
    snprintf(src, sizeof src, "%s%s", pre,
             "task producer() -> Meta:\n"
             "    \"\"\"p\"\"\"\n"
             "    return make_meta(6, 7)\n"
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    with Domain() as dom:\n"
             "        a = spawn producer() inside dom\n"
             "        h: Meta = await a\n"
             "    return meta_area(h)\n");
    TEST_ASSERT_EQUAL_INT64(42, vm_extern_run_int(src));

    /* (4) Fixed-width boundary types: a velo int narrows to i32/u16 across the
     * call and the i32 result widens back — addw(40, 2) = 42. */
    snprintf(src, sizeof src,
             "\"\"\"m\"\"\"\n"
             "@extern[header=\"fix.h\", name=\"addw\", lib=\"%s\"]\n"
             "task addw(a: i32, b: u16) -> i32\n"
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    return addw(40, 2)\n",
             sopath);
    TEST_ASSERT_EQUAL_INT64(42, vm_extern_run_int(src));

    /* (5) By-pointer native struct: velo makes a zeroed struct, the callee
     * fills it through the pointer, and velo reads the fields back (the
     * fixed-width fields marshal to/from the C layout) — 1920 + 1080 = 3000. */
    snprintf(src, sizeof src,
             "\"\"\"m\"\"\"\n"
             "@extern[header=\"fix.h\", name=\"velo_wh\"]\n"
             "struct WH:\n    w: u32\n    h: u32\n    s: f32\n"
             "@extern[header=\"fix.h\", name=\"fill_wh\", lib=\"%s\"]\n"
             "task fill_wh(p: WH) -> None\n"
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    mut wh: WH = WH(0, 0, 0.0)\n"
             "    fill_wh(wh)\n"
             "    return wh.w + wh.h\n",
             sopath);
    TEST_ASSERT_EQUAL_INT64(3000, vm_extern_run_int(src));

    /* (6) str boundary: a str PARAM passes the velo string's bytes to C
     * (slen("hello") = 5), and a str RETURN copies the C string into a pooled
     * velo string (`tag()` -> "velo", len 4) — 5 + 4 = 9. */
    snprintf(src, sizeof src,
             "\"\"\"m\"\"\"\n"
             "@extern[header=\"fix.h\", name=\"slen\", lib=\"%s\"]\n"
             "task slen(s: str) -> int\n"
             "@extern[header=\"fix.h\", name=\"tag\", lib=\"%s\"]\n"
             "task tag() -> str\n"
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    n: int = slen(\"hello\")\n"
             "    t: str = tag()\n"
             "    return n + len(t)\n",
             sopath, sopath);
    TEST_ASSERT_EQUAL_INT64(9, vm_extern_run_int(src));

    /* (7) By-VALUE native struct RETURN: the callee returns a velo_wh by value
     * (libffi FFI_TYPE_STRUCT), which velo unpacks into a fresh struct and
     * reads back — make_wh(1920, 1080, 2.0) -> w + h = 3000. The float field
     * round-trips through the C layout even though the ints are what's read. */
    snprintf(src, sizeof src,
             "\"\"\"m\"\"\"\n"
             "@extern[header=\"fix.h\", name=\"velo_wh\"]\n"
             "struct WH:\n    w: u32\n    h: u32\n    s: f32\n"
             "@extern[header=\"fix.h\", name=\"make_wh\", lib=\"%s\"]\n"
             "task make_wh(w: u32, h: u32, s: f32) -> WH\n"
             "task main() -> int:\n"
             "    \"\"\"d\"\"\"\n"
             "    wh: WH = make_wh(1920, 1080, 2.0)\n"
             "    return wh.w + wh.h\n",
             sopath);
    TEST_ASSERT_EQUAL_INT64(3000, vm_extern_run_int(src));

    (void)unlink(srcpath);
    (void)unlink(sopath);
    (void)rmdir(dir);
}
#endif /* !_WIN32 */

/* A LOGICAL lib alias, resolved against a real system library rather than a
 * fixture: lib="m" goes through the dynlib candidate list to whatever the
 * platform calls its math library, so a binding needs no libm.so.6 (a
 * glibc-only spelling — the unversioned libm.so is a linker script dlopen
 * rejects outright). sqrt(1764.0) is exactly 42.0.
 *
 * This is the resolution path the velo standard library binds C through, and it
 * gets its OWN test deliberately: it needs neither the fixture .so nor a C
 * compiler, so folding it in beside the fixture cases would let a missing cc —
 * or any earlier failed assert, since Unity abandons a test at the first —
 * silently suppress the only pin the alias has. */
void
test_vm_extern_lib_alias(void)
{
    TEST_ASSERT_EQUAL_INT64(
        42, vm_extern_run_int("\"\"\"m\"\"\"\n"
                              "@extern[header=\"math.h\", name=\"sqrt\", "
                              "lib=\"m\"]\n"
                              "task c_sqrt(x: float) -> float\n"
                              "task main() -> int:\n"
                              "    \"\"\"d\"\"\"\n"
                              "    return int(c_sqrt(1764.0))\n"));
}
#endif /* VELO_LANG_HAVE_FFI */

/* A fixture MODULE (linked into this test executable) with a typed "worker"
 * task, so the bytecode VM can spawn a coroutine `@extern` as a native module
 * task: worker receives a VELO_MODULE_ARG_CHAN + INT and sends the int on the
 * channel. Registered in test_vm_coroutine_spawn_runs. */
typedef struct {
    velo_task_header_t header;
    struct velo_chan *ch;
    int64_t n;
} vmco_worker_t;

static velo_task_status_t
vmco_worker_run(velo_task_header_t *self)
{
    vmco_worker_t *t = VELO_CONTAINER_OF(self, vmco_worker_t, header);
    VELO_TASK_INFO(0, 1, 0, "worker", "vm coroutine: sends on a channel");
    VELO_TASK_ENTRY_1(self, READY);
READY:
    velo_chan_send_raw(t->ch, t->n);
    return VELO_TASK_STATUS_SUCCESS;
terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

static velo_task_header_t *
vmco_make_worker(const velo_module_arg_t *argv, size_t argc)
{
    if (argc != 2 || argv[0].kind != VELO_MODULE_ARG_CHAN ||
        argv[1].kind != VELO_MODULE_ARG_INT) {
        return NULL;
    }
    vmco_worker_t *t = calloc(1, sizeof *t);
    if (t == NULL) {
        return NULL;
    }
    velo_task_header_init(&t->header, 'W', vmco_worker_run);
    t->ch = (struct velo_chan *)(intptr_t)argv[0].slot;
    t->n = argv[1].slot;
    return &t->header;
}

static const velo_module_task_argv_t vmco_tasks[] = {
    {"worker", vmco_make_worker},
};
VELO_MODULE(vmco, 0, 1, 0, "vmco", "vm coroutine test module",
            .argv_tasks = vmco_tasks, .argv_task_count = 1);

/* The bytecode VM spawns a coroutine `@extern` as a native module task
 * (VELO_OP_SPAWN_MODULE -> velo_module_spawn_v under the VM-task's nursery) —
 * the same native C `worker` and velo code rendezvous over one core velo_chan,
 * on the VM this time (parity with test_codegen_coroutine_spawn_runs). A velo
 * consumer recv-blocks; main awaits it -> 42. */
void
test_vm_coroutine_spawn_runs(void)
{
    velo_scheduler_reset_ids();
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vmco));
    /* `idle` is declared FIRST and never spawned, so `worker` is the
     * SECOND coroutine table entry: the spawn's index is the plan's
     * coro_index read through the resolved callee (gitea #657 item 3), and
     * a wrong one spawns vmco's nonexistent "idle" task -- a run error. */
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[module=\"vmco\", name=\"idle\", "
                      "coroutine=True]\n"
                      "task idle(n: int) -> None\n"
                      "@extern[module=\"vmco\", name=\"worker\", "
                      "coroutine=True]\n"
                      "task worker(ch: Chan[int], n: int) -> None\n"
                      "task consumer(ch: Chan[int], k: int) -> int:\n"
                      "    \"\"\"c\"\"\"\n"
                      "    total: int = 0\n"
                      "    i: int = 0\n"
                      "    while i < k:\n"
                      "        total += recv(ch)\n"
                      "        i += 1\n"
                      "    return total\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    ch: Chan[int] = Chan()\n"
                      "    with Domain() as g:\n"
                      "        c = spawn consumer(ch, 1) inside g\n"
                      "        spawn worker(ch, 42) inside g\n"
                      "        r: int = await c\n"
                      "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_run_vm(prog, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    velo_module_reset();
}

/* gitea #657 item 3 review: a coroutine `@extern` IMPORTED under an alias
 * (`from x657co_mod import worker as w`). The VM's former flat name scan
 * looked for a declaration named `w`, missed, and compiled the spawn as a
 * child spawn of a body-less task (a Debug kind-walk abort; native spawned
 * the module task). coro_lookup now resolves the target like any spawn
 * (fn_lookup) and reads the plan's coro_index. -> 42 */
void
test_vm_coroutine_spawn_aliased(void)
{
    velo_scheduler_reset_ids();
    TEST_ASSERT_EQUAL_INT(0, velo_module_register(&velo_module_vmco));
    static const char mod_path[] = "x657co_mod.velo";
    static const char mod_src[] =
        "\"\"\"The aliased coroutine fixture module (gitea #657).\"\"\"\n"
        "@extern[module=\"vmco\", name=\"worker\", coroutine=True]\n"
        "task worker(ch: Chan[int], n: int) -> None\n";
    FILE *mf = fopen(mod_path, "wb");
    TEST_ASSERT_NOT_NULL(mf);
    TEST_ASSERT_EQUAL_size_t(sizeof mod_src - 1,
                             fwrite(mod_src, 1, sizeof mod_src - 1, mf));
    TEST_ASSERT_EQUAL_INT(0, fclose(mf));
    const char *main_src = "\"\"\"m\"\"\"\n"
                           "from x657co_mod import worker as w\n"
                           "task consumer(ch: Chan[int]) -> int:\n"
                           "    \"\"\"c\"\"\"\n"
                           "    return recv(ch)\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    ch: Chan[int] = Chan()\n"
                           "    with Domain() as g:\n"
                           "        c = spawn consumer(ch) inside g\n"
                           "        spawn w(ch, 42) inside g\n"
                           "        r: int = await c\n"
                           "    return r\n";
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t lrc =
        velo_case_load_src(main_src, "vm_coro_aliased", &loaded, &diag);
    (void)remove(mod_path);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, lrc, diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag),
        diag.msg);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(42, v.as.i);
    velo_lang_loaded_free(&loaded);
    velo_module_reset();
}

#if !defined(_WIN32) /* a C fixture built with a POSIX compiler line */
/* End-to-end: the C backend lowers `spawn <coroutine>(ch, n) inside dom` to
 * velo_module_spawn_v with a VELO_MODULE_ARG_CHAN + VELO_MODULE_ARG_INT vector.
 * A fixture MODULE (registered via a constructor so the standard driver works)
 * provides the "worker" typed task: it receives the channel + int and sends the
 * int on the channel. A velo consumer recv-blocks and the Domain awaits it —
 * the native C task and velo code rendezvous over one core channel. Prints 42.
 */
void
test_codegen_coroutine_spawn_runs(void)
{
    char dir[] = "/tmp/velo_cgco_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char fixpath[128];
    snprintf(fixpath, sizeof fixpath, "%s/mod.c", dir);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include <stdint.h>\n"
          "#include <stdlib.h>\n"
          "#include <string.h>\n"
          "#include \"velo/chan.h\"\n"
          "#include \"velo/macros.h\"\n"
          "#include \"velo/module.h\"\n"
          "#include \"velo/task.h\"\n"
          "typedef struct {\n"
          "    velo_task_header_t header;\n"
          "    struct velo_chan *ch;\n"
          "    int64_t n;\n"
          "    double scale;\n"
          "} worker_task_t;\n"
          "static velo_task_status_t worker_run(velo_task_header_t *self) {\n"
          "    worker_task_t *t = VELO_CONTAINER_OF(self, worker_task_t, "
          "header);\n"
          "    VELO_TASK_INFO(0, 1, 0, \"worker\", \"sends on a channel\");\n"
          "    VELO_TASK_ENTRY_1(self, READY);\n"
          "READY:\n"
          "    velo_chan_send_raw(t->ch, (int64_t)((double)t->n * t->scale));\n"
          "    return VELO_TASK_STATUS_SUCCESS;\n"
          "terminate:\n"
          "    return VELO_TASK_STATUS_SUCCESS;\n"
          "}\n"
          "static velo_task_header_t *make_worker(const velo_module_arg_t "
          "*argv,\n"
          "                                       size_t argc) {\n"
          "    if (argc != 3 || argv[0].kind != VELO_MODULE_ARG_CHAN ||\n"
          "        argv[1].kind != VELO_MODULE_ARG_INT ||\n"
          "        argv[2].kind != VELO_MODULE_ARG_FLOAT)\n"
          "        return NULL;\n"
          "    worker_task_t *t = calloc(1, sizeof *t);\n"
          "    if (t == NULL) return NULL;\n"
          "    velo_task_header_init(&t->header, 'W', worker_run);\n"
          "    t->ch = (struct velo_chan *)(intptr_t)argv[0].slot;\n"
          "    t->n = argv[1].slot;\n"
          "    memcpy(&t->scale, &argv[2].slot, sizeof t->scale);\n"
          "    return &t->header;\n"
          "}\n"
          "static const velo_module_task_argv_t m_tasks[] = "
          "{{\"worker\", make_worker}};\n"
          "VELO_MODULE(m, 0, 1, 0, \"m\", \"coroutine test\",\n"
          "            .argv_tasks = m_tasks, .argv_task_count = 1);\n"
          "__attribute__((constructor)) static void velo_test_reg(void) {\n"
          "    velo_module_register(&velo_module_m);\n"
          "}\n",
          ff);
    fclose(ff);

    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[module=\"m\", name=\"worker\", coroutine=True]\n"
                      "task worker(ch: Chan[int], n: int, scale: float) -> "
                      "None\n"
                      "task consumer(ch: Chan[int], k: int) -> int:\n"
                      "    \"\"\"c\"\"\"\n"
                      "    total: int = 0\n"
                      "    i: int = 0\n"
                      "    while i < k:\n"
                      "        total += recv(ch)\n"
                      "        i += 1\n"
                      "    return total\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    ch: Chan[int] = Chan()\n"
                      "    with Domain() as g:\n"
                      "        c = spawn consumer(ch, 1) inside g\n"
                      "        spawn worker(ch, 21, 2.0) inside g\n"
                      "        r: int = await c\n"
                      "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgco2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" \"%s\" \"%s\" %s "
                        "-lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), VELO_CG_INCLUDE, cpath, fixpath,
                        VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, crc, "generated coroutine-spawn C failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 42"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The C backend marshals a `str` at the `@extern` boundary through the wrapper:
 * a str PARAM passes the velo string's bytes to the C symbol
 * (`velo__a0->velo__bytes`), and a str RETURN copies the C string into a fresh
 * arena velo_cgstr via velo_cg_extern_str (the wrapper taking the arena first).
 * Compiled + run against a fixture: slen("hello")=5, shout("hi")="HI" (len 2,
 * content verified by ==) -> 5 + 2 + 1 = 8. Parity with the VM path. */
void
test_codegen_extern_str_runs(void)
{
    char dir[] = "/tmp/velo_cgstr_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/s.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/s.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#ifndef S_H\n"
          "#define S_H\n"
          "#include <stdint.h>\n"
          "int64_t slen(const char *s);\n"
          "const char *shout(const char *s);\n"
          "const char *tag(void);\n"
          "#endif\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"s.h\"\n"
          "#include <ctype.h>\n"
          "#include <string.h>\n"
          "int64_t slen(const char *s) { return (int64_t)strlen(s); }\n"
          "static char g_buf[64];\n"
          "const char *shout(const char *s) {\n"
          "    size_t i = 0;\n"
          "    for (; s[i] && i < 63; i++)\n"
          "        g_buf[i] = (char)toupper((unsigned char)s[i]);\n"
          "    g_buf[i] = '\\0';\n"
          "    return g_buf;\n"
          "}\n"
          "const char *tag(void) { return \"z\"; }\n",
          ff);
    fclose(ff);

    /* `tag() -> str` pins the zero-user-arg str return: the wrapper's ONLY
     * parameter is the leading arena, exercising the no-trailing-comma path. */
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"s.h\", name=\"slen\", lib=\"x\"]\n"
                      "task slen(s: str) -> int\n"
                      "@extern[header=\"s.h\", name=\"shout\", lib=\"x\"]\n"
                      "task shout(s: str) -> str\n"
                      "@extern[header=\"s.h\", name=\"tag\", lib=\"x\"]\n"
                      "task tag() -> str\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    n: int = slen(\"hello\")\n"
                      "    t: str = shout(\"hi\")\n"
                      "    u: str = tag()\n"
                      "    same: int = 0\n"
                      "    if t == \"HI\":\n"
                      "        same = 1\n"
                      "    return n + len(t) + same + len(u)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgstr2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(0, crc,
                                  "generated str-extern C failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 9"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A `str` RETURN binds a C symbol whose string is not spelled `const char *`.
 *
 * C has more than one spelling for "a string" and the boundary type is velo's
 * `str` for all of them: sqlite3_column_text returns `const unsigned char *`,
 * which differs from `const char *` in SIGNEDNESS. The wrapper used to declare
 * its temp `const char *`, so binding one tripped -Wpointer-sign — a class
 * tools/codegen_parity.cflags demotes nowhere, therefore fatal for every
 * program in the parity corpus.
 *
 * Compiled with cg_cflags() — the shared file — PLUS `-Werror=pointer-sign`
 * NAMED. Both, not either: the shared set already makes the class fatal, and
 * naming it here is what keeps this case toothed if that file ever demotes it.
 * (Before H1 this site did not read the file at all, and the comment said so;
 * the flags now come from one place and the named class is the belt.)
 * MEASURED: with the wrapper temp back at `const char *`, this compile fails
 * on that flag.
 *
 * A signed/unsigned pair, so the ordinary `const char *` return stays pinned by
 * the same case: utext("hi") is 2 and stext() is "z" -> 3. */
void
test_codegen_extern_str_unsigned_runs(void)
{
    char dir[] = "/tmp/velo_cgustr_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/u.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/u.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#ifndef U_H\n"
          "#define U_H\n"
          "const unsigned char *utext(const char *s);\n"
          "const char *stext(void);\n"
          "#endif\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"u.h\"\n"
          "#include <string.h>\n"
          "static unsigned char g_u[64];\n"
          "const unsigned char *utext(const char *s) {\n"
          "    size_t n = strlen(s);\n"
          "    if (n > 63)\n"
          "        n = 63;\n"
          "    memcpy(g_u, s, n);\n"
          "    g_u[n] = 0;\n"
          "    return g_u;\n"
          "}\n"
          "const char *stext(void) { return \"z\"; }\n",
          ff);
    fclose(ff);

    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"u.h\", name=\"utext\", lib=\"x\"]\n"
                      "task utext(s: str) -> str\n"
                      "@extern[header=\"u.h\", name=\"stext\", lib=\"x\"]\n"
                      "task stext() -> str\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return len(utext(\"hi\")) + len(stext())\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgustr2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -Werror=pointer-sign "
                        "-I \"%s\" -I \"%s\" \"%s\" \"%s\" %s -lm "
                        "-lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, crc, "an unsigned-char str return failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 3"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The full `populate_info(...) -> str` sketch: ONE wrapper marshalling BOTH a
 * native struct BY POINTER and a str RETURN. velo makes a zeroed Box, the
 * wrapper packs it, the callee fills it (w=4, h=6) and returns a string, the
 * wrapper copies the string into the arena and unpacks the struct back:
 * 4 + 6 + len("box") = 13. Pins the arena-first + struct-temp + str-copy path
 * together. */
void
test_codegen_extern_struct_str_runs(void)
{
    char dir[] = "/tmp/velo_cgss_XXXXXX";
    TEST_ASSERT_NOT_NULL(mkdtemp(dir));
    char hpath[128];
    char fixpath[128];
    snprintf(hpath, sizeof hpath, "%s/img.h", dir);
    snprintf(fixpath, sizeof fixpath, "%s/img.c", dir);
    FILE *hf = fopen(hpath, "w");
    TEST_ASSERT_NOT_NULL(hf);
    fputs("#ifndef IMG_H\n"
          "#define IMG_H\n"
          "#include <stdint.h>\n"
          "typedef struct {\n"
          "    uint32_t w;\n"
          "    uint32_t h;\n"
          "} Box;\n"
          "const char *describe(Box *b);\n"
          "#endif\n",
          hf);
    fclose(hf);
    FILE *ff = fopen(fixpath, "w");
    TEST_ASSERT_NOT_NULL(ff);
    fputs("#include \"img.h\"\n"
          "const char *describe(Box *b) {\n"
          "    b->w = 4;\n"
          "    b->h = 6;\n"
          "    return \"box\";\n"
          "}\n",
          ff);
    fclose(ff);

    const char *src =
        "\"\"\"m\"\"\"\n"
        "@extern[header=\"img.h\", name=\"Box\"]\n"
        "struct Box:\n    w: u32\n    h: u32\n"
        "@extern[header=\"img.h\", name=\"describe\", lib=\"x\"]\n"
        "task describe(b: Box) -> str\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut b: Box = Box(0, 0)\n"
        "    d: str = describe(b)\n"
        "    return b.w + b.h + len(d)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    char cpath[] = "/tmp/velo_cgss2_XXXXXX.c";
    int fd = mkstemps(cpath, 2);
    TEST_ASSERT_TRUE(fd >= 0);
    FILE *cf = fdopen(fd, "w");
    TEST_ASSERT_NOT_NULL(cf);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog, cf, &diag);
    if (rc != VELO_SUCCESS) {
        fclose(cf);
        TEST_FAIL_MESSAGE(diag.msg);
    }
    fputs(DRIVER, cf);
    fclose(cf);

    char exe[80];
    snprintf(exe, sizeof exe, "%s.x", cpath);
    char cmd[2048];
    int cmdn = snprintf(cmd, sizeof cmd,
                        "\"%s\" %s -I \"%s\" -I \"%s\" \"%s\" "
                        "\"%s\" %s -lm -lpthread" VELO_CG_SAN " -o \"%s\" 2>&1",
                        VELO_CC, cg_cflags(), dir, VELO_CG_INCLUDE, cpath,
                        fixpath, VELO_CG_LIBS, exe);
    CG_CMD_FITS(cmdn, cmd);
    int crc = cg_system(cmd);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        0, crc, "generated struct+str-extern C failed to compile");

    FILE *p = cg_popen(exe);
    TEST_ASSERT_NOT_NULL(p);
    char out[128] = {0};
    size_t nr = fread(out, 1, sizeof out - 1, p);
    out[nr] = '\0';
    pclose(p);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "I 13"), out);

    (void)unlink(cpath);
    (void)unlink(exe);
    (void)unlink(hpath);
    (void)unlink(fixpath);
    (void)rmdir(dir);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
#endif /* !_WIN32 */

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    /* THE VM ORACLE RUNS IN THIS PROCESS, so this process must have the SAME
     * SIGPIPE disposition the compiled side's driver does. The whole argument
     * -- and the case that measured it -- lives on velo_test_ignore_sigpipe
     * itself. */
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
#if !defined(_WIN32) /* a C fixture built with a POSIX compiler line */
    RUN_TEST(test_codegen_extern_runs);
    RUN_TEST(test_codegen_extern_handle_nonpointer_rejected);
#endif
    RUN_TEST(test_codegen_extern_handle_pin_is_no_function);
    RUN_TEST(test_codegen_coroutine_spawn_str_arg_is_checked);
#if !defined(_WIN32)
    RUN_TEST(test_codegen_extern_two_outs);
    RUN_TEST(test_codegen_extern_u8_array_then_struct);
    RUN_TEST(test_codegen_extern_struct_ptr);
    RUN_TEST(test_codegen_extern_struct_return_runs);
    RUN_TEST(test_codegen_extern_mixed);
    RUN_TEST(test_codegen_extern_divergent_header);
#endif
#ifdef VELO_LANG_HAVE_FFI
#if !defined(_WIN32)
    RUN_TEST(test_vm_extern_runs);
#endif
    RUN_TEST(test_vm_extern_lib_alias);
#endif
    RUN_TEST(test_vm_coroutine_spawn_runs);
    RUN_TEST(test_vm_coroutine_spawn_aliased);
#if !defined(_WIN32)
    RUN_TEST(test_codegen_coroutine_spawn_runs);
    RUN_TEST(test_codegen_extern_str_runs);
    RUN_TEST(test_codegen_extern_str_unsigned_runs);
    RUN_TEST(test_codegen_extern_struct_str_runs);
#endif
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
