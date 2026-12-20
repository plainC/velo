/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_dynlib.c
 * @brief Unit tests for the logical library aliases of the dynlib shim.
 *
 * The alias table is what lets a velo `@extern[lib="m"]` binding name the math
 * library the way a linker flag does (-lm) instead of hard-coding a filename
 * that differs per OS and per libc. These tests pin the table's shape AND that
 * its candidates really do resolve the platform's math/C symbols — a table of
 * plausible-looking filenames that opens nothing would satisfy the former
 * alone.
 */

#include <stddef.h>
#include <string.h> /* uses: strcmp */
#if defined(__APPLE__)
#include <unistd.h> /* uses: access */
#endif

#include "velo/core/dynlib.h"

#include "unity.h"

void
setUp(void)
{
}
void
tearDown(void)
{
}

/* Open the first candidate of @p alias that loads, or NULL — the resolution
 * order every caller of the table is expected to follow. */
static velo_dynlib_t
open_alias(const char *alias)
{
    const char *const *candidates = velo_dynlib_lib_candidates(alias);
    if (candidates == NULL) {
        return NULL;
    }
    for (size_t i = 0; candidates[i] != NULL; i++) {
        velo_dynlib_t lib = velo_dynlib_open(candidates[i]);
        if (lib != NULL) {
            return lib;
        }
    }
    return NULL;
}

/* ========================================================================== */
/* The table's shape */
/* ========================================================================== */

