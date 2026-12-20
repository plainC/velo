/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file dynlib.c
 * @brief Platform-abstracted dynamic-library loading (see dynlib.h).
 *
 * POSIX maps onto dlopen/dlsym/dlclose/dlerror; Windows onto
 * LoadLibraryA/GetProcAddress/FreeLibrary, with the last error formatted into a
 * thread-local buffer. The opaque handle is the raw OS handle cast to a pointer
 * (no allocation). Both translation paths compile on both platforms' relevant
 * toolchains; only one arm is active per build.
 */
#include "velo/core/dynlib.h"

#include <stddef.h>
#include <string.h>

#include "platform.h"

#if defined(VELO_PLATFORM_WINDOWS)
#include <stdio.h>

#include "velo/macros.h" /* VELO_THREAD_LOCAL */

static VELO_THREAD_LOCAL char tl_dynlib_error[256];

velo_dynlib_t
velo_dynlib_open(const char *path)
{
    if (path == NULL) {
        /* THE HOST PROCESS. `dlopen(NULL)` means this on POSIX, and the FFI
         * relies on it for every host-symbol `@extern` — the stdlib's
         * `datetime`, `secrets` and `regex` all bind velo's own C functions
         * with no `lib=`. LoadLibraryA(NULL) does NOT mean that (it fails), so
         * without this the three modules died with "cannot open library" on
         * Windows the moment libffi made them reachable at all.
         *
         * GetModuleHandleEX, with flags 0, because that variant TAKES A
         * REFERENCE and plain GetModuleHandle does not. The caller cannot know
         * which it got: extern_ffi.c closes every handle it opened
         * (velo_dynlib_close -> FreeLibrary) on teardown and on its two error
         * paths, and POSIX's dlopen(NULL) is likewise refcounted and balanced
         * by dlclose. An unreferenced handle here would make those three closes
         * decrement a count nobody incremented — an imbalance against the
         * process's own image.
         *
         * A NULL module name means the PROCESS IMAGE, not "the module this
         * code is in" — which is what `dlopen(NULL)` means and is the same
         * thing only while velo links statically into the exe (it does on
         * Windows: plugins are POSIX-only). Were velo ever built as a DLL, a
         * host-symbol @extern would look in the wrong module and resolve
         * nothing; POSIX has no such divergence. */
        HMODULE self = NULL;
        if (!GetModuleHandleExA(0, NULL, &self) || self == NULL) {
            snprintf(tl_dynlib_error, sizeof(tl_dynlib_error),
                     "GetModuleHandleEx(NULL) failed (error %lu)",
                     (unsigned long)GetLastError());
            return NULL;
        }
        return (velo_dynlib_t)(void *)self;
    }
    HMODULE handle = LoadLibraryA(path);
    if (handle == NULL) {
        snprintf(tl_dynlib_error, sizeof(tl_dynlib_error),
                 "LoadLibrary failed (error %lu)",
                 (unsigned long)GetLastError());
        return NULL;
    }
    return (velo_dynlib_t)(void *)handle;
}

velo_dynlib_t
velo_dynlib_open_loaded(const char *name)
{
    HMODULE handle = NULL;
    /* Flags 0: the handle takes a reference, as LoadLibrary's does. */
    if (name == NULL || !GetModuleHandleExA(0, name, &handle)) {
        return NULL;
    }
    return (velo_dynlib_t)(void *)handle;
}

void *
velo_dynlib_symbol(velo_dynlib_t lib, const char *name)
{
    if (lib == NULL || name == NULL) {
        return NULL;
    }
    return (void *)GetProcAddress((HMODULE)(void *)lib, name);
}

void
velo_dynlib_close(velo_dynlib_t lib)
{
    if (lib != NULL) {
        FreeLibrary((HMODULE)(void *)lib);
    }
}

const char *
velo_dynlib_error(void)
{
    return tl_dynlib_error[0] != '\0' ? tl_dynlib_error : NULL;
}

#else /* POSIX */
#include <dlfcn.h>

#if defined(__APPLE__)
#include <unistd.h>

