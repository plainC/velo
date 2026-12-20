<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Rewinding loops that mutate outer state: the slices as built (gitea #1756)

The per-slice histories of section 7 of `docs/outer-mutation-rewind-design.md`,
moved here to keep that design under the file-size limit. The numbering is
kept: a reference to the design's `7.N` (in code, tests and other docs) means
the section `7.N` below. The slice plan, the decisions and the Current state
stay in the design; a bare "section N" in the text below means the
design's section N.

### 7.1 S1 as built

`velo_lang_task_ll_region` answers `VELO_LANG_LL_CALL` for a method of a
non-generic struct (a generic struct's instance is a concrete clone, so it
qualifies) under the task rule: no generator, no `@export`, and it cannot
park. One more fence: no method gets one when a protocol slot shares its
name and some struct's method of that name may park. Natively an async
dispatch's switch runs every method it reaches as a task of its own, so
no C frame wraps its body, and the switch takes a struct's method by its
name and ctypes (`struct_provides_slot`), not by the protocol's
satisfaction, so the rule goes by name on both sides
(`scope_rewind_method_async_slot`, `..._by_ctype`; the escape rows
`esc_method_async_slot_no_region`, `esc_method_async_slot_by_name`).
Natively the method's body is the static `velo_llb_<S>___S___<m>`, and
its own name, with the signature it had before, borrows the region, calls
the body and adopts the region back (`emit_ll_call_wrapper` names the
body through the struct; a method with destination parameters also gets
a `velo_lld_` entry, forward-declared with the struct's methods). On the
VM a method's chunk takes the frame rule a task's does (`ll_per_call`).

Beyond that, the protocol and sum dispatch fence of section 3.6 is
narrower than planned: every other call of a method, a dispatch included,
reaches the method's own name, and no method call names a destination
(`escape.c`'s `user_call` binds none with a receiver; method calls carry
no `resolved_decl`, so the plan's `ll_calls` never list one). A dispatched
method therefore keeps its own region with nothing to make uniform, and a
caller's loop that reaches a store through the receiver still refuses
(`esc_method_dispatch_store`). Naming a destination for `self` is S2.

**The VM's twin of `ll_call_borrows`.** A per-call frame that no call
named a region for, in a chunk that borrows none (no rewinding loop, no
CALL scope, no call naming a region), keeps into the task's string pool,
as the C backend keeps into the call's arena (`vm_frame_ll_pool`, the
chunk's `ll_call_borrows`). Before, such a frame copied each kept `str`
into the per-call pool, so a destination append (`self.out = self.out +
s`, called once per op) copied the whole string every call: S1 turned
json's `JsonWriter` methods into that shape (`field_append`'s VM arm went
over its 128 MB cap), and a task called from a loop that does not rewind
already had it (over 2 GB for a 235 KB string;
`tests/rss/ll_dest_append_no_region.velo`, 25 / 15 MB now).

Census (at `cf73f8def`): 672 -> 648 refused, 24 loops admitted (tui 5,
loopboard 10, xml 3, sqlparse 2, json, html, sim, datasets;
`outer-mutation` 339 -> 320, `outer-binding` 83 -> 80: str accumulators
that now have a region, `dict-set-store` 23 -> 21); no loop lost. The 20
generated `to_json` loops still refuse: their stored value is a factory's
result (R, S5). Pins: `tests/rss/ll_method_loop.velo` (139 / 72 MB before,
12.8 / 2.5 MB after, VM / native, box at load 22-28); its teeth: with the
method's region neutered to the caller's arena the native run reports a
use-after-poison under ASan, with the VM's `LL_COPY` neutered a
heap-use-after-free, and with the predicate reverted both arms die over
the 24 MB cap. Parity and parity-asan: `scope_rewind_method_regions`
(direct, protocol, sum match, generic instance, lambda, recursion, a `mut`
parameter, a receiver store) and the examples using the admitted stdlib
loops. Escape rows: the `method_regions.velo` group.

### 7.2 S2 as built

**The rule.** A field path `p.f1...fk` (reads of velo struct fields)
reaches its ROOT `p`; every destination question asks the root.
`velo_lang_store_long_lived_shape` admits an append, `add`, index, Dict
or field store whose receiver's root is a root local (or, in a per-call
region, a `mut` parameter), so `velo_lang_store_dest_param` answers a
store through `self.items` with `self`'s index. The walk adds one test
(`store_path_outer`): no container on the path was minted in the pass. It
is a defensive belt: a root local or a `mut` parameter classes OUTER and a
field read classes as its base, so no corpus or test path reaches it.
**Calls.** `velo_lang_ll_call_args` is the one binding of a call to the
callee that can take destinations: a user task, or a method of a
non-generic struct called on a receiver of that struct's type, the
receiver bound to parameter 0. A protocol receiver (one entry per
satisfier) and any other call answer NULL, so a dispatched method keeps
its own region and its store still refuses the caller's loop; no hidden
parameter needs to be uniform and no DEC beyond DEC-1756 was needed. The
walk (`escape_call_lldest`), the plan (`ep_ll_dest_call`, the plan's
`ll_calls`) and the destination set (`velo_lang_task_ll_dests`, which now
counts `self` forwarded to another method) all read it, and an argument
that is a field path names its root's region
(`velo_lang_ll_dest_source`). Natively the call goes through the
method's `velo_lld_` entry (S1 emits it for any method with destination
parameters); on the VM a method call with an `ll_calls` row is a direct
`CALL` of the method with the regions above its arguments
(`compile_method_dest_call`): a struct's method is never overridden, so
the dynamic `CALL_METHOD` was not needed for it. The CALL carries
`VELO_INSTR_METHOD_RECV`, so a None receiver faults as `CALL_METHOD`'s and
the native method's guard do (`scope_rewind_recv_dest_none_receiver`).

**Census** (at `ababa1a82`): 652 -> 607 refused, 45 loops admitted
(`outer-mutation` 326 -> 281; tui 19, xml 5, json 4, dap 4, html 3, gen 3,
http 3, chart, vsh, landq). Before building, the probe (section 9, with a
category for each field-path site) put the target at 127 first sites:
lifting them all admits 109 loops, and 48 when the lifted store's value
must still pass the tier rules (`store_value_kept`); the other 61 store a
fresh record or a factory's result (S5). Three of the 48 still refuse:
their receiver is rebound per pass (`mut f = scr.frame()`, tui `apply`'s
`b`; S4) or is the callee's own local (json `serialize`'s writer, called
from bench 34's loop). No loop lost; two xml loops changed their first
rule (`dict-set-store` and `outer-mutation` swapped).

