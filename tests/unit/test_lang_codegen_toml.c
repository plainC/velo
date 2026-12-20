/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_toml.c
 * @brief The `toml` stdlib module (docs/settings-design.md): both backends
 *        answer the ABSOLUTE text below (tests/lang_cases/codegen/
 *        170_toml_parse.velo, 171_toml_more.velo, 172_toml_derive.velo,
 *        173_toml_encode.velo, 174_toml_doc.velo and
 *        175_toml_datetime_ctors.velo spell each case), and the `settings`
 *        module (177_settings_layers.velo).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every value kind, each string form, headers, dotted keys, inline tables
 * and arrays of tables, at their positions. */
void
test_toml_parse_tree(void)
{
    assert_codegen_loaded_pure_out(
        "toml_parse_tree",
        "table inline=False @1:1\n"
        "  title @2:1\n"
        "    str [TOML é example] @2:9\n"
        "  owner @3:2\n"
        "    table inline=False @3:2\n"
        "      name @4:1\n"
        "        str [Tom] @4:8\n"
        "      dob @5:1\n"
        "        datetime 1979-05-27T07:32:00-08:00 @5:7\n"
        "  database @6:2\n"
        "    table inline=False @6:2\n"
        "      ports @7:1\n"
        "        array @7:9\n"
        "          int 8000 @7:11\n"
        "          int 8001 @7:17\n"
        "          int 8002 @8:3\n"
        "      data @9:1\n"
        "        array @9:8\n"
        "          array @9:10\n"
        "            str [delta] @9:11\n"
        "            str [phi] @9:20\n"
        "          array @9:28\n"
        "            float 3.14 @9:29\n"
        "      temp_targets @10:1\n"
        "        table inline=True @10:16\n"
        "          cpu @10:18\n"
        "            float 79.5 @10:24\n"
        "          case @10:30\n"
        "            float 72 @10:37\n"
        "      enabled @11:1\n"
        "        bool True @11:11\n"
        "  servers @12:2\n"
        "    table inline=False @12:2\n"
        "      alpha @12:10\n"
        "        table inline=False @12:10\n"
        "          ip @13:1\n"
        "            str [10.0.0.1] @13:6\n"
        "  fruits @14:3\n"
        "    array @14:3\n"
        "      table inline=False @14:3\n"
        "        name @15:1\n"
        "          str [apple] @15:8\n"
        "        physical @16:1\n"
        "          table inline=False @16:1\n"
        "            color @16:10\n"
        "              str [red] @16:18\n"
        "        varieties @17:10\n"
        "          array @17:10\n"
        "            table inline=False @17:10\n"
        "              name @18:1\n"
        "                str [red delicious] @18:8\n"
        "      table inline=False @19:3\n"
        "        name @20:1\n"
        "          str [banana] @20:8\n"
        "        a @21:1\n"
        "          table inline=False @21:1\n"
        "            b @21:3\n"
        "              table inline=False @21:3\n"
        "                c @21:5\n"
        "                  int 255 @21:9\n"
        "        local @22:1\n"
        "          time 07:32:00 @22:9\n"
        "        ld @23:1\n"
        "          date 1979-05-27 @23:6\n"
        "        ldt @24:1\n"
        "          datetime 1979-05-27T07:32:00.999999 @24:7\n"
        "        big @25:1\n"
        "          int -9223372036854775808 @25:7\n"
        "        f @26:1\n"
        "          float -0.0015 @26:5\n"
        "        ml @27:1\n"
        "          str [one two] @27:6\n"
        "        lit @30:1\n"
        "          str [raw \\n] @30:7\n");
}

/* One refused document per rule, with its file, line and column; the last
 * two cross the depth bound. */
void
test_toml_parse_errors(void)
{
    assert_codegen_loaded_pure_out(
        "toml_parse_errors",
        "t.toml:2:1: a: duplicate key\n"
        "t.toml:3:2: a: table defined twice\n"
        "t.toml:2:2: a: table defined twice\n"
        "t.toml:3:1: a.b: a dotted key cannot extend a table a header defined\n"
        "t.toml:2:1: a: cannot add to an inline table\n"
        "t.toml:2:3: a: not an array of tables\n"
        "t.toml:2:2: a: already defined as a value or an array of tables\n"
        "t.toml:1:5: leading zeros in a number\n"
        "t.toml:1:5: integer out of the 64-bit range\n"
        "t.toml:1:5: not a number\n"
        "t.toml:1:5: not a number\n"
        "t.toml:1:5: not a number\n"
        "t.toml:1:5: not a real date\n"
        "t.toml:1:5: not a real time\n"
        "t.toml:1:6: escape is not a Unicode scalar value\n"
        "t.toml:1:7: newline in a one-line string\n"
        "t.toml:1:7: expected the end of the line\n"
        "t.toml:1:1: expected a key\n"
        "t.toml:1:5: a sign on a hexadecimal, octal or binary integer\n"
        "t.toml:1:5: not a number\n"
        "t.toml:1:7: unknown escape\n"
        "t.toml:1:14: a.b: duplicate key\n"
        "t.toml:3:4: a.x: already defined as a value or an array of tables\n"
        "t.toml:1:5: not a number\n"
        "t.toml:1:5: bad offset\n"
        "t.toml:1:8: expected ',' or ']' in an array\n"
        "t.toml:1:6: control character in a string\n"
        "t.toml:1:5: integer out of the 64-bit range\n"
        "t.toml:1:5: integer out of the 64-bit range\n"
        "t.toml:1:5: not a real date\n"
        "t.toml:1:5: not a real time\n"
        "t.toml:1:5: unterminated multi-line string\n"
        "t.toml:1:3: expected ']' after a table name\n"
        "t.toml:1:11: control character in a comment\n"
        "t.toml:2:1: expected a value\n"
        "t.toml:1:2: expected '=' after a key\n"
        "t.toml:1:10: expected the end of the line\n"
        "t.toml:1:12: control character in a comment\n"
        "t.toml:1:257: nesting deeper than 128\n"
        "t.toml:1:133: nesting deeper than 128\n"
        "json: 7\n");
}

