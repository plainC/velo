#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Selftest for tools/gi_bind.sh (gitea #35 slice 2): the generator's
# arms against the REAL GLib typelib — generation, the end-to-end round
# trip (generate → import → call through the FFI, asserting only
# version-stable facts), the decline-don't-misbind skips, and the
# usage/missing-typelib fatals. Skips 77 without a built velo or
# without libgirepository (the same runtime detection posture as the
# system row: a GI-less box is a supported configuration).

set -eu

self=$(cd "$(dirname "$0")" && pwd)
# Every program run below is command-substituted through the bounded
# capture (gitea #656): a runaway fails its arm by name, never grows this shell.
# shellcheck disable=SC1091
. "$self/memcap.sh"

# The tool under test with VELO_BIN pointed at this velo, through that capture
# (stdout and stderr merged, the `2>&1` every arm reads).
tool_out()
{
    velo_memcap_capture --merge env VELO_BIN="$velo" "$tool" "$@"
}
tool=$self/gi_bind.sh
velo=${VELO_BIN:-$self/../build/src/velo}
[ -x "$velo" ] || { echo "gi_bind_selftest: no velo at $velo" >&2; exit 77; }
# ldconfig lives in /sbin, which a restricted PATH (some ctest/CI
# environments) may lack — try the known homes explicitly so a PATH
# quirk cannot demote the gate to a silent skip.
have_gi=0
for lc in ldconfig /sbin/ldconfig /usr/sbin/ldconfig; do
    if "$lc" -p 2>/dev/null | grep -q "libgirepository-1\.0\.so"; then
        have_gi=1
        break
    fi
done
# macOS has no ldconfig: Homebrew's libdirs are where velo's dlopen looks
# (src/velo/core/dynlib.c).
for d in /opt/homebrew/lib /usr/local/lib; do
    [ "$have_gi" -eq 0 ] && [ "$(uname -s)" = Darwin ] &&
        [ -e "$d/libgirepository-1.0.dylib" ] && have_gi=1
done
if [ "$have_gi" -eq 0 ]; then
    echo "gi_bind_selftest: libgirepository not detected — skipping" >&2
    exit 77
fi

dir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_gi_bind_XXXXXX")
trap 'rm -rf "$dir"' EXIT INT TERM
fails=0

fail()
{
    echo "gi_bind_selftest: FAIL: $1" >&2
    fails=$((fails + 1))
}

# 1. Generation + the round trip. bit_storage(255) == 8 is mathematics,
#    not a library table; spaced_primes_closest(20) > 20 is the
#    function's contract — both survive any GLib version.
if ! VELO_BIN="$velo" "$tool" GLib 2.0 '<glib.h>' glib-2.0 \
         bit_storage spaced_primes_closest checksum_type_get_length \
         main_context_default main_context_get_thread_default \
         > "$dir/glib.velo"; then
    fail "generation exited nonzero"
fi
grep -q 'name="g_bit_storage"' "$dir/glib.velo" ||
    fail "generated module lacks g_bit_storage"
# Slice 3, one assert per admitted shape: an ENUM argument maps to i32;
# a transfer-none OBJECT return becomes a generated opaque handle named
# by its GTYPE name (short GI names collide across libraries — the
# review's Gtk-3.0 GdkWindow/GtkWindow repro); TWO functions returning
# the same type yield EXACTLY ONE struct declaration (the dedup — a
# seen-set bug caught in-slice and pinned here).
grep -q 'checksum_type: i32' "$dir/glib.velo" ||
    fail "enum argument did not map to i32"
[ "$(grep -c '^struct GMainContext$' "$dir/glib.velo")" -eq 1 ] ||
    fail "expected exactly one GMainContext struct declaration"
grep -q -- '-> GMainContext' "$dir/glib.velo" ||
    fail "handle return not typed"
cat > "$dir/use.velo" <<'EOF'
"""Round-trip probe over the generated module."""

import glib