/* Homebrew's libdirs, Apple Silicon's then Intel's. dyld's own fallback for a
 * bare leafname ($HOME/lib:/usr/local/lib:/usr/lib) misses the first, and
 * setting DYLD_FALLBACK_LIBRARY_PATH replaces it entirely. */
static const char *const g_brew_libdirs[] = {"/opt/homebrew/lib/",
                                             "/usr/local/lib/", NULL};
/* The longest path dynlib_dlopen retries; a longer one goes to dlopen as is. */
#define DYNLIB_PATH_MAX 4096
#define DYNLIB_LIBDIR_MAX 32

/* dlopen @p name (@p len bytes); a bare leafname dyld does not find is opened
 * from the first Homebrew libdir that HAS it. A libdir without the file is not
 * tried, so dyld's error stands for a library that is nowhere and a broken
 * Homebrew copy reports its own. */
static void *
dynlib_dlopen_leaf(const char *name, size_t len, int flags)
{
    void *lib = dlopen(name, flags);
    if (lib != NULL || memchr(name, '/', len) != NULL) {
        return lib;
    }
    for (size_t i = 0; g_brew_libdirs[i] != NULL; i++) {
        char full[DYNLIB_LIBDIR_MAX + DYNLIB_PATH_MAX + sizeof(".dylib")];
        size_t dl = strlen(g_brew_libdirs[i]);
        if (dl > DYNLIB_LIBDIR_MAX) {
            continue;
        }
        memcpy(full, g_brew_libdirs[i], dl);
        memcpy(full + dl, name, len + 1);
        if (access(full, F_OK) == 0) {
            return dlopen(full, flags);
        }
    }
    return NULL;
}
#endif

/* dlopen, and on macOS a library a program names as `libfoo.so` is
 * `libfoo.dylib`, and one named by its leafname may be Homebrew's. */
static void *
dynlib_dlopen(const char *path, int flags)
{
#if defined(__APPLE__)
    size_t len = path != NULL ? strlen(path) : 0;
    if (path == NULL || len > DYNLIB_PATH_MAX) {
        return dlopen(path, flags);
    }
    void *lib = dynlib_dlopen_leaf(path, len, flags);
    if (lib == NULL && len > 3 && strcmp(path + len - 3, ".so") == 0) {
        char dylib[DYNLIB_PATH_MAX + sizeof(".dylib")];
        memcpy(dylib, path, len - 3);
        memcpy(dylib + len - 3, ".dylib", sizeof(".dylib"));
        lib = dynlib_dlopen_leaf(dylib, len + 3, flags);
    }
    return lib;
#else
    return dlopen(path, flags);
#endif
}

velo_dynlib_t
velo_dynlib_open(const char *path)
{
    /* RTLD_NOW surfaces an unresolved velo_* symbol in a PLUGIN immediately as
     * a clean open failure rather than a later crash on first call; RTLD_LOCAL
     * keeps that plugin's private symbols out of the global namespace. Neither
     * flag matters to the other caller (@extern opening a system library that
     * the process has already loaded — there dlopen only bumps a refcount), so
     * the plugin's stricter needs set the policy for both. */
    return (velo_dynlib_t)dynlib_dlopen(path, RTLD_NOW | RTLD_LOCAL);
}

velo_dynlib_t
velo_dynlib_open_loaded(const char *name)
{
#if defined(RTLD_NOLOAD)
    if (name == NULL) {
        return NULL;
    }
    void *lib = dynlib_dlopen(name, RTLD_NOW | RTLD_LOCAL | RTLD_NOLOAD);
    if (lib == NULL) {
        (void)dlerror(); /* a miss is no error */
    }
    return (velo_dynlib_t)lib;
#else
    (void)name;
    return NULL;
#endif
}

void *
velo_dynlib_symbol(velo_dynlib_t lib, const char *name)
{
    if (lib == NULL || name == NULL) {
        return NULL;
    }
    return dlsym((void *)lib, name);
}

void
velo_dynlib_close(velo_dynlib_t lib)
{
    if (lib != NULL) {
        dlclose((void *)lib);
    }
}

const char *
velo_dynlib_error(void)
{
    /* dlerror() returns the most recent error (and clears it); callers invoke
     * this right after a failed open/symbol, before any other dynlib call. */
    return dlerror();
}