/* The path queries and their typed twins, then each failing one. */
void
test_toml_query(void)
{
    assert_codegen_loaded_pure_out(
        "toml_query",
        "Tom\n"
        "8002\n"
        "79.5\n"
        "8000\n"
        "True\n"
        "banana\n"
        "dotted\n"
        "1:2: owner.nam: missing key\n"
        "4:9: database.ports[9]: index 9 out of range (length 3)\n"
        "2:8: owner.name.x: expected a table, got the string \"Tom\"\n"
        "7:3: fruits.name: expected a table, got an array\n"
        "owner..name: empty key in the query path\n"
        "a[: bad index in the query path\n"
        "2:8: owner.name: expected an integer, got the string \"Tom\"\n"
        "done\n");
}

/* TOML 1.1's escapes, multi-line inline table and optional seconds;
 * every integer base, inf and nan, the int64 edges, each date-time form;
 * a multi-line string closed by extra quotes (171_toml_more.velo). */
void
test_toml_values(void)
{
    assert_codegen_loaded_pure_out(
        "toml_values", "table inline=False @1:1\n"
                       "  esc @1:1\n"
                       "    str [A<1b>[0m😀é] @1:7\n"
                       "  it @2:1\n"
                       "    table inline=True @2:6\n"
                       "      a @2:8\n"
                       "        int 1 @2:12\n"
                       "      b @3:3\n"
                       "        array @3:7\n"
                       "          int 2 @3:8\n"
                       "          int 3 @3:11\n"
                       "  hm @5:1\n"
                       "    time 07:32:00 @5:6\n"
                       "  hms @6:1\n"
                       "    time 07:32:05.250000 @6:7\n"
                       "  us @7:1\n"
                       "    time 07:32:05.123456 @7:6\n"
                       "  inf1 @8:1\n"
                       "    float inf @8:8\n"
                       "  inf2 @9:1\n"
                       "    float -inf @9:8\n"
                       "  inf3 @10:1\n"
                       "    float inf @10:8\n"
                       "  nan1 @11:1\n"
                       "    float nan @11:8\n"
                       "  nan2 @12:1\n"
                       "    float nan @12:8\n"
                       "  hex @13:1\n"
                       "    int 3735928559 @13:7\n"
                       "  oct @14:1\n"
                       "    int 493 @14:7\n"
                       "  bin @15:1\n"
                       "    int 13 @15:7\n"
                       "  max @16:1\n"
                       "    int 9223372036854775807 @16:7\n"
                       "  hmax @17:1\n"
                       "    int 9223372036854775807 @17:8\n"
                       "  lt @18:1\n"
                       "    datetime 1979-05-27T07:32:00+00:00 @18:6\n"
                       "  sp @19:1\n"
                       "    datetime 1979-05-27T07:32:00+00:00 @19:6\n"
                       "  neg0 @20:1\n"
                       "    datetime 1979-05-27T07:32:00+00:00 @20:8\n"
                       "  off @21:1\n"
                       "    datetime 1979-05-27T00:32:00.500000+05:30 @21:7\n"
                       "  ldt @22:1\n"
                       "    datetime 1979-05-27T07:32:00 @22:7\n"
                       "  q1 @23:1\n"
                       "    str [a\"] @23:6\n"
                       "  q2 @24:1\n"
                       "    str [a\"\"] @24:6\n"
                       "  lq @25:1\n"
                       "    str [b'] @25:6\n"
                       "  e @26:1\n"
                       "    float 10000000000 @26:5\n"
                       "  small @27:1\n"
                       "    float 6.626e-34 @27:9\n"
                       "  sub @28:1\n"
                       "    float 5e-324 @28:7\n"
                       "  z @29:1\n"
                       "    float -0 @29:5\n"
                       "  lead @30:1\n"
                       "    float 1.5e-07 @30:8\n");
}

/* CRLF, BOMs, bare CRs, invalid UTF-8; the table shapes TOML allows,
 * a header that defines an implicit table standing at the header; the
 * depth bound's last accepted level. */
void
test_toml_layout(void)
{
    assert_codegen_loaded_pure_out(
        "toml_layout", "-- crlf\n"
                       "table inline=False @1:1\n"
                       "  a @1:1\n"
                       "    int 1 @1:5\n"
                       "  b @2:1\n"
                       "    str [x<0d><0a>y] @2:5\n"
                       "  c @4:1\n"
                       "    str [z] @4:5\n"
                       "  d @6:1\n"
                       "    int 2 @6:5\n"
                       "-- bom\n"
                       "table inline=False @1:1\n"
                       "  a @1:1\n"
                       "    int 1 @1:5\n"
                       "-- bom_mid\n"
                       "t.toml:2:1: expected a key\n"
                       "-- bare_cr_ml\n"
                       "t.toml:1:9: a bare carriage return\n"
                       "-- bare_cr_comment\n"
                       "t.toml:1:10: control character in a comment\n"
                       "-- not_utf8\n"
                       "t.toml:2:6: not UTF-8\n"
                       "-- super_after\n"
                       "table inline=False @1:1\n"
                       "  a @3:2\n"
                       "    table inline=False @3:2\n"
                       "      b @1:4\n"
                       "        table inline=False @1:4\n"
                       "          c @1:6\n"
                       "            table inline=False @1:6\n"
                       "              x @2:1\n"
                       "                int 1 @2:5\n"
                       "      y @4:1\n"
                       "        int 2 @4:5\n"
                       "-- dotted_sub\n"
                       "table inline=False @1:1\n"
                       "  fruit @1:2\n"
                       "    table inline=False @1:2\n"
                       "      apple @2:1\n"
                       "        table inline=False @2:1\n"
                       "          color @2:7\n"
                       "            str [red] @2:15\n"
                       "          texture @3:14\n"
                       "            table inline=False @3:14\n"
                       "              smooth @4:1\n"
                       "                bool True @4:10\n"
                       "-- aot_sub\n"
                       "table inline=False @1:1\n"
                       "  a @1:3\n"
                       "    array @1:3\n"
                       "      table inline=False @1:3\n"
                       "        b @2:4\n"
                       "          table inline=False @2:4\n"
                       "            x @3:1\n"
                       "              int 1 @3:5\n"
                       "      table inline=False @4:3\n"
                       "        b @5:4\n"
                       "          table inline=False @5:4\n"
                       "            x @6:1\n"
                       "              int 2 @6:5\n"
                       "-- empty\n"
                       "table inline=False @1:1\n"
                       "  e @1:1\n"
                       "    table inline=True @1:5\n"
                       "  f @2:1\n"
                       "    array @2:5\n"
                       "   @3:1\n"
                       "    int 1 @3:6\n"
                       "key depth 128 accepted\n"
                       "array depth 128 accepted\n");
}