task main() -> int:
    """Version-stable assertions only."""
    if glib.bit_storage(255) != 8:
        print("bit_storage wrong")
        return 1
    if glib.spaced_primes_closest(20) <= 20:
        print("spaced_primes_closest wrong")
        return 1
    ctx: glib.GMainContext = glib.main_context_default()
    if ctx == None:
        print("main_context_default returned NULL")
        return 1
    print("round trip ok")
    return 0
EOF
if out=$(cd "$dir" && velo_memcap_capture --merge "$velo" --quiet use.velo); then
    case "$out" in
    *"round trip ok"*) : ;;
    *) fail "round trip: $out" ;;
    esac
else
    fail "round-trip probe exited nonzero: $out"
fi

# 2. The skips name their reasons — ONE ARM PER ADMISSION RULE (review
#    SF3: with only strdup here, neutering the direction and throws
#    guards left the gate green — a comment claiming coverage the arms
#    lacked): strdup = the keyword guard (its arg is named `str`;
#    its once-skipped transfer-full return now BINDS, next arm);
#    get_charset = out/inout;
#    ascii_string_to_signed = the keyword guard's second face (throws
#    GRADUATED in 6b — arm 2c is the positive pin); malloc = pointer
#    return; clear_error = the void-throws fence;
#    atomic_ref_count_inc = pointer argument (the review-reproduced
#    SEGFAULT shape). is_method has no arm ON PURPOSE: it never fires
#    at namespace level (censused across GLib/GObject/Gio/Gtk) — the
#    guard stands for the object-methods arc and is documented as
#    unpinnable at its site.
out=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
          strdup get_charset ascii_string_to_signed malloc \
          atomic_ref_count_inc clear_error) ||
    fail "skip run exited nonzero"
# strdup's transfer-full return is BINDABLE since T-CAP (a) — but its
# ARGUMENT is literally named `str`, so the keyword guard fires first
# and the arm doubles as that guard's GLib face.
case "$out" in
*"# skipped: strdup (argument 'str' is a velo keyword)"*) : ;;
*) fail "strdup skip reason missing: $out" ;;
esac

# The transfer-full AXIS itself (T-CAP a): an owned utf8 return now
# BINDS with free="g_free" instead of skipping as would-leak — and the
# generated module round-trips with the frees firing (ASan-validated
# in-slice: 301 calls, zero leaks).
tf=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
         markup_escape_text) || fail "transfer-full run exited nonzero"
case "$tf" in
*'free="g_free"'*) : ;;
*) fail "transfer-full return did not bind with free=: $tf" ;;
esac
case "$out" in
*"# skipped: get_charset (an out/inout argument)"*) : ;;
*) fail "out/inout skip reason missing: $out" ;;
esac
# A throws function does not skip early. ascii_string_to_signed walks its arguments and its
# first (named `str`) trips the keyword guard; the assertion is that
# the reason is anything but "throws GError". The throws
# arc's positive arm is 2c below.
case "$out" in
*"# skipped: ascii_string_to_signed (throws GError"*)
    fail "the retired throws skip fired" ;;
*"# skipped: ascii_string_to_signed (argument 'str' is a velo keyword)"*)
    : ;;
*) fail "ascii_string_to_signed skip reason missing: $out" ;;
esac
case "$out" in
*"# skipped: malloc (pointer return"*) : ;;
*) fail "pointer-return skip reason missing: $out" ;;
esac
# The 6b void-throws fence is LOAD-BEARING, not cosmetic: lifted, a
# g_clear_error binding derives to a BARE GError result and the
# generated wrapper's tuple destructure does not type-check — a green
# gate over a generator producing broken modules. clear_error is the
# rule's version-stable GLib face (>= 2.2).
case "$out" in
*"# skipped: clear_error (throws with a void return"*) : ;;
*) fail "void-throws skip reason missing: $out" ;;
esac
case "$out" in
*"# skipped: atomic_ref_count_inc (argument 'arc': pointer"*) : ;;
*) fail "pointer-arg skip reason missing: $out" ;;
esac
case "$out" in
*'name="g_strdup"'*|*'name="g_malloc"'*) fail "a refused shape was emitted" ;;
*) : ;;
esac

