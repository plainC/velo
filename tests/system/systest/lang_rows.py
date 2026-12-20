# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The lang group's row table: LANG_TEST_CASES, one row per examples/ and
script program run against its expected output (the lang_example_* rows and
their neighbours). Moved verbatim out of systest/lang.py, which filters and
runs it."""

from .common import EXAMPLES_DIR, SCRIPT_DIR, SYSTEM_TEST_DIR

# The ECB feeds the xml acceptance rows pipe on stdin (gitea #297 X1).
_ECB_DAILY = (SYSTEM_TEST_DIR / "fixtures" / "xml"
              / "eurofxref-daily.xml").read_text(encoding="utf-8")
_ECB_90D = (SYSTEM_TEST_DIR / "fixtures" / "xml"
            / "eurofxref-hist-90d.xml").read_text(encoding="utf-8")


LANG_TEST_CASES = [
    # The examples/ showcase: one program per language feature cluster.
    # ack(3,3)=61 — recursion + if + growable VM stacks, read from disk.
    ("lang_example_ackermann", "ack.velo", EXAMPLES_DIR, [r"^61$"], [], 61),
    # precedence, parens, modulo, unary minus, true (float) division.
    ("lang_example_arithmetic", "arithmetic.velo", EXAMPLES_DIR,
     [r"^38\.5$"], [], 0),
    # comparisons, and/or/not, short-circuit (1/0 never evaluated).
    ("lang_example_booleans", "booleans.velo", EXAMPLES_DIR,
     [r"^True$"], [], 1),
    # list literals, indexing, len(), for-in iteration.
    ("lang_example_lists", "lists.velo", EXAMPLES_DIR, [r"^118$"], [], 118),
    # a call gives back what it made when it returns (gitea #1160).
    ("lang_example_calc_flat", "calc_flat.velo", EXAMPLES_DIR,
     [r"^1000 14991913$"], [], 0),
    # main(args: List[str]) (gitea #125): argless here, so the count is 0 and
    # no argument line follows. The ARGV case (real arguments, both backends
    # agreeing on the list they build from them) is the argline_cases parity
    # row below — this row exists so the argless shape gets VM AND NATIVE
    # coverage (codegen-parity + count_native.sh) without needing arguments.
    ("lang_example_args_echo", "args_echo.velo", EXAMPLES_DIR, [r"^0$"], [], 0),
    # if / elif / else and while loops.
    ("lang_example_control_flow", "control_flow.velo", EXAMPLES_DIR,
     [r"^120$"], [], 120),
    # cooperative loops: a `coop while` yields to the scheduler past a reduction
    # budget and resumes at the same iteration (native + VM agree). sum(0..2999).
    ("lang_example_coop_loop", "coop_loop.velo", EXAMPLES_DIR,
     [r"^4498500$"], [], 68),
    # cooperative `coop for` over a range: the loop var is the resume index; it
    # yields past the budget and resumes at the same iteration. sum(0..2999).
    ("lang_example_coop_for", "coop_for.velo", EXAMPLES_DIR,
     [r"^4498500$"], [], 68),
    # cooperative `coop for` over a LIST: the loop var holds the element, a
    # synthetic index drives iteration; both survive the budget yield/resume.
    # sum(0..1999) over a 2000-item list.
    ("lang_example_coop_for_list", "coop_for_list.velo", EXAMPLES_DIR,
     [r"^1999000$"], [], 152),
    # cooperative `coop for` over a STRING: the loop var holds each char (a fresh
    # 1-char string), a synthetic index drives it; both survive the budget yield.
    # len("hello, world!") = 13.
    ("lang_example_coop_scan", "coop_scan.velo", EXAMPLES_DIR,
     [r"^13$"], [], 13),
    # cooperative index scan over range(0, len(xs)) — a COMPUTED bound evaluated
    # once into a persisted temp. sum(10,20,30,40) = 100.
    ("lang_example_coop_index_scan", "coop_index_scan.velo", EXAMPLES_DIR,
     [r"^100$"], [], 100),
    # a coop for that skips with continue and stops early with break — loop
    # control lowered as gotos to the manual goto-machine's labels. -> 42.
    ("lang_example_coop_search", "coop_search.velo", EXAMPLES_DIR,
     [r"^42$"], [], 42),
    # a struct-using SYNC helper + async main — the async-feature blanket is
    # async-scoped, so the struct (confined to a sync fn) no longer boxes the
    # program. main seeds from the helper's int result (7) + 0..2 = 10.
    ("lang_example_mixed_native", "mixed_native.velo", EXAMPLES_DIR,
     [r"^10$"], [], 10),
    # a struct used INSIDE an async task, carried across cooperative yields — the
    # state-machine emitter threads it through each park. sum 10 * count 5 = 50.
    ("lang_example_async_struct", "async_struct.velo", EXAMPLES_DIR,
     [r"^50$"], [], 50),
    # a dict used INSIDE an async task, carried across cooperative yields — the
    # state-machine emitter threads it through each park. 6 iterations -> 6.
    ("lang_example_async_tally", "async_tally.velo", EXAMPLES_DIR,
     [r"^6$"], [], 6),
    # float math (** -> pow) accumulated INSIDE an async task across cooperative
    # yields — a float threads through a park like any scalar. sum i^2, 0..4 = 30.
    ("lang_example_async_math", "async_math.velo", EXAMPLES_DIR,
     [r"^30$"], [], 30),
    # errors-as-values used FROM an async task: the fallible helper is
    # matched at a sync seam, so the coop loop consumes an infallible call.
    ("lang_example_async_guard", "async_guard.velo", EXAMPLES_DIR,
     [r"^22$"], [], 22),
    # a range VALUE held INSIDE an async task across cooperative yields — CT_RANGE
    # is a by-value {start,stop,step} triple, a scalar-like task-struct field that
    # threads through a park. r[0..2] of range(5,50,5) = 30, + len 9 -> 39.
    ("lang_example_async_range", "async_range.velo", EXAMPLES_DIR,
     [r"^39$"], [], 39),
    # a scalar-field struct crossing a task boundary — deep-copied in as a spawn
    # arg and out as an await result (velo_cguser_<T>___I___copy). shift(Point(30,40))
    # -> Point(40,60); 40+60 -> 100.
    ("lang_example_async_struct_boundary", "async_struct_boundary.velo",
     EXAMPLES_DIR, [r"^100$"], [], 100),
    # a struct with a STRING field crossing a boundary — the string is deep-
    # copied (velo_cgstr_dup) into the destination arena, so reading it after the
    # source is freed is safe. len("velo") + 5 -> 9.
    ("lang_example_async_struct_str", "async_struct_str.velo",
     EXAMPLES_DIR, [r"^9$"], [], 9),
    # a struct with a Set[int] and a Dict[str,int] field crossing a boundary --
    # each container deep-copied element-wise (velo_cg*_dup, str keys duped).
    # len({1,2,3}) + counts["a"] + counts["b"] -> 33.
    ("lang_example_async_struct_container", "async_struct_container.velo",
     EXAMPLES_DIR, [r"^33$"], [], 33),
    # a struct with a List[int] and a List[str] field crossing a boundary -- the
    # scalar list is copied raw, the string list element-wise (each str duped).
    # len(nums)+nums[0]+len(words)+len(words[0]) -> 8.
    ("lang_example_async_struct_list", "async_struct_list.velo",
     EXAMPLES_DIR, [r"^8$"], [], 8),
    # a BARE Set/Dict (not wrapped in a struct) crossing a boundary -- a set arg
    # privatised into the child, a dict result deep-copied back to the owner.
    # count=3 + twice=6 + 24 -> 33.
    ("lang_example_async_bare_container", "async_bare_container.velo",
     EXAMPLES_DIR, [r"^33$"], [], 33),
    # a bare List[str] crossing a boundary both ways -- each element string is
    # deep-copied (velo_cglist_str_dup), so reading it after the source is freed
    # is safe. len(xs)+len(xs[0]) -> 7.
    ("lang_example_async_bare_list", "async_bare_list.velo",
     EXAMPLES_DIR, [r"^7$"], [], 7),
    # a CYCLIC struct graph crossing a boundary -- the cycle/sharing-safe copy
    # records each node before recursing, so the cycle copies once and
    # terminates. 6 steps around a 3-node ring (1,2,3) -> 12.
    ("lang_example_async_struct_graph", "async_struct_graph.velo",
     EXAMPLES_DIR, [r"^12$"], [], 12),
    # a TREE (a struct with a List[struct] children field) crossing a boundary --
    # the list is rebuilt, each element copied through the struct __rec (threading
    # the map). root(10) + children [1,2,3] -> 16.
    ("lang_example_async_struct_tree", "async_struct_tree.velo",
     EXAMPLES_DIR, [r"^16$"], [], 16),
    # a struct with a Dict[str, struct] field crossing a boundary -- the dict is
    # rebuilt, each value copied through the value struct __rec (keys duped). apple
    # 1 + pear 2 + fee 7 -> 10.
    ("lang_example_async_struct_dict", "async_struct_dict.velo",
     EXAMPLES_DIR, [r"^10$"], [], 10),
    # awaiting a non-int SCALAR result (float + bool) from a spawned child -- a
    # scalar/enum crosses by value through the size-generic promise/future memcpy
    # (no per-type copy). int(12.0*3) + 11 -> 47.
    ("lang_example_async_await_scalar", "async_await_scalar.velo",
     EXAMPLES_DIR, [r"^47$"], [], 47),
    # awaiting a STRING result -- crosses by reference, deep-copied (velo_cgstr_dup)
    # into the owner arena before the child arena is freed. len("hello, world")=12.
    ("lang_example_async_await_string", "async_await_string.velo",
     EXAMPLES_DIR, [r"^12$"], [], 12),
    # per-iteration spawn+await through one binding: the C backend recycles the
    # awaited, consumed future at the await (bounded pool); the VM keeps the
    # pooled model -- behavior identical. 2*sum(0..49) = 2450.
    ("lang_example_async_await_loop", "async_await_loop.velo",
     EXAMPLES_DIR, [r"^2450$"], [], 146),
    # GRANDCHILDREN (#60): a spawned task opens its own Domain, four generations
    # deep. CHILD and OWNER are independent axes -- each middle task is both, so
    # its struct carries its own nursery AND the result future its parent awaits,
    # and its terminate joins its own children BEFORE settling that future. This
    # is the parity target for slice 3: it compiles and RUNS the emitted C, which
    # a lang case cannot do, and the deepest task's sleep forces every owner in
    # the chain to really park on its join. 4.
    ("lang_example_async_grandchildren", "async_grandchildren.velo",
     EXAMPLES_DIR, [r"^4$"], [], 4),
    # An owner-child with a BY-REF argument: the spawner snapshots the list into a
    # region the child adopts and destroys, while that same child owns a Domain.
    # Those axes were briefly treated as exclusive, leaking the region (#60 slice 3).
    # It is an EXAMPLE, not just an assert_codegen case, because a leak is invisible
    # to this suite -- codegen_parity_asan runs every example under ASan, and this
    # file is what makes that class fail CI. 4 + 3 = 7.
    ("lang_example_async_grandchild_byref_arg",
     "async_grandchild_byref_arg.velo", EXAMPLES_DIR, [r"^7$"], [], 7),
    # NESTED DOMAINS (#60 slice 4c): the OTHER half of the epic -- one task
    # holding several live scopes, where grandchildren are one scope per task.
    # Each scope keeps a child outstanding while the next opens, so a single
    # shared nursery strands the outer one (measured: 2, not 112). Also the
    # future-pool rule: only the OUTERMOST join may free a pool the outer
    # scope's live await still reads, which is a use-after-free rather than a
    # wrong answer -- so like the byref_arg row above, this earns its place as
    # an EXAMPLE because codegen_parity_asan globs this directory. 112.
    ("lang_example_async_nested_domains", "async_nested_domains.velo",
     EXAMPLES_DIR, [r"^112$"], [], 112),
    # An ERROR ESCAPING a Domain joins the block instead of cancelling it, and
    # the defers interleave with the joins PER SCOPE. The ORDER is the
    # assertion, and it pins both: the child's line can only come first if the
    # escape waited, and the outer defer can only come second if the block's
    # join ran before it. It is an EXAMPLE because the escape now DRAINS a scope
    # along a path nothing exercised before, reclaiming that block's regions and
    # future pool there for the first time; a leak prints the right answer, and
    # only codegen_parity_asan (which globs this directory) can see it.
    ("lang_example_domain_escape_error", "domain_escape_error.velo",
     EXAMPLES_DIR, [r"worker finished\nouter defer\nhandled\n3"], [], 3),
    # A MULTI-CASE select over BY-REF results (#41). The corpus had multi-case
    # selects and by-ref selects but never both at once, which is exactly where
    # the losing arm's region was orphaned. Like the two rows above this is an
    # EXAMPLE because the defect is invisible to a correctness run -- the winning
    # value is right either way and only codegen_parity_asan's LSan can see it.
    ("lang_example_select_multi_byref", "select_multi_byref.velo",
     EXAMPLES_DIR, [r"^QUICK-done$"], [], 0),
    # The same shape down the OTHER consumer path: non-escaping captures in a
    # loop take the per-binding region SLOT, which frees the previous crossing's
    # region -- so reclaiming an untaken region on its state alone was a
    # use-after-free here rather than a leak. Two examples because the two
    # consumer paths are what escape analysis chooses between.
    ("lang_example_select_multi_byref_loop", "select_multi_byref_loop.velo",
     EXAMPLES_DIR, [r"(?s)QUICK-done.*QUICK-done"], [], 0),
    # A BOUNDED Domain (#59), VM-only until the C backend learned to park every
    # wait on a child with the remaining budget. The NEGATIVE pattern is the
    # assertion: `slow` must be cancelled before it prints, so a deadline that
    # never fires shows up as extra output rather than only as a slow run. 7.
    ("lang_example_domain_deadline", "domain_deadline.velo",
     EXAMPLES_DIR, [r"^7$"], [r"slow-finished"], 7),
    # The FORWARDER (#52): a recv AND a send in one resumable loop body, with a
    # BY-REF element so the region+envelope build inside that loop is covered.
    # An EXAMPLE because only codegen_parity_asan (which globs examples/) can
    # see a leak or double free on that path. 9.
    ("lang_example_chan_forwarder", "chan_forwarder.velo",
     EXAMPLES_DIR, [r"^9$"], [], 9),
    # AN ARRAY/TENSOR CROSSING A TASK BOUNDARY (gitea #111): a struct field, a
    # bare spawn argument, a spawned result, a `select` capture, and a
    # transposed view materialized on the way. An EXAMPLE for the same reason
    # the forwarder above is one — codegen_parity_asan globs examples/, and a
    # shallow copy here prints the RIGHT number until the arena is reused, so
    # five of the eight lang_cases pins catch it only under a sanitizer. 8642.
    ("lang_example_array_cross_region", "array_cross_region.velo",
     EXAMPLES_DIR, [r"^8642$"], [], 194),
    # ONE mint outside the loop, three awaits of the SAME cell (re-read
    # semantics): the recycle gate must DECLINE (a flow-insensitive gate once
    # freed the cell on pass 1 -> NULL reads, parked forever, silent 0). 63.
    ("lang_example_async_await_reread", "async_await_reread.velo",
     EXAMPLES_DIR, [r"^63$"], [], 63),
    # close(ch) then drain: queued values outlive the close (send/recv/close
    # faults after it carry the same code on both backends). 1 + 2 = 3.
    ("lang_example_chan_close", "chan_close.velo",
     EXAMPLES_DIR, [r"^3$"], [], 3),
    # Chan(1) backpressure: the producer's second send PARKS until the
    # consumer's recv frees the slot — on BOTH backends (the native send
    # park awaits the channel's send-side wake future). 40 + 2 = 42.
    ("lang_example_chan_bounded", "chan_bounded.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # A `with Domain()` INSIDE a loop (slice 4): one nursery per iteration,
    # joined before the next begins. 2*(1+2+3) + 30 = 42.
    ("lang_example_domain_in_loop", "domain_in_loop.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # A park-bearing `match` INSIDE a Domain block: arms spawn/await/recv
    # against the nursery (slice 3 — domain_branch_ok had no MATCH arm, so this
    # was VM-only). 36 + 6 = 42.
    ("lang_example_chan_domain_match", "chan_domain_match.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # A Domain OWNER receiving directly, with no consumer child: two standalone
    # recvs (each a park) then the drain-join. 20 + 22 = 42.
    ("lang_example_chan_owner_recv", "chan_owner_recv.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # A BY-REFERENCE element through a single recv (not a loop): the sender's
    # region is adopted by the receiver at the bind. len("hello world") = 11.
    ("lang_example_chan_recv_byref", "chan_recv_byref.velo",
     EXAMPLES_DIR, [r"^11$"], [], 11),
    # NESTED sends: the Domain owner sends from inside its own block and from
    # inside an `if` there — the branch walker's send arm, unbounded (a plain
    # buffered call). 2 + 30 + 10 = 42.
    ("lang_example_chan_owner_feeds", "chan_owner_feeds.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # The same arm BOUNDED and inside a coop loop, where each send is a park
    # point: the owner suspends mid-loop on a full Chan(1) until the consumer
    # drains, then resumes at the send. 1+2+3+4 = 10.
    ("lang_example_chan_owner_backpressure", "chan_owner_backpressure.velo",
     EXAMPLES_DIR, [r"^10$"], [], 10),
    # DOUBLE BUFFERING (gitea #50's "already answered" example): a producer one
    # batch ahead of its consumer, held there by a Chan(1). The pattern is ONE
    # ordered regex over the whole output on purpose — the values alone prove
    # nothing here (an UNBOUNDED channel delivers the same 60), so the pin has
    # to be the INTERLEAVE. Two `fill` lines in a row means backpressure was
    # lost, which is exactly the failure #52 measured and no total can see.
    ("lang_example_double_buffer", "double_buffer.velo",
     EXAMPLES_DIR,
     [r"^fill 0\nuse 0\nfill 1\nuse 1\nfill 2\nuse 2\nfill 3\nuse 3\n60$"],
     [], 60),
    # The CHILD side of the same arm (async_branch_ok, not domain_branch_ok):
    # a producer sending from inside a `match` inside a `coop while`. A match
    # arm may send in a child but NOT in a Domain body. 10+1+10+1 = 22.
    ("lang_example_chan_producer_branches", "chan_producer_branches.velo",
     EXAMPLES_DIR, [r"^22$"], [], 22),
    # `Tensor[T, [dims]]` and its three ZERO-COPY VIEWS (gitea #49 T4). The
    # ALIASING is the row's point: the last two lines are a write through the
    # flattened view read back through the BASE, so a view that copied would
    # print `t[1,2] = 5` here and every other line unchanged.
    ("lang_example_tensor_views", "tensor_views.velo", EXAMPLES_DIR,
     [r"^row 0: 0 1 2\nrow 1: 3 4 5\nflat: 0 1 2 3 4 5\n"
      r"transposed\[2,1\] = 5 \(== t\[1,2\] = 5\)\nrow 1 sums to 12\n"
      r"after flat\[5\] = 99, t\[1,2\] = 99\n99$"], [], 99),
    # `for x in <rank-1 Array/Tensor>` (gitea #78/#80, ITER-ARRAY). The second
    # transcript (0, 2, 4, 6, 8) is the ODOMETER PIN in example form: a
    # strided view's LOGICAL order, which a flat scan of the same backing
    # block would get wrong (it would read 0, 1, 2, 3, 4 instead).
    ("lang_example_array_iteration", "array_iteration.velo", EXAMPLES_DIR,
     [r"^10\n0\n2\n4\n6\n8\n20$"], [], 20),
    # TENSOR ARITHMETIC AND KERNELS (gitea #49 T5 / #50 N3). Two things this
    # row pins that no other rung can:
    #
    #   `they agree: True` is the MATMUL CHECKED TWICE — once by the kernel
    #   and once by a velo triple loop in the same file. Both backends run one
    #   shared C core (velo/lang/tensorkern.h), so the codegen-parity suite
    #   compares that core with itself and a wrong product diffs clean; a
    #   second implementation is the only thing that can disagree with it.
    #
    #   `sum((a*b + b).relu()) = 355` is the FUSED chain's value. Natively the
    #   emitter absorbs it into one loop with no intermediate blocks; on the
    #   VM it is three kernels. The number must not care.
    ("lang_example_tensor_kernels", "tensor_kernels.velo", EXAMPLES_DIR,
     [r"^a\[0\]: 1 2 3\na\[1\]: 4 5 6\n"
      r"b\[0\]: 10 11 12\nb\[1\]: 13 14 15\n"
      r"a\+b\[0\]: 11 13 15\na\+b\[1\]: 17 19 21\n"
      r"a\*b\[0\]: 10 22 36\na\*b\[1\]: 52 70 90\n"
      r"b-a\[0\]: 9 9 9\nb-a\[1\]: 9 9 9\n"
      r"sum\(a\) = 21\nsum\(relu\(a-b\)\) = 0\n"
      r"sum\(\(a\*b \+ b\)\.relu\(\)\) = 355\n"
      r"matmul kernel  = 58 64 139 154\n"
      r"matmul by loop = 58 64 139 154\n"
      r"they agree: True\n"
      r"int: prod=-6 3 sum=-2 relu_sum=1\n152$"], [], 152),
    # SYMBOLIC DIMENSIONS (gitea #49 T4b): matmul's shared `K` unified across
    # two argument shapes, every value parameter INFERRED from them, and the
    # return shape resolved per instantiation and flowing into `show`. The
    # `c` and `d` blocks must be byte-identical — the bracket-less and the
    # explicit call are one clone — and the 420 is c[2,3] + d[2,3] + trace.
    ("lang_example_matmul", "matmul.velo", EXAMPLES_DIR,
     [r"^a\[0\]: 1 2\na\[1\]: 3 4\na\[2\]: 5 6\n"
      r"b\[0\]: 10 11 12 13\nb\[1\]: 14 15 16 17\n"
      r"c\[0\]: 38 41 44 47\nc\[1\]: 86 93 100 107\nc\[2\]: 134 145 156 167\n"
      r"d\[0\]: 38 41 44 47\nd\[1\]: 86 93 100 107\nd\[2\]: 134 145 156 167\n"
      r"trace of the 2x2 = 86\n420$"], [], 164),
    # GRADIENT DESCENT (gitea #49 T7-3) — the `@grad` epic's payoff demo: an
    # ordinary training loop calling the SYNTHESIZED derivative `loss_grad`,
    # whose differentiated loss calls `matmul_accel` (DEC-T7-4: the adjoint
    # inherits the forward's accelerated spelling) — this list feeds
    # run_codegen_parity_tests too, so it also pins native == VM for the
    # accel adjoint (which it does exactly: the VM and the compiled C call
    # the SAME matmul_accel, so they never diverge from each other).
    #
    # The pattern below does NOT pin the loss digits, on purpose. A fresh
    # `VELO_TENSOR_ACCEL=OFF` build (auto-detected when no CBLAS is present —
    # the 4-core travel box's default) runs `matmul_accel` through the
    # pure-C fallback instead of BLAS; that kernel sums in a different order,
    # and 100 iterations of gradient descent compound the resulting rounding
    # difference into real divergence in the printed digits — e.g. the final
    # loss is measured as 2.50679e-11 (OFF) vs 2.75122e-11 (ON), a ~9%
    # difference despite both being a correct fit (docs/backlog-done.md's
    # `lang_example_grad_descent` gate-hole note has the full measurement).
    # An exact-digits pattern is therefore an ON-only pin masquerading as a
    # cross-build one — it happened to be calibrated from an ON run and went
    # red on every fresh OFF clone. What the example is actually FOR — that
    # gradient descent drives the loss down and converges — holds
    # identically on both FP paths, so the example now computes and prints
    # that claim directly (`monotonically decreasing`, checked every epoch;
    # `converged`, checked at the end) and the loss values themselves are
    # matched loosely here, just to confirm the transcript still has the
    # expected shape.
    ("lang_example_grad_descent", "grad_descent.velo", EXAMPLES_DIR,
     [r"^epoch 0: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 10: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 20: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 30: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 40: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 50: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 60: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 70: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 80: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"epoch 90: loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"final loss = -?[0-9]+(?:\.[0-9]+)?(?:[eE][+-][0-9]+)?\n"
      r"monotonically decreasing = True\n"
      r"converged = True\n0$"], [], 0),
    # A send-only helper is an ordinary CALL, not a spawned child (backlog
    # #51): main calls push() twice while the parking consumer is spawned.
    # 40 + 2 = 42.
    ("lang_example_chan_sync_helper", "chan_sync_helper.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # FAN-IN: two consumers on one channel (first-taker; the sum is
    # scheduling-independent). 10+20+30+40 = 100.
    ("lang_example_chan_two_consumers", "chan_two_consumers.velo",
     EXAMPLES_DIR, [r"^100$"], [], 100),
    # a `select` over futures with NON-int result types (a float and a str case);
    # the capture is typed by the future element. label (sleep 1) wins over measure
    # (sleep 3): len("widget-9")*3 + 3 -> 27.
    ("lang_example_select_typed_cases", "select_typed_cases.velo",
     EXAMPLES_DIR, [r"^27$"], [], 27),
    # a park-bearing match over a List and a Dict subject -- an arm destructures
    # the collection then sleeps (parks), the async emitter lowering the length /
    # key-find cond + element/value binds in goto form. (3+5+7) + (4+8) -> 27.
    ("lang_example_async_match_collection", "async_match_collection.velo",
     EXAMPLES_DIR, [r"^27$"], [], 27),
    # gitea #44: refinement types NARROWED by `case <Type> as <name>:` -- the
    # form that makes a refinement inhabitable. int and str bases, plus a nested
    # pattern carrying TWO refinements that must both hold. 118 + 3 + 42 -> 163.
    ("lang_example_refine_narrow", "refine_narrow.velo",
     EXAMPLES_DIR, [r"^163$"], [], 163),
    # gitea #44: refinement CONSTRUCTORS -- `Pos.of(v)` returning
    # `Pos ! RefineError`, handled in a match arm and propagated with `!`.
    # 118 + 43 + 3 + 8 -> 172.
    ("lang_example_refine_of", "refine_of.velo",
     EXAMPLES_DIR, [r"^172$"], [], 172),
    # gitea #44: STRUCT INVARIANTS -- a condition declared WITH the struct
    # (trailing `where`, and the derived `struct X = Base where ...`), checked
    # at construction (`T ! RefineError`, handled in a match arm and propagated
    # with `!`) and at every WRITE. Two LITERAL constructions fold to
    # infallible ones, and a write that keeps the invariant just runs.
    # ...and a derived pair converts both ways by COPY.
    # 115 + 21 + 45 + (15 + 3) + 29 + 26 + 1 -> 255.
    ("lang_example_struct_invariant", "struct_invariant.velo",
     EXAMPLES_DIR, [r"^255$"], [], 255),
    # List[str] == / != / `in` compared by string VALUE (not slot pointer) --
    # concatenated (distinct-allocation) elements still compare equal. 30+2+10=42.
    ("lang_example_list_str_compare", "list_str_compare.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # dict == / != compared structurally by VALUE (same length + every key present
    # with an equal value); str keys/values by value, order-independent. 30+2+10=42.
    ("lang_example_dict_compare", "dict_compare.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    # str-keyed/valued/elemented COMPREHENSIONS -- a str-element set value-dedups
    # (cgset_str_add), a str-key dict is a velo_cgdict, a str value a slot pointer.
    # 3*5 + 3*2 + 5*4 -> 41.
    ("lang_example_str_comprehensions", "str_comprehensions.velo",
     EXAMPLES_DIR, [r"^41$"], [], 41),
    # a comprehension whose ITERABLE is a Set / Dict-keys / string (not a range or
    # list) -- reuses the for-loop iteration. 12 + 4*4 + 3 -> 31.
    ("lang_example_comprehension_iterables", "comprehension_iterables.velo",
     EXAMPLES_DIR, [r"^31$"], [], 31),
    # match pattern CAPTURES bind at their real type: a sum struct-field capture
    # (mixed str+int), a whole-subject str capture, List[str] element captures.
    # 9 + 5 + 5 + 11 -> 30.
    ("lang_example_match_captures", "match_captures.velo",
     EXAMPLES_DIR, [r"^30$"], [], 30),
    # a SUM type in an otherwise-async program (dropped from the async blanket): a
    # sum held across a Domain + dispatched in a sync helper. 5 + rank(Ok(21)) -> 26.
    ("lang_example_sum_in_async", "sum_in_async.velo",
     EXAMPLES_DIR, [r"^26$"], [], 26),
    # a PROTOCOL (interface + dynamic dispatch) in an otherwise-async program (also
    # dropped from the blanket): dispatch two shapes in a sync helper. 5 + 25 + 12
    # -> 42.
    ("lang_example_protocol_in_async", "protocol_in_async.velo",
     EXAMPLES_DIR, [r"^42$"], [], 42),
    ("lang_example_lambda_in_async", "lambda_in_async.velo",
     EXAMPLES_DIR, [r"^120$"], [], 120),
    ("lang_example_valuetask_in_async", "valuetask_in_async.velo",
     EXAMPLES_DIR, [r"^71$"], [], 71),
    ("lang_example_enum_main", "enum_main.velo",
     EXAMPLES_DIR, [r"^2$"], [], 2),
    ("lang_example_sum_spawn_arg", "sum_spawn_arg.velo",
     EXAMPLES_DIR, [r"^37$"], [], 37),
    ("lang_example_sum_await_result", "sum_await_result.velo",
     EXAMPLES_DIR, [r"^25$"], [], 25),
    ("lang_example_sum_select", "sum_select.velo",
     EXAMPLES_DIR, [r"^12$"], [], 12),
    # a PROTOCOL crossing every task boundary (deep-copied via velo_cgproto_copy,
    # like a sum): a spawn ARG (Circle(6) -> 36), an await RESULT (Rect(4,5) ->
    # 20), and a select CAPTURE (Rect(6,2) -> 12). A protocol's obj is an OPEN
    # set, so every satisfying struct must be boundary-copyable.
    ("lang_example_protocol_spawn_arg", "protocol_spawn_arg.velo",
     EXAMPLES_DIR, [r"^36$"], [], 36),
    ("lang_example_protocol_await_result", "protocol_await_result.velo",
     EXAMPLES_DIR, [r"^20$"], [], 20),
    ("lang_example_protocol_select", "protocol_select.velo",
     EXAMPLES_DIR, [r"^12$"], [], 12),
    # a monomorphized (single-instantiation) generic struct crossing a task
    # boundary as a spawn ARG and an await RESULT (velo_cguser_Box___I___copy, unmangled
    # like the plain velo_user_Box). Box(15) doubled -> 30.
    ("lang_example_generic_struct_cross", "generic_struct_cross.velo",
     EXAMPLES_DIR, [r"^30$"], [], 30),
    # a MULTIPLY-instantiated generic crossing a boundary: one name-mangled struct
    # + copy fn per instantiation (Box___G___int / Box___G___str). Box(13) doubled
    # across spawn/await -> 26, + len("hello!") = 6 -> 32.
    ("lang_example_multi_generic_struct_cross",
     "multi_generic_struct_cross.velo", EXAMPLES_DIR, [r"^32$"], [], 32),
    # a NON-FLAT generic crossing: a self-referential Node[T] is a GRAPH node
    # under its instantiation, so it lowers a per-inst graph deep-copy (a __rec
    # worker threading a shared map). A 10->20->30 Node[int] chain crosses -> 60.
    ("lang_example_generic_struct_graph_cross",
     "generic_struct_graph_cross.velo", EXAMPLES_DIR, [r"^60$"], [], 60),
    # a BARE container of structs (not a struct field): a List[Item] spawn ARG and
    # a Dict[str,Item] await RESULT, each element/value deep-copied through the
    # element struct __rec (a fresh src->copy map seeded at the bare boundary).
    # sum_list [3,5,8] -> 16 + dict {3,5} -> 8 = 24.
    ("lang_example_async_bare_struct_containers",
     "async_bare_struct_containers.velo", EXAMPLES_DIR, [r"^24$"], [], 24),
    # a plain for-loop that PARKS on a sleep each iteration, outside a Domain:
    # the resumable plain-loop path admitted at the top level. sum(0..9) = 45.
    ("lang_example_poll_loop", "poll_loop.velo", EXAMPLES_DIR,
     [r"^45$"], [], 45),
    # a sleep PARK inside a with Domain() body (between spawn and await) — a
    # timer park mid-Domain, admitted by domain_branch_ok. 4 + 5 = 9.
    ("lang_example_domain_sleep", "domain_sleep.velo", EXAMPLES_DIR,
     [r"^9$"], [], 9),
    # a match whose arm body parks on a sleep — the async emitter lowers the
    # match as a goto machine, the arm-body sleep a resume state. code 2 -> 42.
    ("lang_example_match_park", "match_park.velo", EXAMPLES_DIR,
     [r"^42$"], [], 42),
    # a match over an ENUM subject whose matched arm parks — the async match
    # emitter typed for an `enum <Name>` subject temp. GREEN -> 30.
    ("lang_example_traffic_light", "traffic_light.velo", EXAMPLES_DIR,
     [r"^30$"], [], 30),
    # a match over a STRING subject whose matched arm parks — value-compared
    # patterns (velo_cgstr_eq), `velo_cgstr *` subject temp. "start" -> 200.
    ("lang_example_command_dispatch", "command_dispatch.velo", EXAMPLES_DIR,
     [r"^200$"], [], 200),
    # function definitions, calls, nested calls, recursion (fib).
    ("lang_example_functions", "functions.velo", EXAMPLES_DIR,
     [r"^66$"], [], 66),
    # structured concurrency: spawn into a Domain + join, plus sleep.
    ("lang_example_concurrency", "concurrency.velo", EXAMPLES_DIR,
     [r"^42$"], [], 42),
    # futures/dataflow: spawn binds a future, await parks for its result.
    ("lang_example_dataflow", "dataflow.velo", EXAMPLES_DIR, [r"^60$"], [], 60),
    # select over futures: the fast racing worker wins.
    ("lang_example_select", "select.velo", EXAMPLES_DIR, [r"^200$"], [], 200),
    # static types: int widens to float; average of a list.
    ("lang_example_types", "types.velo", EXAMPLES_DIR, [r"^18\.3333"], [], 0),
    # structs: construct, mutate fields, pass to a function; an optional
    # docstring on one struct and none on the other.
    ("lang_example_structs", "structs.velo", EXAMPLES_DIR, [r"^23$"], [], 23),
    # struct field defaults: a field's default fills an omitted trailing
    # constructor argument (Window("editor", 100) takes height=24). FFI-free.
    ("lang_example_field_defaults", "field_defaults.velo", EXAMPLES_DIR,
     [r"^9120$"], [], 160),
    # one-line suites: a simple statement on the header line (if n < 0: return
    # -1 / case 1: total += 100). Same AST as the indented form. FFI-free.
    ("lang_example_one_liners", "one_liners.velo", EXAMPLES_DIR,
     [r"^1111$"], [], 87),
    # str classification methods: src[i].isdigit()/isalpha()/isspace() over a
    # sample, with one-line if/elif branches. FFI-free.
    ("lang_example_text_scan", "text_scan.velo", EXAMPLES_DIR,
     [r"^492$"], [], 236),
    # recursive structs: a self-referential Node with a nullable `next`.
    ("lang_example_linked_list", "linked_list.velo", EXAMPLES_DIR, [r"^60$"], [],
     60),
    # reflection: read a task's .__flags__/.__doc__/.__name__ by its code name.
    ("lang_example_reflection", "reflection.velo", EXAMPLES_DIR, [r"^31$"], [], 31),
    # errors as values: error structs, `!` propagation, errdefer, match.
    ("lang_example_errors", "errors.velo", EXAMPLES_DIR, [r"^106$"], [], 106),
    # fallible generators: `-> yields T ! E` on BOTH backends -- a lazy pull
    # whose failure arrives mid-stream (so the elements before it were already
    # delivered), delegation carrying it out, and the eager List bind.
    # 168//10 + 3 + 4 = 23.
    ("lang_example_fallible_generator", "fallible_generator.velo",
     EXAMPLES_DIR, [r"^23$"], [], 23),
    # strings: literals + escapes, concat, compare, len.
    ("lang_example_strings", "strings.velo", EXAMPLES_DIR, [r"^12$"], [], 12),
    # math: the `math` STANDARD-LIBRARY module (C's math.h through `@native`
    # registry rows, embedded in the binary — no file beside the example) +
    # numeric builtins.
    ("lang_example_math", "math.velo", EXAMPLES_DIR, [r"^11$"], [], 11),
    # regex: the `regex` STANDARD-LIBRARY module, bound to velo's own NFA engine
    # through `@native` registry rows (no libffi on either backend).
    ("lang_example_regex", "regex.velo", EXAMPLES_DIR, [r"^21$"], [], 21),
    # datetime: the `datetime` STANDARD-LIBRARY module. The calendar core is pure
    # velo; now() and the named zones bind `@native` registry rows, so it needs no
    # libffi.
    ("lang_example_datetime", "datetime.velo", EXAMPLES_DIR, [r"^2002$"], [], 210),
    # secrets: the `secrets` CSPRNG module, drawing OS entropy through a `@native`
    # registry row (getrandom/urandom). Non-deterministic draws, deterministic
    # output (42 iff every draw stayed in range); needs no libffi.
    ("lang_example_secrets", "secrets.velo", EXAMPLES_DIR, [r"^42$"], [], 42),
    # sys: the `sys` module — the program's args + environment, bound to
    # `@native` registry rows (velo/os_env.h); needs no libffi.
    # Run with no args and VELO_SYS_DEMO unset (as the suite runs it), it is 0
    # on any machine — a clean parity target; the codegen-parity suite runs the
    # compiled binary with no args too, so args() is [] on both sides.
    ("lang_example_sys", "sys.velo", EXAMPLES_DIR, [r"^0$"], [], 0),
    # subprocess: the `subprocess` module's `@native` rows (velo/subprocess.h)
    # run a shell that prints and exits 3; needs no libffi.
    ("lang_example_subprocess", "subprocess.velo", EXAMPLES_DIR, [r"^hi$"], [],
     3),
    # sort: the `sort` STANDARD-LIBRARY module (a stable generic merge sort in
    # pure velo). FFI-free, so NOT in NEEDS_FFI.
    ("lang_example_sort", "sort.velo", EXAMPLES_DIR, [r"^42$"], [], 42),
    # random: the `random` STANDARD-LIBRARY module (SplitMix64 in pure velo,
    # embedded in the binary). Reproducible from a fixed seed and FFI-free, so
    # it is NOT in NEEDS_FFI — it runs on every build config.
    ("lang_example_random", "random.velo", EXAMPLES_DIR, [r"^40$"], [], 40),
    # sql_parse_demo: the `sqlparse` STANDARD-LIBRARY module (a syntactic
    # SELECT/params parser in pure velo, no @extern/@macro — the gitea #39
    # `query_as` prerequisite; docs/backlog.md's "Dogfood finding, query_as").
    # FFI-free, so NOT in NEEDS_FFI. These patterns pin real ANSWERS, not just
    # exit 0 — codegen_parity_asan only proves VM==native, which the review
    # Blocker this fixed (a WHERE-clause scan silently swallowing a trailing
    # ORDER BY/LIMIT/GROUP BY) would have passed identically on both backends.
    # The last pattern is exactly that regression, kept in the demo so it
    # fails loudly here if it ever comes back.
    ("lang_example_sql_parse_demo", "sql_parse_demo.velo", EXAMPLES_DIR, [
        r"^  columns=\[id, nimi, sähköposti\] table=kayttajat params=1$",
        r"^  REJECTED at byte 0: expected keyword 'SELECT', found "
        r"'SELECTi'$",
        r"^  columns=\[id, n, x\] table=users params=2$",
        r"^  columns=\[\*\] table=t params=2$",
        r"^  REJECTED at byte 36: mixing '\?' and '\$N' placeholders in "
        r"one statement is not supported$",
        r"^  REJECTED at byte 16: unsupported SQL \(only a single "
        r"SELECT/FROM/WHERE statement is understood -- no JOIN/GROUP "
        r"BY/ORDER BY/LIMIT/etc\.\): found 'JOIN'$",
        r"^  REJECTED at byte 28: unsupported SQL \(only a single "
        r"SELECT/FROM/WHERE statement is understood -- no JOIN/GROUP "
        r"BY/ORDER BY/LIMIT/etc\.\): found 'ORDER'$",
    ], [], 0),
    # operators: ** // % bitwise, hex/binary/octal literals, bool-as-int.
    ("lang_example_operators", "operators.velo", EXAMPLES_DIR, [r"^1286$"], [], 6),
    # string methods (upper/find/replace/…) + indexing.
    ("lang_example_string_methods", "string_methods.velo", EXAMPLES_DIR,
     [r"^95$"], [], 95),
    # Python-gap showcases (gitea #1347): each new Python-style API in use at
    # least once, VM + native. text_report: the str methods, walrus, chains,
    # enumerate/reversed/zip, print(sep=, end=), str.format and `%`,
    # iter/next.
    ("lang_example_text_report", "text_report.velo", EXAMPLES_DIR, [
        r"^ 2 warn    DB \| slow query \(412 ms\)$",
        r"^ 3 error  NET \| connection reset$",
        r"^ 6 error AUTH \| bad token for user=alice$",
        r"^13 36 7$",
        r"^3$",
        r"^ERROR: Auth: bAd token for user=alice$",
        r'^\["ERROR:", "auth:", "bad token for user=alice"\]$',
        r"^user=alice$",
        r"^Alice Alice alice$",
        r"^module main$",
        r"^module util$",
        r"^net      003  \*    \*    \*  $",
        r"^301 200 $",
        r"^a-b-c$",
        r'^columns: \["module", "errors"\]$',
        r"^net=1 auth=1 $",
        r"^3 errors in 6 lines$",
        r"^error rate: 50%$",
    ], [], 0),
    # inventory: destructuring (swaps, nested, starred, a = b = 0), T | None,
    # d.get, sort(key=, reverse=), min/max(key=, default=), the list / dict /
    # set methods, ordering, divmod, bases, & | ^, for/while-else, assert.
    ("lang_example_inventory", "inventory.velo", EXAMPLES_DIR, [
        r'^\["nut", "bolt", "gear", "belt"\]$',
        r"^cheapest: nut$",
        r"^max of nothing: -1$",
        r"^True True$",
        r"^gear value: 100\.4$",
        r"^nut x300 missing$",
        r"^optionals: True True True$",
        r"^2 1 bolt 300 0$",
        r'^washer 50 0\.05 bolt \["nut", "gear", "belt"\]$',
        r"^8 0$",
        r"^8 left sold out not stocked$",
        r"^total units: 428 popped belt: 0$",
        r"^popitem: gear 8 2$",
        r"^\[1, 2, 3, 3, 4, 1, 2, 3, 3, 4\]$",
        r"^1 3 4$",
        r"^\[4, 3, 3, 2, 1, 4, 3, 3\]$",
        r"^True False 2$",
        r"^ordering: True True True$",
        r"^12 boxes \+ 13 \| sku 0xff 0o10 0b101$",
        r"^sku ff = 255$",
        r"^sku 0b101 = 5$",
        r"^bad sku: zz$",
        r"^True True False$",
        r"^no bulk lines$",
        r"^countdown done$",
    ], [], 0),
    # grade_book: input() to EOFError, int(s) against ValueError, round,
    # `with a, b:` over two files, print(file=). The codegen-parity suite
    # feeds the same stdin to its native side. Writes its two reports in a
    # throwaway cwd.
    ("lang_example_grade_book", "grade_book.velo", EXAMPLES_DIR, [
        r"^line 4: not a score: x$",
        r"^ann     87\.5  \(2 marks\)$",
        r"^bob     72\.0  \(1 marks\)$",
        r"^cid: 60\.0$",
        r"^2 failing$",
    ], [], 0, "ann 90\nbob 72\nann 85\nbob x\ncid 60\n", True),
    # mutable lists: xs[i]=v, append, negative index, aliasing.
    ("lang_example_mutable_lists", "mutable_lists.velo", EXAMPLES_DIR, [r"^171$"],
     [], 171),
    # in-place mutation of an INT-keyed dict: d[k]=v insert + d[k]+=v accumulate
    # (velo_cgdict_ii_set/_find), a histogram of 0..9 by n%3 -> 18+15-12 = 21.
    ("lang_example_dict_int_mutate", "dict_int_mutate.velo", EXAMPLES_DIR,
     [r"^21$"], [], 21),
    # benchmark algorithms (also exercised head-to-head in bench_lang_eval).
    ("lang_example_bubblesort", "bubblesort.velo", EXAMPLES_DIR, [r"^93$"], [], 93),
    ("lang_example_mandelbrot", "mandelbrot.velo", EXAMPLES_DIR, [r"^174$"], [], 174),
    ("lang_example_nqueens", "nqueens.velo", EXAMPLES_DIR, [r"^92$"], [], 92),
    ("lang_example_binary_trees", "binary_trees.velo", EXAMPLES_DIR, [r"^1023$"],
     [], 255),
    # multi-file: `from geometry import …` loads geometry.velo beside it. A
    # program with imports lives in its own subdir (examples/imports/) with the
    # module(s) it imports, so examples/ itself stays single-file standalones.
    # geometry exports one of EVERY shape (task, const, enum, struct + method,
    # generic) because this is the ONLY parity target that crosses a module
    # boundary: per-module mangling (#26) puts the module in each of those C
    # names, and a fixture of plain int tasks emits identical C whether the
    # mangling reaches them or not. An imported enum member was emitting two
    # different spellings with every test green.
    ("lang_example_imports", "imports.velo", EXAMPLES_DIR / "imports",
     [r"^5315$"], [], 195),
    # Two sibling modules each declaring `protocol Shape`: the C backend emits
    # one dynamic-dispatch helper per (protocol, method), and before #26 both
    # were `velo_dispatch_Shape_area` — a redefinition that failed to compile
    # while the VM ran (a review Blocker). The helpers now carry the module.
    # Compiled + diffed here so the collision cannot return silently.
    ("lang_example_imports_dispatch", "app.velo",
     EXAMPLES_DIR / "imports_dispatch", [r"^17$"], [], 17),
    # methods + dynamic dispatch (polymorphism) over two structs.
    ("lang_example_shapes", "shapes.velo", EXAMPLES_DIR, [r"^37$"], [], 37),
    # dotted module access: `import math` then `math.sqrt` / `math.pi` (#26).
    ("lang_example_dotted", "dotted.velo", EXAMPLES_DIR, [r"^11$"], [], 11),
    # dotted access to a module's STRUCT (ctor + type + method) and ENUM member.
    ("lang_example_imports_dotted", "app.velo",
     EXAMPLES_DIR / "imports_dotted", [r"^27$"], [], 27),
    # two modules' (int)->int functions passed as FIRST-CLASS VALUES across a
    # module boundary (#26 follow-up): `ops` and `more` both export `double`,
    # both used as values, so the thunk name MUST carry the module
    # (velo_cgthunk_ops___M___double vs velo_cgthunk_more___M___double) — an
    # unmangled thunk would be a C redefinition that fails to compile here.
    ("lang_example_imports_fnvalue", "app.velo",
     EXAMPLES_DIR / "imports_fnvalue", [r"^43$"], [], 43),
    # `import X as Y` aliasing (#26 follow-up): `geometry` reached as `geo`
    # (ctor, type, function, enum member). The alias is only the source
    # qualifier — the emitted C symbols still carry the REAL module name
    # (velo_user_geometry___M___scale), so aliasing does not change the ABI.
    ("lang_example_imports_alias", "app.velo",
     EXAMPLES_DIR / "imports_alias", [r"^20$"], [], 20),
    # `from X import y as z` flat NAME aliasing (#26 follow-up): renames an
    # imported name to a LOCAL name, letting geometry's `Point` coexist with a
    # local `Point`. The alias is only a local spelling — the emitted C carries
    # the real name (velo_user_geometry___M___scale), never the alias.
    ("lang_example_imports_name_alias", "app.velo",
     EXAMPLES_DIR / "imports_name_alias", [r"^26$"], [], 26),
    # a generic struct at two modules' same-named type arguments (#26 follow-up):
    # Box[cartesian.Point] + Box[polar.Point]. The generic-instantiation SUFFIX
    # is module-qualified (Box___G___cartesian___M___Point vs ___G___polar___M___
    # Point), so the two specializations are distinct C structs — a module-blind
    # suffix emitted one Box___G___Point twice, a C redefinition that failed to
    # compile.
    ("lang_example_imports_generic_arg", "app.velo",
     EXAMPLES_DIR / "imports_generic_arg", [r"^30$"], [], 30),
    # the WITH-METHODS twin of imports_generic_arg (#26 follow-up): a methodful
    # generic Box[T] at Box[cartesian.Point] + Box[polar.Point]. A methodful
    # generic is monomorphized by the FRONT END (its body cloned per
    # instantiation), so the clone's `inner: T` / `held(self) -> T` must
    # re-resolve the CROSS-MODULE arg — the monomorphizer attaches the module
    # qualifier, and the specialized clone names are module-qualified so the two
    # do not collide. Compiled + diffed here, so the round-trip and the
    # collision cannot regress silently. Before the fix the VM reported
    # "unknown type 'Point'" (single arg) / "specialized name already taken"
    # (two modules), and the C backend the same.
    ("lang_example_imports_generic_method", "app.velo",
     EXAMPLES_DIR / "imports_generic_method", [r"^33$"], [], 33),
    # dotted PROTOCOL and SUM types (#26 follow-up): `d: shapes.Drawable`
    # (dispatch off the protocol decl) and `s: shapes.Shape` (a dotted sum, its
    # variants flat-imported for the match). Resolution is module-aware; the
    # backends emit off the decl.
    ("lang_example_imports_protocol_sum", "app.velo",
     EXAMPLES_DIR / "imports_protocol_sum", [r"^34$"], [], 34),
    # a dotted sum matched with DOTTED struct PATTERNS (#26 follow-up):
    # `case shapes.Square(side):` — the variant structs need not be flat-imported.
    # The pattern's module rides in the AST; the codegen gate + emitter share one
    # resolver (else the emitter would segfault on a NULL the gate accepted).
    ("lang_example_imports_sum_pattern", "app.velo",
     EXAMPLES_DIR / "imports_sum_pattern", [r"^16$"], [], 16),
    # REACHABILITY PRUNING (gitea #166, DEC-LOAD-1): one reached declaration
    # per edge kind the walk has to follow — a plain call, a dotted module
    # member, a `spawn` target, a `defer` body, a `match`-arm body, the LIVE
    # arm of a `@if`, a generic instantiation, an error struct riding a
    # `! E` union, a struct's `__str__`, `@derive`d methods, a protocol
    # implementation reached only through dispatch, a sum type's variants,
    # and a module `const`. This row is here rather than only in the diag
    # table because a LANG_TEST_CASES row is ALSO a codegen-parity target:
    # an edge the walk misses drops a declaration the emitted C still calls,
    # which the parity compile catches as an undefined symbol, and a
    # MIS-resolved one shows up as a value divergence against the VM.
    # prune_lib.velo's never-reached twins are the other half, asserted by
    # the diag table's prune_drops_unreached_declarations row.
    # gitea #1126: `json.encode` of a 20k-row document (about 950 KB) under
    # the 2 GiB harness cap, on the VM here and natively in the codegen-parity
    # run: text grown through a struct field's `+` passed the cap at this size.
    ("lang_json_encode_big", "json_encode_big.velo", SCRIPT_DIR,
     [r"^957804$", r'^\{"title":"big","rows":\[\{"id":0,"name":"r$',
      r'^9,"name":"row-19999","tags":\["a","b"\]\}\]\}$', r"^0$"], [], 0),
    # gitea #56: `html.render` of a 20k-row table (about 900 KB) under the
    # 2 GiB harness cap, VM here and native in the codegen-parity run: a page
    # grown through a struct field's `+` passed the cap at 5000 rows.
    ("lang_html_render_big", "html_render_big.velo", SCRIPT_DIR,
     [r"^917810$", r'^<table><tbody><tr id="r0"><td>row &lt;0&$',
      r"^ &lt;19999&gt;</td></tr></tbody></table>$", r"^0$"], [], 0),
    # gitea #56 P1: `html.parse` of that table (about 1.1 MB, an escaped
    # reference in every row) and the render of what it parsed, under the
    # same cap on both backends; the two renders are the same length.
    ("lang_html_parse_big", "html_parse_big.velo", SCRIPT_DIR,
     [r"^1117810$", r"^1$", r"^1117810$",
      r'^<table><tbody><tr id="r0"><td>row &lt;0&$',
      r"^&gt; &amp;amp;</td></tr></tbody></table>$", r"^0$"], [], 0),
    # gitea #297 X0: `xml.parse` of a 1 MB catalog (references, a
    # namespaced element, CDATA, comments) under the 2 GiB harness cap, VM
    # here and native in the codegen-parity run.
    # gitea #1929: a 25-byte regex whose nested counted bounds multiply to
    # 10^9 instructions is refused at compile, at the bound's `{`, before it
    # is expanded: under the 2 GiB harness cap, which the uncapped compile
    # grows past.
    ("lang_regex_compile_bomb", "regex_compile_bomb.velo", SCRIPT_DIR,
     [r"^pattern too large at 10$", r"^pattern too large at 9$",
      r"^pattern too large at 21$", r"^pattern too large at 22$",
      r"^pattern too large at 13$"],
     [r"compiled"], 0),
    ("lang_xml_parse_big", "xml_parse_big.velo", SCRIPT_DIR,
     [r"^1091224$", r"^25001$", r"^368341$", r"^4999$"], [], 0),
    # The large hostile documents of docs/xml-design.md section 5 (50 000
    # attributes and a duplicate, crowds of 65 536 shrinking by quarters to
    # 64 then 10 000 siblings of 17 attributes, 10 000 prefixes used 50 000 times, tokens past 16 MiB):
    # each read or refused in linear time on both backends.
    ("lang_xml_hostile_big", "xml_hostile_big.velo", SCRIPT_DIR,
     [r"^attrs: ok 50000 0$",
      r"^attrs_dup: err 727783 duplicate attribute 'a49999'$",
      r"^crowd: ok 0 10006$",
      r"^prefixes: ok 10000 50000$",
      r"^value: err 6 token longer than 16 MiB$",
      r"^text: err 3 token longer than 16 MiB$"], [], 0),
    # gitea #297 X1, the ECB acceptance: the euro reference rates
    # (checked-in copies of eurofxref-daily.xml and eurofxref-hist-90d.xml,
    # never the network) on stdin, read through xml.get / get_all / get_str
    # / get_float / get_int, VM here and native in the codegen-parity run.
    ("lang_xml_ecb_daily", "xml_ecb.velo", SCRIPT_DIR,
     [r"^Reference rates$",
      r"^European Central Bank$",
      r"^2026-12-02 29$",
      r"^USD 1\.0856$",
      r"^JPY 175\.17$",
      r"^CZK 24\.337$",
      r"^DKK 7\.4734$",
      r"^GBP 0\.83385$",
      r"^HUF 368\.83$",
      r"^PLN 4\.4228$",
      r"^RON 5\.3379$",
      r"^SEK 11\.228$",
      r"^CHF 0\.9223$",
      r"^ISK 137$",
      r"^NOK 10\.684$",
      r"^TRY 55\.2163$",
      r"^AUD 1\.6386$",
      r"^BRL 6\.0715$",
      r"^CAD 1\.5477$",
      r"^CNY 7\.2306$",
      r"^HKD 8\.5072$",
      r"^IDR 19988\.12$",
      r"^ILS 3\.5439$",
      r"^INR 100\.949$",
      r"^KRW 1441\.01$",
      r"^MXN 21\.2887$",
      r"^MYR 4\.5194$",
      r"^NZD 2\.0022$",
      r"^PHP 69\.466$",
      r"^SGD 1\.4055$",
      r"^THB 36\.97$",
      r"^ZAR 18\.9029$",
      r"^175\.17$",
      r"^no element Cube at Cube/Cube/Cube\[99\]$",
      r"^expected int, got '1\.0856' at Cube/Cube/Cube\[0\]/@rate$"],
     [], 0, _ECB_DAILY),
    ("lang_xml_ecb_90d", "xml_ecb.velo", SCRIPT_DIR,
     [r"^Reference rates$", r"^2026-12-02 29$", r"^2026-10-15 29$",
      r"^2026-09-04 29$", r"^USD 1\.0856$", r"^ZAR 18\.9029$",
      r"^no element Cube at Cube/Cube/Cube\[99\]$"], [], 0, _ECB_90D),
    # gitea #297 X3: a 320 KB catalog written to a file and read back from
    # the `File` 64 KiB at a time through `xml.feed_reader` (every boundary
    # lands inside a token), the events summed; VM here and native in the
    # codegen-parity run.
    ("lang_xml_stream_file", "xml_stream.velo", SCRIPT_DIR,
     [r"^320537 5 True$", r"^7501 7501 1124250 624250$",
      r"^1500 1500 27000$"], [], 0, None, True),
    ("lang_prune_reachability_edges", "prune_edges.velo", SCRIPT_DIR,
     [r"^D4$", r"^ReachedDerived\(1, 2\)$", r"^True$", r"^1$", r"^77$"],
     [], 77),
    # gitea #441: an enum with a string form renders by it nested in a printed
    # container, and a module's `@derive[name]` task survives reachability
    # pruning although nothing spells its minted name (the codegen-parity
    # compile of this row catches the dropped task as an undefined symbol; the
    # absolute text is checked here, from the VM).
    ("lang_enum_str_container_cross_module", "enum_str_container_app.velo",
     SCRIPT_DIR, [r"^\[SOUTH\]$", r"^\{green!: NORTH\}$"], [], 0),
    # gitea #946: a module const of enum type reads from an importer, dotted
    # and `from`-imported, on both backends (the const's value names an enum
    # only its own module can see).
    ("lang_enum_const_cross_module", "enum_const_app.velo", SCRIPT_DIR,
     [r"^5 5$", r"^1$"], [], 0),
    # gitea #945: `lib.Mode.of(n)` across a module boundary, plain (fallible)
    # and `@flags` (both fallible), on both backends.
    # gitea #1277: a struct's `@staticmethod` called across a module, dotted
    # and from-imported; a private struct's stays private.
    ("lang_staticmethod_cross_module", "static_app.velo", SCRIPT_DIR,
     [r"^20 30$"], [], 0),
    ("lang_staticmethod_private_struct", "static_private_app.velo", SCRIPT_DIR,
     [r"'_Hidden' is private to its module"], [], 1),
    # gitea #2123: a `_` struct field is private to its struct's module. What
    # another module may still do (methods, a keyword constructor leaving it
    # at its default, `_` in a pattern, the module's own generic, the @derive
    # doors, the standard library reaching its own), then one row per refusal.
    ("lang_private_field_doors", "privfield_app.velo", SCRIPT_DIR,
     [r"^11 3$", r"^4$", r"^a 3$", r"^5 5$", r"^Rec\(1, 5\) True$",
      r'^\{"n":7,"r":\{"a":1,"_x":5\}\}$',
      r"^True Holder\(7, Rec\(1, 5\)\)$", r"^a[/\\\\]b$", r"^in the world$"],
     [], 0),
    ("lang_private_field_read", "privfield_read.velo", SCRIPT_DIR,
     [r"field '_x' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_write", "privfield_write.velo", SCRIPT_DIR,
     [r"field '_x' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_kwctor", "privfield_kwctor.velo", SCRIPT_DIR,
     [r"field '_x' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_posctor", "privfield_posctor.velo", SCRIPT_DIR,
     [r"cannot construct Box positionally here: its field '_x'"],
     [r"runtime error"], 1),
    ("lang_private_field_pattern", "privfield_pattern.velo", SCRIPT_DIR,
     [r"field '_x' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_fncall", "privfield_fncall.velo", SCRIPT_DIR,
     [r"field '_f' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_index", "privfield_index.velo", SCRIPT_DIR,
     [r"field '_x' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_metafield", "privfield_metafield.velo", SCRIPT_DIR,
     [r"field '_x' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_generic", "privfield_generic.velo", SCRIPT_DIR,
     [r"field '_x' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_fake_sim", "privfield_fake_sim.velo", SCRIPT_DIR,
     [r"field '_id' of Session is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_field_fake_os", "privfield_pkg/os.velo", SCRIPT_DIR,
     [r"cannot construct Path positionally here: its field '_raw'"],
     [r"runtime error"], 1),
    # gitea #2186: a `_` method is private to its type's module, as a field
    # is. What another module may still do, then one row per refusal.
    ("lang_private_method_doors", "privmeth_app.velo", SCRIPT_DIR,
     [r"^5 Box 4$", r"^9 9$"], [], 0),
    ("lang_private_method_call", "privmeth_call.velo", SCRIPT_DIR,
     [r"method '_hidden' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_method_property", "privmeth_property.velo", SCRIPT_DIR,
     [r"method '_prop' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_method_static", "privmeth_static.velo", SCRIPT_DIR,
     [r"method '_mk' of Box is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_method_generic", "privmeth_generic.velo", SCRIPT_DIR,
     [r"method '_peek' of Pair is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_method_enum", "privmeth_enum.velo", SCRIPT_DIR,
     [r"method '_tag' of Mode is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_method_slot", "privmeth_slot.velo", SCRIPT_DIR,
     [r"method '_pp' of Slot is private to its module"],
     [r"runtime error"], 1),
    ("lang_private_method_proto_bypass", "privmeth_proto_bypass.velo",
     SCRIPT_DIR, [r"cannot assign Box to 'p' of type Peek"],
     [r"runtime error"], 1),
    ("lang_private_method_proto_param", "privmeth_proto_param.velo",
     SCRIPT_DIR, [r"argument 'p' of 'via' expects Peek, got Box"],
     [r"runtime error"], 1),
    ("lang_enum_of_cross_module", "enum_of_app.velo", SCRIPT_DIR,
     [r"^3211 3$", r"^3214$"], [], 0),
    # PRIVATE declarations (#27): a module's `_scale` (leading '_') is reachable
    # only within the module — importers reach only the public `boost` wrapper.
    # In the generated C the private task is emitted `static` (internal linkage),
    # so this also proves the static'd symbol still links.
    ("lang_example_imports_private", "app.velo",
     EXAMPLES_DIR / "imports_private", [r"^20$"], [], 20),
    # dicts (maps): literals, get/set, insert/update, len.
    ("lang_example_dicts", "dicts.velo", EXAMPLES_DIR, [r"^19$"], [], 19),
    # sets: literals (dedup), set()/add/contains/len.
    ("lang_example_sets", "sets.velo", EXAMPLES_DIR, [r"^14$"], [], 14),
    # enums: named int constants, a distinct type, compared with ==.
    ("lang_example_enums", "enums.velo", EXAMPLES_DIR, [r"^2$"], [], 2),
    # @sizeof: compile-time storage sizes (scalars, an enum, a padded record,
    # a variable) plus a @compile_assert over one. The number is folded in the
    # front end, so this run also says the VM carries the same one the C does.
    ("lang_example_sizeof", "sizeof.velo", EXAMPLES_DIR, [r"^45$"], [], 45),
    # @align: a cache-line-aligned record whose instances the arena hands out
    # on the boundary — including the deep copy made when one crosses a task
    # boundary. The size @sizeof reports is padded to the alignment, as in C.
    ("lang_example_align", "align.velo", EXAMPLES_DIR, [r"^78$"], [], 78),
    # Array[T]: unboxed numeric storage (gitea #49 T3). The lines pin the
    # properties the type exists for, each as an EXACT value rather than
    # a shape: the smoothed sum (F32 storage round-tripping through a helper
    # that takes and returns a block), the F16-vs-BF16 quantization gap (2 —
    # the two formats round 1.1 to DIFFERENT values, which is what proves the
    # storage format does the rounding), and the I16 wrap of 40000. The 3.5 is
    # DEC-49-WIDEN: a FIXED `Array[F32, 4]` passed to a helper declared over
    # the dynamic `Array[F32]`, which was a type error before the ruling — so
    # this row is also the corpus's proof that the widening reaches a running
    # program on both backends, not only the checker.
    #
    # 23.875000029802322, not 23.875 (gitea #124): str()/print() now renders a
    # float's SHORTEST ROUND-TRIP decimal instead of a fixed 6-significant-
    # digit `%g`, and the true double here — an F32-stored moving average
    # summed in double precision — was NEVER exactly 23.875; the old renderer
    # was silently rounding away a real ~3e-8 F32 residue. This is the honest
    # cost of the fix landing on an existing example, not a new defect.
    (
        "lang_example_array",
        "array.velo",
        EXAMPLES_DIR,
        [r"^23\.875000029802322$", r"^2$", r"^-25536$", r"^-1$", r"^3\.5$"],
        [],
        18,
    ),
    # @priority: the band decides which of two ready children runs first —
    # `bulk` is spawned FIRST and prints LAST. ONE ordered pattern, deliberately:
    # missing_patterns() searches each pattern independently, so three separate
    # anchors would pass on either order and pin nothing. A review measured that
    # — with both backends made band-blind, a three-pattern row stayed green.
    # @derive[str]: a str enum renders each member's declared text, while its
    # VALUE stays the ordinal. The strings are the assertion — with the
    # declared literal ignored, these would be DEBUG/WARN/ERROR.
    ("lang_example_str_enum", "str_enum.velo", EXAMPLES_DIR,
     [r"^debug\nwarning\nerror!\n3$"], [], 3),
    # The `path` module: lexical paths. ONE ordered pattern, anchored on the
    # lines whose ORDER carries meaning — several operations produce short
    # strings another could also produce, so independent patterns would pass
    # with the operations shuffled. The result (3, the part count) is stdout,
    # like every other example row; the process still exits 0.
    # The `path` module. ONE ordered pattern (independent ones would pass
    # with the operations shuffled), and SEPARATOR-AGNOSTIC: this suite runs
    # against the Windows binary too, where every one of these lines uses a
    # backslash — which is the whole point of the example.
    ("lang_example_paths", "paths.velo", EXAMPLES_DIR,
     [r"same\?   True\nabs win [/\\\\]etc[/\\\\]hosts\nis_abs  True False\nas \.json data[/\\\\]reports[/\\\\]q3\.json\nno ext   data[/\\\\]reports[/\\\\]q3\ndotfile  \.bashrc \[\]\ndotdot   a[/\\\\]\.\.[/\\\\]b\nempty    \. \.\n3"],
     [], 3),
    # The `bits` module's C-backed natives. ONE ordered pattern rather than a
    # list of independent ones: missing_patterns() searches each separately, so
    # separate rows would pass with the operations in any order — and several
    # of these are one-line results that could be produced by the wrong op.
    ("lang_example_bits", "bits.velo", EXAMPLES_DIR,
     [r"^popcount 255 = 8\npopcount -1  = 64\nclz 1        = 63\n"
      r"ctz 1024     = 10\nffs 1024     = 11\nffs 0        = 0\n"
      r"parity 7     = 1\n"], [], 8),
    # The `term` module alone. Not a terminal here, so the same program writes
    # plain text and no progress line (docs/tui-design.md).
    ("lang_example_term_progress", "term_progress.velo", EXAMPLES_DIR,
     [r"^ready to copy 40 files\ndone \(0 skipped\)\n"], [], 0),
    # The `tui` example off a terminal: its first frame, drawn from a fixed
    # sample on a test screen, the whole screen in one ordered pattern.
    # codegen_parity_asan runs the same program natively and compares.
    ("lang_example_tui_top", "tui_top.velo", EXAMPLES_DIR,
     [r"^ vtop  up 1:02:05  tasks 5  schedulers 2\n"
      r" Tasks │ Schedulers\n"
      r"╭job 0─{19}╮ ╭job 1─{19}╮ ╭job 2─{19}╮\n"
      r"│ {11}0% {11}│ │ {10}40% {11}│ │ {10}100% {10}│\n"
      r"╰─{24}╯ ╰─{24}╯ ╰─{24}╯\n"
      r"┌ Tasks ─{71}┐\n"
      r"│ {4}TID TYPE STATE  PRIO {40}CPU\(ms\)   OVR█│\n"
      r"│ {6}1 V {4}run {4}no {45}1520 {5}2█│\n"
      r"│ {6}2 v {4}sleep  hi {47}12 {5}0█│\n"
      r"│> {5}3 v {4}run {4}no {46}873 {5}0█│\n"
      r"│ {6}4 v {4}io {5}lo {48}4 {5}0█│\n"
      r"│ {6}5 U {4}stop   df {48}0 {5}0█│\n"
      r"│ {77}█│\n"
      r"│ {77}█│\n"
      r"└─{78}┘\n"
      r" q quit  ↑↓ select  Tab switch\n"], [], 0),
    # ONE ordered regex over the WHOLE 8-band ladder — the ABSOLUTE pin the
    # differential codegen case cannot be: with both backends made
    # band-blind they print the reverse ladder, still agree, and main still
    # returns its sum (measured, twice now — the 3-band form of this row
    # was born from the same plant).
    ("lang_example_priority", "priority.velo", EXAMPLES_DIR,
     [r"^first\nurgent\nrush\nsteady\nusual\nbulk\nidle\n"
      r"d1\ns1\ns2\nd2\n13$"], [], 13),
    # The DEFERRED gate's ABSOLUTE pin — ONE ordered regex, because the
    # differential codegen case shares one C core across both backends: a
    # neutered gate inverts the order IDENTICALLY on both sides and the
    # diff still agrees (measured — the third instance of this lesson, and
    # the second in the same feature family as the row above).
    ("lang_example_deferred_gate", "deferred_gate.velo", EXAMPLES_DIR,
     [r"^closed\nreopening\ndeferred ran\n6\nTrue$"], [], 0),
    # The escape-join's ABSOLUTE pin (same reasoning as the two rows
    # above): the differential escape cases cannot see a BOTH-backends
    # join regression — only this ordered regex can.
    ("lang_example_escape_join", "escape_join.velo", EXAMPLES_DIR,
     [r"^sibling done\n7$"], [], 7),
    # nested generics: List[Point], List[List[int]], Dict[str, List[int]].
    ("lang_example_nested_generics", "nested_generics.velo", EXAMPLES_DIR,
     [r"^42$"], [], 42),
    # channels: producers send, a consumer recv-blocks and sums (1+2+3=6).
    ("lang_example_channels", "channels.velo", EXAMPLES_DIR, [r"^6$"], [], 6),
    # EAGER-DEFAULT-MODULE: an omitted parameter DEFAULT is the CALLEE's
    # expression and must resolve in the CALLEE's module. The fixture's lib and
    # app declare same-named base()/tag() twins, so a default lowered in the
    # caller's module answers 99/APP where the VM answers 7/LIB. ABSOLUTE
    # values with the wrong ones FORBIDDEN, because both spellings run clean:
    # this was never a compile error, only a silent backend divergence (the C
    # backend printed 99 at HEAD before 2026-08-23 while the VM printed 7).
    # The codegen-parity leg is the half that matters — it compiles and RUNS
    # the emitted C and diffs it against the VM, which is the only thing that
    # can see a divergence where both sides exit 0.
    # gitea #737: a foreign generic at a main-module refinement over a
    # main-module struct (the refinement's BASE resolves in its own module),
    # and a dotted `lib.GoodQ` annotation over the lib's struct. gitea #749:
    # the struct-refinement `case Good as g` / dotted `case lib.GoodQ as g`
    # lower natively -- ABSOLUTE values, the two live hits (55, 8) and the two
    # None misses (-1, -2); parity runs the same program through the emitter.
    # gitea #750: the lib's generic struct Box at Good keeps the refinement.
    ("lang_refine_generic_mod", "refine_generic_mod_app.velo", SCRIPT_DIR,
     [r"^1\n55\n8\n-1\n-2$"], [], 0),
    # gitea #80: two modules declaring the same struct and enum names, and a
    # struct named like the other module's task, are not refused where no
    # module sees both; each bare name resolves in its own module on both
    # backends (TYPE-COMPLETE: const, enum, struct+method, generic, task).
    ("lang_modscope_same_names", "modscope_app.velo", SCRIPT_DIR,
     [r"^4\n7\n15\n2\n300\n9\n1\n20\n2\n100$"], [], 0),
    # gitea #1430 packages: `import pkgdemo.geo` binds the whole path, the
    # package's modules import each other absolutely, and `as`, `from` and
    # `from <package> import <module>` bind as in Python (TYPE-COMPLETE: a
    # task, a struct and method, an enum double dot, a sum match on dotted
    # variants, generics, dotted annotations, three segments).
    ("lang_pkgdemo", "pkgdemo_app.velo", SCRIPT_DIR,
     [r"^7\n24\n2\n5\n9\n3\n2\n4\n6\n10\n3\n11\n30\n1$"], [], 0),
    # Two modules named `util` in two packages, with the same names inside:
    # distinct on both backends (parity: distinct C symbols, ___P___).
    ("lang_pkgdemo_twins", "pkgdemo_twins_app.velo", SCRIPT_DIR,
     [r"^4\n6\n10\n100$"], [], 0),
    # A package module beside a flat module its path spells with `_`
    # (`pkgdemo.geo` / `pkgdemo_geo`), each declaring `Point`.
    ("lang_pkgdemo_mixed", "pkgdemo_mixed_app.velo", SCRIPT_DIR,
     [r"^6$"], [], 0),
    # ...a local named like the package head is refused at the qualified use,
    # and a one-word alias equal to another package import's head clashes.
    ("lang_pkgdemo_local_head", "pkgdemo_shadow_app.velo", SCRIPT_DIR,
     [r"pkgdemo_shadow_app\.velo:10:\d+: error: the local 'pkgdemo' hides "
      r"the package qualifier 'pkgdemo\.util'"], [], 1),
    ("lang_pkgdemo_alias_head", "pkgdemo_alias_app.velo", SCRIPT_DIR,
     [r"pkgdemo_alias_app\.velo:7:1: error: the module qualifier 'pkgdemo' "
      r"is bound to two different modules"], [], 1),
    # ...but a module that SEES both is refused: a flat import beside its own
    # struct, two flat imports into a third module, and an import ALIAS
    # sharing the local name of its own task.
    # gitea #977: reported in the module that sees both, at the import that
    # brings the task in (never in the task's own, innocent module).
    ("lang_modscope_clash_seen", "modscope_clash_app.velo", SCRIPT_DIR,
     [r"modscope_clash_app\.velo:\d+:\d+: error: 'Foo' names both a struct "
      r"and a task here"], [r"modscope_lib\.velo"], 1),
    ("lang_modscope_clash_third", "modscope_third_app.velo", SCRIPT_DIR,
     [r"modscope_third_app\.velo:\d+:\d+: error: 'Foo' names both a struct "
      r"and a task here"], [r"modscope_lib\.velo"], 1),
    # A NON-main seeing module is the one named (an import's name item
    # carries no module of its own, so the IMPORT node is blamed), and a
    # wildcard does not take the blame for an alias of the same task.
    ("lang_modscope_clash_mid", "modscope_mid_app.velo", SCRIPT_DIR,
     [r"modscope_mid\.velo:\d+:\d+: error: 'Foo' names both a struct and a "
      r"task here"], [r"modscope_mid_app\.velo", r"modscope_lib\.velo"], 1),
    ("lang_modscope_clash_wild_alias", "modscope_wild_alias_app.velo",
     SCRIPT_DIR,
     [r"modscope_wild_alias_app\.velo:6:\d+: error: 'Bar' names both a "
      r"struct and a task here"], [], 1),
    ("lang_modscope_clash_alias", "modscope_alias_app.velo", SCRIPT_DIR,
     [r"modscope_alias_app\.velo:\d+:\d+: error: 'Bar' is already declared "
      r"as a struct; a task cannot share its name"], [], 1),
    # A bare name that is a struct only in a module reached dotted is not in
    # scope as a const-generic value argument: unbound, not "a type".
    ("lang_modscope_valparam_unbound", "modscope_valparam_app.velo",
     SCRIPT_DIR, [r"unbound name 'Foo'"], [r"is a type"], 1),
    # The frozen door reads the CALLING module's struct for `Cell(ys)`: the
    # importer's own int-holding Cell let the lib's mutation through.
    ("lang_modscope_frozen_door", "modscope_frozen_app.velo", SCRIPT_DIR,
     [r"modscope_frozen_lib\.velo:\d+:\d+: error: cannot mutate a member of "
      r"'c': it holds immutable parameter 'ys'"], [], 1),
    # ...through an import alias of the constructor too,
    ("lang_modscope_frozen_alias", "modscope_frozen_alias_app.velo",
     SCRIPT_DIR,
     [r"modscope_frozen_alias_app\.velo:\d+:\d+: error: cannot mutate a "
      r"member of 'c': it holds immutable parameter 'ys'"], [], 1),
    # gitea #976: a DOTTED constructor (`lib.Cell(ys)`, `A.Cell(ys)` under
    # `import ... as A`) holds its arguments as a bare one does; the control
    # row mutates a `mut` parameter and a fresh list through one.
    ("lang_modscope_frozen_dotted", "modscope_dotted_app.velo", SCRIPT_DIR,
     [r"modscope_dotted_app\.velo:\d+:\d+: error: cannot mutate a member of "
      r"'c': it holds immutable parameter 'ys'"], [], 1),
    ("lang_modscope_frozen_dotted_as", "modscope_dotted_as_app.velo",
     SCRIPT_DIR,
     [r"modscope_dotted_as_app\.velo:\d+:\d+: error: cannot mutate a member "
      r"of 'c': it holds immutable parameter 'ys'"], [], 1),
    ("lang_modscope_frozen_dotted_mut", "modscope_dotted_mut_app.velo",
     SCRIPT_DIR,
     [r"modscope_dotted_mut_app\.velo:\d+:\d+: error: cannot pass argument 1 "
      r"to `mut` parameter 'c'"], [], 1),
    ("lang_modscope_frozen_dotted_ok", "modscope_dotted_ok_app.velo",
     SCRIPT_DIR, [r"^3\n2\n3$"], [], 0),
    # ...and the share walk reads a SUM's variant in the sum's own module.
    ("lang_modscope_frozen_sum", "modscope_fsum_app.velo", SCRIPT_DIR,
     [r"modscope_fsum_lib\.velo:\d+:\d+: error: cannot store 'ys' into 'row'"],
     [], 1),
    # gitea #80 part 3: a methodful generic from one module at type arguments
    # from the app and from a module the generic's module never imports
    # (struct, enum, nested List, two modules' Point; dotted, `import as`,
    # `from import as`). lang_modscope_same_names covers a one-method foreign
    # Bag at an app type; this adds third-module types, T in method bodies,
    # and the import spellings.
    ("lang_xgen_foreign_args", "xgen_app.velo", SCRIPT_DIR,
     [r"^16\n7\n3007\n2$"], [], 0),
    ("lang_default_mod_scope", "default_mod_app.velo", SCRIPT_DIR,
     [r"^7$", r"^LIB$"], [r"^99$", r"^APP$"], 0),
    # The GATE half, and a SEPARATE fixture because a decline masks a
    # divergence: every default in the row above has a twin, so that program
    # still lowers with the gate reverted and shows the emitter's wrong answer.
    # This one's default names a lib-only helper, so the caller-module gate
    # could not resolve it and refused to lower the program at all.
    ("lang_default_mod_gate", "default_mod_gate_app.velo", SCRIPT_DIR,
     [r"^5$"], [], 0),
    # a float channel round-trips raw 64-bit slots: 1.5 + 2.5 = 4.0 -> 4.
    ("lang_chan_float", "channels_float.velo", SCRIPT_DIR, [r"^4$"], [], 4),
    # a bool channel round-trips raw 64-bit slots: 2 of 3 sent are true -> 2.
    ("lang_chan_bool", "channels_bool.velo", SCRIPT_DIR, [r"^2$"], [], 2),
    # a BY-REFERENCE channel: the send snapshots into a transferable region the
    # receiver adopts, so a mutation after the send does not cross (6, not
    # 1006), and one sent-but-never-received value is reclaimed at teardown.
    # 1+2+3 + 4*5 -> 26.
    ("lang_chan_byref", "channels_byref.velo", SCRIPT_DIR, [r"^26$"], [], 26),
    # copy-on-write: a child's mutation of a passed list stays private (7).
    ("lang_example_copy_on_write", "copy_on_write.velo", EXAMPLES_DIR, [r"^7$"],
     [], 7),
    # a spawned task returns a list (copied out of the child on escape) -> 60.
    ("lang_example_task_result", "task_result.velo", EXAMPLES_DIR, [r"^60$"], [],
     60),
    # tuples: a fixed immutable sequence — iterate + index + len, plus a
    # heterogeneous shape with a STRUCT position destructured -> 76.
    ("lang_example_tuples", "tuples.velo", EXAMPLES_DIR, [r"^76$"], [], 76),
    # fallible tuple returns (gitea #254): `-> Tuple[...] ! E` — a sync `!`
    # propagation, a spawn/await crossing, and a tuple holding a STRUCT
    # crossing that same boundary (the shallow-copy gap this fix closes;
    # codegen_parity_asan is what actually catches it, see the file's own
    # header). 303 + 9 + 308 + 9 = 629, masked to 117 mod 256.
    ("lang_example_fallible_tuple", "fallible_tuple.velo", EXAMPLES_DIR,
     [r"^629$"], [], 117),
    # Out[T]: @extern params the C callee writes through — a POINTER out in the
    # middle of the list (strtol's endptr) and a SCALAR out (frexp's exp).
    # 0x42abc + 4 = 273088; base 16 so the argument AFTER the out discriminates.
    ("lang_example_extern_out", "extern_out.velo", EXAMPLES_DIR,
     [r"^273088$"], [], 192),
    # extern_view: read-only field views through an opaque handle (a bodied
    # starred-name @extern struct). localeconv()'s C-locale facts: "." then
    # two empty-string lengths, CHAR_MAX int_frac_digits, and frac_digits
    # (127) as the result echo. The VM reads modelled offsets, the C backend
    # real members — this row's parity run IS the layout check.
    ("lang_example_extern_view", "extern_view.velo", EXAMPLES_DIR,
     [r"^\.$", r"^0$", r"^127$"], [], 127),
    # GIR6: an @extern HANDLE crosses a SPAWN boundary as the shared
    # pointer — GI 7a's prerequisite widening (byref_copy_kind's handle
    # arm + struct_crosses_boundary_ok's extern admission), pinned here
    # without GLib so a box with no glib-dev still carries it. The child
    # reads a str and an i8 field through the handle the parent passed
    # (1 + CHAR_MAX = 128) and the parent reads the tail field through
    # the SAME pointer after the join (127) — a copied or absent handle
    # produces neither. The live GLib twin is gi_emit_ticks (the
    # GMainLoop handle the pump calls g_main_loop_quit through).
    ("lang_extern_view_spawn", "extern_view_spawn.velo", SCRIPT_DIR,
     [r"^128$", r"^127$"], [], 0),
    # gitea #716 sweep, REGRESSION COVERAGE (these shapes were already
    # correct; the fix's pins are the two lang_extern_*chan* diag rows):
    # cell-kinded channel elements -- a sum, a protocol and a tuple
    # carrying an @extern handle -- through send / recv, a select over a
    # child that received one, and ask / request recv / reply. A
    # LANG_TEST_CASES row, so the Debug VM's kind walker checks every
    # mover's width AND the codegen-parity run holds native to the same
    # three lines.
    ("lang_chan_cell_elem_movers", "chan_cell_elem_movers.velo", SCRIPT_DIR,
     [r"^507 7 300$", r"^64 4 20$", r"^32 11 61$"], [], 0),
    # GIR6, the twin of lang_extern_view_spawn: a handle crosses a SPAWN
    # boundary AND (gitea #720) a CHANNEL ELEMENT, natively. This row used
    # to pin the DECLINE (the channel gate asked struct_decl_boundary_copyable,
    # which refused every @extern struct; lifting it alone made the emitter
    # segfault -- the gate/emitter drift class); the gate, the E7 cell and the
    # envelope build now share the handle by value, so the row RUNS (a
    # LANG_TEST_CASES row, hence also held to the VM by codegen-parity).
    # 1 + 1 = 2.
    ("lang_extern_view_chan_elem", "extern_view_chan_elem.velo", SCRIPT_DIR,
     [r"^2$"], [], 0),
    # gitea #720: bare / List / struct-field handles and ask+reply, native.
    ("lang_extern_handle_chan_native", "extern_handle_chan_native.velo",
     SCRIPT_DIR, [r"^1 21 71$", r"^2$", r"^252$"], [], 0),
    # gitea #732: `for x in ch` over a channel of handles / of handle-holding
    # structs, and a `select` capture of a handle / of a struct holding one,
    # natively -- absolute 3 (3 handles), 63 (11 + 21 + 31), 1, 51.
    ("lang_extern_handle_chan_forin_select",
     "extern_handle_chan_forin_select.velo", SCRIPT_DIR,
     [r"^3$", r"^63$", r"^1$", r"^51$"], [], 0),
    # gitea #732: the VM mover row (lang_extern_handle_chan_movers, in the
    # diag table above) as a codegen-parity row too: its `for x in ch`, its
    # select over a child result and its ask/reply all lower now.
    ("lang_extern_handle_chan_movers_native", "extern_handle_chan_movers.velo",
     SCRIPT_DIR, [r"^3$", r"^4$", r"^1$", r"^2$"], [], 0),
    # gitea #739: a struct HOLDING a handle prints `#Holder` (no over-refusal
    # of the container-of-handle rule); the refusals are typecheck rows.
    ("lang_print_handle_container", "print_handle_container.velo",
     SCRIPT_DIR, [r"^#Holder$", r"^\[1, 2, 3\]$"], [], 0),
    # gitea #72 S5: a CELL-kinded value at the native-call ABI (a sum / a
    # protocol local appended: the argument's view is its cell,
    # DEC-72-S5-1), a Dict[str, Shape]'s values() listed through the cell
    # column, and a List[Shape] deep-copied into a spawned child and back as
    # its result (the cell crossing, DEC-72-S5-3). The Debug VM's lane checks
    # every narrow; the codegen-parity run holds native to the same lines.
    ("lang_native_cell_args", "native_cell_args.velo", SCRIPT_DIR,
     [r"^19 2$", r"^dog7 1$", r"^19$", r"^20 3 2$"], [], 0),
    # extern_bool: bool at the boundary — the int-width C boolean with
    # != 0 normalization at the call expression. isalpha(65) is 1024 in
    # glibc, so the direct `== True` line is the normalization's teeth.
    ("lang_example_extern_bool", "extern_bool.velo", EXAMPLES_DIR,
     [r"^True$", r"^False$"], [], 1),
    # sqlite3: the `sqlite3` STANDARD-LIBRARY module over the optional system
    # library. In NEEDS_SQLITE3 (and NEEDS_FFI — the VM dlopens it): create a
    # table, insert three bound rows, read count(*)*1000 + sum(a) -> 3060.
    ("lang_example_sqlite3", "sqlite3.velo", EXAMPLES_DIR, [r"^3060$"], [], 244),
    # cuda_hello with no usable GPU: the clean skip (NEEDS_NO_CUDA says when).
    ("lang_example_cuda_hello_no_gpu", "cuda_hello.velo", EXAMPLES_DIR,
     [r"^cuda: no usable GPU .*; skipping$"], [r"error"], 77),
    # metal_hello off macOS: the stub shim sees no device, the clean skip
    # (NEEDS_NO_METAL says when).
    ("lang_example_metal_hello_no_gpu", "metal_hello.velo", EXAMPLES_DIR,
     [r"^metal: no Metal device \(macOS only\); skipping$"], [r"error"], 77),
    # opencl_hello with no OpenCL device: the clean skip (NEEDS_NO_OPENCL).
    ("lang_example_opencl_hello_no_gpu", "opencl_hello.velo", EXAMPLES_DIR,
     [r"^opencl: no OpenCL platform or device; skipping$"], [r"error"], 77),
    # range: a lazy integer sequence (a huge range broken early, no memory) -> 141.
    ("lang_example_range", "range.velo", EXAMPLES_DIR, [r"^141$"], [], 141),
    # a char main renders as UTF-8 on BOTH backends (the driver parity pin).
    ("lang_example_char_result", "char_result.velo", EXAMPLES_DIR, [r"^ä$"],
     [], 228),
    # list/set/dict comprehensions -> 145.
    ("lang_example_comprehensions", "comprehensions.velo", EXAMPLES_DIR,
     [r"^145$"], [], 145),
    # pattern matching (structs/literals/or/guards + sequence/mapping) -> 9246.
    ("lang_example_pattern_matching", "pattern_matching.velo", EXAMPLES_DIR,
     [r"^9246$"], [], 30),
    # user-defined generics (structs + tasks, erased at runtime) -> 65.
    ("lang_example_generics", "generics.velo", EXAMPLES_DIR, [r"^65$"], [], 65),
    # const generics: a compile-time int parameter, two instantiations each,
    # and the folded-value canonicalization -> 12 / 20 / 3 / 8.
    ("lang_example_const_generics", "const_generics.velo", EXAMPLES_DIR,
     [r"^12$", r"^20$", r"^3$", r"^8$"], [], 8),
    # compile-time reflection: @for over @fields(T) + @field, monomorphized per
    # instantiation (prints each int field) -> 3 / 4 / 35 / 42.
    ("lang_example_compile_reflection", "compile_reflection.velo", EXAMPLES_DIR,
     [r"^3$", r"^4$", r"^35$", r"^42$"], [], 42),
    # @derive[str, eq]: synthesized __str__ renders a struct and __eq__ makes ==
    # structural (concrete + generic) -> Point(3, 4) / Box(7) / True / False / 42.
    ("lang_example_derive", "derive.velo", EXAMPLES_DIR,
     [r"^Point\(3, 4\)$", r"^Box\(7\)$", r"^True$", r"^False$", r"^42$"], [], 42),
    # @derive[iter]: a derived object-graph traversal, so `for n in root` walks
    # the structure — preorder 4/2/1/3, postorder 1/3/2/4, a List[Self] edge
    # summed through a comprehension (6), a CYCLE that terminates at 1/2/3 (the
    # cycle-safe default), then a BFS level order 1/2/3/4/5/6 over a shape where
    # depth-first would give 1/2/4/5/3/6 -> 42.
    ("lang_example_derive_iter", "derive_iter.velo", EXAMPLES_DIR,
     [r"^4$", r"^2$", r"^1$", r"^3$", r"^1$", r"^3$", r"^2$", r"^4$", r"^6$",
      r"^1$", r"^2$", r"^3$", r"^1$", r"^2$", r"^3$", r"^4$", r"^5$", r"^6$",
      r"^42$"], [], 42),
    # default parameter values + keyword arguments -> 54 (after 5 greetings).
    ("lang_example_default_args", "default_args.velo", EXAMPLES_DIR,
     [r"^Hello, Velo!$", r"^Hey, Velo!$", r"^Hello, Velo\?$", r"^54$"], [], 54),
    # *args + **kwargs variadic parameters -> 96 (after 4 labels).
    ("lang_example_varargs", "varargs.velo", EXAMPLES_DIR,
     [r"^just positionals$", r"^just keywords$", r"^mixed$", r"^96$"], [], 96),
    # printing a self-referential struct must not crash: with no __str__ it
    # renders as the opaque `#Node` (no field recursion), and exits 0 (99).
    ("lang_print_cycle_no_crash", "cyclic_print.velo", SCRIPT_DIR,
     [r"^#Node$", r"^99$"], [], 99),
    # print(): renders scalars + collections + structs (via __str__) to stdout.
    ("lang_example_print", "print.velo", EXAMPLES_DIR,
     [r"^Hello, Velo!$", r"^scalars: 42 3\.14 True None$", r"^a list: \[1, 2, 3\]$",
      r'^a dict: \{"a": 1, "b": 2\}$', r"^a struct: Point\(3, 4\)$",
      r"^structs in a list: \[Point\(1, 2\), Point\(5, 6\)\]$",
      r'^nested: \[\[1, 2\], \[3, 4\]\]$', r"^0$"], [], 0),
    # a parse error reports a diagnostic with file:line:col and exits non-zero.
    ("lang_syntax_error_diagnostic", "syntax_error.velo", SCRIPT_DIR,
     [r"syntax_error\.velo:\d+:\d+"], [], 1),
    # cooperative stdin: number the piped lines, then the returned count `3` is
    # printed on its own line (7th tuple element is the stdin text).
    ("lang_example_read_input", "read_input.velo", EXAMPLES_DIR,
     [r"^1 alpha$", r"^2 beta$", r"^3 gamma$", r"^3$"], [], 3,
     "alpha\nbeta\ngamma\n"),
    # file output: write a report with print(x, file=f), read it back -> 3.
    # (8th tuple element runs it in a throwaway cwd so report.txt is scratch.)
    ("lang_example_write_file", "write_file.velo", EXAMPLES_DIR,
     [r"^=== Report ===$", r"^items: 3$", r"^done$", r"^3$"], [], 3, None,
     True),
    # model.save a hand-built classifier, model.load it back, compare every
    # weight (gitea #2253). Runs in a throwaway cwd (it writes a model file).
    ("lang_example_model_roundtrip", "model_roundtrip.velo", EXAMPLES_DIR,
     [r"^round trip ok: 3 terms, 0\.41999998688697815$"], [], 0, None, True),
    # AF_UNIX sockets: an echo server + client (spawned, cooperative accept/recv)
    # exchange a message; the client prints the reply, main returns 19+13=32.
    # Runs in a throwaway cwd (its echo.sock is scratch, and the path stays
    # short). POSIX only: NEEDS_AF_UNIX.
    ("lang_example_echo_server", "echo_server.velo", EXAMPLES_DIR,
     [r"^echo: hello sockets$", r"^32$"], [], 32, None, True),
    # TCP sockets: the same echo over 127.0.0.1:port -> 15+9=24. Runs on the
    # Windows target too (gitea #129 S1's pin; temp_cwd=True is historical).
    ("lang_example_tcp_echo", "tcp_echo.velo", EXAMPLES_DIR,
     [r"^echo: hello tcp$", r"^24$"], [], 24, None, True),
    # socket park (accept/sock_recv) inside an if branch — the socket-park
    # emitter folded onto the unified async walker. reply "echo: hi" -> 8+2=10.
    ("lang_example_socket_struct_helper", "socket_struct_helper.velo", EXAMPLES_DIR,
     [r"^self hello$"], [], 0),
    ("lang_example_socket_accept_if", "socket_accept_if.velo", EXAMPLES_DIR,
     [r"^echo: hi$", r"^10$"], [], 10),
    # An owner-child that ALSO parks on an fd: spawned, owns a Domain, waits on
    # accept/sock_recv. The task-info emission used to branch owner-ELSE-io_waiter,
    # so this shape declared no `.io` and the runtime ABORTED while the VM ran it
    # — a divergence, not a decline. Every other socket example parks in a plain
    # child, which is why the suite stayed green through it. len("hi") + 3 = 5.
    ("lang_example_socket_owner_child", "socket_owner_child.velo", EXAMPLES_DIR,
     [r"^5$"], [], 5),
    # Raw-stream sockets (gitea #55 slice S1): sock_write/sock_read speak
    # unframed bytes -- the "GET " prefix a framed sock_recv would misread as
    # a huge length round-trips byte-exact. No \r in the patterns: the
    # reply's embedded \r\n is real in the raw bytes, but subprocess.run's
    # text=True capture does universal-newlines translation (\r\n -> \n),
    # so it never reaches this string to match against. Both sides verify
    # internally; main returns 1 only on a full match.
    ("lang_example_raw_socket", "raw_socket.velo", EXAMPLES_DIR,
     [r"^HTTP/1\.1 200 OK$", r"^hello raw socket$", r"^1$"], [], 1, None,
     True),
    # SIGPIPE on the ordinary script path (gitea #127 review Should-fix 1):
    # three writes to a peer that closed without reading force a real EPIPE
    # (see the .velo file's header for why three, not one or two). This is
    # the ONE lang-example row that specifically needs subprocess.run's
    # DEFAULT restore_signals=True -- it resets SIGPIPE to SIG_DFL for the
    # child before exec, which is exactly the condition under which the bug
    # reproduces (a shell-launched `velo` inherits whatever the shell has,
    # which is not a reliable repro; Python's default child signal reset is).
    # A regression here is silent otherwise: no `^1$`, no output at all,
    # exit 141 -- see match_output's own handling of a killed-by-signal exit.
    ("lang_example_socket_write_after_close", "socket_write_after_close.velo",
     EXAMPLES_DIR, [r"^1$"], [], 1, None, True),
    # The `http` stdlib module's request parser (gitea #55 S3): parse_request
    # over a well-formed POST (method/path/version, three headers, a
    # Content-Length body) and a malformed request line, both matched (never
    # propagated) so `main` stays plain `-> int`. Uses parse_request only
    # (not read_request, the socket accumulation loop, which cannot cross a
    # spawn/await boundary yet -- see docs/http-module-notes.md), so no
    # socket is opened and this needs neither NEEDS_AF_UNIX nor
    # temp_cwd. method_len("POST"=4) + body_len("hello world"=11) = 15.
    ("lang_example_http_parse", "http_parse.velo", EXAMPLES_DIR,
     [r"^POST /submit HTTP/1\.1$", r"^host: example\.com$",
      r"^content-type: text/plain$", r"^content-length: 11$",
      r"^body: hello world$", r"^caught: 400 malformed request line$",
      r"^15$"], [], 15),
    # The `http` stdlib module's response WRITER (gitea #55 S4): a 200 with
    # a custom header (printed as its own wire lines via splitlines(), so
    # the blank header/body separator line is a genuine empty match), a
    # 404 via response_error, and a JSON response's content-type. No
    # socket is opened -- see native_http_response_write_loopback for the
    # real-loopback pin. len("hi"=2) + 404 + len('{"ok":true}'=11) = 417.
    ("lang_example_http_response", "http_response.velo", EXAMPLES_DIR,
     [r"^HTTP/1\.1 200 OK$", r"^content-type: text/plain; charset=utf-8$",
      r"^x-request-id: abc123$", r"^Content-Length: 2$",
      r"^Connection: close$", r"^$", r"^hi$",
      r"^404 Not Found: 404 Not Found$",
      r"^json content-type: application/json$", r"^417$"], [], 161),
    # The `http` stdlib module's SERVER DRIVER (gitea #55 S5): a self-
    # contained `http.serve`/`http.Handler` accept loop (max_conns=1) and a
    # client under the same Domain -- a real TCP loopback round trip, not a
    # hand-fed string, so this is the SELF-CONTAINED half of the S5 pin (see
    # run_http_hello_client_test in systest/net.py for the external-client
    # half).
    ("lang_example_http_hello", "http_hello.velo", EXAMPLES_DIR,
     [r"^HTTP/1\.1 200 OK$", r"^hello from velo$", r"^1$"], [], 1, None,
     True),
    # gitea #206 S1b: a WebSocket echo server (`serve_ready(..., ws=Echo())`)
    # and a `ws_connect` client under the same Domain -- handshake, a text
    # and a binary round trip, a Close echoed. NEEDS_FFI: the client's mask
    # keys and nonce come from `secrets`, and the module imports `tls` (a host @extern).
    ("lang_example_ws_echo", "ws_echo.velo", EXAMPLES_DIR,
     [r"^echo: hello, websocket$", r"^3 bytes$", r"^closed 1000$", r"^1$"],
     [], 1, None, True),
    # gitea #194: the `http.Router` (method+path table, a Handler itself)
    # in http_hello's handler slot -- two routed hits, a 404 path miss, a
    # 405 method miss carrying `Allow`.
    ("lang_example_http_routes", "http_routes.velo", EXAMPLES_DIR,
     [r"^HTTP/1\.1 200 OK$", r"^hello$", r"^echo:hi$",
      r"^HTTP/1\.1 404 Not Found$", r"^HTTP/1\.1 405 Method Not Allowed$",
      r"^allow: POST$", r"^1$"], [], 1, None, True),
    # gitea #1126 J4: a typed JSON service -- `json.decode[Order]` of the
    # request body (an enum, a tagged sum, a list of structs), a Receipt
    # written by `json.encode`, and a bad body answered 400 with the path of
    # the fractional quantity.
    ("lang_example_json_orders", "json_orders.velo", EXAMPLES_DIR,
     [r"^HTTP/1\.1 200 OK$",
      r'^\{"id":7,"items":3,"total":20,"speed":"EXPRESS"\}$',
      r"^HTTP/1\.1 400 Bad Request$",
      r'^\{"msg":"expected integer, got 1\.5 at \$\.lines\[1\]\.qty",'
      r'"path":"\$\.lines\[1\]\.qty"\}$', r"^2$"], [], 2, None, True),
    # gitea #56 H3: a page from the `html` module served by
    # `http.response_html` (its content type, an escaped `<b>` in the data)
    # beside a JSON route over the same structs, a 404, and a flushed log
    # line per request.
    ("lang_example_html_page", "html_page.velo", EXAMPLES_DIR,
     [r"^log: GET / 200$", r"^content-type: text/html; charset=utf-8$",
      r'^<!DOCTYPE html><html lang="en"><head><meta charset="utf-8">'
      r'<meta name="viewport" content="width=device-width, initial-scale=1">'
      r'<title>Catalog'
      r'</title>.*<tr class="sold-out"><td>Cup</td><td>8\.00</td><td>0</td>'
      r"<td>&lt;b&gt;bold&lt;/b&gt; claims</td></tr>.*</html>$",
      r"^log: GET /api/items 200$", r"^content-type: application/json$",
      r'^\{"items":\[\{"name":"Tea","price":3\.5,"stock":12,'
      r'"note":"green & black"\}', r"^log: GET /nope 404$",
      r"^HTTP/1\.1 404 Not Found$", r"^3$"], [], 3, None, True),
    # gitea #1652 S1: the `chart` module's SVG embedded in a page with
    # `html.raw`, the page's stylesheet setting the charts' colours per
    # scheme; and a standalone SVG whose NaN breaks its line in two.
    ("lang_example_chart_page", "chart_page.velo", EXAMPLES_DIR,
     [r'^<!DOCTYPE html>.*--chart-1:#2b6cb0;.*<p>Box load <svg xmlns='
      r'"http://www\.w3\.org/2000/svg" class="velo-chart" viewBox="0 0 100 20"'
      r'.*<text class="title" x="240" y="20" text-anchor="middle">Landings'
      r'</text>.*</html>$'], [], 0),
    ("lang_example_chart_svg", "chart_svg.velo", EXAMPLES_DIR,
     [r'^<svg xmlns="http://www\.w3\.org/2000/svg" class="velo-chart" '
      r'viewBox="0 0 640 320" .*<path class="line s1" d="M[0-9.,]+ '
      r'L[0-9.,]+ L[0-9.,]+ M[0-9.,]+ L[0-9.,]+"></path>.*</svg>$'], [], 0),
    # gitea #297 X2: an Atom feed built with the `xml` builder, rendered
    # indented with the declaration (the Atom default namespace declared
    # once, the XHTML island's by render, `<b>` escaped), then read back.
    ("lang_example_xml_feed", "xml_feed.velo", EXAMPLES_DIR,
     [r'^<\?xml version="1\.0" encoding="UTF-8"\?>$',
      r'^<feed xml:lang="en" xmlns="http://www\.w3\.org/2005/Atom">$',
      r"^    <title>Why &lt;b&gt; stays text</title>$",
      r'^      <div xmlns="http://www\.w3\.org/1999/xhtml">$',
      r"^        <p>Read the <em>whole</em> changelog\.</p>$",
      r"^entry: Why <b> stays text$", r"^entry: Changelog$"], [], 0),
    # gitea #56 C1: cached rendering over a shared Dict. An owner task
    # republishes the `@template` catalog page after each change (the cached
    # string is what the handler answers), `/item/<name>` renders on request
    # and caches under `<name>:<stock>` (an unknown item is a 404 and inserts
    # nothing), and four readers hit the cache at once: every figure is exact
    # at any core count (the --cores rows are cores_html_cached_*).
    ("lang_example_html_cached", "html_cached.velo", EXAMPLES_DIR,
     [r"^published 1$", r"^published 2$",
      r"<h1>Catalog</h1><article class=\"product "
      r"in-stock\"><h2>Tea</h2><p>12 left, 3\.50</p></article><article "
      r"class=\"product sold-out\"><h2>Cup</h2><p>0 left, 8\.00</p>"
      r"</article><article class=\"product in-stock\"><h2>Pot&amp;Pan</h2>"
      r"<p>3 left, 20\.00</p></article></main></body></html>$",
      r"<h2>Cup</h2><p>5 left, 8\.00</p>",
      r"^cached 0 before any item request$",
      r"^/item/Tea 200$", r"<title>Tea</title>.*<p>12 left, 3\.50</p>",
      r"^/item/Nope 404$", r"^404 Not Found$",
      r"^cached 1 after the miss, the hit and the 404$",
      r"^800 readers' answers, 3 cached$", r"^owner rendered 2 times$",
      r"^0$"], [], 0, None, True),
    # gitea #207 S2: a STATEFUL resource (`serve_resource` on its own task,
    # `mount`ed at /counter beside a stateless route) -- two POSTs bump the
    # count across connections, a GET below the mount point reads it plus
    # `path_tail`, a DELETE is the resource's own 405 with `Allow`. The
    # resource ends when main runs `d.cancel()` (a cancelled child is not a
    # fault, so stderr stays empty -- the forbidden pattern below pins it,
    # gitea #506; `close(inbox)` used to leave one contained-fault line).
    ("lang_example_http_counter", "http_counter.velo", EXAMPLES_DIR,
     [r"^HTTP/1\.1 200 OK$", r"^hello$", r"^1$", r"^2$", r"^2 /x$",
      r"^HTTP/1\.1 405 Method Not Allowed$", r"^allow: GET, POST$", r"^1$"],
     [r"contained child fault", r"\[CRIT\]", r"closed, drained channel"], 1,
     None, True),
    # gitea #1052: per-connection handlers `+=` into two shared Dicts (status
    # and route counters); 4 workers x 6 rounds x 4 requests = 96 answered,
    # then /stats; the totals read off the handles equal the requests sent
    # (97 routes with /stats itself, 97 statuses once its reply is counted).
    # The --cores 1/4/8 twins, VM and native, are the cores_http_stats rows.
    ("lang_example_http_stats", "http_stats.velo", EXAMPLES_DIR,
     [r"^routes 24 48 1 24 statuses 72 24$", r"^sent 96 answered 96$",
      r"^route total 97 status total 97$", r"^0$"], [], 0, None, True),
    # loops-in-Domain: a plain `for` in a Domain spawns + awaits a child each
    # iteration (fan-out/gather). The loop is a resumable goto-machine; the
    # per-iteration await parks inside it. sum(i*i, 0..9) = 285.
    ("lang_example_fanout", "fanout.velo", EXAMPLES_DIR,
     [r"^285$"], [], 29),
    # closures: lambdas that capture, higher-order apply, task-as-value -> 42.
    ("lang_example_closures", "closures.velo", EXAMPLES_DIR,
     [r"^add10\(5\)   = 15$", r"^apply\(triple, 7\) = 21$", r"^square\(6\)  = 36$",
      r"^42$"], [], 42),
    # main returning its error half, WITH __str__ (gitea #125): VM-side of the
    # exact-stderr-line pin (the native-agreement half is the dedicated
    # entry_fallible_* comparison in run_codegen_parity_tests, since the ordinary
    # codegen-parity loop in systest/codegen_parity.py skips this row: its VM run prints no result).
    # Forbids the FAULT report's wording so the two classes can never read as
    # each other even by a loose substring match.
    ("lang_example_entry_fallible_error_str", "entry_fallible_error_str.velo",
     SYSTEM_TEST_DIR, [r"^velo: error: FallibleErr: custom: boom$"],
     [r"runtime error"], 1),
    # The OPAQUE `#<Name>` sibling (no __str__ method).
    ("lang_example_entry_fallible_error_opaque",
     "entry_fallible_error_opaque.velo", SYSTEM_TEST_DIR,
     [r"^velo: error: #FallibleErr2$"], [r"runtime error"], 1),
    # An AMBIENT error struct (no __str__) in the error half renders its
    # first `str` field: `<Name>: <text>` (gitea #1298), the sync sibling of
    # the async IoError row below.
    ("lang_example_entry_fallible_ambient_value_error",
     "entry_fallible_ambient_value_error.velo", SYSTEM_TEST_DIR,
     [r"^velo: error: ValueError: abc$"], [r"runtime error|#ValueError"], 1),
    # The ASYNC sibling (gitea #466): main parks (a Domain spawn + await),
    # THEN returns its IoError half; the cross-backend exact-stderr half is
    # its entry_err_cases row below.
    ("lang_example_entry_fallible_async_ioerror",
     "entry_fallible_async_ioerror.velo", SYSTEM_TEST_DIR,
     [r"^velo: error: IoError: cg466_missing_dir/missing.txt$"], [r"runtime error"], 1),
    # A fallible main whose error half is a UNION of error structs (gitea
    # #1843): the line names the RUNTIME variant, with its __str__ or opaque;
    # the native half is the entry_err_cases rows in codegen_parity.py.
    ("lang_example_entry_fallible_union_str", "entry_fallible_union_str.velo",
     SYSTEM_TEST_DIR, [r"^velo: error: UnionStrErr: union: boom$"],
     [r"runtime error"], 1),
    ("lang_example_entry_fallible_union_opaque",
     "entry_fallible_union_opaque.velo", SYSTEM_TEST_DIR,
     [r"^velo: error: #UnionOpaqueErr2$"], [r"runtime error"], 1),
    ("lang_example_entry_fallible_union_async",
     "entry_fallible_union_async.velo", SYSTEM_TEST_DIR,
     [r"^velo: error: IoError: cg1843_missing_dir/missing.txt$"],
     [r"runtime error"], 1),
    # A fallible main returning its OK HALF exits with that value, like a
    # plain `-> int` main (gitea #466 / #271: the VM used to exit 0 here,
    # native's driver always exited 7). The VM side of the rule; reverting
    # vm.c's OK-half kind report fails this row (rc 0).
    # A keyword construction skips a field whose default is a dotted member of
    # another module's enum, with a caller local named like the qualifier
    # (the default is resolved in the struct's module, never at the call).
    ("lang_enum_default_cross_module", "enum_default_module.velo",
     SYSTEM_TEST_DIR / "fixtures" / "enum_default_module", [r"^4 5 2$"],
     [r"error"], 0),
    ("lang_example_entry_fallible_ok_status", "entry_fallible_ok_status.velo",
     SYSTEM_TEST_DIR, [], [r"error"], 7),
    # gitea #590: a child's fault is reported by the language layer, so the
    # engine's `[CRIT] Exception caught in task type N! Error 1304` line
    # must not appear.
    # Teeth: the unconditional VELO_CRITICAL in scheduler.c's terminal switch
    # prints it on this row.
    # gitea #586 on the same fixture: the join says WHICH child failed, its
    # spawn line (line 22 of the fixture) and why.
    ("lang_child_fault_no_engine_log", "child_fault_quiet.velo",
     SYSTEM_TEST_DIR,
     [r"^velo: .*child_fault_quiet\.velo:\d+:\d+: runtime error: "
      r"a spawned task failed: child \(spawned at line 22\): "
      r"division by zero$"],
     [r"\[CRIT\]", r"Exception caught in task type"], 1),
    # gitea #590: a CONTAINED fault stays visible: one WARNING line.
    ("lang_child_fault_contained_warning", "child_fault_contained.velo",
     SYSTEM_TEST_DIR,
     [r"^done$", r"\[WARN\].*contained child fault: child \(spawned at line "
      r"20\): division by zero"], [r"\[CRIT\]"], 0),
    # A genuine FAULT inside a fallible main, pinned distinct from the two
    # rows above: same exit status (1), different stderr wording entirely —
    # forbids "velo: error:" so a driver that confused the two classes fails
    # here even though its exit status alone would look identical.
    ("lang_example_entry_fault_distinct", "entry_fault_distinct.velo",
     SYSTEM_TEST_DIR, [r"runtime error"], [r"^velo: error:"], 1),
    # exit(7) in a Domain child: the child's, the parked sibling's and main's
    # defers all run, the status is 7, and no fault line is written.
    ("lang_example_exit_cleanup", "exit_cleanup.velo", SYSTEM_TEST_DIR,
     [r"worker defer 2", r"slow cleaned up", r"main defer"],
     [r"runtime error", r"awaited task", r"Exception caught"], 7),
    ("lang_example_exit_nested", "exit_nested.velo", SYSTEM_TEST_DIR,
     [r"mid defer", r"main defer"],
     [r"runtime error", r"spawned task failed", r"no detail"], 31),
    ("lang_example_exit_isolate", "exit_isolate.velo", SYSTEM_TEST_DIR,
     [r"worker defer", r"main defer"],
     [r"after", r"WARN", r"contained", r"no detail"], 3),
    # A `__str__` that ITSELF FAULTS while rendering the error half (review
    # Blocker, gitea #125): both backends must DEGRADE to the opaque
    # `#<Name>` form (lang_vm_render_main_error's / emit_main_error_render's
    # shared rule), never the generic fault report — forbids "runtime error"
    # for the same reason the two siblings above do. An EXAMPLE, not a
    # tests/system/ fixture like its siblings — see its own docstring for
    # why (codegen_parity_asan globs examples/ only, and this is the one
    # sibling whose bug is a LEAK, invisible without that gate).
    ("lang_example_entry_fallible_str_faults",
     "entry_fallible_str_faults.velo", EXAMPLES_DIR,
     [r"^velo: error: #FallibleStrFaultsErr$"], [r"runtime error"], 1),
    # A None-returning `main` (gitea #237, #180): VELO_CG_MAIN_KIND 'N', whose
    # `velo_user_main___I___task_t` carries no `velo__result` member at all. The
    # VM-side row here is the ordinary parity target (expect_rc == 0, so it
    # also runs through run_codegen_parity_tests (systest/codegen_parity.py) — the
    # actual compile-and-diff pin for the bug, both backends printing
    # "hi\nNone").
    ("lang_example_entry_none_result", "entry_none_result.velo", EXAMPLES_DIR,
     [r"^hi$", r"^None$"], [], 0),
    # A float `main` under --print-result renders print()/str()'s SHORTEST
    # ROUND-TRIP text, not `%g`'s six digits (gitea #562): absolute on the
    # VM here, and the same row's codegen-parity pass (systest/codegen_parity.py)
    # diffs the native driver's 'F' arm against it.
    ("lang_print_result_float", "print_result_float.velo", SYSTEM_TEST_DIR,
     [r"^0\.30000000000000004$"], [r"^0\.3$"], 0),
    # An ENUM `main` under --print-result renders its INTEGER even when the
    # enum has a `__str__` (gitea #547 S4: both printers call the walker
    # with the enum form NONE); the codegen-parity pass diffs the native
    # driver against it.
    ("lang_print_result_enum", "print_result_enum.velo", SYSTEM_TEST_DIR,
     [r"^256$"], [r"wide!"], 0),
    # Draining a 100k-key Dict and Set from the front and from the back
    # (gitea #1048): O(1) per remove, about a second on a Debug VM; a
    # quadratic remove ran past two minutes, far over the row's clock. The
    # codegen-parity pass runs it natively, and perf_smoke_run times it.
    ("lang_keyed_drain", "keyed_drain.velo", SYSTEM_TEST_DIR,
     [r"^0 0 4999950000$"], [], 0),
    # One Set and one Dict reused for 100k small groups after one 200k-entry
    # group (gitea #1778): clear() costs the live entries, not the grown
    # index (a clear that walked it took over a minute on a Debug VM). The
    # codegen-parity pass runs it natively, and perf_smoke_run times it.
    ("lang_keyed_clear_reuse", "keyed_clear_reuse.velo", SYSTEM_TEST_DIR,
     [r"^0 0 300000 False$"], [], 0),
    # One Set grown to 200k, emptied by `s -= s`, then reused
    # for 100k small union / intersection / self-difference cycles (gitea
    # #1847): the bulk clear and filter cost the members, not the grown index.
    ("lang_keyed_bulk_reuse", "keyed_bulk_reuse.velo", SYSTEM_TEST_DIR,
     [r"^0 8 200000 False$"], [], 0),
    # Two scans of a 1 MB document in a loop (gitea #1757): a call-scope
    # rewind costs the chunks in use, never the spare chunks the first pass
    # left (walking them made the native second pass ~20 s on a Debug
    # build, past the parity pass's clock; 0.1 s fixed). perf_smoke_run
    # times it natively too.
    ("lang_rewind_spares", "rewind_spares.velo", SYSTEM_TEST_DIR,
     [r"^180004$"], [], 0),
    # The `logging` module (gitea #1452): records on stderr below the level
    # stay out; the exact stderr, both backends, is codegen_parity.py's
    # entry_err_cases row.
    ("lang_logging_stderr", "logging_stderr.velo", SYSTEM_TEST_DIR,
     [r"^stdout line$", r"^WARNING:root:default format$",
      r"^DEBUG \[svc\] x=2$"], [r"hidden by the default"], 0),
    ("lang_example_logging_basics", "logging_basics.velo", EXAMPLES_DIR,
     [r"^10$", r"^INFO    app: done: 10$"], [r"not shown"], 0),
    # fs.seek / fs.tell: a log's tail, then a line appended after its end
    # (a throwaway cwd: app.log is scratch).
    ("lang_example_fs_seek", "fs_seek.velo", EXAMPLES_DIR,
     [r"^serving$", r"^idle$", r"^stopped$"], [r"^boot$"], 32, None, True),
    # os.chdir moves the session, not the process (a throwaway cwd).
    ("lang_example_os_sessions", "os_sessions.velo", EXAMPLES_DIR,
     [r"^written in os_work\.d$"], [], 0, None, True),
]