/* Shape errors name the full key; floats beyond binary64 (overflow and
 * underflow to zero) are refused; the query path's refusals; an integer
 * reads as a float only while exact (+-2^53). */
void
test_toml_refusals(void)
{
    assert_codegen_loaded_pure_out(
        "toml_refusals",
        "1:5: float out of the 64-bit range\n"
        "1:5: float out of the 64-bit range\n"
        "1:5: float out of the 64-bit range\n"
        "1:22: a.b: cannot add to an inline table\n"
        "5:1: f[1].x: duplicate key\n"
        "2:1: a: not a table\n"
        "2:2: a: not a table\n"
        "2:2: a: cannot add to an inline table\n"
        "2:2: a: cannot add to an inline table\n"
        "a\"b\": expected '.' or '[' after a key in the query path\n"
        "b.[0]: empty key in the query path\n"
        "b[01]: bad index in the query path\n"
        "b[0]x: expected '.' or '[' after a key in the query path\n"
        "empty key in the query path\n"
        "3:7: big: the integer 9007199254740993 is beyond +-2^53; read it with "
        "get_int\n"
        "9007199254740992\n");
}

/* The quadratic traps of docs/settings-design.md 4.2, each under an
 * absolute clock (a SLOW line fails the row). */
void
test_toml_hostile(void)
{
    assert_codegen_loaded_pure_out("toml_hostile",
                                   "keys: 30000 entries\n"
                                   "keys_dup: 30001:1: k7: duplicate key\n"
                                   "long_header: 1 entries\n"
                                   "aot: 1 entries\n"
                                   "escapes: 1 entries\n"
                                   "dotted: 1 entries\n"
                                   "line_ends: 1 entries\n"
                                   "array: 1 entries\n"
                                   "inline: 1 entries\n");
}

/* `@derive[toml]` on a struct: defaults for absent keys, an absent
 * table decoded empty, an enum by name, `| None`, and each refusal at its
 * key (172_toml_derive.velo). */
void
test_toml_derive_struct(void)
{
    assert_codegen_loaded_pure_out(
        "toml_derive_struct",
        "x True 13 1.5 [80, 100] 127.0.0.1 9000 False {\"ctrl+s\": \"save\"} "
        "None 2020-01-02\n"
        "y False 13 3 [] 127.0.0.1 8080 False {} a.log none\n"
        "s.toml:1:9: theme: expected one of \"dark\", \"light\", got the "
        "string \"dim\"\n"
        "s.toml:2:1: servr: unknown key; did you mean server?\n"
        "s.toml:1:1: name: missing key (declared at line 21)\n"
        "s.toml:3:8: server.port: expected an integer, got the float 1.5\n"
        "s.toml:2:9: ratio: the integer 9007199254740993 is beyond +-2^53, "
        "where a float is not exact\n"
        "s.toml:2:14: rulers[1]: expected an integer, got the string \"x\"\n"
        "s.toml:2:10: server: expected a table, got the integer 1\n"
        "s.toml:2:8: born: expected a date, got the time 07:00:00\n"
        "s.toml:3:5: keymap.x: expected a string, got the integer 1\n"
        "s.toml:1:10: newline in a one-line string\n");
}

/* A fault inside a field's default reports the FIELD's line in the user's
 * struct, not the struct's: the minted default task stands where the user's
 * expression does (172_toml_derive.velo). */
void
test_toml_derive_default_fault_position(void)
{
    assert_fault_position_msg("toml_derive_default_fault", "10 // zero()",
                              "division by zero");
}

/* A sum by its `type` tag, arrays of tables, a Dict of lists, the
 * date-time kinds, each refusal, `strict=False` and `from_toml`. */
void
test_toml_derive_nested(void)
{
    assert_codegen_loaded_pure_out(
        "toml_derive_nested",
        "circle 2\n"
        "rect 3 1\n"
        "plugin lint [\"-q\"]\n"
        "plugin fmt []\n"
        "limits 10 2.5\n"
        "extra none False\n"
        "when 2026-12-10T08:00:00+00:00\n"
        "at 07:30:00\n"
        "{\"a\": [1, 2], \"b\": []}\n"
        "c.toml:2:8: shapes[0].type: expected one of \"Circle\", \"Rect\", got "
        "the string \"Tri\"\n"
        "c.toml:1:3: shapes[0].type: missing key (the tag naming a Shape "
        "variant)\n"
        "c.toml:4:1: shapes[0].d: unknown key\n"
        "c.toml:1:12: plugins[0].name: missing key (declared at line 28)\n"
        "c.toml:1:20: groups.a[1]: expected an integer, got the string \"x\"\n"
        "c.toml:2:1: limits.max_con: unknown key; did you mean max_conn?\n"
        "c.toml:1:1: x: unknown key\n"
        "c.toml:1:10: shapes: expected an array, got the integer 1\n"
        "c.toml:1:8: when: expected a date-time, got the date 2026-12-10\n"
        "lax 10\n"
        "from_toml 5 1\n"
        "1:1: type: missing key (the tag naming a Shape variant)\n");
}

/* `toml.load` reads a file by a relative path and names it in its
 * errors: a missing file, one over `max_bytes`. */