# 2a2. GRADUATED (slice 5): a transfer-full OBJECT return now BINDS —
#      ownership follows the stdlib's manual-release convention, and a
#      typed unref over g_object_unref is emitted beside the handle
#      (round-trip ASan-validated in-slice: 50 owned backends, 0 leaks
#      with the unref, 202 leak lines without). The remaining
#      transfer-full fence is the BOXED kind (no portable releaser in
#      GI) — dbus_gvalue_to_gvariant pins it. Plus the CALLBACK-typed
#      argument (the signals arc).
out=$(tool_out Gio 2.0 '<gio/gio.h>' libgio-2.0.so.0 \
          keyfile_settings_backend_new dbus_gvalue_to_gvariant) ||
    fail "Gio slice-5 run exited nonzero"
case "$out" in
*'name="g_keyfile_settings_backend_new"'*) : ;;
*) fail "transfer-full object return did not bind: $out" ;;
esac
case "$out" in
*"task g_settings_backend_unref(self: GSettingsBackend) -> None"*) : ;;
*) fail "typed unref not emitted beside the object handle: $out" ;;
esac
case "$out" in
*"# skipped: dbus_gvalue_to_gvariant (transfer-full boxed return has no portable releaser)"*) : ;;
*) fail "boxed transfer-full skip reason missing: $out" ;;
esac

# 2a2b. The FUNDAMENTAL fence (the slice-5 review's Blocker: GI's
#       "object" kind is not "GObject-derived" — GParamSpec is an
#       object-kind NON-GObject, and g_object_unref on one fails its
#       G_IS_OBJECT assertion, or corrupts under G_DISABLE_CHECKS; 13
#       param_spec constructors briefly flipped to owned returns with
#       exactly that broken release). A fundamental classifies as the
#       boxed kind: param_spec_int must SKIP, and no GParam unref may
#       exist.
out=$(tool_out GObject 2.0 '<glib-object.h>' \
          libgobject-2.0.so.0 param_spec_int) ||
    fail "GObject fundamental run exited nonzero"
case "$out" in
*"# skipped: param_spec_int (transfer-full boxed return has no portable releaser)"*) : ;;
*) fail "fundamental fence missing: $out" ;;
esac
case "$out" in
*"_unref(self:"*) fail "a fundamental got an unref binding" ;;
*) : ;;
esac

# 2a2c. A struct-kind handle gets NO unref (review SF4: forcing
#       handle_is_object true emitted g_main_context_unref over
#       g_object_unref — GMainContext is not a GObject — and only an
#       unrelated arm reddened). The GLib module from arm 1 has
#       struct-kind handles only.
grep -q "_unref(self:" "$dir/glib.velo" &&
    fail "a struct-kind handle got an unref binding"
# atexit is DEPRECATED (GLib 2.32) but fails loudly if it ever leaves
# the typelib; the non-deprecated callback carriers (timeout_add) trip
# the `priority` keyword guard first.
out=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
          atexit) || fail "callback-skip run exited nonzero"
case "$out" in
*"# skipped: atexit (argument 'func': interface type not mappable yet)"*) : ;;
*) fail "callback skip reason missing: $out" ;;
esac

# 2a3. The NULL-GType-name guard (review SF2 — the entire NULL-marshal
#      safety story rests on the cname == "" check: neutered, GLib
#      emitted `@extern[name=" *"] struct Data`): a NON-REGISTERED
#      struct skips on the arg side (hook_destroy) AND the return side
#      (async_queue_new); a GInterface return (Gio content_type_get_icon)
#      is the same refusal's third face.
out=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
          hook_destroy async_queue_new) ||
    fail "null-gtype run exited nonzero"