void
test_known_aliases_yield_a_nonempty_candidate_list(void)
{
    const char *const *math_lib = velo_dynlib_lib_candidates("m");
    TEST_ASSERT_NOT_NULL_MESSAGE(math_lib, "'m' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(math_lib[0], "'m' needs >= 1 candidate");

    const char *const *c_lib = velo_dynlib_lib_candidates("c");
    TEST_ASSERT_NOT_NULL_MESSAGE(c_lib, "'c' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(c_lib[0], "'c' needs >= 1 candidate");

    /* sqlite3, which the `sqlite3` standard module binds. Its ORDER is the
     * load-bearing part and the reason the row exists: `libsqlite3.so` is a
     * -dev symlink, absent on a machine that merely RUNS sqlite3-linked
     * software, while `.so.0` is what the runtime package ships. A reversed
     * table would still resolve here (the fallback finds it) and fail on a
     * runtime-only box — the failure this asserts against cannot be
     * reproduced on a dev machine, so the ORDER is what gets pinned. */
    const char *const *sq = velo_dynlib_lib_candidates("sqlite3");
    TEST_ASSERT_NOT_NULL_MESSAGE(sq, "'sqlite3' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(sq[0], "'sqlite3' needs >= 1 candidate");
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libsqlite3.so.0", sq[0],
        "the RUNTIME spelling must come first (see the table's comment)");
#else
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libsqlite3-0.dll", sq[0],
        "the MinGW build's spelling must come first (see the table)");
#endif

    /* girepository-1.0 (gitea #35): same order reasoning as sqlite3's —
     * the unversioned .so is a -dev symlink a runtime-only box lacks —
     * and the system row that exercises the alias end-to-end SKIPS on
     * any box without GI, so this unconditional row is the only
     * everywhere coverage (on Windows, of the DLL spelling; the alias
     * itself is versioned because its name IS the -l flag). */
    const char *const *gi = velo_dynlib_lib_candidates("girepository-1.0");
    TEST_ASSERT_NOT_NULL_MESSAGE(gi, "'girepository-1.0' must be an alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(gi[0],
                                 "'girepository-1.0' needs >= 1 candidate");
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libgirepository-1.0.so.1", gi[0],
        "the RUNTIME spelling must come first (see the table's comment)");
#else
    TEST_ASSERT_EQUAL_STRING_MESSAGE("libgirepository-1.0-1.dll", gi[0],
                                     "the MSYS2 spelling comes first");
#endif

    /* glib-2.0 (GIR5): GLib in its own right, same reasoning again —
     * and the reason the alias exists at all is that spelling the
     * soname made it a PATH, which earns no -l and no -I. */
    const char *const *glib = velo_dynlib_lib_candidates("glib-2.0");
    TEST_ASSERT_NOT_NULL_MESSAGE(glib, "'glib-2.0' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(glib[0], "'glib-2.0' needs >= 1 candidate");
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libglib-2.0.so.0", glib[0],
        "the RUNTIME spelling must come first (see the table's comment)");
#else
    TEST_ASSERT_EQUAL_STRING_MESSAGE("libglib-2.0-0.dll", glib[0],
                                     "the MSYS2 spelling comes first");
#endif

    /* gobject-2.0 / gio-2.0 (GIR8): GLib's two upper stacks, each an
     * alias in its own right for the reason the 7b signal fixture
     * measured — the linker refuses to resolve a symbol through an
     * indirect DT_NEEDED ("DSO missing from command line"), so a
     * program calling g_object_unref needs -lgobject-2.0 on its own
     * command line even though libgio-2.0 depends on libgobject-2.0.
     * One alias could never have earned both flags. */
    const char *const *gobj = velo_dynlib_lib_candidates("gobject-2.0");
    TEST_ASSERT_NOT_NULL_MESSAGE(gobj, "'gobject-2.0' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(gobj[0], "'gobject-2.0' needs >= 1 candidate");
    const char *const *gio = velo_dynlib_lib_candidates("gio-2.0");
    TEST_ASSERT_NOT_NULL_MESSAGE(gio, "'gio-2.0' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(gio[0], "'gio-2.0' needs >= 1 candidate");
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libgobject-2.0.so.0", gobj[0],
        "the RUNTIME spelling must come first (see the table's comment)");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libgio-2.0.so.0", gio[0],
        "the RUNTIME spelling must come first (see the table's comment)");
#else
    TEST_ASSERT_EQUAL_STRING_MESSAGE("libgobject-2.0-0.dll", gobj[0],
                                     "the MSYS2 spelling comes first");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("libgio-2.0-0.dll", gio[0],
                                     "the MSYS2 spelling comes first");
#endif
    /* Three DISTINCT libraries, not one list answering to three names —
     * the whole point of separate rows (a shared list would print one
     * -l and re-open the same soname three times). */
    TEST_ASSERT_MESSAGE(strcmp(glib[0], gobj[0]) != 0 &&
                            strcmp(gobj[0], gio[0]) != 0 &&
                            strcmp(glib[0], gio[0]) != 0,
                        "glib / gobject / gio name three different sonames");

    /* gtk-4 (GTK4-NATIVE): the same three rules a fourth time. The
     * runtime-name-first rule has its clearest evidence here — this dev
     * box carries GTK 3 WITHOUT the unversioned -dev symlink, which is
     * why the GTK 3 demo can never be more than a VM fixture and why
     * GTK 3 deliberately has no alias at all (an alias buys a -l and an
     * -isystem, and a headerless box can use neither). */
    const char *const *gtk4 = velo_dynlib_lib_candidates("gtk-4");
    TEST_ASSERT_NOT_NULL_MESSAGE(gtk4, "'gtk-4' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(gtk4[0], "'gtk-4' needs >= 1 candidate");
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libgtk-4.so.1", gtk4[0],
        "the RUNTIME spelling must come first (see the table's comment)");
#else
    TEST_ASSERT_EQUAL_STRING_MESSAGE("libgtk-4-1.dll", gtk4[0],
                                     "the MSYS2 spelling comes first");
#endif

    /* pq (gitea #41): the same runtime-name-first order; the alias is
     * the -l flag (-lpq). */
    const char *const *pq = velo_dynlib_lib_candidates("pq");
    TEST_ASSERT_NOT_NULL_MESSAGE(pq, "'pq' must be a known alias");
    TEST_ASSERT_NOT_NULL_MESSAGE(pq[0], "'pq' needs >= 1 candidate");
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "libpq.so.5", pq[0],
        "the RUNTIME spelling must come first (see the table's comment)");