#endif /* VELO_PLATFORM_WINDOWS */

velo_dynlib_t
velo_dynlib_open_first_loaded(const char *const *candidates)
{
    for (size_t i = 0; candidates != NULL && candidates[i] != NULL; i++) {
        velo_dynlib_t lib = velo_dynlib_open_loaded(candidates[i]);
        if (lib != NULL) {
            return lib;
        }
    }
    return NULL;
}

const char *const *
velo_dynlib_lib_candidates(const char *spec)
{
    if (spec == NULL) {
        return NULL;
    }
#if defined(VELO_PLATFORM_WINDOWS)
    /* Both the math and the C runtime live in the Universal CRT (sin and strlen
     * alike are exported from ucrtbase.dll), so one list serves both aliases;
     * msvcrt.dll is the pre-UCRT fallback. Note this makes the LIBRARY
     * portable, not every symbol in it — the UCRT exports plenty of C names
     * under different spellings than a POSIX libc does. */
    static const char *const crt[] = {"ucrtbase.dll", "msvcrt.dll", NULL};
    /* MSYS2's spelling first, as for GI below: the MinGW build's apps link
     * it. A copy already loaded wins whatever its place here
     * (velo_dynlib_open_first_loaded); the order picks which copy loads when
     * none is. */
    static const char *const sqlite_lib[] = {"libsqlite3-0.dll", "sqlite3.dll",
                                             NULL};
    /* MSYS2's spelling first, gvsbuild/MSVC's lib-less one second; GI
     * on Windows is best-effort. */
    static const char *const gi_lib[] = {"libgirepository-1.0-1.dll",
                                         "girepository-1.0-1.dll", NULL};
    /* Same two spellings, same best-effort posture, for GLib itself. */
    static const char *const glib_lib[] = {"libglib-2.0-0.dll",
                                           "glib-2.0-0.dll", NULL};
    /* GLib's two upper stacks, same spellings again (GIR8). */
    static const char *const gobject_lib[] = {"libgobject-2.0-0.dll",
                                              "gobject-2.0-0.dll", NULL};
    static const char *const gio_lib[] = {"libgio-2.0-0.dll", "gio-2.0-0.dll",
                                          NULL};
    /* GTK 4, same two spellings and the same best-effort posture. */
    static const char *const gtk4_lib[] = {"libgtk-4-1.dll", "gtk-4-1.dll",
                                           NULL};
    static const char *const pq_lib[] = {"libpq.dll", NULL};
    /* CUDA: the driver ships `nvcuda.dll` (System32) and the
     * toolkit `nvrtc64_<MAJOR><MINOR>_0.dll`, its ABI tag in the name -- the
     * releases the `cuda` module's NVRTC calls are known to answer, newest
     * first. UNMEASURED on Windows (no NVIDIA box); a wrong candidate costs
     * one failed LoadLibrary, which is what makes listing them safe. Under
     * wine `cuda.is_available()` answers False: wine-staging may ship an
     * `nvcuda.dll` forwarding to the host's libcuda, but no NVRTC DLL. */
    static const char *const cuda_lib[] = {"nvcuda.dll", NULL};
    static const char *const nvrtc_lib[] = {
        "nvrtc64_130_0.dll", "nvrtc64_120_0.dll", "nvrtc64_112_0.dll", NULL};
    /* OpenCL: the Khronos ICD loader, which Windows ships in System32. */
    static const char *const opencl_lib[] = {"OpenCL.dll", NULL};

    if (strcmp(spec, "m") == 0 || strcmp(spec, "c") == 0) {
        return crt;
    }
    if (strcmp(spec, "sqlite3") == 0) {
        return sqlite_lib;
    }
    if (strcmp(spec, "girepository-1.0") == 0) {
        return gi_lib;
    }
    if (strcmp(spec, "glib-2.0") == 0) {
        return glib_lib;
    }
    if (strcmp(spec, "gobject-2.0") == 0) {
        return gobject_lib;
    }
    if (strcmp(spec, "gio-2.0") == 0) {
        return gio_lib;
    }
    if (strcmp(spec, "gtk-4") == 0) {
        return gtk4_lib;
    }
    if (strcmp(spec, "pq") == 0) {
        return pq_lib;
    }
    if (strcmp(spec, "cuda") == 0) {
        return cuda_lib;
    }
    if (strcmp(spec, "nvrtc") == 0) {
        return nvrtc_lib;
    }
    if (strcmp(spec, "OpenCL") == 0) {
        return opencl_lib;
    }
#else
    /* The VERSIONED name must come first: glibc ships libm.so / libc.so as
     * linker scripts, which dlopen rejects outright ("invalid ELF header") —
     * only the .so.6 spelling opens. The unversioned name is the fallback for
     * the libcs that answer to it instead.
     *
     * This ORDER is not pinned by a test, and cannot portably be: one list
     * serves every POSIX libc, so on glibc a reversed table still resolves via
     * the fallback and on another libc the reverse. Only the outcome is pinned
     * (test_dynlib: some candidate opens and yields sin/strlen). Reversing it
     * would cost a wasted dlopen per alias, not correctness — but keep the
     * spelling a platform actually ships first. */
    static const char *const math_lib[] = {"libm.so.6", "libm.so", "libm.dylib",
                                           NULL};
    static const char *const c_lib[] = {"libc.so.6", "libc.so", "libc.dylib",
                                        NULL};
    /* The RUNTIME name first: `libsqlite3.so` is a -dev symlink and absent on
     * a machine that merely RUNS sqlite3-linked software, while `.so.0` is
     * what the runtime package ships. The macOS spellings last, harmless
     * elsewhere — the same shape as the two above, and the reason an alias
     * exists at all: there is no one portable filename to write.
     *
     * The macOS ROWS here and below (sqlite3, the GLib family, gtk-4, pq)
     * follow one pattern: the VERSIONED dylib before the unversioned
     * symlink, because Homebrew ships both wherever the package is (brew
     * has no -dev split). Measured on Apple-Silicon Homebrew for
     * girepository-1.0 and the GLib family (GI 1.86, GLib 2.90); the gtk-4
     * and pq rows are convention-derived, and a wrong candidate costs one
     * failed dlopen try. SPELLING is the only question these rows answer:
     * the PATH is dynlib_dlopen's, which tries a leafname dyld misses in
     * Homebrew's libdirs (/opt/homebrew/lib, /usr/local/lib). */
    static const char *const sqlite_lib[] = {"libsqlite3.so.0", "libsqlite3.so",
                                             "libsqlite3.0.dylib",
                                             "libsqlite3.dylib", NULL};
    /* The RUNTIME name first, same reasoning as sqlite3's: the
     * unversioned .so is a -dev symlink most user boxes lack (this dev
     * box included — runtime package only), while .so.1 is what the
     * runtime package ships. The alias name IS the linker flag
     * (run_link_libs prints -l<alias>, the documented contract), so it
     * must be the -l name: -lgirepository-1.0 links, -lgirepository
     * names no library anywhere (review Blocker). VERSIONED on purpose:
     * girepository-2.0 (GLib 2.80+'s merged copy) has a DIFFERENT API
     * (gi_repository_*), so an unversioned alias promising "whatever GI
     * is here" would be a mis-bind — 2.0 gets its own alias when
     * targeted. This is the GObject-introspection binder's bootstrap
     * library. */
    static const char *const gi_lib[] = {
        "libgirepository-1.0.so.1", "libgirepository-1.0.so",
        "libgirepository-1.0.1.dylib", "libgirepository-1.0.dylib", NULL};
    /* GLib itself, by the same three rules as girepository's row above.
     * RUNTIME name first: `libglib-2.0.so` is the -dev symlink, `.so.0`
     * is what the runtime package ships. The alias name IS the -l flag
     * (-lglib-2.0 is the real linker name; -lglib names nothing
     * anywhere), and it is VERSIONED because glib-2.0's ABI major is
     * part of that name. GI 7a's mainloop fixtures bound the soname
     * DIRECTLY before this row existed, which cost them the -l and both
     * -I flags — i.e. every automated native gate (GIR5). */
    static const char *const glib_lib[] = {"libglib-2.0.so.0", "libglib-2.0.so",
                                           "libglib-2.0.0.dylib",
                                           "libglib-2.0.dylib", NULL};
    /* GLib's two upper stacks (GIR8), by the same three rules again:
     * RUNTIME `.so.0` first (the unversioned `.so` is the -dev symlink),
     * the alias name IS the -l flag (-lgobject-2.0 / -lgio-2.0), and the
     * ABI major is part of that name.
     *
     * They are SEPARATE aliases from glib-2.0 and from each other because
     * they are separate shared objects: the linker will not resolve a
     * symbol through an indirect DT_NEEDED (`DSO missing from command
     * line`), so a program calling `g_object_unref` needs -lgobject-2.0
     * on its own command line even though libgio-2.0 depends on it —
     * MEASURED while wiring the 7b signal fixture, whose Gio cancellable
     * and GObject signal/unref calls therefore name two libs. The VM's
     * dlopen is laxer (a handle searches its dependencies), so a
     * single-alias fixture BINDS on the VM and fails to LINK natively —
     * the backend-divergence shape, and the reason the rows are split
     * even though one dlopen would have served the VM. */
    static const char *const gobject_lib[] = {
        "libgobject-2.0.so.0", "libgobject-2.0.so", "libgobject-2.0.0.dylib",
        "libgobject-2.0.dylib", NULL};
    static const char *const gio_lib[] = {"libgio-2.0.so.0", "libgio-2.0.so",
                                          "libgio-2.0.0.dylib",
                                          "libgio-2.0.dylib", NULL};
    /* GTK 4 (GTK4-NATIVE), by the same three rules once more: the
     * RUNTIME `.so.1` first (`libgtk-4.so` is the -dev symlink, and
     * this box is the live proof the distinction matters — it carries
     * GTK 3 runtime-only, which is why `gtk_hello.velo` can never be
     * more than a VM fixture here), the alias name IS the -l flag
     * (-lgtk-4), and the ABI major belongs to that name.
     *
     * GTK 3 deliberately gets NO row. An alias buys two things over a
     * bare soname — the -l and the -I — and a runtime-only GTK 3 can
     * use neither: its emitted C has no headers to compile against, so
     * the alias would be a promise the box cannot keep. The GTK 3 demo
     * keeps spelling `lib="libgtk-3.so.0"` for exactly that reason,
     * and that pairing is what the two demos pin between them. */
    static const char *const gtk4_lib[] = {"libgtk-4.so.1", "libgtk-4.so",
                                           "libgtk-4.1.dylib", "libgtk-4.dylib",
                                           NULL};
    /* The RUNTIME name first, sqlite3's reasoning; the alias name IS the
     * -l flag (-lpq — the GI review's lesson), and libpq's soname has
     * been .5 across every major since PostgreSQL 8. This is the `pq`
     * standard module's library. */
    static const char *const pq_lib[] = {"libpq.so.5", "libpq.so",
                                         "libpq.5.dylib", "libpq.dylib", NULL};
    /* CUDA. The DRIVER library: `libcuda.so.1` is what the
     * NVIDIA driver package installs (the unversioned name is a -dev
     * symlink some boxes lack). The alias name IS the -l flag (-lcuda).
     * No macOS rows: CUDA has no current macOS driver. */
    static const char *const cuda_lib[] = {"libcuda.so.1", "libcuda.so", NULL};
    /* NVRTC, the TOOLKIT's run-time compiler: its soname carries the
     * toolkit MAJOR (13 on the dev box, 12 the previous line), newest first;
     * the unversioned -dev name last. It lives in the toolkit's lib64,
     * which a toolkit install puts on the loader path (ld.so.conf.d) but NOT
     * on the linker's: `--link-libs` adds the matching -L (the
     * library-directory row below). */
    static const char *const nvrtc_lib[] = {"libnvrtc.so.13", "libnvrtc.so.12",
                                            "libnvrtc.so", NULL};
    /* OpenCL: the Khronos ICD loader (ocl-icd), which dispatches to every
     * vendor driver /etc/OpenCL/vendors names; the runtime soname first
     * (the unversioned one is a -dev symlink). The alias IS the -l flag
     * (-lOpenCL). No macOS row: Apple's OpenCL is a framework. */
    static const char *const opencl_lib[] = {"libOpenCL.so.1", "libOpenCL.so",
                                             NULL};

    if (strcmp(spec, "m") == 0) {
        return math_lib;
    }
    if (strcmp(spec, "c") == 0) {
        return c_lib;
    }
    if (strcmp(spec, "sqlite3") == 0) {
        return sqlite_lib;
    }
    if (strcmp(spec, "girepository-1.0") == 0) {
        return gi_lib;
    }
    if (strcmp(spec, "glib-2.0") == 0) {
        return glib_lib;
    }
    if (strcmp(spec, "gobject-2.0") == 0) {
        return gobject_lib;
    }
    if (strcmp(spec, "gio-2.0") == 0) {
        return gio_lib;
    }
    if (strcmp(spec, "gtk-4") == 0) {
        return gtk4_lib;
    }
    if (strcmp(spec, "pq") == 0) {
        return pq_lib;
    }
    if (strcmp(spec, "cuda") == 0) {
        return cuda_lib;
    }
    if (strcmp(spec, "nvrtc") == 0) {
        return nvrtc_lib;
    }
    if (strcmp(spec, "OpenCL") == 0) {
        return opencl_lib;
    }
#endif
    return NULL;
}

