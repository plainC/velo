/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_json_derive.c
 * @brief `@derive[json]` on a struct, an enum and a sum type (gitea #1126):
 *        both backends answer the ABSOLUTE text below
 *        (tests/lang_cases/codegen/86_json_derive.velo and
 *        87_json_derive_sum.velo spell each case), plus derived types in an
 *        imported module.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/stdlib.h"
#include "velo/lang/typecheck.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every field kind decodes; encode writes struct members in field order and
 * a None struct as null; `json.encode[T]` is the same call. */
void
test_json_derive_roundtrip(void)
{
    static const char kEnc[] =
        "{\"name\":\"ann\",\"age\":-3,\"ok\":true,\"tags\":[\"a\",\"b\"],"
        "\"pts\":[{\"x\":1,\"y\":2.5},{\"x\":2,\"y\":0.1}],"
        "\"grid\":[[1],[],[2,3]],\"meta\":{\"k\":9,\"j\":8},"
        "\"home\":null,\"away\":null}\n";
    char want[1024];
    (void)snprintf(want, sizeof want,
                   "ann -3 True b 2 0.1\n3 3 9 8\nTrue True\n%s%s", kEnc, kEnc);
    assert_codegen_loaded_pure_out("json_derive_roundtrip", want);
}

/* Each error with its full path, the int rules at the int64 bounds, and the
 * strict rule at the top and in a nested struct. */
void
test_json_derive_errors(void)
{
    assert_codegen_loaded_pure_out(
        "json_derive_errors",
        "path expected number, got string at $.id | $.id\n"
        "path missing key at $.pts | $.pts\n"
        "path expected integer, got 1.5 at $.id | $.id\n"
        "path expected integer, got 1e3 at $.id | $.id\n"
        "path integer 9223372036854775808 out of range at $.id | $.id\n"
        "path integer -9223372036854775809 out of range at $.id | $.id\n"
        "ok 9223372036854775807 0 0 0\n"
        "ok -9223372036854775808 0 0 0\n"
        "path missing key at $.pts[1].y | $.pts[1].y\n"
        "path expected number, got null at $.grid[1][1] | $.grid[1][1]\n"
        "path expected array, got object at $.grid | $.grid\n"
        "path expected bool, got number at $.meta[\"a.b\"] | $.meta[\"a.b\"]\n"
        "path expected bool, got number at $.meta.ok | $.meta.ok\n"
        "path expected number, got string at $.at.x | $.at.x\n"
        "path expected object, got array at $.at | $.at\n"
        "syntax unterminated array 5\n"
        "path expected object, got array at $ | $\n"
        "ok 1 0 0 0\n"
        "path unknown key at $.more | $.more\n"
        "path unknown key at $.pts[0].z | $.pts[0].z\n"
        "ok 1 0 0 0\n");
}

/* An ABSENT member of a field with a declared default takes it, built only
 * then (a task call prints once per use, a module constant, each field
 * kind); a present member, null included, decodes as for a field without
 * one, and a missing member of a field with none is still "missing key". */
void
test_json_derive_defaults(void)
{
    assert_codegen_loaded_pure_out(
        "json_derive_defaults",
        "pick called\n"
        "1 8080 1.5 True anon True\n"
        "[\"a\"] {\"k\": 1} 1 2.5 n 7\n"
        "2 9 0.5 False z False\n"
        "[] {} 5 2.5 None 3\n"
        "pick called\n"
        "3 8080 1.5 True anon True\n"
        "[\"a\"] {\"k\": 1} home None None 7\n"
        "path missing key at $.req | $.req\n"
        "path expected number, got null at $.port | $.port\n"
        "pick called\n"
        "1 8080 1.5 True anon True\n"
        "[\"a\"] {\"k\": 1} 1 2.5 n 7\n");
}

/* `T.from_json` / `x.to_json()` under an import alias: exact floats, a
 * recursive struct, an empty one. */
void
test_json_derive_from_to(void)
{
    assert_codegen_loaded_pure_out(
        "json_derive_from_to",
        "True True True -42\n"
        "{\"a\":0.1,\"b\":1e+300,\"c\":-2.5e-07,\"n\":-42}\n"
        "4 c\n"
        "{\"label\":\"r\",\"kids\":[{\"label\":\"a\",\"kids\":[]},"
        "{\"label\":\"b\",\"kids\":[{\"label\":\"c\",\"kids\":[]}]}]}\n"
        "{}\n"
        "path unknown key at $.a\n");
}

/* An infinity has no JSON spelling: encoding one FAULTS at json's site. */
void
test_json_derive_nan_faults(void)
{
    const char *src = velo_lang_stdlib_source("json", 4);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(
        "json_derive_nan_faults", src, "<json>", "fault(f\"json: cannot encode",
        "{\"x\":1.5}\n", true,
        "json: cannot encode -inf: JSON has no nan or infinity");
}

/* A derived struct in an imported module (json imported under an alias
 * there), decoded and encoded from the main module, nested in a main-module
 * struct. */
void
test_json_derive_across_modules(void)
{
    static const char *const kMod = "\"\"\"shapes\"\"\"\n"
                                    "import json as js\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "struct Node:\n"
                                    "    \"\"\"n\"\"\"\n"
                                    "    label: str\n"
                                    "    kids: List[Node]\n"
                                    "    next: Node\n";
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import json\n"
        "import jdx_mod as shapes\n"
        "\n"
        "@derive[json]\n"
        "struct Wrap:\n"
        "    \"\"\"w\"\"\"\n"
        "    root: shapes.Node\n"
        "    all: Dict[str, List[shapes.Node]]\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"x\"\"\"\n"
        "    t = \"{\\\"root\\\": {\\\"label\\\": \\\"a\\\", \\\"kids\\\": "
        "[{\\\"label\\\": \\\"b\\\", \\\"kids\\\": [], \\\"next\\\": "
        "{\\\"label\\\": \\\"c\\\", \\\"kids\\\": []}}]}, \\\"all\\\": "
        "{\\\"x\\\": [{\\\"label\\\": \\\"d\\\", \\\"kids\\\": []}]}}\"\n"
        "    match json.decode[Wrap](t):\n"
        "        case json.JsonError(msg, pos):\n"
        "            print(msg)\n"
        "        case json.JsonPathError(msg, path):\n"
        "            print(msg)\n"
        "        case w:\n"
        "            print(w.root.kids[0].next.label, w.all[\"x\"][0].label)\n"
        "            print(json.encode(w.root.kids[0]))\n"
        "    match json.decode[shapes.Node](\"{\\\"label\\\": 1}\"):\n"
        "        case json.JsonError(msg, pos):\n"
        "            print(msg)\n"
        "        case json.JsonPathError(msg, path):\n"
        "            print(msg)\n"
        "        case n:\n"
        "            print(n.label)\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("jdx", kMod, kMain, &loaded);
    g_cg_expect_out =
        "c d\n"
        "{\"label\":\"b\",\"kids\":[],\"next\":{\"label\":\"c\",\"kids\":[],"
        "\"next\":null}}\n"
        "expected string, got number at $.label\n";
    assert_codegen_prog(loaded.merged, "json_derive_across_modules");
    velo_lang_loaded_free(&loaded);
}

/* An enum is its member's name (a str enum's declared string): decoded,
 * encoded, as a field, in a list and a dict, an unknown member and a
 * non-string naming their paths. */
void
test_json_derive_enum(void)
{
    assert_codegen_loaded_pure_out(
        "json_derive_enum",
        "\"GREEN\"\n"
        "\"BLUE\"\n"
        "True\n"
        "{\"c\":\"BLUE\",\"cs\":[\"RED\",\"GREEN\"],\"m\":{\"a\":\"GREEN\"}}\n"
        "path unknown member PINK of Color at $.cs[1] | $.cs[1]\n"
        "path missing key at $.c | $.c\n"
        "path expected string, got number at $ | $\n"
        "\"fast-1\"\n"
        "slow\n"
        "path unknown member SLOW of Mode at $ | $\n");
}

/* A sum is its variant's object, tagged by "type" first: `x.to_json()`,
 * `json.encode` and `json.encode[S]` of a variant, a sum field (missing and
 * null are None), a list of them, strict mode knowing the tag, and every
 * tag error with its path. */
void
test_json_derive_sum(void)
{
    assert_codegen_loaded_pure_out(
        "json_derive_sum",
        "{\"type\":\"Rect\",\"w\":2,\"h\":3,\"tags\":[\"a\"]}\n"
        "{\"type\":\"Rect\",\"w\":2,\"h\":3,\"tags\":[\"a\"]}\n"
        "{\"type\":\"Circle\",\"r\":1.5}\n"
        "{\"main\":{\"type\":\"Circle\",\"r\":2.5},\"all\":[{\"type\":\"Dot\"},"
        "{\"type\":\"Rect\",\"w\":1,\"h\":2,\"tags\":[]},null],\"opt\":null}\n"
        "{\"main\":{\"type\":\"Circle\",\"r\":2.5},\"all\":[],\"opt\":null}\n"
        "path unknown key at $.main.x | $.main.x\n"
        "path unknown variant Square of Shape at $.main.type | "
        "$.main.type\n"
        "path missing key at $.main.type | $.main.type\n"
        "path expected string, got number at $.main.type | $.main.type\n"
        "path expected object, got array at $.main | $.main\n"
        "path expected integer, got 2.5 at $.main.h | $.main.h\n"
        "path expected object, got null at $ | $\n");
}

/* `return f() !` where f's ok half is a variant and the task's is the sum. */
void
test_return_variant_propagated_into_sum(void)
{
    assert_codegen_loaded_pure_out("return_variant_propagated_into_sum",
                                   "sq 3\nbad negative\n");
}

/* The writer path escapes every string position (a field, a dict key at two
 * depths, a str enum's declared string as a field, a list element and at the
 * top), writes the tree path's text byte for byte, and encodes a None struct
 * at the top as null. */
void
test_json_encode_escapes(void)
{
    assert_codegen_loaded_pure_out("json_encode_escapes",
                                   "{\"s\":\"\\u0001\\t\\\"q\\\"\\\\\\u001fé\","
                                   "\"m\":{\"k\\\"ey\":{\"a\\\\b\":1},\"plain"
                                   "\":{}},\"q\":\"a\\\"b\\\\c\\nd\",\"qs\":["
                                   "\"plain\",\"a\\\"b\\\\c\\nd\"],\"shapes\":"
                                   "[{\"type\":\"Sq\",\"side\":2},{\"type\":"
                                   "\"Ci\",\"r\":0.5}],\"none_in\":null}\n"
                                   "True\n"
                                   "\"a\\\"b\\\\c\\nd\"\n"
                                   "null\n");
}

/* A `T | None` field of every payload kind, present and None, through the
 * writer: byte for byte the tree path's text. */
void
test_json_encode_optional_fields(void)
{
    assert_codegen_loaded_pure_out(
        "json_encode_optional_fields",
        "{\"n\":3,\"f\":0.5,\"b\":true,\"s\":\"q\\\"\",\"e\":\"OFF\","
        "\"xs\":[1,2],\"m\":{\"k\":\"v\"}}\n"
        "True\n"
        "{\"n\":null,\"f\":null,\"b\":null,\"s\":null,\"e\":null,"
        "\"xs\":null,\"m\":null}\n"
        "True\n");
}

/* More distinct error-union types than a fixed table of 32 held. */
void
test_many_error_union_types(void)
{
    assert_codegen_loaded_pure_out("many_error_union_types", "702\n");
}

/* An enum and a sum derived in an imported module, nested in a main-module
 * struct and decoded and encoded from there. */
void
test_json_derive_sum_across_modules(void)
{
    static const char *const kMod = "\"\"\"shapes\"\"\"\n"
                                    "import json as js\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "enum Kind:\n"
                                    "    \"\"\"k\"\"\"\n"
                                    "    BIG\n"
                                    "    SMALL\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "struct Sq:\n"
                                    "    \"\"\"s\"\"\"\n"
                                    "    side: int\n"
                                    "    kind: Kind\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "struct Ci:\n"
                                    "    \"\"\"c\"\"\"\n"
                                    "    r: int\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "type Shape = Sq | Ci\n";
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import json\n"
        "import jsx_mod as shapes\n"
        "\n"
        "@derive[json]\n"
        "struct Pic:\n"
        "    \"\"\"p\"\"\"\n"
        "    items: List[shapes.Shape]\n"
        "    kind: shapes.Kind\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"x\"\"\"\n"
        "    t = \"{\\\"items\\\": [{\\\"type\\\": \\\"Sq\\\", \\\"side\\\": "
        "2, "
        "\\\"kind\\\": \\\"BIG\\\"}, {\\\"type\\\": \\\"Ci\\\", \\\"r\\\": "
        "1}], \\\"kind\\\": \\\"SMALL\\\"}\"\n"
        "    match json.decode[Pic](t, strict=True):\n"
        "        case json.JsonError(msg, pos):\n"
        "            print(msg)\n"
        "        case json.JsonPathError(msg, path):\n"
        "            print(msg)\n"
        "        case p:\n"
        "            print(json.encode(p))\n"
        "            print(json.serialize(p.items[1].to_json()))\n"
        "    match shapes.Shape.from_json(json.JStr(\"Sq\")):\n"
        "        case json.JsonPathError(msg, path):\n"
        "            print(msg)\n"
        "        case s:\n"
        "            print(json.encode(s))\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("jsx", kMod, kMain, &loaded);
    g_cg_expect_out =
        "{\"items\":[{\"type\":\"Sq\",\"side\":2,\"kind\":\"BIG\"},"
        "{\"type\":\"Ci\",\"r\":1}],\"kind\":\"SMALL\"}\n"
        "{\"type\":\"Ci\",\"r\":1}\n"
        "expected object, got string at $\n";
    assert_codegen_prog(loaded.merged, "json_derive_sum_across_modules");
    velo_lang_loaded_free(&loaded);
}

/* A derived sum whose variants are module-qualified (`pay.Card | pay.Invoice`):
 * encode and decode through the tag, on both backends. */
void
test_json_derive_sum_qualified_variants(void)
{
    static const char *const kMod = "\"\"\"pay\"\"\"\n"
                                    "import json as js\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "struct Card:\n"
                                    "    \"\"\"c\"\"\"\n"
                                    "    last4: int\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "struct Invoice:\n"
                                    "    \"\"\"i\"\"\"\n"
                                    "    days: int\n";
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import json\n"
        "import jq_mod as pay\n"
        "\n"
        "@derive[json]\n"
        "type Payment = pay.Card | pay.Invoice\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"x\"\"\"\n"
        "    ps: List[Payment] = [pay.Card(4242), pay.Invoice(30)]\n"
        "    for p in ps:\n"
        "        print(json.encode(p))\n"
        "    t = \"{\\\"type\\\": \\\"Invoice\\\", \\\"days\\\": 3}\"\n"
        "    match json.decode[Payment](t):\n"
        "        case json.JsonError(msg, pos):\n"
        "            print(msg)\n"
        "        case json.JsonPathError(msg, path):\n"
        "            print(msg)\n"
        "        case pay.Invoice(d):\n"
        "            print(\"invoice\", d)\n"
        "        case pay.Card(c):\n"
        "            print(\"card\", c)\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("jq", kMod, kMain, &loaded);
    g_cg_expect_out = "{\"type\":\"Card\",\"last4\":4242}\n"
                      "{\"type\":\"Invoice\",\"days\":30}\n"
                      "invoice 3\n";
    assert_codegen_prog(loaded.merged, "json_derive_sum_qualified_variants");
    velo_lang_loaded_free(&loaded);
}

/* Two variants spelled alike (a local `Card` and `pay.Card`) would share one
 * JSON tag: refused, on the sum. */
void
test_json_derive_sum_same_spelling_refused(void)
{
    static const char *const kMod = "\"\"\"pay\"\"\"\n"
                                    "import json as js\n"
                                    "\n"
                                    "\n"
                                    "@derive[json]\n"
                                    "struct Card:\n"
                                    "    \"\"\"c\"\"\"\n"
                                    "    last4: int\n";
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "import json\n"
                                     "import jr_mod as pay\n"
                                     "\n"
                                     "@derive[json]\n"
                                     "struct Card:\n"
                                     "    \"\"\"c\"\"\"\n"
                                     "    n: int\n"
                                     "\n"
                                     "@derive[json]\n"
                                     "type P = Card | pay.Card\n"
                                     "\n"
                                     "task main() -> int:\n"
                                     "    \"\"\"x\"\"\"\n"
                                     "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("jr", kMod, kMain, &loaded);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, diag.msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "two variants are spelled 'Card'"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_json_derive_roundtrip);
    RUN_TEST(test_json_derive_errors);
    RUN_TEST(test_json_derive_defaults);
    RUN_TEST(test_json_derive_from_to);
    RUN_TEST(test_json_derive_nan_faults);
    RUN_TEST(test_json_derive_across_modules);
    RUN_TEST(test_json_derive_enum);
    RUN_TEST(test_json_derive_sum);
    RUN_TEST(test_return_variant_propagated_into_sum);
    RUN_TEST(test_json_derive_sum_across_modules);
    RUN_TEST(test_json_derive_sum_qualified_variants);
    RUN_TEST(test_json_derive_sum_same_spelling_refused);
    RUN_TEST(test_json_encode_escapes);
    RUN_TEST(test_many_error_union_types);
    RUN_TEST(test_json_encode_optional_fields);
#endif
    return UNITY_END();
}