**Pins.** `tests/rss/ll_receiver_dest.velo` (html's `text` shape: a
direct call and one on a field path; 154 / 147 MB before, 12.8 / 2.8 MB
after, VM / native) and `tests/rss/ll_field_path.velo` (tui's `_unwide`:
a method's loop calling `self._put`, and a task's append through
`h.keep.syms`; 299 / 290 MB before, 12.2 / 3.0 MB). Parity and
parity-asan: the `scope_rewind_recv_dest_*` cases (direct, a field path,
forwarded three deep and recursively, a protocol dispatch that refuses
beside a direct call in a sum match's arm, a generic instance, kept-as-is
records built and shared, a lambda, a parking spawned caller). Escape
rows: `receiver_destinations.velo`.

### 7.3 A call's result kept twice on the VM (gitea #1795)

**What.** After S1 and S2 `xml_parse_10m` [vm] held 1.85M strings at its
peak against 1.70M before S1, the extra being character data, not
attributes: `_Parser._children` appends `self._decode(raw, ...)!` to
`self.run`, a store through `self` that copies the decoded `str` into
`self`'s region, and its loop does not rewind (`_text` grows `kids` with a
fresh record), so the decoded original stayed in the task's string pool
beside its copy until the parse returned. Before S2 the store kept the
original as it was.

**The value scope.** `velo_lang_call_result_scope_escapes` walks a callee
as a `VELO_LANG_SCOPE_CALL_RESULT` scope: the CALL scope's walk, with any
`return` value the caller's to copy (a fallible union's included, which no
CALL scope admits) and an error exit (`fail`, `!`, a raise) keeping what
the call minted. The exit plan's `ll_value_scopes` lists each long-lived
`append` / `add` whose `str` value is such a call (or `!` over one) of a
callee that cannot park, every parameter written by an argument that mints
nothing, in a task whose copy cannot land in the memory given back (a
region root, or a per-call region that is borrowed). The VM marks the
task's pools after the receiver, before the value, and rewinds them after
the store; an error or a fault leaving the call skips the rewind.

**A region that is the string pool.** A per-call frame that borrows no
region keeps into the task's string pool (7.1); its `LL_COPY` now keeps a
string of that pool as it is, since the copy would lie above it and so be
given back no later. Such a frame gets no value scope: the store then holds
the original.

**Measured** (Debug VM, caged, box loaded): `xml_parse_10m` [vm] 343 ->
324 MB peak RSS, 1.85M -> 1.65M strings at the peak (the S1 per-call
regions also free about 300k intermediates the original kept). Residue: a
callee that returns its argument unchanged (`_lines(raw)` with no CR, the
whitespace runs) still leaves the caller's own `raw` beside its copy, about
400k strings here; giving those back needs a scope over the caller's block
(an `if` body), which no slice plans yet. Natively xml's store is not a
long-lived one at all (the `!` hoist binds the receiver to a temporary), and
the C backend reads no value scope: a non-hoisted shape keeps the call's
result in the caller's arena beside its copy until the caller's scope ends.
**Pins.** `test_lang_escape` (the plan rows, and the VM's string pool at
one string per kept token on `esc_value_scope_pool`), the parity case
`scope_rewind_value_scope_call`, and the `xml_parse_10m_vm` rss row.

### 7.4 A field a method replaces, carried (gitea #1798)

**What.** A pull reader's `feed` replaces a field of its receiver with a
value it minted (`self.buf = self.buf[self.pos:self.n] + chunk`). Called
from a rewinding loop on a root local (`r.feed(chunk)`), S2 names `r`'s
region as `self`'s destination, so each call copies the new buffer into
the region the loop never rewinds, and the old ones stay until the loop
ends: the reader holds memory in proportion to its input. The same store
written in the loop (`r.buf = r.buf[r.n:r.n] + chunk`) is a CARRIED FIELD
(escape_carry.c): it stays in the pass and the rewind copies only its
current value across. What refuses the carry is the carried field's alias
rule: every use of `r` must be a field access, and a method call on `r` is
not one.

**The rule.** A method call `r.m(...)` on a carried field's struct is
admitted as a use of `r` when `m` is CONFINED: a method of the struct's
own type reached directly (velo_lang_ll_call_args binds it; no protocol or
sum dispatch), not generic, no generator, unable to park, whose body uses
`self` only as the base of a field read or store, or as the receiver of
another confined method (the same rule, transitively; a cycle back into a
method being checked counts as confined), with no lambda naming `self`.
Nothing then holds `r` but `r`, so every read of its fields is a read
through `r` or through the `self` of a frame a call bound to `r`. A
confined method's `self.f = v` (a `str` field) is a store of `r.f`: it
makes `r.f` a candidate as an inline store does (an accumulator, every
store `self.f = self.f + ...`, is again carried only by a scope that
rewinds once). In the walk a callee frame entered through such a call
knows that its `self` is `r` (the frame's carried receiver, passed down
through `self.m2()`), so its stores of `r.f` are carried and its reads of
`r.f` class as a carried name's reads do (fresh and outer both: an old
value read before the store is judged at every sink as a value minted in
the pass). The cycle rule compares that binding too.

**Where the value lives.** The exit plan's `ll_calls` names no region for
`self` on a call whose receiver is a carried root of the loop when every
destination store the method makes through `self`, followed through
`self.m2()`, is a store of one of the loop's carried fields of that root.
Any other one (`self.items.append(x)`, a field path of `self` forwarded to
another task's destination) keeps the region named. With none named the
method keeps in the call's own region on both backends (natively the
`velo_lld_` entry's NULL, the caller's arena; on the VM the frame's own
pool), which lies in the pass, and the loop's carry copies `r.f` across
the rewind as for an inline store. A call that still names a region is
sound with a carried field too: its store copies into the outer region,
and the carry copies that value again. No hidden parameter, no boxing,
so no decision beyond DEC-1756.

**A carry is paid once per replacement, not once per pass.** A carried
value lives above the loop's mark after the rewind that copied it, so every
later rewind copied it again, replaced or not: a reader loop that reads one
token a pass beside a 64 KB buffer copied the buffer every pass (`spike1`,
feed plus events, 1.15 s -> 6.5 s natively once the buffer carried).
Natively each loop mark has a CARRY FLOOR (`<amark>_cf`, set with the
mark): a pass whose carried values a rewind to the floor keeps rewinds
there and copies nothing; otherwise the values are copied out, the arena
rewinds to the mark, they are minted again and the floor moves past them
(`velo_cgstr_carry_rewind`, cgcarry.h). On the VM a carried string that
owns its bytes moves to the first position past the mark and the string
pool rewinds past it, uncopied (`velo_lang_string_pool_place`); one that
shares an append's buffer is still copied. Both hold for every carry, not
only a field's.