/* The include tables live at file scope because ONE of these lists is
 * read by two rows: glib's own include dir is where `glib-2.0` finds
 * <glib.h> AND the companion `girepository-1.0` needs, since
 * <girepository.h> pulls <glib-object.h>. Two copies of a directory
 * list is exactly the drifted-duplicate shape the project forbids. */

/* Only the aliases whose headers hide off the default path have a row;
 * m/c/sqlite3 need no -I and return NULL like a non-alias. Order: the
 * Debian-family spelling first (this project's dev boxes), then the
 * common source-install prefix — the CALLER probes <dir>/<header>
 * existence, so a wrong-for-this-box entry costs a stat, not a lie.
 * POSIX spellings only, on purpose (unlike the lib table's two arms):
 * Windows has no fixed include prefix — vcpkg/MSYS2 roots move — so a
 * Windows caller finds no candidate and prints nothing, which IS the
 * honest answer there. */
static const char *const g_pq_inc[] = {"/usr/include/postgresql",
                                       "/usr/local/include/postgresql",
                                       "/usr/local/include", NULL};
static const char *const g_gi_inc[] = {
    "/usr/include/gobject-introspection-1.0",
    "/usr/local/include/gobject-introspection-1.0",
    "/opt/homebrew/include/gobject-introspection-1.0", NULL};