void
test_toml_derive_load(void)
{
    assert_codegen_loaded_pure_out(
        "toml_derive_load", "app 8\n"
                            "toml_derive_load.toml: file larger than 8 bytes\n"
                            "toml_derive_missing.toml: no such file\n"
                            "toml_derive_load.toml:1:11: workers: expected an "
                            "integer, got the string \"many\"\n");
}

/* Derived types from an imported module (toml imported under an alias
 * there): a field, a list of its sum, a constructor default, a direct
 * `toml.decode[parts.Server]`; a default whose task prints shows it runs
 * only for an absent key. */
void
test_toml_derive_across_modules(void)
{
    static const char *const kMod = "\"\"\"settings parts\"\"\"\n"
                                    "import toml as tm\n"
                                    "\n"
                                    "task _default_port() -> int:\n"
                                    "    \"\"\"The port when the file names "
                                    "none, saying it was asked for.\"\"\"\n"
                                    "    print(\"default port taken\")\n"
                                    "    return 8080\n"
                                    "\n"
                                    "@derive[toml]\n"
                                    "enum Level:\n"
                                    "    \"\"\"l\"\"\"\n"
                                    "    low\n"
                                    "    high\n"
                                    "\n"
                                    "@derive[toml]\n"
                                    "struct Server:\n"
                                    "    \"\"\"s\"\"\"\n"
                                    "    host: str = \"localhost\"\n"
                                    "    port: int = _default_port()\n"
                                    "    level: Level = Level.low\n"
                                    "\n"
                                    "@derive[toml]\n"
                                    "struct Circle:\n"
                                    "    \"\"\"c\"\"\"\n"
                                    "    r: float\n"
                                    "\n"
                                    "@derive[toml]\n"
                                    "type Shape = Circle | Server\n";
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import toml\n"
        "import tdx_mod as parts\n"
        "\n"
        "@derive[toml]\n"
        "struct App:\n"
        "    \"\"\"a\"\"\"\n"
        "    server: parts.Server\n"
        "    shapes: List[parts.Shape] = []\n"
        "    backup: parts.Server = parts.Server(port=1)\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"x\"\"\"\n"
        "    match toml.decode[App](\"[server]\\nport = 9\\nlevel = "
        "'high'\\n[[shapes]]\\ntype = 'Circle'\\nr = 0.5\\n\"):\n"
        "        case toml.TomlError(m, f, l, c, k):\n"
        "            print(str(toml.TomlError(m, f, l, c, k)))\n"
        "        case a:\n"
        "            print(a.server.port, a.server.level == parts.Level.high, "
        "len(a.shapes), a.backup.port)\n"
        "    match toml.decode[App](\"\"):\n"
        "        case toml.TomlError(m, f, l, c, k):\n"
        "            print(str(toml.TomlError(m, f, l, c, k)))\n"
        "        case a:\n"
        "            print(a.server.host, a.server.port, a.backup.port)\n"
        "    match toml.decode[parts.Server](\"level = 'mid'\\n\"):\n"
        "        case toml.TomlError(m, f, l, c, k):\n"
        "            print(str(toml.TomlError(m, f, l, c, k)))\n"
        "        case s:\n"
        "            print(s.port)\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("tdx", kMod, kMain, &loaded);
    g_cg_expect_out = "9 True 1 1\n"
                      "default port taken\n"
                      "localhost 8080 1\n"
                      "default port taken\n"
                      "1:9: level: expected one of \"low\", \"high\", got the "
                      "string \"mid\"\n";
    assert_codegen_prog(loaded.merged, "toml_derive_across_modules");
    velo_lang_loaded_free(&loaded);
}

/* `toml.encode` and `x.to_toml()`: a value's layout (inline values first,
 * then each table and array of tables under its header, an array of arrays
 * of tables inline, a table under an element of an array of tables), its
 * round trip through `toml.decode`, a None field read back as its default,
 * a sum by its `type` tag, and the tree with no positions
 * (173_toml_encode.velo). */