**Measured** (Debug VM, `-O0` native, caged, box loaded; XML4's spikes,
58 MB of input in 64 KiB chunks). Feed alone (`spikeE`): 65 / 71 MB ->
2.8 / 13 MB native / VM, about the inline store's 3 / 13 MB. Feed plus
events (`spike1`, a `match r.next()` loop): 159 / 235 MB -> 97 / 176 MB,
1.15 / 34 s -> 1.15 / 36 s; the rest is the reader's `open` list of names,
appended through `self` and popped (churn, S6). Census: refused 613
unchanged and the corpus's 31 carries unchanged (no corpus loop calls such
a method yet; X3's reader will). Pins: `tests/rss/ll_recv_carry_feed.velo`
and `ll_recv_carry_events.velo` (both over their 24 MB cap on both arms
with the plan's drop of `self`'s region reverted), the
`scope_rewind_recv_carry_*` parity cases (a field replaced directly,
through `self.m()`, two fields, an old value handed back, a list or struct
field beside it, an accumulator, an aliasing or parking method, a parking
caller), the `escape/receiver_carry.velo` rows, `velo_cgstr_carry_rewind`'s
and `velo_lang_string_pool_place`'s unit tests.

**Out of scope.** Only `str` and `bytes` fields carry (one string object to
the carry; `bytes` since #2091 Z2: `scope_rewind_recv_carry_bytes`). A
field path (`r.a.f`), a `mut` parameter or `self` as the root, and a list
or struct field the method replaces keep today's rules (a list or struct
has no carry copy yet).

### 7.5 Parking callees (S3, as built)