static const char *const g_glib_inc[] = {
    "/usr/include/glib-2.0", "/usr/local/include/glib-2.0",
    "/opt/homebrew/include/glib-2.0", NULL};
/* CUDA: <cuda.h> and <nvrtc.h> ship in the TOOLKIT's include
 * dir, the conventional prefix first (a distro package that puts them in
 * /usr/include needs no row and finds none here, which is the honest
 * answer). */
/* x86-64 toolkit layouts only (`targets/x86_64-linux`); an aarch64
 * (`sbsa-linux`) toolkit gets no row yet and prints nothing. */
static const char *const g_cuda_inc[] = {
    "/usr/local/cuda/include", "/usr/local/cuda/targets/x86_64-linux/include",
    NULL};

/* glibconfig.h is GENERATED at GLib's build time and therefore lives in
 * a LIBDIR, not an include prefix: Debian multiarch spells it per
 * triplet, Fedora uses /usr/lib64, a source install /usr/local/lib. The
 * marker probe makes an ABSENT wrong-arch entry cost only a stat — but
 * a co-installed cross-dev package HAS the marker in the other arch's
 * dir too (review: first-hit-wins would then hand the native compile a
 * glibconfig.h with the wrong GLIB_SIZEOF_*, the confidently-wrong-flag
 * class T-INCLUDE rejected), so the COMPILING arch's triplet is listed
 * first: velo is built for the same target as the C it flags. */