void
test_toml_encode_struct(void)
{
    assert_codegen_loaded_pure_out("toml_encode_struct",
                                   "name = \"we \\\"ird\\\"\"\n"
                                   "ratio = 2.0\n"
                                   "on = false\n"
                                   "mode = \"slow\"\n"
                                   "rulers = [80, 100]\n"
                                   "born = 2024-02-29\n"
                                   "grid = [[1, 2], []]\n"
                                   "inline = [[{ host = \"i\", port = 5, tls = "
                                   "{ cert = \"\" }, extras = [] }]]\n"
                                   "\n"
                                   "[server]\n"
                                   "host = \"h\"\n"
                                   "port = 1\n"
                                   "extras = []\n"
                                   "\n"
                                   "[server.tls]\n"
                                   "cert = \"\"\n"
                                   "\n"
                                   "[[servers]]\n"
                                   "host = \"a\"\n"
                                   "port = 2\n"
                                   "\n"
                                   "[servers.tls]\n"
                                   "cert = \"a.pem\"\n"
                                   "\n"
                                   "[[servers.extras]]\n"
                                   "k = 1\n"
                                   "\n"
                                   "[[servers.extras]]\n"
                                   "k = 2\n"
                                   "\n"
                                   "[[servers]]\n"
                                   "host = \"b\"\n"
                                   "port = 3\n"
                                   "extras = []\n"
                                   "\n"
                                   "[servers.tls]\n"
                                   "cert = \"\"\n"
                                   "\n"
                                   "[[shapes]]\n"
                                   "type = \"Circle\"\n"
                                   "r = 1.5\n"
                                   "\n"
                                   "[[shapes]]\n"
                                   "type = \"Square\"\n"
                                   "side = 2.0\n"
                                   "\n"
                                   "[keymap]\n"
                                   "\"ctrl+s\" = \"save\"\n"
                                   "q = \"quit\"\n"
                                   "\n"
                                   "[hosts]\n"
                                   "\n"
                                   "[hosts.\"x.y\"]\n"
                                   "host = \"z\"\n"
                                   "port = 4\n"
                                   "extras = []\n"
                                   "\n"
                                   "[hosts.\"x.y\".tls]\n"
                                   "cert = \"\"\n"
                                   "\n"
                                   "[shape]\n"
                                   "type = \"Square\"\n"
                                   "side = 4.0\n"
                                   "\n"
                                   "[maybe]\n"
                                   "\n"
                                   "[maybe.kept]\n"
                                   "host = \"k\"\n"
                                   "port = 6\n"
                                   "extras = []\n"
                                   "\n"
                                   "[maybe.kept.tls]\n"
                                   "cert = \"\"\n"
                                   "\n"
                                   "True\n"
                                   "#Date\n"
                                   "None\n"
                                   "#Square\n"
                                   "a.pem 2 3 quit 1\n"
                                   "0\n"
                                   "default note\n"
                                   "--\n"
                                   "name = \"plain\"\n"
                                   "ratio = 1.0\n"
                                   "on = true\n"
                                   "mode = \"fast\"\n"
                                   "rulers = []\n"
                                   "servers = []\n"
                                   "shapes = []\n"
                                   "grid = []\n"
                                   "inline = []\n"
                                   "\n"
                                   "[server]\n"
                                   "host = \"127.0.0.1\"\n"
                                   "port = 8080\n"
                                   "extras = []\n"
                                   "\n"
                                   "[server.tls]\n"
                                   "cert = \"\"\n"
                                   "\n"
                                   "[keymap]\n"
                                   "\n"
                                   "[hosts]\n"
                                   "\n"
                                   "[shape]\n"
                                   "type = \"Circle\"\n"
                                   "r = 1.0\n"
                                   "\n"
                                   "[maybe]\n"
                                   "\n"
                                   "--\n"
                                   "type = \"Square\"\n"
                                   "side = 3.0\n"
                                   "\n"
                                   "type = \"Circle\"\n"
                                   "r = 0.5\n"
                                   "\n"
                                   "r = 0.5\n"
                                   "\n"
                                   "b\n"
                                   "slow\n"
                                   "5\n"
                                   "Square\n"
                                   "15 entries at 0:0 False\n");
}

/* Each scalar's spelling, TOML 1.0 syntax: a basic string's escapes, quoted
 * keys, int64's ends, floats that read back as floats, each date-time kind;
 * every document reads back to the same text. */
void
test_toml_encode_values(void)
{
    assert_codegen_loaded_pure_out(
        "toml_encode_values",
        "s = \"q\\\" b\\\\ t\t n\\n r\\r e\\u001B d\\u007F \xc3\xa9\"\n"
        "i = 9223372036854775807\n"
        "f = 1.0\n"
        "b = true\n"
        "dt = 1970-01-01T00:00:00+00:00\n"
        "d = 0001-01-01\n"
        "t = 23:59:59.000005\n"
        "\n"
        "[keys]\n"
        "\"\" = 1\n"
        "\"a.b\" = 2\n"
        "\"sp ace\" = 3\n"
        "bare-ok_9 = 4\n"
        "\"\xc3\xa4\" = 5\n"
        "\n"
        "True\n"
        "s = \"\"\n"
        "i = -9223372036854775808\n"
        "f = -0.0\n"
        "b = false\n"
        "dt = 2023-11-14T14:13:20.123456-08:00\n"
        "d = 2026-12-10\n"
        "t = 00:00:00\n"
        "\n"
        "[keys]\n"
        "\n"
        "True\n"
        "s = \"x\"\n"
        "i = 0\n"
        "f = 0.30000000000000004\n"
        "b = true\n"
        "dt = 1970-01-02T00:00:00\n"
        "d = 2026-01-02\n"
        "t = 07:30:00\n"
        "\n"
        "[keys]\n"
        "\n"
        "True\n"
        "f = 1e+300\n"
        "True\n"
        "f = 5e-324\n"
        "True\n"
        "f = 1.5e-07\n"
        "True\n"
        "f = 1.2345678901234568e+17\n"
        "True\n"
        "f = inf\n"
        "True\n"
        "f = -inf\n"
        "True\n"
        "f = nan\n"
        "True\n");
}

/* Byte identity: an unedited document renders back as it was read (comments,
 * blank lines, CRLF, a BOM, no final newline); parse_value. */
void
test_toml_doc_identity(void)
{
    assert_codegen_loaded_pure_out("toml_doc_identity",
                                   "plain: True\n"
                                   "crlf: True\n"
                                   "bom: True\n"
                                   "no_newline: True\n"
                                   "empty: True\n"
                                   "comments_only: True\n"
                                   "dotted: True\n"
                                   "bad: 2:1: a: duplicate key\n"
                                   "value: v = [80, 100]\n"
                                   "value: v = { a = 1, b = { c = \"x\" } }\n"
                                   "value: v = 1979-05-27T07:32:00+00:00\n"
                                   "value: 1:3: expected the end of the value\n"
                                   "value: 1:1: expected a value\n");
}

/* The edit verbs on one document: values replaced in place (a string
 * keeping its style when it can), keys inserted after their table's last
 * line, into a dotted table and an inline one, new tables at the end;
 * removals; kind changes; refusals at the key. */
