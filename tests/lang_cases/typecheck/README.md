# typecheck cases

The `typecheck` case group (one directory group): `velo_case("typecheck", name)` reads every file here, and each `<feature>.velo` pairs with `tests/unit/test_lang_typecheck_<feature>.c` (shared helpers: `tests/unit/lang_typecheck_harness.{c,h}`).
Features: containers_structs_loops, strings_scalars_consts, diagnostics_entry, patterns_sums, operators_dunders, pysmall, generics_inference, flow_merges, defer_bodies, defer_faults, del, discard, mutability_frozen, crossings_spawn, io_handles, extern_export, tensors_arrays, refinements, variant_patterns, macros, json_derive, yield_frozen, stored_results, soundness_census.
A new case goes in the file of the feature it pins (a case name is unique across the whole group); a new feature file needs a matching test .c and a `VELO_LANG_TYPECHECK_TESTS` entry in `tests/unit/CMakeLists.txt`.