#endif
}

/* The macOS rows' ONE non-tautological property: the VERSIONED dylib
 * precedes the unversioned symlink in every row that carries the pair
 * (R-SMALL; the .so.N-first pins above are this rule's Linux twins). A
 * reversed order costs one wasted dlopen, not correctness — pinned so a
 * future reorder is deliberate rather than accidental. Data-driven over
 * the seven aliases so a new alias's row joins by adding a triple. */
static void
test_macos_dylib_rows_versioned_first(void)
{
#if defined(_WIN32)
    /* The Windows candidate table (`VELO_PLATFORM_WINDOWS` in dynlib.c)
     * carries only `.dll` spellings -- there is no versioned/unversioned
     * dylib pair to order -- so this macOS property has nothing to assert
     * on. Reproduced on the maintainer's MSVC ctest and under wine with the
     * MinGW cross-build (`libsqlite3.0.dylib` absent from the list). */
    TEST_IGNORE_MESSAGE("the Windows candidate table has no dylib rows");
#endif
    static const struct {
        const char *alias;
        const char *versioned;
        const char *unversioned;
    } rows[] = {
        {"sqlite3", "libsqlite3.0.dylib", "libsqlite3.dylib"},
        {"girepository-1.0", "libgirepository-1.0.1.dylib",
         "libgirepository-1.0.dylib"},
        {"glib-2.0", "libglib-2.0.0.dylib", "libglib-2.0.dylib"},
        {"gobject-2.0", "libgobject-2.0.0.dylib", "libgobject-2.0.dylib"},
        {"gio-2.0", "libgio-2.0.0.dylib", "libgio-2.0.dylib"},
        {"gtk-4", "libgtk-4.1.dylib", "libgtk-4.dylib"},
        {"pq", "libpq.5.dylib", "libpq.dylib"},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        const char *const *cand = velo_dynlib_lib_candidates(rows[r].alias);
        TEST_ASSERT_NOT_NULL_MESSAGE(cand, rows[r].alias);
        int vi = -1;
        int ui = -1;
        for (int i = 0; cand[i] != NULL; i++) {
            if (strcmp(cand[i], rows[r].versioned) == 0) {
                vi = i;
            }
            if (strcmp(cand[i], rows[r].unversioned) == 0) {
                ui = i;
            }
        }
        TEST_ASSERT_MESSAGE(vi >= 0, rows[r].versioned);
        TEST_ASSERT_MESSAGE(ui >= 0, rows[r].unversioned);
        TEST_ASSERT_MESSAGE(vi < ui, "versioned dylib must precede the "
                                     "unversioned symlink");
    }
}

/* The INCLUDE-candidates table (T-INCLUDE): the only teeth the TABLE can
 * have that do not depend on what is installed — the system rows probe
 * the box and skip or assert nothing positive on a box without the dev
 * headers (review SF5), so the spellings and the NULL contract are
 * pinned here, unconditionally, Windows included. */