void
test_toml_doc_edit(void)
{
    assert_codegen_loaded_pure_out(
        "toml_doc_edit",
        "--- in place: a comment and the indentation stay; a string kee"
        "ps its style when it can\n"
        "# settings\n"
        "title = \"it's\"  # the title\n"
        "\n"
        "# the server\n"
        "[server]\n"
        "    host = \"b\"   # h\n"
        "    port = 9090\n"
        "    path = 'D:\\x'\n"
        "    motd = '''hello\n"
        "there'''\n"
        "    note = \"\"\"a \\\"q\\\"\n"
        "b\"\"\"\n"
        "    tls.cert = \"c.pem\"\n"
        "\n"
        "[[peer]]\n"
        "name = \"p1\"\n"
        "\n"
        "[[peer]]\n"
        "name = \"p2\"\n"
        "opts = { fast = true }\n"
        "rulers = [80, 100, 120]\n"
        "\n"
        "[a.b.c]\n"
        "x = 1\n"
        "--- inserted: after the table's last line, into a dotted table"
        " and an inline one, new tables at the end\n"
        "# settings\n"
        "title = \"it's\"  # the title\n"
        "ratio = 1.5\n"
        "\n"
        "# the server\n"
        "[server]\n"
        "    host = \"b\"   # h\n"
        "    port = 9090\n"
        "    path = 'D:\\x'\n"
        "    motd = '''hello\n"
        "there'''\n"
        "    note = \"\"\"a \\\"q\\\"\n"
        "b\"\"\"\n"
        "    tls.cert = \"c.pem\"\n"
        "    debug = true\n"
        "    tls.key = \"k.pem\"\n"
        "\n"
        "[[peer]]\n"
        "name = \"p1\"\n"
        "role = \"main\"\n"
        "\n"
        "[[peer]]\n"
        "name = \"p2\"\n"
        "opts = { fast = true, level = 3 }\n"
        "rulers = [80, 100, 120]\n"
        "\n"
        "[a.b.c]\n"
        "x = 1\n"
        "\n"
        "[a]\n"
        "since = 2026-12-10\n"
        "\n"
        "[log]\n"
        "at = 07:30:00\n"
        "removed: True\n"
        "removed: True\n"
        "removed: True\n"
        "removed: True\n"
        "removed: False\n"
        "--- removed: a line with its comment, an element's section, an"
        " array element, an inline key\n"
        "# settings\n"
        "title = \"it's\"  # the title\n"
        "ratio = 1.5\n"
        "\n"
        "# the server\n"
        "[server]\n"
        "    port = 9090\n"
        "    path = 'D:\\x'\n"
        "    motd = '''hello\n"
        "there'''\n"
        "    note = \"\"\"a \\\"q\\\"\n"
        "b\"\"\"\n"
        "    tls.cert = \"c.pem\"\n"
        "    debug = true\n"
        "    tls.key = \"k.pem\"\n"
        "\n"
        "[[peer]]\n"
        "name = \"p2\"\n"
        "opts = { level = 3 }\n"
        "rulers = [80, 120]\n"
        "\n"
        "[a.b.c]\n"
        "x = 1\n"
        "\n"
        "[a]\n"
        "since = 2026-12-10\n"
        "\n"
        "[log]\n"
        "at = 07:30:00\n"
        "--- a kind change: the value, a table by a string, an array of"
        " tables by an array\n"
        "# settings\n"
        "title = \"it's\"  # the title\n"
        "ratio = 1.5\n"
        "peer = [{ name = \"q\" }]\n"
        "\n"
        "# the server\n"
        "[server]\n"
        "    port = [1, 2]\n"
        "    path = 'D:\\x'\n"
        "    motd = '''hello\n"
        "there'''\n"
        "    note = \"\"\"a \\\"q\\\"\n"
        "b\"\"\"\n"
        "    tls.cert = \"c.pem\"\n"
        "    debug = true\n"
        "    tls.key = \"k.pem\"\n"
        "\n"
        "[a]\n"
        "since = 2026-12-10\n"
        "b = \"flat\"\n"
        "\n"
        "[log]\n"
        "at = 07:30:00\n"
        "refused: s.toml:2:9: title: not a table\n"
        "refused: s.toml:4:8: peer[5]: index 5 out of range (length 1)"
        "\n"
        "refused: a..b: empty key in the query path\n"
        "refused: s.toml:2:9: title: not an array\n"
        "--- the root's first key goes above the first section's commen"
        "t; no final newline\n"
        "# top\n"
        "\n"
        "first = 1\n"
        "\n"
        "# about t\n"
        "[t]\n"
        "k = 1\n"
        "j = 2\n"
        "\n"
        "[u]\n"
        "when = 2026-01-02T03:04:05+02:00\n"
        "True\n"
        "removed: True\n"
        "--- one key edited twice, its table removed and made again; a "
        "table value as a section\n"
        "[x]\n"
        "w = 4\n"
        "\n"
        "[y]\n"
        "k = 5\n");
}

/* `toml.update[T]` writes only the keys whose value differs from what the
 * document decodes to, so a default stays out of the file (DEC-TOML-10):
 * scalars, a nested table, an array of tables element by element, a
 * dict, a field set to None, a sum's tag. */
void
test_toml_doc_update(void)
{
    assert_codegen_loaded_pure_out(
        "toml_doc_update",
        "True\n"
        "--- five fields changed: five keys written, the defaults left "
        "out\n"
        "# my editor\n"
        "theme = \"dark\"  # dark is the default\n"
        "size = 14\n"
        "log = \"x.log\"\n"
        "\n"
        "[[peers]]\n"
        "name = \"a\"\n"
        "\n"
        "[[peers]]\n"
        "name = \"b\"\n"
        "weight = 3\n"
        "\n"
        "[tags]\n"
        "x = \"1\"\n"
        "y = \"2\"\n"
        "\n"
        "[server]\n"
        "port = 9090\n"
        "--- a field None, a list and a dict replaced\n"
        "# my editor\n"
        "theme = \"light\"  # dark is the default\n"
        "size = 14\n"
        "\n"
        "[[peers]]\n"
        "name = \"z\"\n"
        "weight = 1\n"
        "\n"
        "[tags]\n"
        "\n"
        "[server]\n"
        "port = 9090\n"
        "--- a default list the document lacks: written whole\n"
        "size = 3\n"
        "\n"
        "[[peers]]\n"
        "name = \"a\"\n"
        "weight = 5\n"
        "--- a sum: its tag rewritten in place, the other variant's fie"
        "lds\n"
        "type = \"Square\"  # the kind\n"
        "side = 3.0\n"
        "refused: 1:8: size: expected an integer, got the string \"big"
        "\"\n");
}

/* `load_doc` and `save_doc` (relative paths): the save, the lost-update
 * refusal, `force=True`. */