case "$out" in
*"# skipped: hook_destroy (argument 'hook_list': interface type not mappable yet)"*) : ;;
*) fail "non-registered arg skip reason missing: $out" ;;
esac
case "$out" in
*"# skipped: async_queue_new (return interface type not mappable yet)"*) : ;;
*) fail "non-registered return skip reason missing: $out" ;;
esac
case "$out" in
*'name=" *"'*) fail "a NULL GType name reached an emitted declaration" ;;
*) : ;;
esac
out=$(tool_out Gio 2.0 '<gio/gio.h>' libgio-2.0.so.0 \
          content_type_get_icon) ||
    fail "ginterface run exited nonzero"
case "$out" in
*"# skipped: content_type_get_icon (return interface type not mappable yet)"*) : ;;
*) fail "GInterface skip reason missing: $out" ;;
esac

# 2a4. The COLLISION class end to end (review Blocker: GdkWindow and
#      GtkWindow are both GI-named "Window"; short-named structs made
#      the module unparseable behind exit 0): a full Gtk-3.0 module
#      must PARSE. Skips quietly when Gtk 3 is not on the box.
if ldconfig -p 2>/dev/null | grep -q "libgtk-3\.so\.0" ||
   /sbin/ldconfig -p 2>/dev/null | grep -q "libgtk-3\.so\.0"; then
    VELO_BIN="$velo" "$tool" Gtk 3.0 '<gtk/gtk.h>' libgtk-3.so.0 \
        > "$dir/gtk3.velo" 2>/dev/null || fail "Gtk-3.0 generation failed"
    cat > "$dir/usegtk3.velo" <<'EOF'
"""Gtk-3.0 parse probe (the collision class)."""

import gtk3

task main() -> int:
    """Parsing IS the assertion."""
    return 0
EOF
    if ! (cd "$dir" && "$velo" --quiet usegtk3.velo > /dev/null 2>&1); then
        fail "the generated Gtk-3.0 module does not parse"
    fi
fi

# 2b. The keyword guard (review Blocker 2): Gio's content_type_is_unknown
#     carries an argument literally named `type` — emitted, the module
#     does not PARSE while the tool exits 0 behind a redirect.
out=$(tool_out Gio 2.0 '<gio/gio.h>' libgio-2.0.so.0 \
          content_type_is_unknown) || fail "Gio run exited nonzero"
case "$out" in
*"# skipped: content_type_is_unknown (argument 'type' is a velo keyword)"*) : ;;
*) fail "keyword skip reason missing: $out" ;;
esac

# 2c. The THROWS arc (slice 6b): a GError-throwing function binds as a
#     raw `_x(..., gerr: Out[GError])` plus a fallible wrapper, with the
#     one-per-module prelude (the GError VIEW, its releaser, the GIError
#     error struct). The round trip proves BOTH paths live against
#     GLib: success returns the widened int; failure carries a real
#     GError's domain/message into a `fail` and frees the GError —
#     version-stable facts only (domain nonzero, message non-empty).
#     spawn_check_wait_status: GLib >= 2.70, one in-arg, pure.
if ! VELO_BIN="$velo" "$tool" GLib 2.0 '<glib.h>' glib-2.0          spawn_check_wait_status > "$dir/glibthrow.velo" 2>&1; then
    fail "throws generation exited nonzero"
fi
grep -q 'name="g_spawn_check_wait_status"' "$dir/glibthrow.velo" ||
    fail "spawn_check_wait_status absent from the typelib — GLib < 2.70?"
grep -q '^struct GError:$' "$dir/glibthrow.velo" ||
    fail "throws prelude lacks the GError view"
grep -q '^error struct GIError:$' "$dir/glibthrow.velo" ||
    fail "throws prelude lacks the GIError error struct"
grep -q 'task _g_error_free(err: GError) -> None' "$dir/glibthrow.velo" ||
    fail "throws prelude lacks g_error_free"