void
test_include_candidates_table(void)
{
    const char *const *pq = velo_dynlib_include_candidates("pq");
    TEST_ASSERT_NOT_NULL_MESSAGE(pq, "'pq' has an include row");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "/usr/include/postgresql", pq[0],
        "the Debian-family spelling comes first (this project's boxes)");
    size_t n = 0;
    while (pq[n] != NULL) {
        n++;
    }
    TEST_ASSERT_MESSAGE(n >= 1, "NULL-terminated with >= 1 entry");

    TEST_ASSERT_NOT_NULL_MESSAGE(
        velo_dynlib_include_candidates("girepository-1.0"),
        "'girepository-1.0' has an include row");

    /* GIR5: glib is an alias in its OWN right (the fixtures used to
     * spell the soname, which cost them the -l and both -I flags), and
     * its primary dir is the fixed prefix — the arch libdir is a
     * COMPANION, never the answer to <glib.h>. */
    const char *const *glib = velo_dynlib_include_candidates("glib-2.0");
    TEST_ASSERT_NOT_NULL_MESSAGE(glib, "'glib-2.0' has an include row");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "/usr/include/glib-2.0", glib[0],
        "the fixed prefix comes first; the libdir is a companion");

    /* GIR8: <gobject/gsignal.h> and <gio/gio.h> ship inside GLib's OWN
     * prefix, so the two upper stacks answer with the SAME list object
     * glib does — pointer equality, because the alternative is a copied
     * directory list and drift. They are separate LIB rows (three
     * sonames) but one INCLUDE row. */
    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        glib, velo_dynlib_include_candidates("gobject-2.0"),
        "'gobject-2.0' reuses glib's include list, never a copy");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        glib, velo_dynlib_include_candidates("gio-2.0"),
        "'gio-2.0' reuses glib's include list, never a copy");

    /* GTK4-NATIVE: gtk-4's primary is GTK's own prefix, and everything
     * else <gtk/gtk.h> drags in is a COMPANION — the same primary /
     * companion split glib has, at eight groups instead of one. */
    const char *const *gtk4 = velo_dynlib_include_candidates("gtk-4");
    TEST_ASSERT_NOT_NULL_MESSAGE(gtk4, "'gtk-4' has an include row");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "/usr/include/gtk-4.0", gtk4[0],
        "the fixed prefix comes first; the rest are companions");

    /* Default-path aliases and non-aliases have NO row — the flag must
     * print nothing for them, and NULL here is what guarantees it. */
    TEST_ASSERT_NULL(velo_dynlib_include_candidates("sqlite3"));
    TEST_ASSERT_NULL(velo_dynlib_include_candidates("m"));
    TEST_ASSERT_NULL(velo_dynlib_include_candidates("c"));
    TEST_ASSERT_NULL(velo_dynlib_include_candidates("libpq"));
    TEST_ASSERT_NULL(velo_dynlib_include_candidates("./libimage.so"));
    TEST_ASSERT_NULL(velo_dynlib_include_candidates(""));
    TEST_ASSERT_NULL(velo_dynlib_include_candidates(NULL));
}

/* The IMPORT-LIBRARY column (an MSVC link line's `<base>.lib`): platform-free
 * table logic, so pinned on every box. The CRT aliases are implicit, the
 * names that differ from their alias are spelled, every other name is its own
 * base. */
void
test_import_lib_table(void)
{
    TEST_ASSERT_NULL_MESSAGE(velo_dynlib_import_lib("m"), "m is the CRT");
    TEST_ASSERT_NULL_MESSAGE(velo_dynlib_import_lib("c"), "c is the CRT");
    TEST_ASSERT_EQUAL_STRING("libpq", velo_dynlib_import_lib("pq"));
    TEST_ASSERT_EQUAL_STRING("libssl", velo_dynlib_import_lib("ssl"));
    TEST_ASSERT_EQUAL_STRING("libcrypto", velo_dynlib_import_lib("crypto"));
    TEST_ASSERT_EQUAL_STRING("ws2_32", velo_dynlib_import_lib("ws2_32"));
    TEST_ASSERT_EQUAL_STRING("sqlite3", velo_dynlib_import_lib("sqlite3"));
    TEST_ASSERT_NULL(velo_dynlib_import_lib(NULL));
}

/* The COMPANION table (GIR5). Same posture as the row above: the
 * spellings and the NULL contract, unconditionally, on every box — the
 * "does this dir exist here" half belongs to the system row, which
 * skips where GLib is absent and therefore asserts nothing positive.
 * The teeth that matter are (a) glib carries a glibconfig.h group at
 * all, (b) girepository carries glib's dirs too — <girepository.h>
 * pulls <glib-object.h>, so its one dir was never enough either — and
 * (c) every group is marker-terminated with at least one candidate,
 * since a marker-less group would make the caller print a directory it
 * never probed, the exact "confidently wrong -I" the primary table's
 * review rejected. */