void
test_toml_doc_save(void)
{
    assert_codegen_loaded_pure_out(
        "toml_doc_save",
        "saved\n"
        "a = 2  # keep\n"
        "refused: toml_doc_save.toml: changed on disk since it was read"
        "\n"
        "saved\n"
        "a = 2  # keep\n"
        "b = 3\n"
        "refused: toml_doc_save.toml:3:14: t.k: duplicate key\n"
        "a = 2  # keep\n"
        "b = 3\n"
        "refused: toml_doc_missing.toml: no such file\n");
}

/* 3*10^3 keys set, removed and inserted under a clock: edits of distinct keys
 * never parse the document again (a SLOW line fails the row). */
void
test_toml_doc_hostile(void)
{
    assert_codegen_loaded_pure_out("toml_doc_hostile", "36787 4 36784\n");
}

/* The validating constructors datetime.date / time / datetime (gitea #2047):
 * leap days, each field's bounds, the offset, and the field a refusal names. */
void
test_datetime_ctors(void)
{
    assert_codegen_loaded_pure_out(
        "datetime_ctors", "date 2024-02-29\n"
                          "date 2023-2-29: day 1700\n"
                          "date 1900-2-29: day 1700\n"
                          "date 2000-02-29\n"
                          "date 2024-13-1: month 1700\n"
                          "date 2024-4-31: day 1700\n"
                          "date 0-1-1: year 1700\n"
                          "date 10000-1-1: year 1700\n"
                          "time 23:59:59.999999\n"
                          "time 24:0:0.0: hour 1700\n"
                          "time 0:60:0.0: minute 1700\n"
                          "time 0:0:60.0: second 1700\n"
                          "time 0:0:0.1000000: microsecond 1700\n"
                          "time -1:0:0.0: hour 1700\n"
                          "time 0:-1:0.0: minute 1700\n"
                          "time 0:0:-1.0: second 1700\n"
                          "time 0:0:0.-1: microsecond 1700\n"
                          "time 07:05:00.000500\n"
                          "datetime 2026-12-10T01:02:00\n"
                          "datetime 2026-12-10T01:02:00+05:30\n"
                          "datetime 2026-12-10T01:02:00-08:00\n"
                          "datetime 2026-12-10T01:02:00+23:59\n"
                          "datetime 2026-12-10T01:02:00-23:59\n"
                          "datetime 2026-12-10 1:2: offset_minutes 1700\n"
                          "datetime 2026-12-10 1:2: offset_minutes 1700\n"
                          "datetime 2026-2-30 1:2: day 1700\n"
                          "datetime 2026-1-1 24:2: hour 1700\n"
                          "1000000000\n");
}

/* settings (docs/settings-design.md section 6): defaults, a config file, a
 * workspace file over it (a missing one skipped), the environment and
 * overrides merged at the tree level, each value's origin, and the dump. */
void
test_settings_layers(void)
{
    assert_codegen_loaded_pure_out(
        "settings_layers",
        "dark 13 [] 127.0.0.1:8080 False {\"save\": \"C-s\"}\n"
        "prompt: none\n"
        "theme = \"dark\" from settings_layers_a.toml line 2\n"
        "font_size = 13 from default line 0\n"
        "rulers = [] from default line 0\n"
        "server.host = \"127.0.0.1\" from default line 0\n"
        "server.port = 8080 from settings_layers_a.toml line 4\n"
        "server.tls = false from default line 0\n"
        "keys.save = \"C-s\" from settings_layers_a.toml line 6\n"
        "theme = \"dark\"             # settings_layers_a.toml:2\n"
        "font_size = 13             # default\n"
        "rulers = []                # default\n"
        "\n"
        "[server]\n"
        "host = \"127.0.0.1\"         # default\n"
        "port = 8080                # settings_layers_a.toml:4\n"
        "tls = false                # default\n"
        "\n"
        "[keys]\n"
        "save = \"C-s\"               # settings_layers_a.toml:6\n"
        "\n"
        "dark 15 [] 127.0.0.1:8080 False {\"save\": \"C-s\", \"quit\": "
        "\"C-q\"}\n"
        "prompt: none\n"
        "theme = \"dark\" from settings_layers_a.toml line 2\n"
        "font_size = 15 from settings_layers_b.toml line 1\n"
        "rulers = [] from default line 0\n"
        "server.host = \"127.0.0.1\" from default line 0\n"
        "server.port = 8080 from settings_layers_a.toml line 4\n"
        "server.tls = false from default line 0\n"
        "keys.save = \"C-s\" from settings_layers_a.toml line 6\n"
        "keys.quit = \"C-q\" from settings_layers_b.toml line 3\n"
        "theme = \"dark\"             # settings_layers_a.toml:2\n"
        "font_size = 15             # settings_layers_b.toml:1\n"
        "rulers = []                # default\n"
        "\n"
        "[server]\n"
        "host = \"127.0.0.1\"         # default\n"
        "port = 8080                # settings_layers_a.toml:4\n"
        "tls = false                # default\n"
        "\n"
        "[keys]\n"
        "save = \"C-s\"               # settings_layers_a.toml:6\n"
        "quit = \"C-q\"               # settings_layers_b.toml:3\n"
        "\n"
        "no 15 [80, 100] 127.0.0.1:9090 True {\"save\": \"C-s\", \"quit\": "
        "\"C-q\", \"a.b\": \"x\"}\n"
        "prompt: [velo> ]\n"
        "theme = \"no\" from env VELO_SET_T_THEME line 0\n"
        "font_size = 15 from settings_layers_b.toml line 1\n"
        "rulers = [80, 100] from env VELO_SET_T_RULERS line 0\n"
        "server.host = \"127.0.0.1\" from default line 0\n"
        "server.port = 9090 from override line 0\n"
        "server.tls = true from env VELO_SET_T_SERVER__TLS line 0\n"
        "prompt = \"velo> \" from override line 0\n"
        "keys.save = \"C-s\" from settings_layers_a.toml line 6\n"
        "keys.quit = \"C-q\" from settings_layers_b.toml line 3\n"
        "keys.\"a.b\" = \"x\" from override line 0\n"
        "theme = \"no\"               # env VELO_SET_T_THEME\n"
        "font_size = 15             # settings_layers_b.toml:1\n"
        "rulers = [80, 100]         # env VELO_SET_T_RULERS\n"
        "prompt = \"velo> \"          # override\n"
        "\n"
        "[server]\n"
        "host = \"127.0.0.1\"         # default\n"
        "port = 9090                # override\n"
        "tls = true                 # env VELO_SET_T_SERVER__TLS\n"
        "\n"
        "[keys]\n"
        "save = \"C-s\"               # settings_layers_a.toml:6\n"
        "quit = \"C-q\"               # settings_layers_b.toml:3\n"
        "\"a.b\" = \"x\"                # override\n"
        "\n");
}

