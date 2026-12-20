/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_sim.c
 * @brief The `sim` module's World on both backends (docs/testing-dream.md 5,
 *        tests/lang_cases/codegen/124_sim_world.velo and 125_sim_overlay.velo):
 *        file effects held in the overlay and journaled, in every block
 *        context and in a spawned child; every effect a World cannot simulate
 *        refused with IoError 1412; a chdir noted once; discard forgetting;
 *        two Worlds apart; an `@extern` call faulting its caller unless
 *        declared contained; and the overlay's limits.
 *
 * Every expectation is ABSOLUTE, and each case reads the real files after
 * its World: a write that escaped the overlay shows there.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_sim_world_every_kind(void)
{
    assert_codegen_loaded_pure_out(
        "sim_world_every_kind",
        "0\n0\n0\n0\n0\n1403\n1403\nopened\n"
        "run velo_sim_no_such_program 1412\nlisten 1412\nconnect 1412\n0\n"
        "FileWrite velo_sim_kinds.txt 5\nDirMake velo_sim_kinds.d\n"
        "FileRemove velo_sim_kinds.txt\nDirRemove velo_sim_kinds.d\n"
        "proc start velo_sim_no_such_program\nnet listen :0\n"
        "net connect 127.0.0.1:9\nnot written 1403\n");
}

void
test_sim_world_in_every_block_context(void)
{
    assert_codegen_loaded_pure_out(
        "sim_world_block_contexts",
        "if 0\nwhile 0 0\nwhile 1 0\nfor 0\nmethod 0\nmatch 0\nselect 0\n"
        "spawned 0\nbody\ndefer 0\nfile_with 0\n"
        "FileWrite velo_sim_ctx_if.txt 1\nFileWrite velo_sim_ctx_w.txt 1\n"
        "FileWrite velo_sim_ctx_f.txt 1\nFileWrite velo_sim_ctx_m.txt 1\n"
        "FileWrite velo_sim_ctx_a.txt 1\nFileWrite velo_sim_ctx_s.txt 1\n"
        "FileWrite velo_sim_ctx_c.txt 1\nFileWrite velo_sim_ctx_d.txt 1\n"
        "FileWrite velo_sim_ctx_fw.txt 2\n");
    assert_codegen_loaded_pure_out("sim_open_in_world_with", "written\nreal\n");
}

void
test_sim_chdir_reads_and_discard(void)
{
    assert_codegen_loaded_pure_out(
        "sim_chdir_reads_discard",
        "lower\nvelo_sim_cd.d\n1\nTrue\n0\nafter discard 1412\n0\nFalse\n");
    assert_codegen_loaded_pure_out(
        "sim_two_worlds",
        "FileWrite velo_sim_two_a.txt 1\n"
        "FileWrite velo_sim_two_a2.txt 1\nFileWrite velo_sim_two_b.txt 1\n");
}

/* DEC-TEST-36 (a): the argument runs, then the call faults its caller. */
void
test_sim_extern_faults_unless_contained(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_loaded_pure_out(
        "sim_extern_refused",
        "2 2 True 4\narg -3\n"
        "fault call @extern: 'abs' is refused in a World (declare it "
        "contained=True to run it there)\n"
        "fault call @extern: 'strlen' is refused in a World (declare it "
        "contained=True to run it there)\n"
        "fault call @extern: 'isdigit' is refused in a World (declare it "
        "contained=True to run it there)\n"
        "fault call @extern: 'srand' is refused in a World (declare it "
        "contained=True to run it there)\n"
        "ok 10\nextern abs\nextern strlen\nextern isdigit\nextern srand\n");
    /* An argument with no call in it that faults faults first, and nothing
     * is refused or journaled. */
    assert_codegen_loaded_pure_out(
        "sim_extern_faulting_args",
        "fault division by zero\nfault index out of range\n0\n");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C function");
#endif
}

/* A session made inside a World is in that World. */
void
test_sim_session_made_inside_stays_in(void)
{
    assert_codegen_loaded_pure_out("sim_session_made_inside",
                                   "written in the World\nFileWrite "
                                   "velo_sim_inner_session.txt 1\nreal 1403\n");
}

/* The overlay (125_sim_overlay.velo): copy-up, whiteouts, renames, merged
 * listings, the open modes, children, a second World and the whole-tree
 * calls; each case checks the real files after its discard. */
void
test_sim_overlay(void)
{
    assert_codegen_loaded_pure_out(
        "sim_overlay_write_read",
        "fresh lower+more+again\nTrue\nfresh!\nw.read lower+more+again\n"
        "FileWrite velo_sov_wr.d/new.txt 6\n"
        "FileWrite velo_sov_wr.d/old.txt 16\nFalse\nlower\n");
    assert_codegen_loaded_pure_out(
        "sim_overlay_remove_rename_list",
        "c.txt sub\nFalse\nb\nb gone 1403\nagain\na.txt c.txt\n"
        "FileRemove velo_sov_rr.d/a.txt\n"
        "Rename velo_sov_rr.d/b.txt velo_sov_rr.d/c.txt\n"
        "DirMake velo_sov_rr.d/sub\nFileWrite velo_sov_rr.d/sub/x.txt 0\n"
        "FileWrite velo_sov_rr.d/a.txt 5\n"
        "FileRemove velo_sov_rr.d/sub/x.txt\nDirRemove velo_sov_rr.d/sub\n"
        "a.txt b.txt\n");
    assert_codegen_loaded_pure_out(
        "sim_overlay_dirs",
        "old after remake 0\nz\nexists 1405\nlower old 1\n");
    assert_codegen_loaded_pure_out(
        "sim_overlay_modes_children",
        "x existing 1405\nchild 0\nchild 0\nLOWER;child0;child1;\n"
        "other world 1403\nmade\nlower;\n");
    assert_codegen_loaded_pure_out(
        "sim_overlay_tree",
        "a a/b a/b/x a/new y\n[\"velo_sov_tr.d/a/b/x\"]\ny\n"
        "FileRemove velo_sov_tr.d/a/b/x\nDirRemove velo_sov_tr.d/a/b\n"
        "FileRemove velo_sov_tr.d/a/new\nDirRemove velo_sov_tr.d/a\n"
        "a a/b a/b/x y\n");
}

/* The honest limits of testing-dream.md 5.8, pinned as they stand. */
void
test_sim_overlay_limits(void)
{
    assert_codegen_loaded_pure_out(
        "sim_overlay_limits",
        "lower dir rename 1412\nchdir made 1403\n"
        "Refused fs rename velo_sov_lim.d/sub\nDirMake velo_sov_lim.d/made\n"
        "through the old handle\n");
    /* No model for a permission, a link, a disk or a canonical name:
     * refused, the real file untouched (still read-only, the bit Windows
     * keeps too). */
    assert_codegen_loaded_pure_out(
        "sim_overlay_path_queries",
        "chmod 1412\nreadlink 1412\ndisk_free 1412\nresolve 1412\n"
        "Refused fs chmod velo_sov_pq.txt\n"
        "Refused fs readlink velo_sov_pq.txt\nRefused fs disk_free .\n"
        "Refused fs resolve velo_sov_pq.txt\n0o444 True\n");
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
    RUN_TEST(test_sim_world_every_kind);
    RUN_TEST(test_sim_world_in_every_block_context);
    RUN_TEST(test_sim_chdir_reads_and_discard);
    RUN_TEST(test_sim_extern_faults_unless_contained);
    RUN_TEST(test_sim_session_made_inside_stays_in);
    RUN_TEST(test_sim_overlay);
    RUN_TEST(test_sim_overlay_limits);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