void
test_include_companions_table(void)
{
    const velo_dynlib_include_companion_t *glib =
        velo_dynlib_include_companions("glib-2.0");
    TEST_ASSERT_NOT_NULL_MESSAGE(glib, "'glib-2.0' has companions");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "glibconfig.h", glib[0].marker,
        "glib's companion is the GENERATED config header's libdir");
    TEST_ASSERT_NULL_MESSAGE(glib[1].marker, "one group, NULL-terminated");
    /* GIR8: same prefix, same GENERATED header — so the same group,
     * by reference (see the include row above). */
    TEST_ASSERT_EQUAL_PTR_MESSAGE(
        glib, velo_dynlib_include_companions("gobject-2.0"),
        "'gobject-2.0' reuses glib's companion group");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(glib,
                                  velo_dynlib_include_companions("gio-2.0"),
                                  "'gio-2.0' reuses glib's companion group");

    const velo_dynlib_include_companion_t *gi =
        velo_dynlib_include_companions("girepository-1.0");
    TEST_ASSERT_NOT_NULL_MESSAGE(gi, "'girepository-1.0' has companions");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("glib.h", gi[0].marker,
                                     "<girepository.h> pulls <glib-object.h>");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("glibconfig.h", gi[1].marker,
                                     "...which pulls glibconfig.h in turn");
    TEST_ASSERT_NULL_MESSAGE(gi[2].marker, "two groups, NULL-terminated");

    /* GTK4-NATIVE: the widest row in the table — <gtk/gtk.h> is the ONE
     * header GTK lets a program include, and it drags seven more
     * prefixes in behind glib's two. The COUNT is the teeth: it was
     * derived by compiling the demo's emitted C and adding a group only
     * when the compiler named its marker, against `pkg-config --cflags
     * gtk4`'s SEVENTEEN dirs — so a later "just transcribe pkg-config"
     * fails here, and so does dropping one. The first two groups are
     * glib's, BY REFERENCE (the file-scope no-copies rule), which is
     * what makes a gtk-4-only program self-sufficient: <gtk/gtk.h>
     * includes <glib.h>, and nothing else on the program's declarations
     * would have supplied it. */
    const velo_dynlib_include_companion_t *gtk4 =
        velo_dynlib_include_companions("gtk-4");
    TEST_ASSERT_NOT_NULL_MESSAGE(gtk4, "'gtk-4' has companions");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("glib.h", gtk4[0].marker,
                                     "<gtk/gtk.h> pulls <glib.h>");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("glibconfig.h", gtk4[1].marker,
                                     "...which pulls glibconfig.h in turn");
    TEST_ASSERT_EQUAL_PTR_MESSAGE(glib[0].dirs, gtk4[1].dirs,
                                  "glib's libdir list is shared, never copied");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("cairo.h", gtk4[2].marker,
                                     "gdk/gdktypes.h includes <cairo.h>");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("pango/pango.h", gtk4[3].marker,
                                     "...and <pango/pango.h>");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("hb.h", gtk4[4].marker,
                                     "pango-coverage.h includes <hb.h>");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "gdk-pixbuf/gdk-pixbuf.h", gtk4[5].marker,
        "gdk/deprecated/gdkpixbuf.h is still in <gtk/gtk.h>");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("graphene.h", gtk4[6].marker,
                                     "gsk/gsktypes.h includes <graphene.h>");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "graphene-config.h", gtk4[7].marker,
        "graphene's GENERATED header, glibconfig.h's twin in a libdir");
    TEST_ASSERT_NULL_MESSAGE(gtk4[8].marker, "eight groups, NULL-terminated");

    /* Every group must name a marker AND at least one candidate. */
    const velo_dynlib_include_companion_t *rows[] = {glib, gi, gtk4};
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        for (size_t g = 0; rows[r][g].marker != NULL; g++) {
            TEST_ASSERT_NOT_NULL_MESSAGE(rows[r][g].dirs,
                                         "a group needs a candidate list");
            TEST_ASSERT_NOT_NULL_MESSAGE(rows[r][g].dirs[0],
                                         "a group needs >= 1 candidate");
        }
    }

    /* libpq-fe.h is self-contained, and a non-alias has no answer at
     * all — the NULL that keeps the flag silent for them. */
    TEST_ASSERT_NULL(velo_dynlib_include_companions("pq"));
    TEST_ASSERT_NULL(velo_dynlib_include_companions("sqlite3"));
    TEST_ASSERT_NULL(velo_dynlib_include_companions("m"));
    TEST_ASSERT_NULL(velo_dynlib_include_companions("libglib-2.0.so.0"));
    TEST_ASSERT_NULL(velo_dynlib_include_companions(""));
    TEST_ASSERT_NULL(velo_dynlib_include_companions(NULL));
}