grep -q 'gerr: Out\[GError\]) -> bool' "$dir/glibthrow.velo" ||
    fail "raw throws binding lacks the GError out-parameter"
grep -q -- '-> bool ! GIError:' "$dir/glibthrow.velo" ||
    fail "throws wrapper is not fallible"
cat > "$dir/usethrow.velo" <<'EOF'
"""Throws round trip: both paths, version-stable facts only."""

from glibthrow import spawn_check_wait_status, GIError

task main() -> int:
    """0 is a clean exit; 256 encodes a child exit of 1."""
    mut ok: int = 0
    match spawn_check_wait_status(0):
        case GIError(d, c, m):
            print("unexpected error")
        case v:
            if v:
                ok = 1
    match spawn_check_wait_status(256):
        case GIError(d, c, m):
            if d != 0 and len(m) > 0:
                print("throws round trip ok")
        case v:
            print("unexpected success")
    return ok
EOF
out=$(cd "$dir" && velo_memcap_capture --merge "$velo" --quiet usethrow.velo) && rc=0 || rc=$?
# main returns `ok`, which its own body sets to 1 on the success path (the
# first match's `v` is truthy) — so since gitea #271 (the exit status is
# always main's own masked result, not always 0) the CORRECT exit code
# here is 1, not 0. Assert it explicitly rather than dropping the exit
# check: a real crash before the print would leave `out` empty too, but
# checking the code keeps this a positive assertion, not a weaker one.
if [ "$rc" -eq 1 ]; then
    case "$out" in
    *"throws round trip ok"*) : ;;
    *) fail "throws round trip: $out" ;;
    esac
else
    fail "throws round-trip probe exited $rc (want 1): $out"
fi

# 2d. The filename-tag admission (rode in with 6b): an OS-encoded
#     filename ARGUMENT binds as str (returns keep their skip — the
#     free= logic keys on utf8 deliberately). g_file_test("/", IS_DIR=4)
#     is a version-stable fact.
if ! VELO_BIN="$velo" "$tool" GLib 2.0 '<glib.h>' glib-2.0          file_test > "$dir/glibfile.velo" 2>&1; then
    fail "filename generation exited nonzero"
fi
# The return is `bool` since T-BOOL (gboolean IS the int-width C
# boolean velo bool now names).
grep -q 'task file_test(filename: str, test: i32) -> bool' \
    "$dir/glibfile.velo" ||
    fail "filename argument did not bind as str"
cat > "$dir/usefile.velo" <<'EOF'
"""Filename-argument round trip."""

import glibfile

task main() -> int:
    """G_FILE_TEST_IS_DIR = 4 (ABI-frozen); "/" is a directory."""
    return int(glibfile.file_test("/", 4))
EOF
# main has no print() at all -- its only signal is its own return value,
# is the exit status (int(True) masks to 1): check `rc` directly rather
# than a stdout pattern that would now match trivially against an EMPTY
# string on any exit code.
out=$(cd "$dir" && velo_memcap_capture --merge "$velo" --quiet usefile.velo) && rc=0 || rc=$?
if [ "$rc" -ne 1 ]; then
    fail "file_test round trip: exited $rc (want 1): $out"
fi

# 2e. The gi_strv slice: a zero-terminated GI_ARRAY_TYPE_C argument of
#     utf8 elements binds as List[str] (reusing the closed T-CAP b
#     `@extern` capability). strjoinv's separator+array PLUS the
#     round trip prove the shape actually crosses the FFI, not merely
#     that the generator prints the right text; strv_length is a second,
#     differently-shaped (bool-free, u32-returning) callsite of the same
#     detection so one lucky match cannot be the whole story.
if ! VELO_BIN="$velo" "$tool" GLib 2.0 '<glib.h>' glib-2.0 \
         strjoinv strv_length > "$dir/glibstrv.velo" 2>&1; then
    fail "gi_strv generation exited nonzero"