static const char *const g_glibconfig_inc[] = {
#if defined(__aarch64__)
    "/usr/lib/aarch64-linux-gnu/glib-2.0/include",
    "/usr/lib/x86_64-linux-gnu/glib-2.0/include",
#else
    "/usr/lib/x86_64-linux-gnu/glib-2.0/include",
    "/usr/lib/aarch64-linux-gnu/glib-2.0/include",
#endif
    "/usr/lib64/glib-2.0/include",
    "/usr/local/lib/glib-2.0/include",
    "/opt/homebrew/lib/glib-2.0/include",
    NULL};

/* GTK 4 (GTK4-NATIVE). `<gtk/gtk.h>` is the ONE header GTK lets a
 * program include, and it drags a stack of siblings in with it — so
 * this alias has by far the longest companion list here, and every
 * entry on it was MEASURED rather than transcribed. `pkg-config
 * --cflags gtk4` prints SEVENTEEN -I dirs on this box; compiling the
 * demo's emitted C with the set below (nine dirs: this primary, glib's
 * two, and six more) succeeds, and each of the six was added only when
 * the compiler demanded its marker by name. The eight pkg-config names
 * with no row here — fribidi, freetype2, libpng16, pixman-1, glycin-2,
 * libmount, blkid, sysprof-6 — are wanted by pango's and gdk-pixbuf's
 * own *implementations*, not by anything `<gtk/gtk.h>` reaches, and
 * adding them anyway would be eight more chances to inject a
 * confidently wrong prefix for no compile that needs it.
 *
 * pkg-config also prints `-mfpmath=sse -msse -msse2` for graphene.
 * They are not include dirs and this flag prints none of their kind;
 * they are also moot on x86-64, where SSE2 is baseline. */