/* The alias set is CLOSED: anything else is not an alias, and a caller is meant
 * to fall back to opening it as a path. "math" is the plausible slip from -lm.
 */
void
test_unknown_names_are_not_aliases(void)
{
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("math"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("sqlite")); /* not sqlite3 */
    /* The UNVERSIONED slip: the alias is "girepository-1.0" because the
     * name is the -l flag (review Blocker — -lgirepository names no
     * library anywhere). */
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("girepository"));
    /* Same slip on the GIR5 alias, and its soname the other way round:
     * `lib="libglib-2.0.so.0"` is a PATH, which is why the fixtures
     * that spelled it got no -l and no -I. */
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("glib"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("libglib-2.0.so.0"));
    /* The GIR8 pair takes the same two slips: the -l name carries the
     * ABI major, and the soname is a PATH. */
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("gobject"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("gio"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("libgio-2.0.so.0"));
    /* GTK4-NATIVE: "gtk" is the slip (the -l flag is -lgtk-4), and
     * "gtk-3" is the DELIBERATE absence — the GTK 3 demo spells its
     * soname because an alias's -l and -isystem are worth nothing on a
     * box with no GTK 3 headers. If a GTK 3 row ever appears, this line
     * is where the decision gets re-argued. */
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("gtk"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("gtk-3"));
    TEST_ASSERT_NULL(velo_dynlib_include_candidates("gtk-3"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("libgtk-4.so.1"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("libpq")); /* the alias
                                                              is "pq" */
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("libm.so.6"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates("./libimage.so"));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates(""));
    TEST_ASSERT_NULL(velo_dynlib_lib_candidates(NULL));
}

/* ========================================================================== */
/* The candidates actually resolve — the teeth */
/* ========================================================================== */

void
test_math_alias_resolves_a_math_symbol(void)
{
    velo_dynlib_t lib = open_alias("m");
    TEST_ASSERT_NOT_NULL_MESSAGE(lib, "no 'm' candidate opened");
    TEST_ASSERT_NOT_NULL_MESSAGE(velo_dynlib_symbol(lib, "sin"),
                                 "'sin' must resolve through the 'm' alias");
    velo_dynlib_close(lib);
}

void
test_c_alias_resolves_a_c_symbol(void)
{
    velo_dynlib_t lib = open_alias("c");
    TEST_ASSERT_NOT_NULL_MESSAGE(lib, "no 'c' candidate opened");
    TEST_ASSERT_NOT_NULL_MESSAGE(velo_dynlib_symbol(lib, "strlen"),
                                 "'strlen' must resolve through the 'c' alias");
    velo_dynlib_close(lib);
}

/* The alias table must be doing real work: "m" is not a filename any platform
 * can open, so if a plain path-open of it ever started succeeding, the tests
 * above would be proving nothing. */
void
test_alias_name_is_not_openable_as_a_path(void)
{
    TEST_ASSERT_NULL(velo_dynlib_open("m"));
    TEST_ASSERT_NULL(velo_dynlib_open("c"));
}

/* THE HOST PROCESS (a NULL path): the entry every host-symbol `@extern` binds
 * through — the stdlib's sys/regex have no `lib=`. Two halves, and
 * on Windows each is a separate way to fail: the handle must open at all
 * (dlopen(NULL) / GetModuleHandleEx), and a symbol of the running image must
 * resolve through it (which on MinGW needs an export table — hence
 * ENABLE_EXPORTS / --export-all-symbols on this target). Measured, not argued:
 * reverting the Windows NULL-path arm fails the first assertion, dropping
 * --export-all-symbols fails the second, and dropping ENABLE_EXPORTS fails it
 * on Linux.
 *
 * ON MSVC THE TABLE IS AN EXPLICIT .def. MSVC has no
 * `--export-all-symbols`, and asserting this half there before it had a table
 * was this test's own bug (it failed on the maintainer's run the day it
 * landed; an MSVC-only IGNORE stood in until the export existed). Now
 * velo_export_host_externs(test_dynlib SYMBOLS velo_dynlib_lib_candidates)
 * (cmake/VeloHostExports.cmake) links an EXPORTS .def naming THE SYMBOL THIS
 * TEST RESOLVES — not the stdlib's host `@extern` list, which does not contain
 * it and which this velo_core-only test could not link anyway. The entry also
 * pulls the member out of the static archive, so the assertion holds on MSVC
 * with no carve-out. The same .def path, with VELO_WIN_EXPORTS_DEF=ON, is what
 * a MinGW build links in place of --export-all-symbols, so wine runs this arm.
 */
void
test_host_process_opens_and_resolves_its_own_symbol(void)
{
    velo_dynlib_t host = velo_dynlib_open(NULL);
    TEST_ASSERT_NOT_NULL_MESSAGE(host, "the host process must open");
    void *sym = velo_dynlib_symbol(host, "velo_dynlib_lib_candidates");
    velo_dynlib_close(host);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        sym, "a host symbol must resolve through the host handle");
}