fi
grep -q 'task strjoinv(separator: str, str_array: List\[str\]) -> str' \
    "$dir/glibstrv.velo" ||
    fail "zero-terminated utf8 array argument did not bind as List[str] (strjoinv)"
grep -q 'task strv_length(str_array: List\[str\]) -> u32' \
    "$dir/glibstrv.velo" ||
    fail "zero-terminated utf8 array argument did not bind as List[str] (strv_length)"
cat > "$dir/usestrv.velo" <<'EOF'
"""List[str] array-argument round trip: g_strjoinv / g_strv_length."""

import glibstrv

task main() -> int:
    """"a,b,c" and 3 are library facts (string-join, array length), not
    version-fragile GLib internals."""
    joined: str = glibstrv.strjoinv(",", ["a", "b", "c"])
    if joined != "a,b,c":
        print(f"strjoinv wrong: {joined}")
        return 1
    if int(glibstrv.strv_length(["a", "b", "c"])) != 3:
        print("strv_length wrong")
        return 1
    print("array round trip ok")
    return 0
EOF
if out=$(cd "$dir" && velo_memcap_capture --merge "$velo" --quiet usestrv.velo); then
    case "$out" in
    *"array round trip ok"*) : ;;
    *) fail "array round trip: $out" ;;
    esac
else
    fail "array round-trip probe exited nonzero: $out"
fi

# T-CAP c (gitea #35): base64_encode's `(const guint8 *data, gsize len)`
# is GI's own textbook length-carrying-array shape, and the ruled
# capability this slice implements — it BINDS as List[u8] with
# array_len="len" (see docs/gi-binder.md's T-CAP c row). byte_array_sort's `array` argument stays a SEPARATE
# fenced shape (a GByteArray, GI_ARRAY_TYPE != C) — proving the kind
# check and the zero-terminated/counted-array check are distinct gates,
# not one guard doing both jobs by accident.
out=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
          base64_encode byte_array_sort) ||
    fail "array-decline run exited nonzero"
case "$out" in
*'@extern[header="<glib.h>", name="g_base64_encode", lib="glib-2.0", free="g_free", array_len="len"]'*)
    : ;;
*) fail "base64_encode did not bind as a counted List[u8] array: $out" ;;
esac
case "$out" in
*"task base64_encode(data: List[u8]) -> str"*) : ;;
*) fail "base64_encode's signature is not the expected List[u8] shape: $out" ;;
esac
case "$out" in
*"# skipped: byte_array_sort (argument 'array': a GByteArray array is not mappable yet)"*)
    : ;;
*) fail "non-C-array-kind skip reason missing: $out" ;;
esac

# The end-to-end round trip through the REAL binding: base64("hi") is a
# library fact (RFC 4648), not a version-fragile GLib internal.
cat > "$dir/usebase64.velo" <<'EOF'
"""base64_encode round trip: a counted List[u8] argument."""

import glibb64

task main() -> int:
    """"aGk=" is base64("hi") — RFC 4648, not a GLib internal."""
    h: str = glibb64.base64_encode([104, 105])
    if h != "aGk=":
        print(f"base64_encode wrong: {h}")
        return 1
    print("base64 round trip ok")
    return 0
EOF
if out=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
             base64_encode > "$dir/glibb64.velo"); then
    :
else
    fail "base64_encode generation exited nonzero: $out"
fi
if out=$(cd "$dir" && velo_memcap_capture --merge "$velo" --quiet usebase64.velo); then
    case "$out" in
    *"base64 round trip ok"*) : ;;
    *) fail "base64 round trip: $out" ;;
    esac
else
    fail "base64 round-trip probe exited nonzero: $out"
fi

# decline-don't-misbind, the NEW teeth: a SECOND counted-array parameter
# on one declaration (compute_hmac_for_data's key+data is a live GLib
# instance) must still skip — array_len= is one string per declaration,
# so binding both would silently drop the first array's length pairing.
# Caught here rather than only by the checker's own one-array rule (a
# generated module that fails to TYPE-CHECK is still a worse failure
# mode than a printed skip).
out=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
          compute_hmac_for_data) ||
    fail "second-counted-array-decline run exited nonzero"