**The probe** (section 9 has the programs). Natively a call of a task that
may park is a hidden spawn of a child task, and the caller parks on its
future. The result is COPIED: at its terminate the child deep-copies its
result into a region the promise carries (`velo_cglist_str_dup`, a
struct's generated copier), the caller adopts that region at the await, and
only then does the child free its arena. This holds for every result kind
probed (a list of `str`, a struct holding a list, a scalar) and for a child
that borrows its caller's frame as for one that does not. A keep through a
`mut` parameter is different: the hidden spawn hands such a child its
caller's arena (`velo__borrow_arena`, task_borrows_caller_frame), and
everything the child allocates lands there, so a value kept into the
caller's object already outlives the child. Neither needs a destination
from the caller, so S3 needs no hidden parameter and no decision beyond
DEC-1756.

**The rule.** `velo_lang_task_ll_region` answers `VELO_LANG_LL_CALL` for a
called task or a method whether or not it can park (the method fence of
7.1 for a protocol slot another struct's method parks in stays). As built
in S3 a task that may park took no destination parameters, so a store it
made through its `mut` parameter kept into its own per-call region and a
caller's loop whose callee kept through such a parameter refused; since
#2104 (7.11) it takes them as a non-parking callee does, and its own
per-call region is the default where its caller names none. Natively such
a task is a child with a per-call region (`cg_task_ll_child`: per call,
and its body is the run_fn), whose run_fn borrows the region at its first
entry whatever `ll_call_borrows` says.

**Natively** the child's task struct holds `velo__ll` beside `velo__arena`
(`cg_task_ll_child`). At its first entry the run_fn borrows the region from
the arena it allocates in (`velo_arena_borrow_spare`: its own, or its
caller's when the hidden spawn handed that down), and at its terminate,
after the future's fulfill has copied the result out, it adopts the region
back into that arena (`velo_arena_adopt`), on every end: a return, a
fault, a cancel, joined or not (an adoption frees nothing, so the give-up
edge leaks nothing it must not). A child with its own arena then frees the
region with it; a frame borrower's region joins its caller's arena, which
is what holds a value it kept through a `mut` parameter. A settle that
tears an unfinished child down frees the region with the arena. **On the
VM** the call is a frame and takes the per-call rule as it is (7.1): the
frame's region joins the task's pools at the frame's return or its
cancel's unwind. No VM change.

**Census** (at `144badeb6`): 613 -> 555 refused, 58 loops admitted
(`outer-mutation` 41, `outer-binding` 15, `dict-set-store` 2): landq
selftests 17, vsh 13, loopboard selftests 6, landq growth / daemon / land
11, httpclient 3, http 2, websocket, loopboard, httpbench 2, bench_dict 2.
Two loops moved to another rule (vsh `_fields` to `spawn-shares`,
httpclient `_read_response` to `outer-mutation`); no loop lost. Of the 71
loops in parking tasks that refused with `outer-mutation`, 41 rewind; 1
moved on; 29 still refuse for another category of section 1: a fresh list
appended (`f += expect(...)` in landq's selftests, L), a factory's result
(`sts.append(again(...))`, R), a value that may be fresh or outer (landq
`pass_locked`'s `held`, FO), a receiver rebound or bound in an enclosing
pass (the bench `batch_client` loops, vsh `_expand`, landq `regenerate`'s
`argv`, N), and callee frames whose argument is no root local (vsh `_scan`
/ `_feed` / `_flush_run`, html_cached `extend`, vsh_edit `_finish`,
vsh_top `_unwide`, http `_parse_chunked_body`). A lift that also let
callers name destinations for parking callees admits no further loop, so
the destination fence costs nothing today.

**Measured** (Debug VM, `-O0` native, caged): `tests/rss/ll_parking_callee`
(a called task parking every 100 passes, keeping into a list it returns and
through a `mut` list) 156 / 146 MB -> 12.6 / 2.9 MB, VM / native.

**Pins.** The rss fixture (both arms over their 24 MB cap with
escape_region.c reverted); `scope_rewind_park_callee_*` codegen cases
(a result kept, called and spawned; keeps through `mut` list and struct
parameters; a caller loop that refuses; nested parking callees with a
non-parking callee named the parking task's region; a lambda and a
generator beside a rewinding loop; a parking method, called directly and
through an async protocol dispatch; a cancel mid-loop
whose caller's defer reads what the callee kept), each under
`parity-asan.sh` and the VM under `build-asan`. With the terminate's
adoption replaced by a free, the `mut` parameter and cancel cases report a
heap-use-after-free natively. Escape rows: `escape/parking_callees.velo`
(a per-call parking task; since 7.11 the caller names its region).

### 7.6 A receiver a fresh factory made, carried (gitea #1854)

**What.** 7.4's carried field needs a root local that nothing else holds.
Its alias rule (escape_carry.c `field_use_visit`) admits a binding of the
root only to a struct constructor, so `mut r = xml.feed_reader()` (a task
whose one return is `_new_reader(...)`, whose one return is
`XmlReader(...)`) refuses the carry, and `r.feed(chunk)` in a loop keeps
every buffer it replaced: XML6's 110 MB stream peaks at 117 MB natively,
3.8 MB with `r = XmlReader(...)` written in place of the call.

**The rule.** A binding of the root (`let` or `=`) to a call of a FRESH
FACTORY is admitted as one to a constructor is (its arguments walked for
the root as a constructor's are). A fresh factory is a user task called by
its name or a module's (`f(...)`, `m.f(...)`, the checker's
`resolved_decl`; no method, no dispatch) with a body, not generic, no
generator, unable to park, that returns at least once and whose every
`return` (outside a lambda, which has its own) returns a struct
constructor's result or the result of a call of another fresh factory.
A factory being checked is not fresh to itself: the fixpoint starts from
"no", so a recursive or mutually recursive factory refuses.

**Why it is sound.** Such a return's value is a struct minted by the
return expression itself (or by a callee that, by induction, returned one
it minted that way): no name of the factory holds it, so it cannot be
appended, stored into a field or a global, sent, captured or kept as the
factory's own state, and a constructor's argument cannot name the struct
being built. The caller's root is then the struct's only holder, as with
an inline constructor, and every later use of the root is judged by 7.4's
rule unchanged. What the struct HOLDS (a list a constructor argument
shares) does not matter: only a `str` field the pass replaces is carried,
and a carried field's old value is judged at every sink as both fresh and
outer. A returned parameter, field or local, or a value that is fresh on
one path and stored on another, fails "every return". A parking factory
and a generic one are refused to keep the proof to one shape (a parking
call's result is copied at its await, 7.5, so it is likely fresh too;
nothing needs it yet). Where the struct LIVES is unchanged: a call before
the loop returns into the caller's frame as any call's result does, and a
call inside the pass that rebinds the root is an outer binding of a pass
value, refused there as a constructor is. No hidden parameter, no boxing,
so no decision beyond DEC-1756. Two shapes the walk sees as fresh on their
own: a self tail call runs as a loop before the walk (its one return is
the constructor's), and a generic task's call binds its concrete clone,
judged as any task.

**Measured** (Debug VM, `-O0` native, caged; `tests/rss/
ll_recv_carry_factory.velo`, XML6's shape without the xml module: a
`match r.next()` event loop over 64 MB fed through `feed_reader()` ->
`_new()` -> the constructor): 3.0 / 13.2 MB native / VM, the constructed
reader's figures; 67 / 76 MB with escape_carry.c reverted (both arms
past the pin's 24 MB cap). **Census:** refused unchanged; the corpus's
carries 33 -> 37, all xml `parse`'s two `_step` loops (`r._t_name`,
`r._t_ns`), its reader bound to `_new_reader(...)`. **Pins:** the rss
fixture; `escape/receiver_carry.velo`'s `esc_rcarry_factory*` rows (a
two-level factory, a module's (`argparse.opt_str`), a self tail call and
a generic one carry; a factory keeping, capturing, or answering a
parameter, a field or either, a recursive and a mutually recursive one do
not, nor a parking one, and the root rebound in the pass refuses); the
`scope_rewind_recv_carry_factory*` parity cases (a kept alias reading the
last value among them), each under `parity-asan.sh` and the VM under
`build-asan`.

**A local returned unaliased (gitea #2098).** A factory may also return
a plain local of its own (no parameter, no loop or lambda binder) that
nothing but that local holds between its construction and the `return`:
`mut r = T(...); r.f = ...; r.m(); return r`. The local's every write is a
constructor's or a fresh factory's result, its every other use a field
access or a confined callee's receiver or argument (`field_use_visit` with
the constructor writes admitted, the root's own rule), no pattern binds
its name, and the `return` of the bare name is the one use that hands it
on (`factory_local_unaliased`). Passing it to a callee that keeps it,
storing or appending it, sending it, a lambda naming it, rebinding it to a
second name (returned on another path or not), a parameter handed back and
a write of a value from elsewhere each fail; a spawn of it that is awaited
parks, which a fresh factory may not. Sound by the same argument: the factory's local is
then the struct's only holder up to the `return`, so the caller's root is
afterwards. Before it such a factory's result was a plain receiver: a
method's `str` stores kept long-lived into its destination (7.2), sound
but growing by every replaced value (CSV's `_make`: `r._take(...)` before
`return r`). **Pins:** `escape/factory_local.velo` (the carried shape and
ten aliased ones, each with no carry), rss `ll_factory_local.velo`
(300000 passes of 400 bytes: 13 / 2.6 MB VM / native; both arms past the
24 MB cap before).

### 7.7 A confined method that parks (gitea #2074)

**What.** 7.4's confined method could not park, so a loop calling a
reader's `mut self` method that waits on a channel or a socket kept every
buffer the method replaced (`tests/rss/ll_recv_carry_parking.velo`: about
65 MB through a loop whose carried form holds 13 / 9 MB, VM / native). A
CSV or XML reader over a socket is that shape. The rule drops "unable to
park" and keeps the rest of 7.4: the method is reached directly, has a
body, is not generic or a generator, and uses `self` only as a field base
or the receiver of another confined method.

**Why it is sound.** Confinement proves that nothing holds the struct
but the root local and the `self` of confined frames bound to it: a
spawn or a send of `self`, a store of it, a return or a lambda naming it
refuses. A park lets other tasks run, but none of them holds the struct,
and the caller itself waits for the call, so the callee frame is the only
writer of a carried field until the call returns. Seen from the loop, a
park in a confined callee is a park in the pass, which the loop already
carries across (7.4's parking caller). What differs is where the callee's
stores land:

- Natively a parking call is a hidden child (7.5) that borrows its
  caller's arena, so what it mints lands there, above the loop's mark, and
  the carry copies a field's value out at the rewind. A child that keeps
  through `self` (`cg_task_ll_child`) keeps into a per-call region
  instead, which its terminate adopts into the caller's arena after the fulfill, on
  every end; `velo_arena_adopt` splices the region's chunks after the
  arena's current one, above the mark, and the carry's position test
  (`velo_cgarena_since`) sees them. A value in the chunk behind (below the
  mark) survives the rewind and is kept, uncopied: 7.5's bounded leak.
  The adoption always precedes the rewind: a sync-call child runs on its
  caller's scheduler (it is never placed or stolen, and the caller has
  started, so it is not stolen either), and the caller resumes only on the
  child's terminal credit, posted after its run_fn returned. A sync call
  that could be placed elsewhere would have to keep that order.
- On the VM the call is a frame of the parked task; its region joins the
  task's pools at the return, as a non-parking method's does.
- The plan names no region for a CARRIED `self` (velo_lang_ll_recv_carried:
  the callee keeps only carried fields through it), so it keeps into its
  own per-call region: one plan fact, read by both backends. A receiver the
  callee does not confine takes the loop's destination since #2104 (7.11).

**A received message.** What a frame-borrowing child adopts into its
caller's region pool, a received message's region among it, is rewound
with the caller's pass (7.8). A method that receives 8 KB messages is
bounded on both backends (`tests/rss/ll_recv_carry_parking_chan.velo`). A
socket read allocates in the borrowed arena and is bounded on both.

A cancel during the park unwinds the loop with no carrying rewind; what
the cut call stored stays where 7.5 put it (the adoption runs on a cancel
too), and a `defer` of the caller reads it.

**Pins.** The rss fixtures (`ll_recv_carry_parking.velo`: both arms over
their 24 MB cap with the park refusal restored; the channel-fed one above); `escape/receiver_carry.velo`'s `esc_rcarry_park_*`
rows (a receive, a socket read through `self.m()`: carried, no
destination; a park then `spawn peek(self)`, a park then `send(out,
self)`: refused); the `scope_rewind_recv_carry_park_*` parity cases (a
receive, a cancel mid-park read by a `defer`, the spawn of `self`, and a
child that keeps through `self`, with and without a cancel), each
under `parity-asan.sh` with the VM under `build-asan`.

**A free task's parameter (part B).** A method is a task whose parameter
0 is its receiver, so the rule reads "the parameter the call binds the
root to": a call that `velo_lang_ll_call_args` resolves (a struct's own
method, or a user task called by its name or a module's) and that binds
the root, as a plain name, to exactly one parameter is a use of the root
when the callee is confined in that parameter (it is used only as a field
base or passed, bare, to a callee confined in its own parameter; never
written, named by no lambda). The walk's callee frame records which
parameter holds the carried root (`crecv_param`), and the plan's
`velo_lang_ll_recv_carried` asks about that parameter, not `self`. The
root bound to two parameters of one call, a parameter passed on as two
arguments, and a root a `spawn` names are not confined; nor is a callee
that rebinds its parameter's name by a `for` target or a `match` capture
(its stores through the name would reach another struct). A csv reader fed
by `pull(mut r: csv.CsvReader, s: Socket)` is carried (`r._buf`,
`r._err`): `csv_socket_pull_rss_bounded` (`179_csv_sources.velo`) reads
256000 rows over TCP in the bound its inline twin keeps; escape rows
`esc_rcarry_free_*`; parity cases `scope_rewind_recv_carry_free_*`.

**A None test of the parameter (gitea #2102).** A confined callee's
parameter may also be tested against None: `p is None`, `p is not None`
(the parser's `==` / `!=` against the None literal, either side; `none_test`
in `escape_carry.c`). Both backends compare the pointer alone (the VM's
`EQ_REF`, native's NULL test), and the checker's `__eq__` rewrite needs two
operands of one struct type, so no method sees the struct: the test hands
it to nothing. The root passed to a `T | None` parameter guarded this way
(csv's `CsvReader | None` callees) stays carried. The narrowed name's later
uses are judged as before: one appended or stored into an outer object
still leaves the callee unconfined. A `match p` whose capture binds the
struct (`case x:`) is not admitted: the capture rebinds it. Escape rows
`esc_none_test_*` (`escape/none_test.velo`); rss `ll_none_test.velo`.

### 7.8 A pass that calls a frame borrower rewinds its region pool (gitea #2080)

**What.** A pass that called a frame borrower (a hidden spawn of a child
that borrows a struct it writes, so it works in its caller's arena and
pools) did not rewind its region pool (`cg_loop_rewinds`' second term), so
everything the child adopted there stayed until the caller ended: 73 MB for
8000 received 8 KB messages natively, 74 MB for 100000 small ones minting
8 KB chunks (#2087). The term is gone: such a pass rewinds its region pool
with its arena. A borrower's own loops did not (their adopts land in the
caller's pool) until #2156 (7.13).

**What a borrower adds to the pool in a pass.** Its recv / select / await
adopts, and its copied arguments' regions (`arg_region_joins_frame`: a
by-ref parameter the hidden spawn copies whose type can hold a str, bytes
or a tuple; in the corpus only a closure argument, read-only or `mut`). The adopts are values the walk already classes as minted in the
pass (a recv result in a callee frame is MIXED). A copied argument was not:
the walk bound the parameter to the argument's class, OUTER for one from
before the loop, which has no sink. The plan now binds it as natively
stored: at a call that is a hidden spawn natively, every parameter that a
hidden spawn may copy into a region joining the pool is bound to the
argument's class plus FRESH (`escape.c`'s `user_call`,
`velo_lang_hidden_spawn_binds_fresh`): not `mut`, of a kind a hidden spawn
may copy (a struct, a sum or protocol, a tuple, a container, an array, a
function value's captures; not a str, a Chan, a handle, a future), whose
copy can hold a pointer-shared value (a str, bytes, a tuple, a function
value: `arg_region_joins_frame`'s type test). A read-only receiver is
included. Every value a borrower adds to the pool is then one the pass's
escape proof covers, as the arena's. The filters keep the cost where the
hazard is: binding every parameter refused a loop in `http`'s connection
handler, whose dispatch bound a receiver holding only a Chan.

**The per-call fact.** A hidden spawn is a property of the CALL, not of the
callee's `velo_lang_task_may_park`: a callee that only replies, or only
reaches a TLS park position, parks nowhere and is still spawned natively,
and a protocol dispatch spawns every implementation when any of the slot's
implementations may park. The one fact is `velo_lang_call_hides_spawn`
(`waits.h`): the NATIVE `WAIT_CALLEE` answer, the same the cancel plan's
CALL park reads. Two codegen belts hold the emitter to it: a hidden spawn
that hands a frame borrower the caller's region pool at a call the fact
does not name fails, and so does one that COPIES an argument or receiver
into a region joining the pool where `velo_lang_hidden_spawn_binds_fresh`
answers no (a `mut` parameter among them).

**Why the FRESH bit changes nothing today.** Every route an OUTER copied
argument could take out of the pass already closes: a store into a caller
object refuses (outer mutation, or the checker's immutable-parameter rule),
a send copies, a return copies at the fulfill, a carried field's write is
copied out, and a function-value call refuses the scope. With the bit
removed the escape rows still pass. It is the plan stating what native
storage is, so the next widening cannot reopen the hole silently.

**Pins.** `ll_recv_carry_parking_chan.velo` at 24 MB (was 96 MB) and
`ll_recv_parking_mint.velo` (#2087's shape, 100000 calls), both arms; with
the term restored both native arms go over their cap. Escape rows
`esc_hspawn_*` (`escape/hidden_spawn.velo`); parity cases
`scope_rewind_hspawn_*` (a reply-only borrower forwarding a copied
closure, a dispatch to a non-parking implementation with a closure, a
borrowed struct's str kept in a carried field), each under `parity-asan.sh`
with the VM under `build-asan`. `scope_rewind_fborrow_regions_kept` now
rewinds the loops calling a borrower that writes only a scalar.

### 7.9 A free call's return class follows its arguments (gitea #2006)

**What.** DEEP mode classed a user task's call by joining its returns in a
frame whose parameters were all MIXED|REACH, whatever the call passed. A
task handing back its parameter (`pick(h, all) -> h`) therefore made
`held[0] = pick(held[0], held)` store an outer-reaching value into a
container, DEEP mode broke, and the whole loop refused (500 / 658 MB for
3000 passes of the landq shape). Now the returns frame binds each
parameter to the class the call itself binds it to.

**The rule.**
- **A (free calls only).** A `USER_TASK` call's class is the join of the
  callee's returns with parameter i bound to the call's i-th class. The
  vector comes from ONE helper, `escape_call_param_cls` (escape_callee.c),
  which the callee walk (`user_call`) reads too: the receiver, each bound
  argument (a default classed in the callee's own scope, as `chk_defaults`
  walks it), a packed `*args` / `**kwargs` FRESH|REACH, and FRESH added to
  each parameter a hidden spawn copies. The answer is memoised per (task,
  vector): three bits a parameter packed into a 64-bit key, a task of more
  than 16 parameters (or a call that does not bind) keeps the all
  MIXED|REACH key. The chaotic-iteration fixpoint and its budget are
  unchanged, per slot. Methods and dispatch keep their old class (they are
  not `USER_TASK` calls).
- **B (the result of a hidden spawn).** A call that is a hidden spawn
  natively (`velo_lang_call_hides_spawn`, the per-call fact of 7.8, not
  `velo_lang_task_may_park`: a reply-only callee is one) answers FRESH
  whatever its returns hand back: its result is a copy the caller adopts in
  the pass. It sits in `escape_ecls`'s call arm, so every frame that classes
  a call applies it, a returns frame included.
- **A carried root.** A returns frame models no carried field (the callee
  walk classes a carried root's `p.f` MIXED through its frame's carried
  receiver). A parameter the call binds to a carried root (the scope's own
  root local, or a callee frame's carried parameter) is bound MIXED|REACH.
  Without it a free task reading `r.name` of a carried `o.name` answered
  OUTER, and its result handed to a retaining `@extern` dangled after the
  rewind (the #2070 review's hole 3).

**Soundness.** A replaces an over-approximation (every argument MIXED|REACH)
with the classes the site already judges; a returned parameter carries
exactly what the site passed. B covers the one place the native value is
not the argument. A long-lived store keeps a non-FRESH value as it is, so a
wrong OUTER is a dangling pointer in an outer container too: B is what keeps
a hidden spawn's result appended to an outer list copied.

**Census.** 4 loops admitted: httpclient `_pool_sweep`, `_pool_park`,
`_pool_drain` (`_pool_take`'s result is the pool's own element, handed to
`_close_conn`'s `@extern`: OUTER, no longer extern-arg) and `tools/fuzz`'s
`rand_conc` (budget: the keyed joins converge in fewer rounds). Two refused
loops change only their first rule (`vsh_top` `_live`, httpclient
`client_session`). No loop moves to refusal.

**Pins.** Escape rows `escape/returns_class.velo` (a fresh argument handed
back, an outer one kept long-lived, a fresh one bound outside, a parking
callee, a recursive one, a reply-only callee's carried result, the hole-3
shape refusing its carry); parity cases `scope_rewind_hspawn_reply_returns_param`
(the reply-only result carried and kept in an outer list),
`scope_rewind_hspawn_nested_borrower` and
`scope_rewind_hspawn_cancel_mid_park` (7.8's two open shapes), each under
`parity-asan.sh` with the VM under `build-asan`; rss `ll_returned_param.velo`
(3000 passes over 1000 rows: 14 MB VM, 3 MB native; both arms over the
24 MB cap before).

### 7.10 A field reached through struct fields, carried (gitea #2070)

**What.** 7.4's carried field is `R.g`. A CARRIED PATH FIELD is
`R.p1. ... .pk.g` (1 <= k <= `VELO_LANG_CARRY_PATH_MAX`, 3): R a root local
as in 7.4, each `pi` a field holding a struct (no @extern handle), `g` a
`str` field of the last one, stored inline (`o.inner.last = v`) or in a
confined callee the root or an intermediate is bound to (`o.inner.step(i)`,
`o.step(i)` whose body calls `self.inner.step(i)`, `feed(o.inner, i)`).
Before, such a store was a long-lived keep into R's region, which the loop
never rewinds, so every replaced value stayed: `o.inner.step(i)` over
300000 passes of 1 KB went over 24 MB on both backends.

**The rule (escape_carry.c, under the #2070 adversarial review's
conditions).** Every INTERMEDIATE `R.p1. ... .pi` is held to the root's own
alias rule (`field_use_visit` with the path): anywhere in the task's body,
and in every confined callee reached through R or the path (transitively,
the callee's parameter standing for `R.p1. ... .pi` with the rest of the
path), it is only the base of a further field access or the receiver or
argument of a callee confined along the rest of the path. A value use of
one (`x = o.inner`, a `match` on it, a list literal holding it, a method or
free task returning `self.inner`, a protocol conversion, `o.inner == y`) or
a lambda naming R refuses the path. An intermediate is never written in the
scope or in a callee; outside the scope it may be written only with a value
DEEP-FRESH along the rest of the path (`deep_fresh`): a constructor whose
field `p1` is again deep-fresh (its argument, keyword or positional, or the
field's default), or a fresh factory (7.6) every return of which is
deep-fresh, or an unaliased local of it held to this same rule, including
its intermediates' writes and uses in the factory's body. A name, a
parameter and None are never deep-fresh, so R's binding
(`Outer(inner, ...)` with `inner` a local, `Outer(None, ...)`, `mk(x)`
around a parameter) refuses too. So every intermediate is the one object a
constructor built for that slot, before the mark, and nothing but the path
from R reaches it: every read of `g` reads through the path, which after
the rewind holds the copy.

**The walk.** A carried field's identity is (root, path field indexes,
leaf index): `cfield_index`, the plan's `ep_store_carried` and
`velo_lang_ll_recv_carried` (a call binding the root or a path of it whose
callee stores only carried fields names no region for it) all read it. A
callee frame entered through a call binding `R.p1. ... .pi` records the
path with its carried receiver (`frame_t.crecv_path`), so its `self.g` is
the carried field, and a call binding a carried root or any leading part
of a carried path classes that parameter MIXED|REACH in a returns frame
(7.9's hole-3 rule, extended to paths). A callee frame binds one carried
receiver; every OTHER parameter the call binds to a carried root or path
(`f(o.a, o.b)`, `o.a.peer(o.b)`, a root handed on as two paths) is classed
MIXED|REACH in the callee walk too (`uncarried_params_mixed`,
escape_callee.c), so its field is never taken for an outer value: rows
`esc_path_two_paths*`.

**The backends.** `velo_lang_scope_carry_t` gains `path` (the intermediate
ATTR nodes) and `root_type` (the binding's type: the C variable's identity
and the VM's slot row, whatever the intermediates' types; a generic root,
`Box[Inner]`, is pinned). Each step is guarded against None on both
backends although the rule proves none is: native carries
`*(R != NULL && (R)->p1 != NULL ? &((R)->p1)->g : &velo__cynil<id>)`, a
NULL stand-in the rewind carries as nothing; the VM reads the owner
through the path with a None test per step and stores back only when there
is one (its temporary otherwise holds an empty str, carried as the field
would be, so it never names freed memory and the kind walk sees it written
on every path).

**Pins.** Escape rows `escape/path_carry.velo` (`test_escape_path_carry`):
carried inline, through a method, a root method, a free task, a fresh
factory, a factory's local, an outside fresh write, a None-tested callee,
three levels, a generic root, a generic intermediate (`o.box.v.last`), a
free task returning the field; refused for
a constructor alias (the review's a1), None at construction, a value read,
a keeping callee, a free task and a method returning the intermediate, a
match, a list literal, a protocol conversion, a lambda, a write in the pass, a callee's write, an outside write
of a held struct, a factory around its parameter, a factory local leaking
its intermediate, a path past the cap. Teeth: deep freshness neutered
names the constructor alias, None and the parameter factory; the value-use
rule names the read, both returning callees, the match, the literal and
the protocol conversion; the
write rule the pass's and the callee's writes; the factory local's path
the leaking factory. Parity cases `scope_rewind_path_carry_contexts`
(if / elif / match arm / nested loop, two levels down) and
`scope_rewind_path_carry_park_cancel` (a parking confined method on
`o.inner`, the consumer cut mid-park by a sibling's fault, its defer reading
the carried field), each under `parity-asan.sh` with the VM under
`build-asan`; rss `ll_path_carry.velo` (12.6 / 2.5 MB VM / native; both
arms over the 24 MB cap before).

### 7.11 A parking callee takes its caller's destination (gitea #2104)

**What.** A loop over a `mut` parameter's parking method (`task drain(mut
r: csv.CsvReader)` looping `r.next()` over a socket) refused with
`outer-mutation`, where the same loop over a non-parking `next` was
eligible: 7.5 gave a parking task no destination parameters, so its `self`
stores had no region to keep into. CSV's socket reader is that shape.

**The rule.** `task_takes_ll_dests` drops "cannot park": a per-call task
takes destination parameters whether or not it parks, so the walk binds
them (`escape_call_lldest`) and the plan records the same `ll_calls` rows
for a parking callee as for its non-parking twin. The escape argument is
the twin's; what is new is how a destination crosses a hidden spawn
natively and how long the memory it names lives.

- **The VM** runs the callee as a frame of the same task, so a destination
  reaches it as for any frame; no VM change.
- **Natively** a per-call task whose body is its run_fn (`cg_task_ll_child`:
  `task_is_async_eff`, which counts a `reply` or TLS position, so a
  reply-only method is one; gitea #2107) holds, per destination parameter
  `j`, `velo__dst<j>` (the region its caller named, NULL for none),
  `velo__dsth<j>` (the task whose struct holds it) and a keepalive on that
  task. Its run_fn aliases `velo__dst<j>` to the named region, else to its
  own `velo__ll`, on every resume. A sync call's hidden spawn of a DIRECT
  callee writes them from the call's row (`emit_spawn_ll_dests`, after the
  argument-fault edge): its own `velo__ll` (holder: itself) or a
  destination it forwards (holder: the one it was handed). A `spawn`, a
  dispatch arm and a function value name none, and the plan records no row
  for a spawn's call. Belts: the row matches a frame-borrowing per-call
  child, the named region lives in the caller's struct, and a run_fn
  lowering a body with destination parameters is a per-call child.

**Why it is sound.**
- *One writer.* A sync-call child is pinned to its caller's scheduler and
  every frame between the region's holder and the running child is parked
  on the next one's future, so every arena operation on the destination,
  its lender and the regions borrowed from that lender is sequential (the
  future's fulfil / await are the happens-before edges, as for 7.5's
  borrowed arena).
- *Tails.* A tail lies inside an allocation and is found only in the arena
  that opened it; the destination joins its lender's tail chain at its
  first allocation, and the caller's `velo_arena_tail_close(velo__arena)`
  before every hidden spawn walks that chain, so no tail is open across a
  call. Regions of one lender share at most the lender's chunk behind,
  each bumping its own cursor; `grow_last` extends only an arena's own
  current chunk.
- *The chunk behind.* A per-call region takes its lender's chunk behind at
  the BORROW (`velo_arena_borrow_spare`, at the child's first entry), not
  at its lazy open, and the borrow precedes every mark of the lender taken
  inside the call; a mark taken before the call is rewound only after the
  call returns and the region was adopted. So a region opens no allocation
  in a chunk a rewind it outlives can reclaim.
- *Give-up.* An owner that gives up on a live descendant releases nothing
  it reaches. The holder adopts its region into its lender on every end
  (which frees nothing), and the lender is leaked: every hop from the
  holder's callee down to the writer is a frame borrower (a belt), so the
  give-up reports to the owner of the arena the region was borrowed from
  (`velo__borrow_leak`), which then does not free it; a write through the
  emptied region afterwards makes a fresh chunk nothing frees. The arena
  STRUCT lives in the holder's task struct, which the frame keepalive does
  not cover when the holder itself borrows a frame: the destination
  keepalive does (a holder may hold several keepalives;
  `velo_task_keepalive_drop` drops every one, releasing after its lock).

**Pins.** Escape rows `escape/park_dest.velo` (the parameter loop, the
nested forward, a dispatch over a parking and a non-parking implementation
refusing, a spawned instance naming none), the S3 rows now naming the
caller's region (`esc_park_caller_names`), and three loops of 7.7 that are
not carried now keep long-lived (a parking method spawning or sending its
receiver, a match capture). Parity cases `183_park_dest.velo` (the
parameter loop over 20000 items, a cancel mid-park read by a defer, the
method's own failure read by an errdefer, a forward through two parking
tasks, two destinations from two sources, a spawned instance, the
reply-only method of #2107) and the give-up cases
`borrow_giveup_park_dest` (the holder borrows the root's frame; the middle
gives up and the holder's defer keeps first) and `_scope` (the holder owns
the frame), each under `parity-asan.sh` (the give-up ones also under the
50 ms deadline run) with the VM under `build-asan`; rss
`ll_park_dest.velo` (50000 items, a small kept string and 480 bytes of
scratch a pass: 15.6 / 5.8 MB VM / native, both arms over the 24 MB cap
before). Teeth: the parking fence restored fails the escape rows; the alias
forced to the child's own region reports a use-after-poison in the
parameter, cancel, nested and two-source cases; the destination keepalive
removed reports a heap-use-after-free on the holder in the give-up case.
Core: `test_parked_task_teardown`'s several-keepalives cases.

### 7.12 The carry cap (gitea #2121)

A scope carries at most `VELO_LANG_SCOPE_MAX_CARRY` (8, cgcarry.h's
`VELO_CGSTR_CARRY_MAX`: one rewind's copy array and the VM's carry array
are fixed) names and fields. With a cap of four a field past it became a
long-lived store, and a callee storing it through its parameter failed
`velo_lang_ll_recv_carried`, so the call named the region and the callee
kept every store through the parameter there, the carried fields' too:
the loop grew while `--why-not-rewind` said eligible. csv's
`SocketReader.next` stores five (`_err`, `_io_path`, `_raw`, `_buf`,
`_bad_msg`); the walk's order chose which four carried (#2122), and the
socket loop grew 16 MB per 8 MB of input natively. That was sound (the plan
reads the walk's own carries list, `ep_store_carried` and
`velo_lang_ll_recv_carried`, so a missing carry is a long-lived store,
never a value left in the pass) but invisible. Now more used carries than
the cap refuse the scope, rule `carry-cap` (escape_collect_carried counts
them; the walk tracks up to twice as many candidates, since a name written
only values from before the mark takes none, and more candidates than that
refuse while marking; the predicate does not retry without carries after
it, and a caller asking with no carries is refused it too), so the census
never counts a rewind that keeps part of the pass long-lived. Pins: escape
rows `escape/carry_cap.velo` (eight fields carried, no region named; and a
pre-mark name beside them, still eligible; nine fields, nine names, and
eight fields beside nine pre-mark names (the candidate bound, which may
refuse eight used carries) refused); parity cases
`scope_rewind_carry_cap_wrapper` (five fields one struct down and one of
the wrapper's, one carry rewind, no destination handed) and `_over` (nine:
no carry rewind), under `parity-asan.sh` and the VM under `build-asan`; rss
`ll_carry_cap_parking.velo` (13.2 / 4.6 MB VM / native, 393 / 354 MB at a
cap of four, which also fails the eight-field row and the wrapper case).

### 7.13 A frame borrower's own loop rewinds its pool (gitea #2156, #2153)

**What.** A loop in a frame borrower (a task or method that writes through
a struct it borrows, so a hidden spawn hands it its caller's arena and
pools) rewound its arena per pass but not its region pool: `cg_loop_rewinds`
left `CG_SCOPE_REWIND_REGIONS` out for a borrower, and the emitted mark and
rewind named the task struct's own pool (`&velo__t->velo__regions`), not the
one it adopts into. A parking callee's answer comes back in a region the
caller adopts into that pool (7.5), so every pass kept its answer: a `mut
self` method's loop awaiting a 12 KB str kept 40 MB over 3000 passes
(#2153), and http's `_handle_conn` (a borrower through its `lim: _Limits`
parameter, which takes the RW tier) kept every response of a keep-alive
connection when the `Handler` may park (a struct holding a `Chan` it sends
on): 13.5 KB a request for a 12 KB body, 268 MB for 20000 requests, while
`--why-not-rewind` called the loop eligible. The VM was flat (each call is
a frame whose region joins the task's pools, 7.5).

**The rule.** A borrower's pass marks and rewinds the pool it adopts into,
the run_fn's `velo__regions` (its caller's while borrowed, its own
otherwise), as it does the arena; every pool operation of a scope rewind
(the mark, the rewind, the carry rewind's pool, a carried future's untrack
and re-track) names that local, so a non-borrower behaves as before (only
the pool's spelling changes). Sound
as the arena rewind a borrower already did: the caller is parked on the
sync call until the borrower returns, so only the borrower's pass adds to
that pool between its mark and its rewind (a nested borrower's marks nest
inside), and the plan covers what the pass adopts (a value kept past it is
carried or copied into a named destination, 7.11).

**Pins.** rss `http_keepalive_parking.velo` (20000 keep-alive requests of a
12 KB body, the `Handler` may park, an in-process client: 26 / 4.3 MB VM /
native; with the three codegen files reverted the native arm goes over its
48 MB cap, 268 MB uncaged); parity case `borrower_loop_regions_rss_bounded`
(`145_region_rewind.velo`: 30000 passes of a `mut self` method awaiting a
parking callee's 4 KB answer, under 20 MB of peak growth;
`test_borrower_loop_regions`, a smoke row); `scope_rewind_fborrow_regions_kept`
counts the borrower `gather`'s loop rewind. The emitted C of every codegen
case and example differs beyond the pool's spelling in 144 cases (http,
websocket, csv, the park-callee and park-destination scope cases): each
under `parity-asan.sh`, clean.