/* The loaded-first pass: a library this process has loaded opens without a
 * load, and a name it has not loaded opens nothing. It is what keeps a program
 * on the copy of a library it linked. Every process has kernel32 (Windows) or
 * the C runtime (glibc) loaded; a Debug MSVC test loads neither "c"
 * candidate, and macOS is unmeasured (its C runtime is in the shared cache
 * under another name). */
void
test_open_loaded_finds_only_what_is_loaded(void)
{
#if defined(_WIN32)
    const char *const loaded[] = {"velo-never-built.dll", "kernel32.dll", NULL};
    const char *sym = "GetCurrentProcessId";
#else
    const char *const *loaded = velo_dynlib_lib_candidates("c");
    const char *sym = "strlen";
#endif
#if !defined(__APPLE__)
    velo_dynlib_t lib = velo_dynlib_open_first_loaded(loaded);
    TEST_ASSERT_NOT_NULL_MESSAGE(lib, "a loaded library must be found");
    TEST_ASSERT_NOT_NULL(velo_dynlib_symbol(lib, sym));
    velo_dynlib_close(lib);
#else
    (void)loaded;
    (void)sym;
#endif
#if defined(VELO_TEST_UNLOADED_SO)
    /* A library that exists but is not loaded stays unloaded, and once loaded
     * it is found. */
    TEST_ASSERT_NULL(velo_dynlib_open_loaded(VELO_TEST_UNLOADED_SO));
    velo_dynlib_t real = velo_dynlib_open(VELO_TEST_UNLOADED_SO);
    TEST_ASSERT_NOT_NULL(real);
    velo_dynlib_t again = velo_dynlib_open_loaded(VELO_TEST_UNLOADED_SO);
    TEST_ASSERT_TRUE(again == real);
    velo_dynlib_close(again);
    velo_dynlib_close(real);
#endif
    TEST_ASSERT_NULL(velo_dynlib_open_loaded("libvelo-never-built.so"));
    TEST_ASSERT_NULL(velo_dynlib_open_loaded(NULL));
    TEST_ASSERT_NULL(velo_dynlib_open_first_loaded(NULL));
}