static const char *const g_gtk4_inc[] = {"/usr/include/gtk-4.0",
                                         "/usr/local/include/gtk-4.0", NULL};
static const char *const g_cairo_inc[] = {"/usr/include/cairo",
                                          "/usr/local/include/cairo", NULL};
static const char *const g_pango_inc[] = {"/usr/include/pango-1.0",
                                          "/usr/local/include/pango-1.0", NULL};
static const char *const g_harfbuzz_inc[] = {
    "/usr/include/harfbuzz", "/usr/local/include/harfbuzz", NULL};
static const char *const g_gdkpixbuf_inc[] = {
    "/usr/include/gdk-pixbuf-2.0", "/usr/local/include/gdk-pixbuf-2.0", NULL};
static const char *const g_graphene_inc[] = {
    "/usr/include/graphene-1.0", "/usr/local/include/graphene-1.0", NULL};

/* graphene-config.h is glibconfig.h's exact twin — GENERATED at build
 * time, so it lives in a LIBDIR and not an include prefix — and the
 * candidate order carries the same reasoning: a co-installed cross-dev
 * package has the marker in the OTHER arch's dir too, and first-hit
 * wins, so the COMPILING arch's triplet is listed first. */
static const char *const g_grapheneconfig_inc[] = {
#if defined(__aarch64__)
    "/usr/lib/aarch64-linux-gnu/graphene-1.0/include",
    "/usr/lib/x86_64-linux-gnu/graphene-1.0/include",
#else
    "/usr/lib/x86_64-linux-gnu/graphene-1.0/include",
    "/usr/lib/aarch64-linux-gnu/graphene-1.0/include",
#endif
    "/usr/lib64/graphene-1.0/include", "/usr/local/lib/graphene-1.0/include",
    NULL};

/* A row per alias-with-companions. `glib-2.0` already has <glib.h> from
 * its primary row and needs only the config dir (and `gobject-2.0` /
 * `gio-2.0` share that exact answer — same prefix, same generated
 * header); `girepository-1.0` needs BOTH of glib's dirs on top of its
 * own, because <girepository.h> includes <glib-object.h>. Adding a
 * future alias is a row here, not new code in the caller. */
static const velo_dynlib_include_companion_t g_glib_companions[] = {
    {"glibconfig.h", g_glibconfig_inc}, {NULL, NULL}};
static const velo_dynlib_include_companion_t g_gi_companions[] = {
    {"glib.h", g_glib_inc}, {"glibconfig.h", g_glibconfig_inc}, {NULL, NULL}};