/* Each error names the layer that wrote its key: a file at its line, an
 * environment variable or an override. */
void
test_settings_errors(void)
{
    assert_codegen_loaded_pure_out(
        "settings_errors",
        "settings_errors_a.toml:3:8: server.port: expected an integer, got the "
        "string \"80x\"\n"
        "settings_errors_b.toml:2:1: nmae: unknown key; did you mean name?\n"
        "settings_errors_c.toml:1:8: expected ']' after a table name\n"
        "settings_errors_missing.toml: no such file\n"
        "override: nmae: an override is key=value\n"
        "override: server.port: expected an integer, got the text \"x\"\n"
        "ok a 81 False\n"
        "env VELO_SET_E_SERVER__TLS: server.tls: expected a boolean, got the "
        "text \"no\"\n"
        "env VELO_SET_E_SERVR__PORT: servr: unknown key; did you mean "
        "server?\n");
}

/* The system and user directories, from the session's environment. */
void
test_settings_dirs(void)
{
    assert_codegen_loaded_pure_out("settings_dirs", "True\nTrue\nTrue\n");
}

/* A whole table from one environment variable explains as that variable, a
 * quoted key holding an escaped quote is found in its file and the dump reads
 * back, and the user file under $XDG_CONFIG_HOME (%APPDATA%) is a layer. */
void
test_settings_more(void)
{
    assert_codegen_loaded_pure_out(
        "settings_more",
        "name = \"q\" from settings_more_a.toml line 1\n"
        "server.host = \"e\" from env VELO_SET_U_SERVER line 0\n"
        "server.port = 80 from env VELO_SET_U_SERVER line 0\n"
        "keys.\"a\\\"b\" = \"x\" from settings_more_a.toml line 3\n"
        "keys.\"a\\\"b\" = \"x\" from settings_more_a.toml line 3\n"
        "the dump reads back\n"
        "name = \"u\" from the user file True line 1\n");
}

/* velo.conf, the schema of velo.toml (docs/ide-design.md section 5): the
 * user file is read, VELO_CONFIG=none reads no file (DEC-IDE-11), a
 * VELO_CONFIG path replaces the system and user files, and a typo or a
 * missing file is an error naming it. */
void
test_velo_conf(void)
{
    assert_codegen_loaded_pure_out(
        "velo_conf",
        "user file: [u> ] 4\n"
        "[velo> ] 20 False 8\n"
        "[\xce\xbb ] 20 True 8\n"
        "error: velo_conf_b.toml:2:1: ide.shell_percnt: unknown key; did you "
        "mean shell_percent?\n"
        "error: velo_conf_absent.toml: no such file\n");
}

/* The settings doors are minted on a struct whose module imports settings: a
 * call on one declared where settings is not imported says so. */
void
test_settings_needs_the_import_where_declared(void)
{
    static const char *const kMod = "\"\"\"parts\"\"\"\n"
                                    "import toml\n"
                                    "\n"
                                    "@derive[toml]\n"
                                    "struct S:\n"
                                    "    \"\"\"s\"\"\"\n"
                                    "    x: int = 1\n";
    static const char *const kMain =
        "\"\"\"m\"\"\"\n"
        "import settings\n"
        "import toml\n"
        "import tdy_mod as parts\n"
        "\n"
        "task main() -> None ! toml.TomlError:\n"
        "    \"\"\"x\"\"\"\n"
        "    s: parts.S = settings.load[parts.S](\"a\") !\n"
        "    print(s.x)\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("tdy", kMod, kMain, &loaded);
    char msg[512];
    TEST_ASSERT_FALSE(
        codegen_program_checks_clean(loaded.merged, msg, sizeof msg));
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(msg, "'settings.load[T]' needs 'import settings' in the "
                    "module that declares 'S'"),
        msg);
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
    RUN_TEST(test_toml_parse_tree);
    RUN_TEST(test_toml_parse_errors);
    RUN_TEST(test_toml_query);
    RUN_TEST(test_toml_values);
    RUN_TEST(test_toml_layout);
    RUN_TEST(test_toml_refusals);
    RUN_TEST(test_toml_hostile);
    RUN_TEST(test_toml_derive_struct);
    RUN_TEST(test_toml_derive_default_fault_position);
    RUN_TEST(test_toml_derive_nested);
    RUN_TEST(test_toml_derive_load);
    RUN_TEST(test_toml_derive_across_modules);
    RUN_TEST(test_toml_encode_struct);
    RUN_TEST(test_toml_encode_values);
    RUN_TEST(test_toml_doc_identity);
    RUN_TEST(test_toml_doc_edit);
    RUN_TEST(test_toml_doc_update);
    RUN_TEST(test_toml_doc_save);
    RUN_TEST(test_toml_doc_hostile);
    RUN_TEST(test_datetime_ctors);
    RUN_TEST(test_settings_layers);
    RUN_TEST(test_settings_errors);
    RUN_TEST(test_settings_dirs);
    RUN_TEST(test_settings_more);
    RUN_TEST(test_velo_conf);
    RUN_TEST(test_settings_needs_the_import_where_declared);
#endif
    return UNITY_END();
}