/* The -L table: on macOS GLib and GI answer with Homebrew's libdir, which
 * Apple's ld does not search; elsewhere only the CUDA toolkit has a row. */
void
test_libdir_candidates_table(void)
{
    const char *const *gi = velo_dynlib_libdir_candidates("girepository-1.0");
#if defined(__APPLE__)
    TEST_ASSERT_NOT_NULL_MESSAGE(gi, "'girepository-1.0' has a macOS -L row");
    TEST_ASSERT_EQUAL_STRING("/opt/homebrew/lib", gi[0]);
    TEST_ASSERT_EQUAL_PTR(gi, velo_dynlib_libdir_candidates("glib-2.0"));
    TEST_ASSERT_EQUAL_PTR(gi, velo_dynlib_libdir_candidates("gobject-2.0"));
    TEST_ASSERT_EQUAL_PTR(gi, velo_dynlib_libdir_candidates("gio-2.0"));
#else
    TEST_ASSERT_NULL_MESSAGE(gi, "GI is on the linker's path off macOS");
#endif
    TEST_ASSERT_NULL(velo_dynlib_libdir_candidates("sqlite3"));
    TEST_ASSERT_NULL(velo_dynlib_libdir_candidates("m"));
    TEST_ASSERT_NULL(velo_dynlib_libdir_candidates(NULL));
}

/* On macOS a bare leafname dyld does not find opens from Homebrew's libdir:
 * dyld's fallback path misses Apple-Silicon Homebrew's /opt/homebrew/lib. */
void
test_macos_brew_leafname_opens(void)
{
#if defined(__APPLE__)
    if (access("/opt/homebrew/lib/libglib-2.0.0.dylib", F_OK) != 0) {
        TEST_IGNORE_MESSAGE("no Apple-Silicon Homebrew GLib here");
    }
    velo_dynlib_t lib = velo_dynlib_open("libglib-2.0.0.dylib");
    TEST_ASSERT_NOT_NULL_MESSAGE(lib, "a Homebrew leafname must open");
    TEST_ASSERT_NOT_NULL(velo_dynlib_symbol(lib, "g_strdup"));
    velo_dynlib_close(lib);
    /* The .so spelling a program writes reaches the same library. */
    lib = velo_dynlib_open("libglib-2.0.so");
    TEST_ASSERT_NOT_NULL_MESSAGE(lib, "libglib-2.0.so is the .dylib there");
    velo_dynlib_close(lib);
#else
    TEST_IGNORE_MESSAGE("macOS only");
#endif
}

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_known_aliases_yield_a_nonempty_candidate_list);
    RUN_TEST(test_macos_dylib_rows_versioned_first);
    RUN_TEST(test_unknown_names_are_not_aliases);
    RUN_TEST(test_include_candidates_table);
    RUN_TEST(test_import_lib_table);
    RUN_TEST(test_include_companions_table);
    RUN_TEST(test_libdir_candidates_table);
    RUN_TEST(test_macos_brew_leafname_opens);

    RUN_TEST(test_math_alias_resolves_a_math_symbol);
    RUN_TEST(test_c_alias_resolves_a_c_symbol);
    RUN_TEST(test_alias_name_is_not_openable_as_a_path);
    RUN_TEST(test_host_process_opens_and_resolves_its_own_symbol);
    RUN_TEST(test_open_loaded_finds_only_what_is_loaded);

    return UNITY_END();
}