/* GTK 4's eight groups, in the order the compiler asked for them (the
 * measurement is written up at g_gtk4_inc). glib's two are shared BY
 * REFERENCE with the rows above rather than copied, for the reason the
 * file-scope comment gives: two copies of a directory list drift. */
static const velo_dynlib_include_companion_t g_gtk4_companions[] = {
    {"glib.h", g_glib_inc},
    {"glibconfig.h", g_glibconfig_inc},
    {"cairo.h", g_cairo_inc},
    {"pango/pango.h", g_pango_inc},
    {"hb.h", g_harfbuzz_inc},
    {"gdk-pixbuf/gdk-pixbuf.h", g_gdkpixbuf_inc},
    {"graphene.h", g_graphene_inc},
    {"graphene-config.h", g_grapheneconfig_inc},
    {NULL, NULL}};

const char *const *
velo_dynlib_include_candidates(const char *spec)
{
    if (spec == NULL) {
        return NULL;
    }
    if (strcmp(spec, "pq") == 0) {
        return g_pq_inc;
    }
    if (strcmp(spec, "girepository-1.0") == 0) {
        return g_gi_inc;
    }
    /* GIR8: <gobject/gsignal.h> and <gio/gio.h> ship in GLib's OWN
     * prefix (/usr/include/glib-2.0/gobject, .../gio) — one primary dir
     * for all three aliases, so this returns the SAME list rather than
     * copying it, and the glibconfig companion below follows. */
    if (strcmp(spec, "glib-2.0") == 0 || strcmp(spec, "gobject-2.0") == 0 ||
        strcmp(spec, "gio-2.0") == 0) {
        return g_glib_inc;
    }
    if (strcmp(spec, "gtk-4") == 0) {
        return g_gtk4_inc;
    }
    if (strcmp(spec, "cuda") == 0 || strcmp(spec, "nvrtc") == 0) {
        return g_cuda_inc;
    }
    return NULL;
}

const char *const *
velo_dynlib_libdir_candidates(const char *spec)
{
#if defined(VELO_PLATFORM_WINDOWS)
    (void)spec;
    return NULL; /* no fixed toolkit prefix there (the include table's rule) */
#else
    static const char *const cuda_libdir[] = {
        "/usr/local/cuda/lib64", "/usr/local/cuda/targets/x86_64-linux/lib",
        NULL};
    if (spec != NULL &&
        (strcmp(spec, "cuda") == 0 || strcmp(spec, "nvrtc") == 0)) {
        return cuda_libdir;
    }
#if defined(__APPLE__)
    /* Apple's ld searches /usr/lib and /usr/local/lib, not Apple-Silicon
     * Homebrew's libdir, where GLib and GI live. */
    static const char *const brew_libdir[] = {"/opt/homebrew/lib", NULL};
    if (spec != NULL &&
        (strcmp(spec, "girepository-1.0") == 0 ||
         strcmp(spec, "glib-2.0") == 0 || strcmp(spec, "gobject-2.0") == 0 ||
         strcmp(spec, "gio-2.0") == 0)) {
        return brew_libdir;
    }
#endif
    return NULL;
#endif
}

const char *
velo_dynlib_import_lib(const char *name)
{
    static const struct {
        const char *name;
        const char *base; /* NULL: the CRT, linked implicitly */
    } rows[] = {{"m", NULL},
                {"c", NULL},
                {"pq", "libpq"},
                {"ssl", "libssl"},
                {"crypto", "libcrypto"}};
    if (name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        if (strcmp(rows[i].name, name) == 0) {
            return rows[i].base;
        }
    }
    return name;
}

const velo_dynlib_include_companion_t *
velo_dynlib_include_companions(const char *spec)
{
    if (spec == NULL) {
        return NULL;
    }
    if (strcmp(spec, "glib-2.0") == 0 || strcmp(spec, "gobject-2.0") == 0 ||
        strcmp(spec, "gio-2.0") == 0) {
        return g_glib_companions;
    }
    if (strcmp(spec, "girepository-1.0") == 0) {
        return g_gi_companions;
    }
    if (strcmp(spec, "gtk-4") == 0) {
        return g_gtk4_companions;
    }
    /* pq's libpq-fe.h is self-contained: one dir is the whole answer. */
    return NULL;
}