case "$out" in
*"# skipped: compute_hmac_for_data (argument 'data': a second counted array parameter is not supported yet — array_len= binds only one per declaration)"*)
    : ;;
*) fail "second-counted-array skip reason missing: $out" ;;
esac

# The TRANSFER fence (review Blocker): g_strfreev's zero-terminated utf8
# argument is <parameter transfer-ownership="full"> — GLib's own strv
# DESTRUCTOR. Admitted unguarded (the shape alone looks identical to
# strjoinv's borrowed array) it is a live double-free: extern_marshal
# borrows each element's bytes, the callee frees them plus the array
# block, and velo frees the same memory again on return — reproduced
# under ASan in review. It must skip with a reason naming TRANSFER, not
# the shape reasons above (both of which g_strfreev's argument passes).
out=$(tool_out GLib 2.0 '<glib.h>' glib-2.0 \
          strfreev) || fail "transfer-full array run exited nonzero"
case "$out" in
*"# skipped: strfreev (argument 'str_array': a transfer-full/container array argument would be freed by the callee)"*)
    : ;;
*) fail "transfer-full array skip reason missing: $out" ;;
esac
case "$out" in
*'name="g_strfreev"'*) fail "a transfer-full array argument was emitted" ;;
*) : ;;
esac

# 3. A missing typelib is a loud failure (exit 1 + a # comment naming
#    it), never an empty module a redirect would silently trust.
rc=0
out=$(tool_out NoSuchNs 9.9 '<x.h>' libx.so) || rc=$?
[ "$rc" -eq 1 ] || fail "missing-typelib exit $rc, want 1"
case "$out" in
*"cannot load typelib NoSuchNs-9.9"*) : ;;
*) fail "missing-typelib reason absent: $out" ;;
esac

# 4. Usage is exit 2 with the usage text; a missing binary is exit 2
#    from the WRAPPER (its own arm — the usage path never runs).
rc=0
out=$(velo_memcap_capture --merge env VELO_BIN=/nonexistent "$tool" GLib 2.0 x y) || rc=$?
[ "$rc" -eq 2 ] || fail "no-binary arm exit $rc, want 2"
case "$out" in
*"no velo binary"*) : ;;
*) fail "no-binary arm reason missing: $out" ;;
esac

# 4b. Usage is exit 2 with the usage text.
rc=0
out=$(tool_out GLib) || rc=$?
[ "$rc" -eq 2 ] || fail "usage arm exit $rc, want 2"
case "$out" in
*"usage:"*) : ;;
*) fail "usage arm printed no usage text: $out" ;;
esac

# The bounded capture every arm above reads through (gitea #656): a velo
# program printing ~2.4 MB against VELO_HARNESS_OUT_MB=1 comes back as exit
# 125 and a NAMED runaway, its output never read into this shell.
cat >"$dir/loud.velo" <<'LOUD'
"""Prints about 2.4 MB, then returns."""

task main() -> int:
    """Print 40000 lines of 60 characters."""
    for i in range(40000):
        print("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx")
    return 0
LOUD
rc=0
out=$(VELO_HARNESS_OUT_MB=1 &&
    export VELO_HARNESS_OUT_MB &&
    velo_memcap_capture --merge "$velo" --quiet "$dir/loud.velo") || rc=$?
[ "$rc" -eq 125 ] || fail "runaway arm exit $rc, want 125"
case "$out" in
*"OUTPUT RUNAWAY"*) : ;;
*) fail "runaway arm did not name OUTPUT RUNAWAY: $(printf '%.200s' "$out")" ;;
esac

if [ "$fails" -ne 0 ]; then
    echo "gi_bind_selftest: $fails failure(s)" >&2
    exit 1
fi
echo "gi_bind_selftest: all arms ok"
