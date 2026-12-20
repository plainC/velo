/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_optional.c
 * @brief The optional type `T | None` (docs/optional-design.md): both
 *        backends agree and print the ABSOLUTE text below
 *        (tests/lang_cases/codegen/86_optional.velo spells each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* `P | None` is `P` in every position a type is written. */
void
test_optional_reference_identity(void)
{
    assert_codegen_out("optional_reference_identity",
                       "False True\n7 3\n3\nTrue True\n");
}

/* The macro `ast` module spells `Type.nullable` back as `| None`. */
void
test_optional_type_to_source(void)
{
    assert_codegen_out("optional_type_to_source", "P | None / P | None ! E\n");
}

/* `@derive[iter]` takes a `Node | None` field as the `Node` edge it is. */
void
test_optional_derive_iter_edges(void)
{
    assert_codegen_out("optional_derive_iter_edges", "[4, 2, 1, 3, 5]\n");
}

/* Each by-value payload (int, enum, char, bool, float) as a return, printed
 * as its payload or `None`; an int literal widens into `float | None`. */
void
test_optional_scalar_payloads(void)
{
    assert_codegen_out("optional_scalar_payloads", "2 None\n"
                                                   "None Color.GREEN True\n"
                                                   "c None\n"
                                                   "True False None\n"
                                                   "3 None\n"
                                                   "3 True\n");
}

/* Every edge that proves a local present: a diverting arm, if/else, elif,
 * a conditional expression, `or` / `and` / `not`, a while body, a loop's
 * `continue`, and a store. */
void
test_optional_narrowing_forms(void)
{
    assert_codegen_out("optional_narrowing_forms",
                       "some 20 none\n8\nbig 7\n8\nbig or none\nodd 7\n"
                       "14\n3\n3\n100\nNone\n");
}

/* gitea #1399: a conditional expression's None test proves its arm, in
 * every spelling (`!=`, `is not`, `==`, `is`) and for a pointer payload. */
void
test_optional_conditional_narrowing(void)
{
    assert_codegen_out("optional_conditional_narrowing",
                       "1111 -1234\n5 0\n7\n");
}

/* gitea #1352: `None == None` lowers to a constant; a None-typed call on
 * either side still runs, in order. */
void
test_none_equals_none(void)
{
    assert_codegen_out("none_equals_none",
                       "True\nTrue\nTrue\nFalse\n1\n2\nTrue\n3\nFalse\n"
                       "4\nTrue\n5\n6\nTrue\n7\nFalse\n");
}

/* Equal when both are absent or both present and equal; NaN stays
 * unequal to itself. */
void
test_optional_equality(void)
{
    assert_codegen_out("optional_equality",
                       "True False True\nFalse True True True True\n"
                       "False True True False\nTrue False\n");
}

/* Defaults, a method parameter, a rebound parameter, a match arm, a
 * Domain body and a local carried across a park. */
void
test_optional_params_and_contexts(void)
{
    assert_codegen_out("optional_params_and_contexts",
                       "0 3 103 0\n2\n42\n2 None\n5 8\n9\n9\n10\n2\n"
                       "4\n");
}

/* A generator body, a defer body, a Domain body and a comprehension read
 * an optional the enclosing code proved or tests. */
void
test_optional_more_contexts(void)
{
    assert_codegen_out("optional_more_contexts",
                       "4\n0\n1\n2\ndefer 2\ndefer None\n2 -1\n"
                       "[3, 4, 5]\nx=3\n");
}

/* Each pointer payload (str, List, Dict, Set, a uniform tuple, bytes)
 * returned, printed as itself or `None`, narrowed and used. */
void
test_optional_niche_payloads(void)
{
    assert_codegen_out("optional_niche_payloads",
                       "b! None\n2 b!?\n[0, 1, 4] None\n14 9\nNone\n2 2\n"
                       "3 True\nNone\n[4, 8] None\n12\nb\"abcd\" None\n4\n");
}

/* A pointer payload's `==`: None equals only None, a str or bytes payload
 * compares its bytes, a container one meets only None. */
void
test_optional_niche_equality(void)
{
    assert_codegen_out("optional_niche_equality",
                       "True False True False\nFalse True True True True\n"
                       "False True False\nTrue False False\n"
                       "True False True\nFalse True True True\n");
}

/* A method parameter, a `= None` default, a while loop, a generator, a
 * defer, a match arm, a Domain body and a local across a park. */
void
test_optional_niche_contexts(void)
{
    assert_codegen_out("optional_niche_contexts",
                       "hi ann hi dr ann\n3 3kg\n- - z\nfound 2\nbc\ndef\n"
                       "defer abc\ndefer None\n3 0\ntwo\ndom!\n1\n");
}

/* str() and an f-string hole of every unproved optional: the payload's
 * text (a char as its character) or `None`. */
void
test_optional_str_render(void)
{
    assert_codegen_out("optional_str_render",
                       "3 1.5 True q txt <3|1.5|True|q|txt>\n"
                       "None None None None None <None|None|None|None|None>\n"
                       "Color.GREEN\n"
                       "[None] [None]\n");
}

/* A store of None into a pointer optional (a NULL store), at top level
 * and in a Domain body. */
void
test_optional_niche_store_none(void)
{
    assert_codegen_out("optional_niche_store_none",
                       "z [1] b\"q\"\nNone None None\nNone None\n");
}

/* OS-3: by-value and pointer optional FIELDS -- construction with a
 * default, a store of a T and of None, a nested struct, a sum variant's
 * field captured by a pattern (codegen/88_optional_fields.velo). */
void
test_optional_fields_basic(void)
{
    assert_codegen_out("optional_fields_basic",
                       "1 None None\nhas\nTrue x False\n2.5 None z\n"
                       "3 None None\n5\n0\nTrue True False\n"
                       "sq None sq 1.5 ci none ci 16\nsq 2.5\nci none\n"
                       "1 a\nNone None\n");
}

/* A constructor with nine optional fields of mixed payloads sequences its
 * arguments through temps typed by the field's optional. */
void
test_optional_fields_many_payloads(void)
{
    assert_codegen_out("optional_fields_many_payloads",
                       "False False False False\nTrue True True True x\n");
}

/* `@derive[str]` renders an optional field's None; `@derive[eq]` compares
 * one like its payload. */
void
test_optional_fields_derive(void)
{
    assert_codegen_out("optional_fields_derive",
                       "Q(1, True, x, 2.5, s)\n"
                       "Q(None, None, None, None, None)\nFalse True\nTrue\n"
                       "2 -1\nFalse True True\nFalse False\n");
}

/* `@derive[json]`: a missing member or a null decodes to None, None
 * encodes as null, a present member keeps its payload's errors. */
void
test_optional_fields_json(void)
{
    assert_codegen_out(
        "optional_fields_json",
        "None None None None\nTrue True True\n"
        "{\"n\":null,\"f\":null,\"b\":null,\"s\":null,\"xs\":null,"
        "\"m\":null,\"p\":null}\n"
        "None 1.5 False x\nFalse False False\n"
        "{\"n\":null,\"f\":1.5,\"b\":false,\"s\":\"x\",\"xs\":[1,2],"
        "\"m\":{\"a\":\"b\"},\"p\":{\"x\":4}}\n"
        "7 None None None\nTrue True True\n"
        "{\"n\":7,\"f\":null,\"b\":null,\"s\":null,\"xs\":null,"
        "\"m\":null,\"p\":null}\n"
        "path expected number, got string at $.n | $.n\n"
        "path expected number, got null at $.xs[1] | $.xs[1]\n");
}

/* `@derive[json]` on an optional enum field. */
void
test_optional_fields_json_enum(void)
{
    assert_codegen_out("optional_fields_json_enum",
                       "{\"c\":null}\n{\"c\":\"GREEN\"}\n{\"c\":null}\n"
                       "path unknown member BLUE of Color at $.c\n");
}

/* A struct with optional fields crosses a spawn, an await and a channel,
 * present and None (a None pointer field copies as NULL). */
void
test_optional_fields_cross(void)
{
    assert_codegen_out("optional_fields_cross",
                       "2 a! False False\n2\nNone None True True\n"
                       "5 None False True\n0\n");
}

/* Fields stored in a Domain body and a loop with a defer, a generic
 * struct's optional field, a pattern capture. */
void
test_optional_fields_contexts(void)
{
    assert_codegen_out("optional_fields_contexts",
                       "4 None x\nd None\nd 1\nNone 9 v\n0 0 3\n");
}

/* `x if c else None` lowers natively for a by-value and a pointer
 * payload. */
void
test_optional_conditional_none_arm(void)
{
    assert_codegen_out("optional_conditional_none_arm",
                       "1 None\n2 None\n3 None\na None\nNone\n");
}

/* OS-3b: optionals of both representations as spawn arguments and
 * results, awaited, across a park and a sync call to a parking task
 * (tests/lang_cases/codegen/89_optional_async.velo). */
void
test_optional_async_spawn_await(void)
{
    assert_codegen_out("optional_async_spawn_await",
                       "None 50\n4\n40 s 7 None None 2.5\n41\n-1 6 -1 9\n");
}

/* A parking method, three optional parameters across a park, a container
 * optional result, a Domain capture of an optional local. */
void
test_optional_async_methods_captures(void)
{
    assert_codegen_out("optional_async_methods_captures",
                       "None 2 8 5\nab None q\nTrue [2, 2]\n7 None\nz\n");
}

/* A select capture of a by-value and of a pointer optional. */
void
test_optional_async_select(void)
{
    assert_codegen_out("optional_async_select", "pick 4\nword None\n");
}

/* `str | None ! E`: an error, an absent and a present ok value; `!`
 * propagates. */
void
test_optional_errunion_niche_ok(void)
{
    assert_codegen_out("optional_errunion_niche_ok",
                       "bad -1\nbad -1\nok None\nok None\nok w\nok w!\n");
}

/* A generic `T | None` result and parameter, at a scalar, a str, a List,
 * a struct (where it is the struct) and an optional T. */
void
test_optional_generic_tasks(void)
{
    assert_codegen_out("optional_generic_tasks",
                       "1 a\nNone\n3 None s None\nFalse\n5 2 d\n"
                       "4 None 4 None 3\n");
}

/* A generic struct's `T | None` field. */
void
test_optional_generic_struct_field(void)
{
    assert_codegen_out("optional_generic_struct_field",
                       "None 5 s None\n7 5 s d\nnow\n"
                       "True 3 2.5 2.5 [1]\n");
}

/* OS-3c: a by-value optional as an error union's ok half, for each payload
 * kind, through `!`, a pass-through return, a method and two error sets. */
void
test_optional_errunion_by_value(void)
{
    assert_codegen_out("optional_errunion_by_value", "num bad -7\n"
                                                     "flt worse deep\n"
                                                     "col bad -7\n"
                                                     "ch bad -7\n"
                                                     "flag bad -7\n"
                                                     "chain bad -7\n"
                                                     "through bad -7\n"
                                                     "get bad -7\n"
                                                     "num bad -1\n"
                                                     "flt bad -1\n"
                                                     "col bad -1\n"
                                                     "ch bad -1\n"
                                                     "flag bad -1\n"
                                                     "chain bad -1\n"
                                                     "through bad -1\n"
                                                     "get bad -1\n"
                                                     "num none\n"
                                                     "flt None\n"
                                                     "col None\n"
                                                     "ch None\n"
                                                     "flag None\n"
                                                     "chain -1\n"
                                                     "through None\n"
                                                     "get None\n"
                                                     "num 7\n"
                                                     "flt 3\n"
                                                     "col Color.GREEN\n"
                                                     "ch c\n"
                                                     "flag True\n"
                                                     "chain 6\n"
                                                     "through 6\n"
                                                     "get 103\n"
                                                     "num 25\n"
                                                     "flt 12\n"
                                                     "col Color.GREEN\n"
                                                     "ch c\n"
                                                     "flag True\n"
                                                     "chain 24\n"
                                                     "through 24\n"
                                                     "get 112\n");
}

/* The same union across a sync call to a parking task, a spawn + await
 * and a select capture. */
void
test_optional_errunion_crossing(void)
{
    assert_codegen_out("optional_errunion_crossing",
                       "sync bad -1\nuse bad -1\nsync None\nuse 0\n"
                       "sync 102\nuse 102\nawait bad -2\nawait None\n"
                       "await 104\nsel 109\n");
}

/* `!` on one in a for, a while, if/else, a match arm and a Domain body,
 * with a defer and an errdefer. */
void
test_optional_errunion_block_contexts(void)
{
    assert_codegen_out("optional_errunion_block_contexts",
                       "defer -1\nerrdefer -1\nbad -1\narm None\n"
                       "domain None\ndefer 0\nok 1001\narm 6\ndomain 6\n"
                       "defer 3\nok 20\n");
}

/* An int returned as a `float ! E` (or `float | None ! E`) ok value
 * widens on the VM as natively. */
void
test_errunion_float_ok_widens(void)
{
    assert_codegen_out("errunion_float_ok_widens", "3\n3\n");
}

/* A generic struct at an optional argument: a constructor taking None or
 * the payload by the expected type, stores, methods, `@derive[str, eq]`,
 * a parameter, a return, two parameters, a park and a spawn. */
void
test_optional_generic_struct_arg(void)
{
    assert_codegen_out("optional_generic_struct_arg",
                       "Box(None, 1) None -1\nBox(4, 1) 4\nNone -1\n18\n"
                       "True False True\nk None q\nNone 3\n0.5 2.5\n2.5\n"
                       "Box(None, 3) None\nNone\n2\n");
}

/* A method-less generic struct's `T | None` field at each payload kind,
 * an optional T flattening into it. */
void
test_optional_generic_field_methodless(void)
{
    assert_codegen_out("optional_generic_field_methodless",
                       "None 4 None d 2.5 None 7 None\nset!\n");
}

/* A method-less generic struct at several optional payloads: each is its
 * own specialization (named `None` + the payload). */
void
test_optional_generic_struct_specializations(void)
{
    assert_codegen_out("optional_generic_struct_specializations",
                       "None 2.5 True 3 Color.B None\n");
}

/* A None-typed call as the None arm of a pointer or by-value optional
 * conditional runs, then yields None. */
void
test_optional_conditional_none_call_arm(void)
{
    assert_codegen_out("optional_conditional_none_call_arm",
                       "a 3\nnoop\nnoop\nNone None\n");
}

/* A comprehension filter that proves `v is not None` narrows `v` in the
 * element (list, set, dict; str and struct payloads; sorted and sum). */
void
test_optional_comprehension_filter_narrows(void)
{
    assert_codegen_out("optional_comprehension_filter_narrows",
                       "[2, 6]\n[1, 3] 4\n{4}\n{1: 10, 3: 30}\n[1, 2]\n"
                       "[1, 5]\n");
}

/* A fallible task's constructor return takes its ok half's type
 * (`-> Box[int | None] ! E`, `return Box(None)`). */
void
test_optional_errunion_generic_struct_ok(void)
{
    assert_codegen_out("optional_errunion_generic_struct_ok",
                       "bad -1\nNone\n2\n");
}

/* `@derive[str]` renders a None str field as `None`. */
void
test_optional_derive_str_none_field(void)
{
    assert_codegen_out("optional_derive_str_none_field",
                       "Flat(None)\nFlat(None)\nFlat(None)\n[Flat(None)]\n");
}

/* OS-4a (tests/lang_cases/codegen/91_optional_containers.velo): a List of
 * optionals at each payload kind -- literal, append, insert, store, pop,
 * slice, index, iteration, comprehensions, copies. */
void
test_optional_list_elements(void)
{
    assert_codegen_out(
        "optional_list_elements",
        "[9, None, None, 7, 3] 5\n3 16\n"
        "[0, None, 2, None, 4] [None, 2] 4 [4, None, 2, None, 0]\nTrue\n"
        "1 hole\n3 hole\n[0, 2, 4] [0, None, 2, None, 4]\n"
        "[1.5, 4, 2, 3] [True, None, False] [\"a\", None] "
        "[\"a\", None, \"c\"]\n"
        "2 [0, None, 2, None, 4] [0, None, 2, None, 4]\n");
}

/* A Dict of optional values: stores, reads, del, both iterations, the
 * views, setdefault, an int key, a comprehension, a None store into a
 * struct and a pointer-optional column, update() from optional pairs. */
void
test_optional_dict_values(void)
{
    assert_codegen_out(
        "optional_dict_values",
        "{\"a\": 1, \"b\": None, \"c\": 5} 6 3 True\na 2\nb missing\n"
        "c 6\n{\"a\": 1, \"b\": None} [\"a\", \"b\"] [1, None] "
        "{\"a\": 1, \"b\": None}\nNone 1\n{1: \"one\", 2: None} True\n"
        "{\"x\": 1, \"y\": None} {\"k3\": 3, \"kNone\": None}\n"
        "True {\"a\": None} {\"z\": 0, \"a\": 1, \"b\": None}\n");
}

/* `d.get(k) -> V | None` over each column kind (a by-value, a pointer, a
 * struct, a sum, an optional column flattening), str / int / struct keys,
 * the free-function spelling and a walrus. */
void
test_optional_dict_get(void)
{
    assert_codegen_out("optional_dict_get",
                       "2\nNone 0 None\n10\nNone 2 None\n3\nNone\n3\n"
                       "True\n2.5 None False None [1, 2] None\n"
                       "10 None None 3 None\nFalse True\n");
}

/* An optional tuple position, a uniform optional tuple, unpacking, a List
 * of tuples and a pointer optional inside a tuple's container. */
void
test_optional_tuple_positions(void)
{
    assert_codegen_out("optional_tuple_positions",
                       "[\"pos\", 3] [\"none\", None]\n4\nnone True\n"
                       "a 1\nb None\n"
                       "[1, None] [None, 2] [[\"a\", None], 1]\n");
}

/* Containers of optionals across a spawn (argument and result), as struct
 * fields, nested, in a tuple list, an error union's ok half, a generator
 * yield, a lambda capture and a generic struct. */
void
test_optional_containers_cross(void)
{
    assert_codegen_out("optional_containers_cross",
                       "[1, None, 4, None] 5 2 [2, 0.5]\nerr -1\n[2, None]\n"
                       "[0, None]\n[1, None]\n3 [None, 9] {\"a\": [None]}\n");
}

/* `d.get(k)` and an element read in every block context. */
void
test_optional_containers_block_contexts(void)
{
    assert_codegen_out("optional_containers_block_contexts",
                       "elif 5\nwhile hole 0\nfor 1\nfor None\n"
                       "arm 1 None\n-1 3 -1\ndomain 2\nslow 1\n"
                       "defer 2 None\n");
}

/* `==` over tuples, lists and dicts holding optionals (gitea #1328). */
void
test_optional_containers_equality(void)
{
    assert_codegen_out("optional_containers_equality",
                       "True False True True\nTrue False True\n"
                       "True False True\nTrue False False\n"
                       "True False False\nTrue False\n"
                       "True False True False\nTrue False\nTrue False\n"
                       "True False True True True False True True\n"
                       "True False True False\n");
}

/* `in` over a list of optionals in the block contexts (gitea #1328). */
void
test_optional_containers_in(void)
{
    assert_codegen_out("optional_containers_in",
                       "True True False False True\nopt -1\nopt 0\nopt 0\n"
                       "xs\nTrue False True\nFalse True\n"
                       "True False True False True True False\n"
                       "True [False, True] True\nhit 0\nhit 2\narm\n"
                       "defer True\n");
}

/* Records minted inside a loop outlive it in an outer List and Dict. */
void
test_optional_containers_loop_stores(void)
{
    assert_codegen_out("optional_containers_loop_stores",
                       "3\n3\n3\n3\n3\n3\n2\n2\n2\n"
                       "[100, 101, 6, None, 12, 15] {0: None, 1: False, "
                       "2: True, 3: None, 4: True, 5: False} [0, 1, 2]\n");
}

/* OS-4b (tests/lang_cases/codegen/92_optional_channels.velo): a
 * `Chan[T | None]` at each scalar payload -- send, recv, `for v in c` over a
 * bounded channel, close and drain. */
void
test_optional_chan_scalar_payloads(void)
{
    assert_codegen_out("optional_chan_scalar_payloads",
                       "1\nNone\n2.5\nTrue\nyes\nNone\nFalse\n319\n");
}

/* An optional record in a program with no str of its own. */
void
test_optional_record_no_strings(void)
{
    assert_codegen_out("optional_record_no_strings", "1\n1.5\n");
}

/* A received optional discarded between two bound ones. */
void
test_optional_chan_discard(void)
{
    assert_codegen_out("optional_chan_discard", "1004\n");
}

/* Pointer payloads (Dict, struct, bytes, List, str) carry their None. */
void
test_optional_chan_pointer_payloads(void)
{
    assert_codegen_out("optional_chan_pointer_payloads",
                       "None {\"a\": 1}\nTrue False\n4\nNone b\"xy\"\n"
                       "[1, 2]\n103\n");
}

/* Sends and recvs in nested blocks, a match arm, a method body, a relay,
 * a Domain body, and a select capture of the result. */
void
test_optional_chan_block_contexts(void)
{
    assert_codegen_out("optional_chan_block_contexts",
                       "1 3\n7\nNone\nnone via select\n481004\n");
}

/* An optional request, an optional reply, and both. */
void
test_optional_chan_ask_reply(void)
{
    assert_codegen_out("optional_chan_ask_reply",
                       "30 -1 50\nwas none None y!\n7 None\n");
}

/* A receive-only program over an optional record channel. */
void
test_optional_chan_recv_only(void)
{
    assert_codegen_out("optional_chan_recv_only", "done\n");
}

/* Optionals nested in a tuple and a container element, and a discarded
 * ask whose reply is an optional. */
void
test_optional_chan_nested_elements(void)
{
    assert_codegen_out("optional_chan_nested_elements",
                       "[\"a\", None] [\"b\", 2]\n[1, None, 3]\n"
                       "None [None]\n0.5\n");
}

/* OS-5 (tests/lang_cases/codegen/93_optional_match.velo): `match` over a
 * scalar payload -- None, literal, or, guarded and capture arms, an enum
 * match total with `case None:`, float / bool / char payloads, and a plain
 * float and bool subject. */
void
test_optional_match_scalar_payloads(void)
{
    assert_codegen_out("optional_match_scalar_payloads",
                       "none tiny big 42 small 4\nno color red cool\n"
                       "none one and a half 4.5\nunset yes no\n"
                       "none a other\nhalf true some false\n");
}

/* A str, List and Dict payload, each arm kind behind the None test. */
void
test_optional_match_pointer_payloads(void)
{
    assert_codegen_out("optional_match_pointer_payloads",
                       "absent greeting word yo\nno list pair 1 2 other list\n"
                       "-1 7 0\n");
}

/* The subject narrowed in its arms, a whole capture, a guarded None arm, a
 * refinement pattern, and an arm that retypes the subject local. */
void
test_optional_match_narrowing(void)
{
    assert_codegen_out("optional_match_narrowing",
                       "0 42 105 -1 -1\nwhole None seven whole 8\n"
                       "strict none y=None y=2\nnone pos 3 whole -2\n"
                       "14 1 12\n");
}

/* A method, a generic subject, a park in an arm, `match recv(ch):`, a
 * generator, nested and defer bodies, a Domain body. */
void
test_optional_match_block_contexts(void)
{
    assert_codegen_out("optional_match_block_contexts",
                       "empty box box 4\ngot 4 got a\nnothing\n-1 90 2\n"
                       "sum 3\n101\n0\n103\nnested none\nbefore defer\n"
                       "defer 1\nawaited 3\n");
}

/* The goto form's `_` and whole-capture arms (a park in a sibling arm, a
 * generator body) keep their fail label referenced. */
void
test_optional_match_goto_whole_arms(void)
{
    assert_codegen_out("optional_match_goto_whole_arms",
                       "seven rest rest\nquit whole None whole z\n0\n1\n0\n");
}

/* A bare capture over a dict, list or mixed-tuple subject (a plain one, or
 * the payload of a `T | None` after `case None:`) binds the whole subject, in
 * a method, a guarded arm, a park in the arm, a generator, nested and defer
 * bodies and a Domain body. */
void
test_optional_match_container_captures(void)
{
    assert_codegen_out("optional_match_container_captures",
                       "-1 1\n-1 1 103\n-1 20\n2 3\n-1 3\nbig x small y\n"
                       "-1 1 0 3\n0\n2\nnested none\nbefore defer\n"
                       "defer 1\nawaited 1\n");
}

/* A struct payload: `case None:` then a bare capture (`case it:`), guarded and
 * not, a capture alone (None bound whole), a struct pattern beside it, in a
 * method, a generator, a park in the arm, a Domain body, a generic clone, a
 * generic struct's optional and `continue` / `break` out of an arm; str and
 * sum payloads alongside. */
void
test_optional_match_struct_payloads(void)
{
    assert_codegen_out("optional_match_struct_payloads",
                       "small a\nwhole False\nother\nbig b 2\nwhole False\n"
                       "two b\nnone z\nwhole True\nother\nno label\n"
                       "no shape\nn1!\ncircle 3\nn2!\nsq 4\nc3 -\n1\n30\n"
                       "-1\n102 0\ndom a 103\ngot none got\n7 -1 3\n");
}

/* OS-6b (tests/lang_cases/codegen/94_optional_field_paths.velo): a field
 * of an immutable local that owns its value, narrowed on every None-test
 * edge, for every payload class and a generic struct's field. */
void
test_optional_field_path_narrowing(void)
{
    assert_codegen_out("optional_field_path_narrowing",
                       "n=5 f=3 b c=q k=1 xs=2\ns=3 f=0.5 c? k=-1 \n"
                       "none nof\nbox!\n9\n");
}

/* gitea #1460: a match arm's guard narrows its arm like an `if`'s condition,
 * a field of an owning local and a plain optional local alike. */
void
test_optional_match_guard_narrowing(void)
{
    assert_codegen_out("optional_match_guard_narrowing",
                       "field 6 other local 8 other\nnone other other\n");
}

/* gitea #1399 with #1460: a guard narrows a field of a capture that owns
 * its fresh subject, in every generic clone. */
void
test_optional_match_guard_owned_capture(void)
{
    assert_codegen_out("optional_match_guard_owned_capture",
                       "n 5 4 n 2 0 none\n13 0\n");
}

/* gitea #1399: the conditional expression narrows a field of an owning
 * immutable local by the same rule as an `if`, in each spelling. */
void
test_optional_field_conditional_narrowing(void)
{
    assert_codegen_out("optional_field_conditional_narrowing",
                       "7 7 7 7 x\n-1 -2 -3 -4 -\n");
}

/* gitea #1399 (DEC-1399 a): a match capture of a fresh subject (a call, a
 * constructor, a fallible call's ok arm) owns it, so its optional fields
 * narrow in the statement and the conditional form. */
void
test_optional_capture_field_narrowing(void)
{
    assert_codegen_out("optional_capture_field_narrowing",
                       "5 5 x 5 5\n-1 -2 0 -4\n-1 -2 -1 neg\n");
}

/* gitea #1399: a capture of a fresh subject that rebinds a `mut` local
 * keeps that local mutable after the match. */
void
test_match_capture_rebinds_mut_local(void)
{
    assert_codegen_out("match_capture_rebinds_mut_local", "1\n7\n3\n8\n");
}

/* A method body, a match arm, a park between the test and the read, a
 * generator (a yield ends the proof), a Domain body, a lambda and a defer
 * body. */
void
test_optional_field_path_block_contexts(void)
{
    assert_codegen_out("optional_field_path_block_contexts",
                       "14 -1\nmatch 5\ndomain 7\nlate 5\n5\n6\n8\n"
                       "defer seven\n");
}

/* A `str | None` / `bytes | None` Set element and Dict key, None a key of
 * its own: insert, lookup, in, del, iteration, render, ==, the Set algebra,
 * copies, crossings and a mapping pattern
 * (tests/lang_cases/codegen/158_optional_keys.velo). */
void
test_optional_str_keys(void)
{
    assert_codegen_out(
        "optional_str_keys",
        "{\"a\", None, \"b\"} 3 True True True False False\n"
        "{\"a\", \"b\"} 2 False\n"
        "elem a\nelem b\nelem None\n"
        "{None: 4, \"x\": 2} 4 True False 4 7\n"
        "{\"x\": 2} False None\n"
        "5 9 6 {\"x\": 2, None: 6}\n"
        "item x 2\nitem None 6\n"
        "{\"a\", None, \"b\", \"c\"} {None} {\"a\", \"b\"} "
        "{\"a\", \"b\", \"c\"}\n"
        "True True True\n"
        "{\"a\", None, \"b\"} {\"x\": 2, None: 6} {None, \"c\"} True\n"
        "{\"x\", None} {\"x\", None} {\"x\": 1, None: 1}\n"
        "c {None}\n102\n{None: 42, \"q\": 2}\n{\"a\", None, \"b\"}\n"
        "none key 6\n"
        "{b\"x\", None} True True {None: 0, b\"k\": 1} 0\n");
}

/* A None key survives a rehash (200 inserts after it) and a clear. */
void
test_optional_str_keys_grow_and_clear(void)
{
    assert_codegen_out("optional_str_keys_grow_and_clear",
                       "201 True True 201 -1 199\nFalse 0 False 0\n"
                       "{None, \"z\"} {None: 7}\n");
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
    RUN_TEST(test_optional_reference_identity);
    RUN_TEST(test_optional_str_keys);
    RUN_TEST(test_optional_str_keys_grow_and_clear);
    RUN_TEST(test_optional_list_elements);
    RUN_TEST(test_optional_dict_values);
    RUN_TEST(test_optional_dict_get);
    RUN_TEST(test_optional_tuple_positions);
    RUN_TEST(test_optional_containers_equality);
    RUN_TEST(test_optional_containers_in);
    RUN_TEST(test_optional_containers_cross);
    RUN_TEST(test_optional_containers_block_contexts);
    RUN_TEST(test_optional_containers_loop_stores);
    RUN_TEST(test_optional_chan_scalar_payloads);
    RUN_TEST(test_optional_record_no_strings);
    RUN_TEST(test_optional_chan_discard);
    RUN_TEST(test_optional_chan_pointer_payloads);
    RUN_TEST(test_optional_chan_block_contexts);
    RUN_TEST(test_optional_chan_ask_reply);
    RUN_TEST(test_optional_match_scalar_payloads);
    RUN_TEST(test_optional_match_pointer_payloads);
    RUN_TEST(test_optional_match_narrowing);
    RUN_TEST(test_optional_match_block_contexts);
    RUN_TEST(test_optional_match_goto_whole_arms);
    RUN_TEST(test_optional_match_container_captures);
    RUN_TEST(test_optional_match_struct_payloads);
    RUN_TEST(test_optional_field_path_narrowing);
    RUN_TEST(test_optional_match_guard_narrowing);
    RUN_TEST(test_optional_match_guard_owned_capture);
    RUN_TEST(test_optional_capture_field_narrowing);
    RUN_TEST(test_match_capture_rebinds_mut_local);
    RUN_TEST(test_optional_field_conditional_narrowing);
    RUN_TEST(test_optional_field_path_block_contexts);
    RUN_TEST(test_optional_chan_recv_only);
    RUN_TEST(test_optional_chan_nested_elements);
    RUN_TEST(test_optional_type_to_source);
    RUN_TEST(test_optional_derive_iter_edges);
    RUN_TEST(test_optional_scalar_payloads);
    RUN_TEST(test_optional_narrowing_forms);
    RUN_TEST(test_optional_conditional_narrowing);
    RUN_TEST(test_none_equals_none);
    RUN_TEST(test_optional_equality);
    RUN_TEST(test_optional_params_and_contexts);
    RUN_TEST(test_optional_more_contexts);
    RUN_TEST(test_optional_niche_payloads);
    RUN_TEST(test_optional_niche_equality);
    RUN_TEST(test_optional_niche_contexts);
    RUN_TEST(test_optional_str_render);
    RUN_TEST(test_optional_niche_store_none);
    RUN_TEST(test_optional_fields_basic);
    RUN_TEST(test_optional_fields_many_payloads);
    RUN_TEST(test_optional_fields_derive);
    RUN_TEST(test_optional_fields_json);
    RUN_TEST(test_optional_fields_json_enum);
    RUN_TEST(test_optional_fields_cross);
    RUN_TEST(test_optional_fields_contexts);
    RUN_TEST(test_optional_conditional_none_arm);
    RUN_TEST(test_optional_async_spawn_await);
    RUN_TEST(test_optional_async_methods_captures);
    RUN_TEST(test_optional_async_select);
    RUN_TEST(test_optional_errunion_niche_ok);
    RUN_TEST(test_optional_generic_tasks);
    RUN_TEST(test_optional_generic_struct_field);
    RUN_TEST(test_optional_errunion_by_value);
    RUN_TEST(test_optional_errunion_crossing);
    RUN_TEST(test_optional_errunion_block_contexts);
    RUN_TEST(test_errunion_float_ok_widens);
    RUN_TEST(test_optional_generic_struct_arg);
    RUN_TEST(test_optional_generic_field_methodless);
    RUN_TEST(test_optional_derive_str_none_field);
    RUN_TEST(test_optional_errunion_generic_struct_ok);
    RUN_TEST(test_optional_conditional_none_call_arm);
    RUN_TEST(test_optional_comprehension_filter_narrows);
    RUN_TEST(test_optional_generic_struct_specializations);
#endif
    return UNITY_END();
}
