<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# landq: the loop's merge queue, written in velo (gitea #1569)

## Current state (2026-12-11): L1..L7 built and LIVE (switched over 2026-11-29, steps below); conflicts at the door gained the table-driven REGENERATE class and the ROW TABLE merge (5)

Built: L1 the CLI `apps-velo/landq.velo` and ticket store (2), L2 the
daemon (3), L3 conflicts at the door (5: append files, the naming
renumbering, REGENERATE: a conflict confined to the generated files of
`tools/landq_regen.tsv` takes master's side and reruns their generators,
caged, in the landing worktree, and ROW TABLES: a conflict in a file of
`tools/landq_rows.tsv` merges row by row, gitea #2182), L4 batches and bisection (6),
L5 `landq lease` on a box registry (7), L6 the board's merge queue section
(with paged findings and a statistics section, 8) and `landq capacity` (8,
9.4), L7 `landq measure` (trend, growth, budgets,
OVER CAPACITY; 9.2, 9.3) and `landq report` (9.5); `tools/finish_slice.sh`
(section 12) is a lane's prep and land in order; `finish_slice.sh land
--remote <box>` runs the lane ladder on a remote Linux box (7.4, 7.6;
gitea #1818). Decisions
DEC-LANDQ-1..13, all ruled (a): section 11.

SWITCH-OVER (done 2026-11-29; kept as the setup and rollback recipe; the
shell queue stays the rollback). D is `$VELO_SCRATCH/landq`, L `tools/landq.sh`:
1. Nothing landing, no ladder running; `L list --state D` builds landq.
2. Write `D/boxes.tsv` (7.4): super slots 3, `lane:2`, load_max 24,
   mem_min_g 12, tw_max 15000, `mem_g` from /proc/meminfo; the mac row's
   `verdict` the nightly's copy of the Mac's `latest.verdict`; the win row.
3. `L measure --state D --repo <main repo>` once; triage `D/flags/` (about
   60 growth flags on 2026-11-29's history), file what is real, move every
   file to `D/flags/done/` (DEC-LANDQ-13).
4. `git -C <main repo> worktree add D/wt origin/master`, then `touch
   "$(git -C D/wt rev-parse --git-path landq-worktree)"`.
5. A systemd user service: `L daemon --state D --worktree D/wt --remote
   origin --mirror gitea --ctest-j <today's landing width> --stats
   $VELO_SCRATCH/ladder-stats.tsv --reports $VELO_SCRATCH/notes/landq-reports`,
   `Restart=on-failure`, `VELO_WIN_BUILD_J=8` in its environment (as
   land_verify.sh sets); first prove from the unit that it can push
   (`git -C D/wt push --dry-run origin master` and `gitea`: no
   `SSH_AUTH_SOCK` there).
6. Landings: `L submit --state D [--tier full] <tag> <clone> <shas> <issue>`
   in place of `sh notes/land_queue.sh`; `L status` answers a lane.
7. Lanes: in notes/lane-common.txt and every brief, `sh notes/ladder_wait.sh
   && VELO_VERIFY_CTEST_J=4 tools/verify.sh` becomes `L lease run --kind
   lane --who <lane> --needs linux --prefer warm:<clone> --clone <clone>
   --tier full -- env VELO_LADDER_CONTEXT=lane VELO_VERIFY_CTEST_J=4
   tools/verify.sh`; `HOLD_LADDERS` becomes `D/hold/super`.
8. `LANDING.lock` is no longer written: DONE in the tools. `tools/nightly.sh`
   and `tools/idle_bench.sh` also treat a batch in flight (`D/batch` with a
   `D/daemon.lock/beat` fresher than 120 s; `NIGHTLY_LANDQ_STATE`,
   `NIGHTLY_LANDQ_STALE`, `IDLE_BENCH_LANDQ`, `IDLE_BENCH_LANDQ_STALE`) as a
   landing, beside the lock check that stays while both systems run, and
   nightly.sh leaves a ladder running in `D/wt` out of its lane count.
9. Restart the board (`tools/board.sh stop`, `start`) so its scan reads D.
10. The first day: the board's merge queue section, `L capacity`,
   `D/measure.tsv` against the shell queue's times; cap lanes from
   `D/capacity`'s `sustainable_lanes`; file each new file of `D/flags/`.
Known differences from land_verify.sh: no flaky rerun before a bisection
(6.2); running lane ladders are not drained or reniced before a landing,
and up to two run beside it (`lane:2`; 9.1's rows measure the cost).
Rollback: stop the service; lanes go back to ladder_wait.sh, landings to
land_queue.sh; the tickets stay in D.

Gaps found and where they went: section 10.

## 1. What it replaces and why

Today one `sh notes/land_queue.sh BATCH...` process per batch takes turns
through `flock` and `LANDING.lock`, cherry-picks in the MAIN repo's work tree
and runs `land_verify.sh`; a lane's ladder waits in `ladder_wait.sh` while
the lock is held. Seen failing (2026-11-28): lane ladders STARVED behind
back-to-back batches (2.7 h); the same generated files conflicted again and
again (`docs/api/c/*.md`, `docs/lang/naming.md`, `NEWS.md`); a queued process
ran stale script code after an edit; an identical-edit merge was silent; and
every landing used the main repo's work tree.

landq is one daemon owning one queue of numbered tickets, every piece of its
state in files, so a crash or a reboot resumes where it stopped.

## 2. Tickets (L1)

### 2.1 The store

`--state DIR` (default `$VELO_SCRATCH/landq`; the orchestrator's live one is
never a test's):

```
DIR/tickets/<N>/ticket     what was submitted, written once
DIR/tickets/<N>/state      the ticket's state, rewritten whole (tmp + rename)
DIR/submit.lock/           a directory: the submit lock
DIR/batch                  the batch in flight (L2), rewritten whole
DIR/logs/<N>/              a ticket's ladder log and kept failure files
DIR/next                   the archive's high-water ticket number
DIR/archive/               old terminal tickets (and requests/, 7.2)
DIR/daemon.lock/           the daemon's lock and heartbeat (3.1)
DIR/measure.tsv            one row per job (9.1)
DIR/requests/<N>/          a lease request: request, state, beat, ended (7.1, 7.6)
DIR/requests.next, pass    requests' high-water mark; the last grant pass (7.3)
DIR/boxes.tsv, warm.tsv    the box registry and the warm builds (7.4)
DIR/hold/<box>             new jobs but landings wait there (7.3)
DIR/flags/                 growth and long-job flags for the orchestrator (9.3)
DIR/budgets.tsv, trend/, capacity, reports/   L7 (9.2-9.5)
```

A ticket NUMBER is claimed by creating `tickets/<N>/` (`fs.make_dir`, not
`parents`): the creation is the atomic claim, so two submitters never share a
number, and the next number is one past the largest directory. Both files
are `key value` lines (the value runs to the end of the line, a newline in
one is a space), so a shell or the board reads them without velo:

```
number 12            state queued          (the `state` file)
tag shared2-s3       at 2026-11-28T18:40:11Z
clone /var/tmp/...   note
shas a1b2,c3d4       result
issue 1569
tier land
submitted 2026-11-28T18:40:11Z
```

A directory without a `ticket` file is a submit in progress (or one that
died before its rename) and is never read as a ticket; one with a ticket but
no readable `state` (written first) is damaged and skipped, never read as
queued. A file is written to a synced `.<name>.<random>.tmp` and renamed
over `<name>` (`fs.write_file`), so a reader sees the old or the new text,
never half.

ARCHIVE: a terminal ticket (landed, bounced, superseded, cancelled)
older than 14 days moves to `DIR/archive/<N>/`, so a submit, `status` and
the board's poll read only the recent ones; `DIR/next` keeps the high-water
number, written before a move, and `claim` starts from the larger of it and
the largest directory, so an archived number is never reused. The daemon
archives under the submit lock at each take; `status` of an archived
number answers "no ticket" (its files stay readable in the archive).

### 2.2 States

`queued` -> `landing` -> `landed` | `bounced`; `queued` -> `superseded` |
`cancelled`. Only the daemon moves a ticket out of `queued` into `landing`
and on; a submit or `cancel` moves only a `queued` one. EVERY move out of
or back into `queued` (a submit's supersede, a cancel, the daemon's take,
a resume's re-queue) is a read-modify-write under the submit lock, so a
cancel never overwrites a take or the reverse. A `bounced` ticket names why (`red`, `conflict <files>`, `fetch`) and
where its logs are; its lane fixes and submits again, which is a new number.

### 2.3 Submit, idempotent

`landq submit [--state DIR] [--tier land|full] <tag> <clone> <sha,...>
[issue]`, under the submit lock (a stale lock, older than 5 s, is taken
over: a submit holds it for milliseconds, and a waiter retries longer than
the stale age, a self-test row holding the two together; known limit: two
waiters can both take over one stale lock in a window of microseconds,
which an owner token closes once #1537 S6 gives a pid):

- a live ticket (`queued` or `landing`) with the same shas: no-op, prints
  its number;
- a `queued` ticket with the same tag and other shas: superseded by the new
  ticket (it names its successor), which is a new number at the back of the
  line, as a bounced ticket's resubmission is (section 4); a ticket of the
  tag in any other state is left alone;
- a live ticket with the same shas on the other tier: refused, exit 3;
- a `landing` ticket with the same tag and other shas: refused, exit 3,
  "ticket N is landing; submit again after it ends" (DEC-LANDQ-2, ruled);
- otherwise a new ticket.

It prints `ticket <N> <state> position <P>`. The shas are full or abbreviated
hashes as the lane reports them; the daemon resolves each to its full hash
in the clone's fetched refs and records it in `state` (a 7-digit sha unique
in its clone can be ambiguous among many clones' refs); the queue fetches the clone's branches
(`KEEP REPORTED COMMITS REACHABLE`), so a sha no branch holds bounces at
fetch, not at submit (a submit runs no git: it must answer at once).

### 2.4 Status

`landq status <N|tag>` prints the ticket's fields, its state, and for a
queued ticket its POSITION (1 + the queued tickets with a lower number) and
an ETA until it has landed: the mean landing time over the last ten landed
tickets times the batches up to and including its own (one batch = up to
three tickets, section 6; a batch in flight is not counted), "unknown"
before any landing. `landq list [--all]` prints one line per live ticket, oldest
first (`--all`: every ticket). `landq cancel <N|tag>` cancels a queued one.

## 3. The daemon (L2)

### 3.1 One owner

`landq daemon [--state DIR] --worktree WT [--remote origin] [--mirror gitea]
[--ladder CMD] [--ctest-j N] [--poll S] [--executor ID] [--once]`: a velo
program, a systemd user service in production (`--once` stops when the
queue is empty: the self-test's mode). It refuses (exit 2) a worktree
without the mark `$(git -C WT rev-parse --git-path landq-worktree)`, which
whoever sets the worktree up creates, so a mistyped `--worktree` never
resets someone's work tree, and a `--remote` that is not a configured
remote of WT. Single instance: it claims `DIR/daemon.lock/` and keeps a
heartbeat file there, rewritten every poll and about once a second while a
ladder or a network git call runs (each bounded at 5 minutes); a second
daemon refuses while the heartbeat (or, before the first beat, the lock)
is younger than three polls. `--executor` is the daemon's box id (7):
its rows' `executor`, and the box its landing leases need. Known limit:
two daemons starting at once over one stale lock can both take it over
(no owner token until #1537 S6 gives a pid). A signal is velo's graceful
stop: the ladder's process tree ends, a `defer` drops the lock, and the
batch file stays for the next start.
A stop signals the daemon and its children at once, and a child can die
first: the ladder, a regeneration's build or generator, or the fetch of a
lane's branches that ended by a signal a stop sends (HUP, INT, TERM, or
the KILL after the stop's grace), or by verify.sh's TERM, INT or HUP trap
(129, 130, 143), waits 10 seconds for the daemon's own stop before its
failure counts, so a stop there writes no verdict (gitea #1579). Any
other signal is the command's own death and counts at once. Known limit:
the quick local git steps (a pick, a reset) have no grace, and a
push cut short goes back to the queue once. A
daemon killed outright leaves the lock to go stale. Everything it prints
goes to stderr.

### 3.2 A landing, one ticket

In the dedicated worktree `WT` (a `git worktree add --detach` of the main
repo, or any clone; `landq` never touches the main repo's work tree):

1. `git cherry-pick --quit` in WT (a crash mid-pick of several commits
   leaves a sequencer that `reset --hard` keeps and an empty pick's
   `--skip` would go on with); delete the previous ticket's `refs/landq/`;
   `fetch <remote>`; `reset --hard <remote>/master`; `clean -fdq`
   (the build directory is ignored, so it stays and the build is
   incremental); the base is `<remote>/master`. A git failure here retries
   the ticket once (as in step 7).
2. fetch the clone's branches into `refs/landq/<N>/*` and resolve each sha
   to its full hash among the commits those branches hold beyond
   `<remote>/master` (or, failing that, a commit already on master: its
   pick is empty), recorded in the ticket's `state`; a failed fetch, an
   ambiguous or unknown sha bounces the ticket (`fetch: ...`).
3. cherry-pick each sha in order; a conflict goes to section 5, anything it
   cannot resolve bounces THAT ticket and the queue goes on.
4. an EMPTY pick (the identical edit already on master) is not silent: the
   ticket's note says `empty: <sha> already on master` and the pick is
   skipped (`--allow-empty` never).
5. the ladder: `VELO_LAND_BASE=<base> VELO_LADDER_CONTEXT=landing
   [VELO_VERIFY_CTEST_J=<j>] tools/verify.sh --land` (`--full` for a `full`
   ticket; without `--ctest-j` the ladder's own default, `nproc/2`), its
   stdout and stderr streamed to `logs/<N>/verify.log` (the daemon holds
   64 KiB of it at a time, never the whole log).
6. green is an exit 0 and the log's last three lines holding `verify: LAND
   GREEN` (or `verify: ALL GREEN`); then `git push <remote>
   HEAD:refs/heads/master`, bounded at 5 minutes (a push that failed or ran
   out of time but whose head the remote's master holds after a fetch
   counts as pushed), and on success the mirror, best effort and bounded at
   60 s by a Domain whose cancel ends the git process; its failure is
   printed only. Known limit: a push that ran out of time and completed on
   the remote only after the follow-up fetch reads as not pushed; its
   retry then finds every pick empty and bounces `empty` although it
   landed. Red: the ticket bounces `red` with `build/verify-failed.*` and
   `LastTest*.log` copied under `logs/<N>/` (an earlier ladder's are removed
   before the ladder starts, since `build/` is kept); land_verify's flaky-rerun rule
   is L4's (it reruns cases in a batch's tree).
7. a push refused because master moved (or failed, or ran out of time): the
   batch is retried from step 1 once, then bounced with the reason (`push
   refused: master moved`, `push failed (exit N)`, `push timed out`).

### 3.3 Running commands: cwd and env

`landq_land.run_logged` and `git` start every argv, git's and the ladder's,
through `subprocess.start`/`run` with `cwd=` the worktree and
`unset_env=repo_vars()`: the `GIT_*` variables naming a repository, which a
caller's git hook exports (the self-test runs under the pre-commit hook's
ctest), so no git run reaches the caller's repository; the ladder's own
variables ride in `env=`. DEC-LANDQ-1 (a) bridged this through `env -C` until
#1537 S2 gave `subprocess` its `cwd=`/`env=`/`unset_env=`; the bridge is gone,
and the self-test's daemon checks need only git.

### 3.4 Crash and resume

The `batch` file names the tickets, the base, the phase (`picking`,
`verifying`, `pushing`) and, once picked, the HEAD to push. On start,
a batch file means a batch died: after a fetch (without one the daemon
stops: it cannot tell), if the phase is `pushing` and that HEAD is an ANCESTOR
of `<remote>/master` (`git merge-base --is-ancestor`: the push went through,
perhaps with later pushes on top) its tickets are `landed`; otherwise they
go back to `queued` with their numbers (their place in line is kept), under
the submit lock. The end of every batch writes the ticket states first and
removes the batch file last, so a resume is idempotent. No step needs the
daemon's memory. A crash between a submit's new ticket and its supersede of
the old one leaves two queued tickets of one tag: the daemon takes only the
newest queued ticket of a tag and supersedes the older. A crash between
the take and the first batch write leaves a `landing` ticket and no batch
file: the start settles every `landing` ticket, not only the batch's; so
does a bisection (6.2), whose later halves stay `landing` while an
earlier one runs: the batch file names only the group in flight. A
ticket re-queued after a crash carries a `retried` note, so a ticket that
kills the daemon twice bounces instead of blocking the queue (a crash and
a step-7 retry share that one retry). Every move
the daemon makes is under the submit lock and checks the ticket is still
in the state it moves from; a state it cannot write stops it with the
batch file left, so the next start settles that ticket. A settled
ticket gets its `measure.tsv` row too (`ladder_s` -1).

## 4. Fairness of the queue

Tickets are served by number: a batch takes the oldest `queued` tickets.
A bounced ticket's resubmission is a new number at the back, so one bad
lane cannot hold the head of the line. Every wait is shown (position and ETA).

## 5. Conflicts at the door (L3)

A conflicted pick lists its unmerged files. If every one is a GENERATED,
APPEND-ONLY or ROW TABLE file below, it is resolved in the tree and the pick continues;
otherwise the pick is aborted and only that ticket bounces (`conflict
<files>`, naming the files it could not resolve and, for a known file it
refused, why).

- APPEND files, `NEWS.md`, `docs/lang/naming.md` and every
  `docs/lang/naming-rulings*.md`: the file is re-shown
  in zdiff3 style (`git checkout --conflict=zdiff3`, whatever the user's
  config) and resolved only when every hunk's BASE is empty, that is both
  sides added lines at one place; a hunk with a base is an edit on both
  sides and bounces (`conflict NEWS.md (an edit, not an append)`;
  DEC-LANDQ-7 (a), ruled: keep-both on an edit would duplicate or drop text
  no ladder checks). zdiff3 moves the lines both sides added alike (a
  shared heading) out of the hunk, so they are kept once. `NEWS.md`
  keeps theirs above ours (prepend mode, the land_queue `news_merge`
  rule), the naming files ours then theirs (their rows ascend).
- ROW TABLES, the files of `tools/landq_rows.tsv` (one row `<path>
  <directives>` each; today `tools/ladder_paths.tsv`,
  `tools/nightly_set.txt` with `pin,base,smoke,mac`, and
  `tools/file_size_allow.txt`): files whose lines are independent rows,
  where lanes each add a wake row, a nightly block or a ceiling beside
  another lane's. The file is re-shown in diff3 style
  (`--conflict=diff3`: zdiff3 trims ours and theirs but not the base, so
  the three sections would not line up) and each hunk is merged ROW BY
  ROW: each side is aligned to the hunk's base along a longest common
  subsequence of whole lines (exact text, so a whitespace or CR change is
  a changed line), a base line stays when both sides keep it and goes
  when one side dropped it, and in each gap ours' new lines come before
  theirs'. So rows each side added, edited or removed stand together,
  adjacent or not; a base line BOTH sides changed (an edit against an
  edit, a removal, a rename or a move) bounces (`conflict
  tools/ladder_paths.tsv (a row both sides changed: nightly-image)`). Then
  every row KEY must be held by exactly one row of the whole merged file,
  hunks and the regions git merged cleanly alike, else it bounces (`row
  nightly-pq twice`): the key is a row's first word (split at a space or
  a TAB, trimmed, so a trailing CR or space does not make a new key), and
  a `# <d>: <name>` line of a directive the table names is keyed `# <d>:
  <name>`; any other comment, indented or not, is prose with no key
  (`real_table_checks` holds the real tables to no key twice today). This
  catches an edit disguised as an insert beside its own row, two lanes
  adding one key, and one key both sides wrote in clean regions beside an
  unrelated hunk. A content line that reads as a conflict marker where
  its section expects none is refused, never taken for one. Prose both
  sides added identically is kept twice (diff3 does not fold it); only
  comments are affected and no check reads them. The same row added
  identically by both lanes also bounces (decided: never deduplicated,
  the two lanes own one case and a person should look); git itself merges
  an identical change at one place with no conflict. A moved row merges
  when the other side left it alone (the tables have no order a check
  reads); the both-changed test sees one hunk at a time, so a row one
  side removes and the other moves into another hunk or a clean region
  is kept, as git's own merge keeps it. The table is read as the tree
  under the ticket has it (the remote's master, or the batch's tickets
  before it), a malformed row names nothing, and the batch ladder judges
  the merged file
  (`nightly_labels`, `ladder_paths_tooling`, `file_size`).
  `docs/dos-census.md` is not a row table: a census row's slice also
  edits the Current-state counts line, which both sides change.
- naming RENUMBERING, after the ticket's picks: the rows of `naming.md` and
  of every `naming-rulings*.md` count as one list (naming.md first, then the
  rulings files in git's path order), "master's largest" is the largest R
  number across all of them, and a row may collide with one in another file.
  When a row the ticket
  added (a `- **R<n>` line the remote's master lacks) takes a number
  another row has, every row of the ticket whose number collides or is new
  is numbered on from master's largest, in file order, and every `R<old>`
  reference (not inside a longer word or number) in the lines the ticket
  added to any file it changes follows; a line master already has is never
  rewritten, and a row the ticket only edited keeps its number (a number
  collides when the result has more rows of it than master had). The
  rewrite covers code files too: only colliding or new numbers move. It runs
  whether or not a naming file conflicted (two rows can collide without one).
- REGENERATE, the GENERATED files of `tools/landq_regen.tsv` (a file whose
  content is a pure function of the tree): one row per file or tree, `<path>
  <seconds> <command>`, today `docs/api/` (`check_docgen_fresh.sh --fix`),
  `docs/reports/ast-opaque-baseline.txt` (`ast_census.sh` with
  `VELO_AST_CENSUS_WRITE_BASELINE=1`) and `tools/rewind_baseline.txt`
  (`rewind_census.sh --write-baseline`); a new generated file is a row,
  never code. The table is read as the tree under the ticket has it (the
  remote's master, or the batch's tickets before it), so a ticket never
  changes its own resolution, and a malformed row owns nothing. A conflict
  on a row's file takes ours (master's, or removes the file when master has
  none); after the picks, `--build` (default `sh tools/capped_build.sh
  build`, the worktree's build directory configured once at setup) runs
  once, then each conflicted row's command in the table's order through
  `--regen` (default `sh tools/landq_regen.sh`, given the row's seconds and
  command: `sh -c` in the worktree inside the memory cage, `LANDQ_REGEN_MEM`
  default 8G, with the row's clock), their output in the ticket's
  `verify.log`. The build failing, a generator failing (`its regeneration
  failed: exit N`), running out of time or memory, or changing a tracked
  file outside its row (`its regeneration changed <files>`: the ladder
  would run on a tree the commit does not hold) bounces the ticket. Each
  row's seconds are noted on the ticket (`regenerated
  tools/rewind_baseline.txt in 41 s`): they are the landing's, outside
  `ladder_s`. A pick whose only change was a generated file is empty once
  ours is taken, and is skipped as any empty pick. Known limit: two
  tickets that wrote the SAME new content to a generated file merge without
  a conflict, so nothing regenerates although the count may be both
  tickets' together; the nightly census catches it.

Every git call landq makes runs with `core.hooksPath=/dev/null`: a
landing worktree of the main repo shares its pre-commit hook, which a
`cherry-pick --continue` or an amend would run, unbounded. A git failure
while resolving retries the ticket (as in 3.2), it does not bounce it.

What the renumbering and the regeneration change (only the paths they
wrote: a stray file a build leaves is never committed) is amended into
the ticket's last pick, so a landing's commits are the lanes' with their
resolutions. Each resolution is noted on the ticket (`resolved NEWS.md
keep-both`, `renumbered R148->R149 in 2 files`, `resolved
docs/api/c/c-runtime.md master's side`, `regenerated docs/api in 4 s`), so
a landing never merges silently, and the landing ladder runs on the result, so a bad resolution goes red.
The self-test drives each from today's real conflicts: naming.md's
R145/R146 and R146/R147 appends beside NEWS.md, a row number two lanes
took, `docs/api/c/c-runtime.md`'s index count line, two tickets adding
refusals to the rewind baseline (ticket 286) and one conflicting on both
census baselines (302), through stub generators in a fake table and the
real runner, and the conflicts that still bounce (a source file beside a
baseline, a failing, slow or stray-writing generator, a row only the
ticket's table has); it checks the real table's rows against the real
generators' flags without running them (each sweeps the corpus and
rewrites a tracked file). The row merge is driven on the shapes of the
bounces of 2026-12-10/11 (inserts at one place, 595; neighbouring rows
each lane widened, 758; a row added beside a widened one, 464; a nightly
name added above a reworded comment, 731) and on what must still bounce
(one row changed both ways, as an edit, a removal, a rename, a move, a
CR or a trailing space; a key twice, an edit disguised as an insert, a
key the file holds outside the hunk; a file the table does not name; a
file beside a table), and with the table emptied on master an insert
conflict bounces again (its teeth).

## 6. Batches and bisection (L4)

### 6.1 Batching

Built (L4, L5). The daemon takes the oldest queued tickets,
`max(min(2, queued), ceil(queued / 2))` of them, at most 6 under load and 3
otherwise (9.4, DEC-LANDQ-5 (a); DEC-LANDQ-10 (a), RULED by the user
2026-11-29: two queued take two, three take two, five take three), stacks them onto the base in order
and runs ONE ladder; one push lands the batch, and every ticket of it records
the same head and the batch it was taken in (a bisected one too). A `full`
ticket lands alone (DEC-LANDQ-3, ruled): the batch before it stops short
of it. A ticket whose picks conflict with the tickets stacked before it,
or are already among theirs, is dropped back to the head of the queue (it
keeps its number and its retry; `dropped from a batch` in its note) and
the next is tried; the next batch tries it on master alone, where a
conflict bounces. A git failure or a bounce while stacking (an unknown
sha, an empty pick) touches only that ticket.

### 6.2 Bisection

Green: one push lands the whole batch. Red: the batch splits in halves
(built, L4); the first (older) half lands its own ladder (and pushes when
green), the second half is tried on top of what it pushed, each half split
again when red; a single ticket that is red bounces with its logs (the
group's log directory, `logs/<its first ticket>/`, which every ladder of
the group appends to). A push that fails sends the group's tickets back to
the queue once. Not built yet: the flaky-rerun rule before bisecting
(land_verify.sh: a red at the ctest rung whose failed cases are in no group
the diff wakes and each pass alone once is green, with a FLAKE row in
ladder-stats). k tickets cost one
ladder when green and at most about 2 log2(k) + 1 with one bad ticket (each
level may run a green half and then a red one).

## 7. Requests and leases on a box registry (L5: the first piece of EPIC #1578)

L5 builds the slot queue as the first piece of the resource allocator of
gitea #1578, so nothing is rewritten when the allocator grows: every job
(a landing, a lane ladder, later a nightly, a bench, a proof run) asks for
a LEASE through a REQUEST, and the allocator places it on a box from a
registry. L5 builds the request, the lease, the registry with its rows
and their windows, and placement; the other boxes are rows from the
start, so a second box is data, not a redesign.

Decisions (ruled (a) by the user 2026-11-28): DEC-LANDQ-8, a lane ladder
holds its lease through the wrapper `landq lease run -- <command>` (7.6);
DEC-LANDQ-9, nothing is stopped for running long: past four times its
estimate a lease raises a flag (9.3), and only a missed heartbeat expires
it (7.2).

A BOX ID names a box everywhere: a row of `boxes.tsv`, the daemon's
`--executor` (default `super`), the `executor` column of `measure.tsv` and
`warm.tsv`'s `box`.

### 7.1 A request

`landq lease request` (and `lease run`, 7.6) writes a request under the
submit lock, numbered as tickets are (`DIR/requests/<N>/`, claimed by
creating the directory; `request` written once, `state` rewritten whole,
`beat` the heartbeat), all `key value` lines:

```
kind       landing | lane | nightly | bench | proof | stress
who        the lane or job name (a landing: its batch's first ticket, land-<N>)
needs      what the box must have, comma-separated; every word must match:
           an os (linux, macos, windows) against the row's `os`, an arch
           (x86_64, arm64) against `arch`, `box:<id>` against `id`, any
           other word against `caps` (gcc, clang, msvc, wine, apple-clang,
           cblas, asan, ubsan, tsan)
exclusive  yes | no: the job takes the whole box (7.3)
slots      the slots it takes (default 1; a nightly or stress 2; exclusive: all)
prefer     soft wishes, comma-separated, scored by placement only (7.5):
           `warm:<clone>`, `box:<id>`
tier       the ladder tier (land, full, fast) or `-`
clone      the absolute path of the clone the job builds, or `-`
est_s      the estimate given with `--est`, or -1
est        the estimate on each box, `<box>:<s>` comma-separated (below)
cold       the measured cold cost on each box, the same way (7.5)
priority   0 landing, 1 lane and nightly, 2 proof, 3 bench and stress
           (lower first)
after_s    the earliest start in epoch seconds (0: now), or -1 for `idle`
in_window  yes | no: the job may run inside its box's window (a nightly)
beat_s     the heartbeat period, 60 (a test sets less)
beat       the heartbeat file: the request's own, or the daemon's (7.6)
host       the hostname the request was made from
submitted  epoch seconds
```

`--after` takes `now`, epoch seconds, a UTC time `YYYY-MM-DDTHH:MM:SSZ`, a
`HH:MM` (its next occurrence in UTC: the box is not known when the
request is made, so no box's `tz` can apply) or `idle` (once the box it
is placed on is at or below its `idle_load`); all but `idle` are resolved
to `after_s` at the request. The ESTIMATES are measured once, at the
request, for every box of the registry: `--est` on every box when given,
else the median `slot_s` of the last 30 `measure.tsv` rows with the same
`kind` and `tier` on that box whose `warm` is not `no` (a cold row's
build is the cold cost's, 7.5), else the same over any box, else a
default: landing 300 s, lane 1800, nightly 7200, bench and stress 3600,
proof 1800.
A grant writes the granted box's estimate into the state as `est_s`,
which the long-job flag (9.3) reads. A request's holder is its NUMBER on
the host it names (velo has no pid until #1537 S6).

### 7.2 A lease

A request is GRANTED a lease: its `state` moves `waiting` -> `granted`
with `box <id>`, `slot <k>` and `granted_s`. The state is the lease: no
other file names it, so the files are the allocator's whole memory and a
crash loses nothing. The holder touches `beat` every `beat_s` (60 s),
from the request on, waiting or granted (`landq lease beat <N>`, or `lease
wait`'s and `lease run`'s own loops). A beat more than three periods old
(180 s) ENDS the request at the next grant pass: a granted one `expired`
(its job died; the slot frees), a waiting one `abandoned` (its waiter died
before the grant). A job that beats but runs past four times its estimate
is never stopped: it raises the long-job flag of 9.3 (a hung job is a
finding, not a timeout; DEC-LANDQ-9 (a), ruled). `landq lease release <N>
[--result R]` ends a granted request `released` and appends its row (9.1);
`landq lease cancel <N>` ends a waiting one `cancelled` (a granted one is
refused, exit 3: its holder releases it). A lease can expire under a
holder that is alive but stalled past 180 s: its job is not stopped
either; `lease run` prints that the lease expired, lets the command
finish and releases nothing (the expiry wrote the row), and the daemon
lands the batch it is in and requests a new lease before the next. Every
move is under the submit lock and checks the state it moves from, as a
ticket's are.

States: `waiting` -> `granted` -> `released` | `expired`; `waiting` ->
`abandoned` | `cancelled`. A terminal request older than 14 days moves to
`DIR/archive/requests/<N>/`, as a ticket does (2.1).

### 7.3 Granting: who, in what order, under which gates

The GRANT PASS runs under the submit lock, from every `lease request` and
`release` (always), from every waiter's poll (`lease wait` and `lease
run`, every 5 s) and the daemon's poll (each skipped when a pass ran less
than a second ago: `DIR/pass` holds its time), so no request waits for
one particular process and an expiry frees its slot within a poll of the
third missed beat. Each poll (a waiter's, and each turn of the daemon's
loop) runs in a child task of its own, so what it reads (every request of
the last 14 days) is freed with it: a wait of hours and a daemon of weeks
stay flat (gitea #2005; `landq_selftest` holds 20 polls under 8 MiB). A
beat (`lease beat`, a holder's loop, the daemon's heartbeat) only touches
the file and runs no pass. A pass reads this machine's gates once. One
pass:

1. ends the requests whose beat is stale (7.2) and flags the leases past
   four times their estimate (9.3), once each;
2. grants each `exclusive` request whose `after_s` has passed and whose
   reserved box (below) holds no lease (and, for `--after idle`, is idle);
3. walks the other waiting requests by `priority`, then number, and
   grants each that placement (7.5) puts on a box that can take it now;
   one it cannot place keeps its turn for the next pass. A request that
   waits for SLOTS on its placed box (it needs more than are free) holds
   that box for the rest of the pass: no request after it starts there
   but a landing, so a nightly's two slots are not taken one by one by
   lanes.

A box FITS a request when every `needs` word matches its row and the
request may run in its window: with `in_window`, or when the window is
not open now and does not open before the estimate on that box has run
out (a lane is not started at 21:55 on a box that closes at 22:00, nor a
3 h job at 04:00 on one shut 05:00-06:30). A box whose `slots` are fewer
than a request takes never fits it (but a landing or an exclusive job);
a request no box of the registry could ever take is refused, exit 3, and
the daemon refuses to start (exit 2) without a linux row of its
`--executor`. A box fitting a request
CAN TAKE it now when its `after_s` has passed (`-1`, `idle`: the box's 1
min load is at most `idle_load`), its leases' slots plus the request's
are at most its `slots`, its `limits` allow the kind (`lane:2`: at most
two lane leases at once; how the Linux nightly runs beside at most one
lane ladder: `slots 3`, `lane:2`, a nightly's 2 slots; a STRESS run,
`tools/stress_nightly.sh`, is one per box whatever the limits say), no `DIR/hold/<id>`
file exists (the orchestrator's switch for an idle-box measurement; it
holds every kind but a landing, and running jobs finish), and its GATES
pass: the 1 min load at most `load_max`, MemAvailable at least
`mem_min_g` and the TIME_WAIT sockets at most `tw_max` (gitea #904). A
LANDING takes no slot: it ignores `slots`, holds and gates, and is limited
only to one landing lease per box at a time (the daemon holds at most one
anyway), so a landing always starts. In L5 a gate is read only for
a `local` box (`/proc/loadavg`, `/proc/meminfo`, `/proc/net/tcp*`); a
remote box's gates pass until #1578 reads the loop board's box rows
(`loopboard_box.velo`).

FAIRNESS between landings and lanes needs no rule: a landing takes no
slot and a lane never waits for one, so neither can starve the other.
Low priorities (a bench behind lanes) may wait as long as higher ones
fill the box: by design, and `--after idle` is how a bench says so. An
EXCLUSIVE request reserves the first box that fits it (by `boxes.tsv`
order) once its `after_s` has passed (`idle` counts as passed: the
reservation drains the box, and the grant waits for it to be idle);
while it waits, only a landing may start there; it is granted at the
first pass that finds the box empty, not held and through its gates,
before anything else. A landing still starts beside a granted exclusive
lease (the daemon is never held for hours), nothing else does.

### 7.4 The box registry

`DIR/boxes.tsv`, one row per box, tab separated, a `#` line a comment
(the values are the shape; the switch-over writes the real ones):

```
id     os       arch    cores  mem_g  slots  limits  load_max  mem_min_g  tw_max  idle_load  cold_s  caps                              tz               window          verdict  reach
super  linux    x86_64  32     64     3      lane:2  24        12         15000   4          900     gcc,clang,asan,ubsan,tsan,wine,cblas  Europe/Helsinki  -               -        local
mac    macos    arm64   10     32     1      -       6         8          -       1          1800    apple-clang                       Europe/Helsinki  22:00+verdict   <path>   ssh:mac
win    windows  x86_64  16     32     1      -       8         8          -       1          1800    msvc                              Europe/Helsinki  05:00-06:30     -        ssh:win
```

- `cores` and `mem_g` are what the box has; placement does not read them,
  `landq capacity` and the board do (9.4).
- `window` is when the box takes no job but one with `in_window`, in the
  box's `tz`: `HH:MM-HH:MM`, or `HH:MM+verdict`, the Mac night, from 22:00
  until the file `verdict` names (the copy of the Mac's `latest.verdict`
  that the nightly pulls) is newer than that night's 22:00 (the user's rule
  of 2026-11-22); `-` none. A missing verdict keeps the window shut.
- `reach` is how a job gets there: `local`, or `ssh:<host>` (7.6). A
  `linux` box whose reach is not `local` is met only by needs that name it
  (`box:<id>`): `lease run` runs its command on super, so a plain `needs
  linux` job placed there would still run here; only a job that reaches
  the box itself asks for it (`tools/remote_ladder.sh`, gitea #1818).
  A grant that breaks this (a landq process still running older rules
  granted it) is MISPLACED: `lease run` releases it unused (result
  `misplaced`), says so on stderr and requests again, three times at most,
  then exits 3; `finish_slice.sh land` also refuses to run its local
  ladder under a lease whose `LANDQ_REACH` is not `local` (gitea #2007).
  The daemon itself cannot run older rules for long: `tools/landq.sh`
  names the binary it runs in `LANDQ_SELF`, and on an idle turn a daemon
  whose binary was rebuilt since it started prints one line and exits 75,
  for its service (`Restart=on-failure`) to start it again on the new build.
  The daemon records that time first thing at start. A restart that fails
  (tools/landq.sh refusing a stale velo, say) exits 1 each time until
  systemd's start limit leaves the unit failed: rebuild velo and start it.
- Any value `-` is "none": no gate, no limit, no window.
- A fresh DIR without `boxes.tsv` gets one implicit row, written to
  `boxes.tsv` by the first command that reads the registry (so every later
  process sees the same row): the id the daemon's `--executor` or a lease
  verb's `--box` gives (default `super`; `--box` does nothing else), linux
  on this machine's arch, `slots 3`, `limits lane:2`, no gates, `cold_s
  900`, no caps, no window, `local`.
- DEC-LANDQ-6 (a) is a HARD need: a landing requests `needs
  linux,box:<its --executor>` (7.6), `super` in production, so placement
  can never move it; a lane ladder's `needs linux`
  lets it spill onto any Linux box.

WARM BUILDS: `DIR/warm.tsv`, rows `box clone head at` (the clone's HEAD in
10 hex digits, `-` for a box that is not `local`, where `super` cannot
read it; epoch seconds), one per (box, clone), rewritten by any release
(whatever its result, the job built there) whose request names a clone (its job built that clone on that
box), so placement knows where a warm build is and how old it is.

### 7.5 Placement prefers a warm build

Among the boxes that fit a request, placement takes the one with the
lowest expected finish: its start delay (0 when it can take the request
now, else the least remaining estimate of its leases), plus the estimate on
that box (7.1), plus its COLD cost when the request names a clone and
`warm.tsv` has no row of that clone on that box: the median `slot_s` of
its rows with `warm` `no` less that of its rows with `warm` `yes` (same
kind and tier, at least five of each; never below 0), else the row's
`cold_s`. A box the request prefers (`box:<id>`, or `warm:<clone>` with
that row) wins against any finish within 10% of the lowest (among
several, the lowest finish, then `boxes.tsv` order, as for any tie), so work moves off `super` only when
another box would really finish sooner. The request is granted when the
box placement picks can take it now; otherwise it waits for that box (a
free box that would finish later is not taken).

### 7.6 The command line, and the two jobs

```
landq lease request [--state DIR] --kind K --who W [--needs A,B] [--prefer P,Q]
                    [--tier T] [--clone C] [--est S] [--priority P] [--after T]
                    [--slots K] [--exclusive] [--in-window] [--beat S] [--box ID]
landq lease wait    [--state DIR] <N>
landq lease beat    [--state DIR] <N>
landq lease release [--state DIR] <N> [--result R]
landq lease cancel  [--state DIR] <N>
landq lease status  [--state DIR] <N>
landq lease list    [--state DIR] [--all]
landq lease run     [--state DIR] <request options> -- <command...>
```

`request` prints `request <N> waiting position <P>` (P among the waiting
requests ahead of it whose needs some box meets with its own), or
`request <N> granted box <id> slot <k>` when its own pass granted it, and
returns. `wait` polls (beating)
until granted and prints `request <N> granted box <id> slot <k>`. `status`
prints the request's fields, its state, and for a waiting one its
position and an ETA from the estimates ahead of it on its boxes. `list`
prints one line per live request (`--all`: every one). Exit codes, as the
tickets' (2.3): 0; 1 a failure (no such request, the store unreadable, a
`wait` or `beat` whose request ended: its holder must stop); 2 usage; 3
refused (a release of a request not granted, a cancel of one not waiting).
`--result` is one word or phrase on one line (a tab or a newline becomes
a space: it lands in a TSV column).

`run` is `request`, `wait`, then the command on landq's own stdin, stdout
and stderr, beating meanwhile, then `release` with `ok` or `exit <s>`; it
exits with the command's status, so the lease lives exactly as long as the
command (DEC-LANDQ-8 (a), ruled). A `run` that fails before the command
starts (usage, the store, a request that ended while waiting) prints a
`landq:` or `request <N> <state>` line to stderr and exits 1, 2 or 3;
once the command started, every exit status is the command's. A signal
is velo's graceful stop: the Domain running the command ends its process
tree, and a `defer` (which may not wait for the lock) writes the mark
`requests/<N>/ended`, which the next grant pass turns into a `signal`
release, or a cancel of a request still waiting. A stop signals the
whole tree at once and the command can die first, so when the command
ends with a status a stop can cause (3.1's), `run` waits 10 seconds,
beating, for its own stop before it releases the lease (gitea #1593).
The command runs where `run` was invoked, with `LANDQ_REQUEST`, `LANDQ_BOX`, `LANDQ_SLOT`
and `LANDQ_REACH` (`local` or the ssh host) added to its environment.

- a LANDING: when tickets are queued, before it takes a batch, the daemon
  requests `--kind landing --who land-<N> --needs linux,box:<executor>
  --tier <tier>` (N and the tier the head of the queue's) whose `beat` is
  the daemon's own heartbeat file, waits for the grant, takes the batch
  and releases the lease when the batch ends (every group of a bisection
  inside the one lease; an empty take releases at once). The daemon's
  start ends every open request naming its heartbeat file (`released
  crashed`: a dead daemon's, which the new heartbeat would keep alive).
  A lease the daemon holds writes NO row: the batch's per-group rows
  (9.1) already stand. A landing lease held any other way (`lease run
  --kind landing`, 7.7) writes its row as any lease does.
- a LANE LADDER: what `ladder_wait.sh` becomes, `landq lease run --kind
  lane --who <lane> --needs linux --prefer warm:<clone> --clone <clone>
  --tier full -- tools/verify.sh ...`.

REMOTE BOXES. The state lives on `super` only, and in L5 every holder runs
there: a job for the Mac or Windows is a `lease run --needs macos ...` on
`super` whose command reaches the box (`ssh "$LANDQ_REACH" ...`). A box's
own scheduler (the Mac's launchd nightly, the Windows nightly) later
reaches the queue the same way the other way round, `ssh super landq lease
request|wait|beat|release ...`, which these verbs are shaped for; moving
those schedulers is #1578's, not L5's.
A LANE LADDER ON A REMOTE LINUX BOX (gitea #1818) is the same shape:
`lease run --needs linux,box:<box> -- sh tools/remote_ladder.sh <box>`
syncs the clone there, runs the ladder there and writes super's stamp
only for the very tree it proved (docs/dev/verify-ladder.md#a-lane-ladder-on-a-remote-box).

### 7.7 The drop-in (not switched by L5)

The live `ladder_wait.sh` and `land_queue.sh` stay until the orchestrator
switches, after the user's OK. The switch: write `boxes.tsv` (the rows
above with the real values), replace a lane's `sh notes/ladder_wait.sh &&
VELO_VERIFY_CTEST_J=4 tools/verify.sh ...` with `tools/landq.sh lease run
--kind lane --who <lane> --needs linux --prefer warm:<clone> --clone
<clone> --tier full -- env VELO_VERIFY_CTEST_J=4 tools/verify.sh ...`,
and set `DIR/hold/super` where `HOLD_LADDERS` was set. One difference:
a lane may start while a landing runs when a lane slot is free (today it
waits); the 9.1 rows measure what that costs a landing. Until the landings
move to the daemon, `land_queue.sh` holds a landing's lease by wrapping
its `land_verify.sh` in `lease run --kind landing --needs linux,box:super
--who <batch>` the same way.

## 8. The board (L6)

Built (L6). The loop board reads landq the way it reads everything else, on
its 10-minute scan: `tools/board_scan.sh --landq DIR` (the board passes
`$BOARD_LANDQ`, default `$VELO_SCRATCH/landq`) prints landq's own files as
rows: `lqticket` (each ticket not archived, every `key value` line of its
`ticket` and `state` a field, `--` between the two), `lqrequest` (each
waiting or granted request, the same way), `lqbox` (the rows of
`boxes.tsv`), `lqjob` (the `measure.tsv` rows of the last 26 hours),
`lqflag` (each flag not in `flags/done/`), `lqdaemon` (the daemon's last
heartbeat) and `lqreport` (the newest weekly report, 9.5). The scan does
no arithmetic: the board (`apps-velo/loopboard_landq.velo`) parses the
rows back with landq's own parsers and shows landq's own numbers, so the
board and `landq status`/`capacity` cannot disagree:

- the daemon's heartbeat, a warning past 5 minutes or without one;
- the capacity line per box and in total (`landq_capacity.velo`, 9.4):
  slots, capacity, demand with its landing share, utilisation, p50/p90
  wait (and per kind), the sustainable lane count, `OVER CAPACITY` in red;
- the open flags (9.3), the "ladder-time findings", newest first, ten a
  page (`/?findings=N`), each with its rule, id and what it says;
- the tickets: the live ones by number, then the ten newest ended in the
  last day, each with its issue, tier, state, position and ETA
  (`landq_store.position`, `eta_s`), since when, and the result or note;
- per box the slots its leases take of its slots and the leases (kind,
  who, request, slot, how long, flagged long), and the waiting requests
  with their position and ETA (`landq_lease.ahead_of`, `eta_of`);
- a link to the newest weekly report, `/landq/report/<week>`, which the
  board serves from `$BOARD_NOTES/landq-reports/<week>.md` under the same
  guard as a brief.

A statistics section below it (`apps-velo/loopboard_stats.velo`, #1651)
reads the same rows: per window (1 h, 6 h, 12 h, a day, a week) the
tickets landed and bounced, the bounce rate, and the bounces by cause from
the note (`conflict`, `red` split into a flake when a later ticket landed
the same commits and a real catch when none did, and fetch/other), and
the utilisation per executor as a bar chart; beside them each box's load
now and over the last day (sampled by the board itself into its own
database, not by the scan).

The section stands beside the old landing queue (`notes/land-*.out`),
which keeps its rows until the switch-over (7.7): those files then stop
being written and their rows age out. A scan older than five periods
shows no landq section rows, as for the other scanned rows. `landq
capacity` prints the same model on the command line.

## 9. Measurement and capacity (first-class; L2 writes, L6/L7 read)

### 9.1 What is recorded

`DIR/measure.tsv`, one row per JOB (a landing group or a leased job), tab
separated, appended by the daemon (landings) and by a lease's end (7.2):

```
utc  job  kind  executor  tier  who  tickets  batch_size  head  base
     wait_s  slot_s  ladder_s  load_start  mem_start_g  result  warm
```

A LEASE's row (L5), written when it is released or expires (an abandoned
or cancelled request writes one too, `slot_s` -1, so demand counts
arrivals): `job` `lease-<N>`, `kind` the request's, `executor` its box
(`-` never granted), `tier` and `who` the request's, `tickets` and
`batch_size` `-`, `head` the clone's HEAD at the end (10 hex digits, `-`
without a clone, on a box that is not `local`, or for a request a grant
pass ended: git never runs under the submit lock), `base` `-`, `wait_s` request to grant, `slot_s` grant to
the end (an expired one: to its last beat), `ladder_s` the command's own
wall time under `lease run` (-1 otherwise), `load_start` and `mem_start_g`
at the grant, `result` `ok`, `exit <s>`, `signal <n>` (the command died
of signal n; `lease run` then exits 128 + n), `signal` (a `lease run`
stopped, released by its mark), the `--result` given,
`expired`, `abandoned` or `cancelled`, and `warm` `yes` or `no` (whether
`warm.tsv` held the clone on that box at the grant; `-` without a clone).
A lease the daemon holds writes no row (7.6); its group rows' `warm` is `-`. A row
written before L5 has no `warm` column: a reader takes it as `-`.

`wait_s` is submit (or the lease request) to grant, `slot_s` grant to release,
`ladder_s` the ladder's own wall time; `tickets` the numbers in the batch
(`12,13,14`), `head` the tree's commit as `ladder_stats.sh ident` spells it,
so a job row JOINS ladder-stats.tsv's per-check rows on `(commit, tier,
context)`: the per-check times of the very ladder the job ran. Each ticket's
`state` file also carries its `wait_s`, `land_s` and batch, so `status`
answers without the TSV. A landing's row (L2): `job` is `land-<N>`, `who`
the ticket's tag, `base` and `head` 10 hex digits (`-` when nothing was
picked), `ladder_s` -1 when the ladder did not run, `load_start` and
`mem_start_g` from `/proc/loadavg` and `MemAvailable` (`-` without them),
`result` `landed`, `bounced` or `retry` (sent back to the queue once). A
batch (L4) writes one row per group that ran a ladder, its `tickets` and
`batch_size` those stacked, `who` their tags, `wait_s` the oldest's, and
`result` `split` for a red group sent to bisection; a ticket that never
reached a ladder (bounced or dropped while stacking, `result` `dropped` for
the latter) gets a row of its own, as does each ticket a resume settles.

### 9.2 Reading it at scale

Built (L7). ladder-stats.tsv is about a million rows (81 MB on
2026-11-29); nothing reads it whole on a poll. `landq measure` keeps
`DIR/trend/` up to date incrementally: `trend/offset` holds the byte
offset it read to and the file's first line (a new first line or a file
shorter than the offset is a rotation: it reads again from 0, the trend
dropped), and only whole lines are folded (a partial last line waits).
It keeps, per (tier, context, check) of a watched context (`landing`,
`lane`, `nightly`: a `hand` run's times are not comparable; DEC-LANDQ-12
(a), RULED by the user 2026-11-29), the last 60
passing runs, `trend/runs.tsv` (`tier context check at commit secs`),
and per (tier, context) the wall time of each green ladder (from its
`rung:format` to its `rung:tidy`, which every tier writes last; a red
ladder never closes), the last 400, `trend/ladders.tsv`; a ladder still
running waits in `trend/open.tsv` (a day at most). A row merged from
another box (its eighth cell, the host) is not folded. The detectors and
the weekly report read only these files. Measured on super's real file:
the first fold 1.4 to 3.9 s (with the load) at a 1.2 GB peak, a fold
with nothing new 0.5 s at 0.4 GB (the native binary; a process keeps its
high-water mark). A stats file that cannot be read is an error (`landq
measure` exits 1; the daemon says so and lands on; the capacity file is
still written). Each trend file is
replaced whole, the offset last, so a crash folds some rows twice at
worst; two measures at once are not locked against each other (the
daemon's and a hand run should not overlap). Two ladders of one ident,
tier and context at once (two clones at one HEAD) share one open entry,
so one wall is lost: rare, and accepted.

### 9.3 Growth: never silent

Built (L7). Three rules; the first two run at every `landq measure`, which
a daemon given `--stats TSV` runs after every batch and at least every 10
minutes while idle:

- PER CHECK: a check's median over the last W runs (W = 30) against its
  median over the W runs before; more than +10% and more than +2 s absolute
  is a growth FLAG. The commit is the change point of the two windows'
  runs: the split that leaves the most runs on their own side of the
  midpoint of the two medians (below it before, above it after; the first
  such split), so one slow run before the step takes no blame; the
  commit's subject (read with `git log` in `--repo`, the
  daemon's worktree) names the culprit.
- PER LADDER: each tier's wall time against its BUDGET: a landing
  (`land` tier, context `landing`) 5 minutes, a lane ladder (`full`, `lane`)
  40 minutes (`DIR/budgets.tsv`, `tier context seconds`, written with
  these two rows when missing); the median of the last ten crossing it is a
  flag, and so is the median of the last 7 days past +10% of the 7 days
  before. Where each tier stands (`<tier>/<context>: median of the last 10
  N min, budget M min`) is written to `trend/ladders.status` at every
  measure, which the board shows under the capacity lines.

- LONG JOB (L5, during a job): every grant pass checks each granted
  lease, and one running past four times its `est_s` raises a flag once
  (its state's `flagged` key): the job runs on (DEC-LANDQ-9 (a)).

A flag goes three places: a line in `landq measure` and `landq capacity`,
the board's merge queue section, and `DIR/flags/` for the orchestrator to
pick up (it files the issue; landq posts nothing but its push). A flag is a
file `DIR/flags/<utc>-<rule>-<id>` of `key value` lines (`rule`, `id`: the
series (`<tier>.<context>.<check>`), the tier (`<tier>.<context>`) or the
request, `what`: one line for the issue's title, and the numbers that
raised it, a growth's `commit`, `subject` and `since`); the orchestrator
moves a file it has acted on to `DIR/flags/done/`, so a flag is filed
once, and no new file is written while one of the same (rule, id) is in
`flags/` or in `flags/done/` raised at or after what raised it: a
growth's change point, the first of a budget's ten ladders, a week back
for a trend, a day back for OVER CAPACITY (9.4); a long-job flag's id is
its request, raised once. W, the 10% and the 2 s are DEC-LANDQ-4 (a),
ruled. The first measure over a long history raises its backlog at once
(about 60 growth flags on super's file of 2026-11-29): the orchestrator triages
it once at the switch-over, files what is real and moves every flag to
`flags/done/` (DEC-LANDQ-13 (a), RULED by the user 2026-11-29). A row
whose seconds are no time (NaN, an infinity, past 10^7) is not folded.

### 9.4 The capacity model

Per executor, over the last 24 h of measure.tsv:

```
capacity  (jobs/h) = slots * 3600 / mean slot_s           (per kind mix)
demand    (jobs/h) = landing batches/h + lane ladders/h  (arrivals, not grants)
utilisation        = demand / capacity
sustainable lanes  = (capacity - landing demand) / (lane ladders/h per lane)
```

`lane ladders/h per lane` is measured (lane ladders by `who` over hours a
lane was alive), not assumed. `landq capacity` prints the model, the queue
length, p50/p90 wait per kind and the flags. When utilisation passes 0.8 or
the queue's p90 wait passes 30 minutes:

- the batch grows adaptively: the next batch takes up to
  `min(batch_cap, max(min(2, queued), ceil(queued / 2)))` tickets (cap 6,
  and 3 when not under load; DEC-LANDQ-5 and DEC-LANDQ-10, ruled; built
  in L4, which reads the load off the store: the batches that ended in the last hour spent more than 0.8
  of it landing, or the p90 wait, over the tickets taken in the last day
  and the queued ones' waits so far, is past 30 minutes), since one
  green ladder for k tickets is the cheapest throughput there is, and the
  bisection cost of a bad ticket grows only with log2 k;
- landings stay on `--land` (a `full` ticket waits for an idle hour, unless
  marked urgent);
- the sustainable lane count is written to `DIR/capacity` and printed: the
  orchestrator caps its lanes from that number, not from a constant;
- an `OVER CAPACITY` flag says so to the orchestrator explicitly (9.3's
  three places), one per executor over and one for `all` (built in L7,
  `landq measure`).

Built (L6): `apps-velo/landq_capacity.velo`, the one copy `landq capacity`
and the board read. Its readings: the wait that decides OVER CAPACITY is
the p90 of the queue's own kinds (landings and lanes; a nightly or bench
job waits for its `--after` by design), all kinds are shown; a known
sustainable count is never below 0 (landings alone past capacity leave
none). Simplifications, named here so a reader does not mistake them for
the model: capacity does not read a box's per-kind limits or windows (the
Mac's slots count though lanes cannot use them), landing rows feed the
mean `slot_s` although a landing takes no slot, each group of a
bisection counts as a landing arrival, and a lane's rate runs from its
first request to its last end, so a lane idle for hours lowers its rate.

### 9.5 The weekly capacity report (L7)

Built (L7). `landq report [--week YYYY-Www] [--reports DIR] [--repo R]`
writes `<reports>/<week>.md` (default last week, into
`$VELO_SCRATCH/notes/landq-reports`, DEC-LANDQ-11 (a), RULED by the user
2026-11-29): the ladder wall time per tier
against its budget (ladders, median, p90, the week before and the
change), the ten checks that grew most (their two medians, the growth,
the change point's day, commit and subject, whether it is a flag), the
jobs, capacity, demand, utilisation and p50/p90 wait per executor and in
total, the sustainable lane count over the week, and the flags raised in
it. The growing checks are the trend's as it stands when the report is
written, not the week's own: a report of an old week shows today's. A
daemon given `--reports DIR` writes last week's report once it is
over (when the file is missing), and the board links the newest
(`/landq/report/<week>`, 8).

## 10. Gaps found in velo

| gap | where it went |
|-----|---------------|
| `subprocess` has no `cwd=`/`env=` | closed by #1537 S2 (3.3); DEC-LANDQ-1 (a) bridged it meanwhile |
| no process id (`os.getpid`) for a lock's owner | ruled as #1537 S6; locks here are directories with a heartbeat age instead |
| no way to set a file's times (`fs` has no `utime`), so the stale-lock takeover has no self-test | #1574 (`fs.set_times`); the daemon lock's takeover is tested by waiting out three one-second polls |
| a Process's streams cannot move into tasks of their own (a spawn refuses a Socket read off a struct field), so two streams cannot be drained concurrently | #1573; L2 reads the two in turn with bounded reads |
| `@compile_assert` does not fold const arithmetic (`lock_tries * 50 > lock_stale_s * 1000`) | #1575; the pairing is a self-test row |
| a sync callee handed a borrowed struct (or a list of structs) from a parking task declines natively (`sync-call-to-async: the callee's result may share a value with an argument it borrows`) | gitea #1599, fixed: a local list built with builtin calls (`append`, `str`, `len`) is now proved fresh, so the callee lowers; `landq_growth`'s `detect`, `report_text` and `measure_trend` still load the trend themselves, and can take it as a parameter again |
| no `os.loadavg`/available memory | read from `/proc/loadavg` and `/proc/meminfo` with `fs.read_file` (Linux executors; a remote one reports through its box probe) |

## 11. Decisions

All ruled (a) by the user (2026-11-28 and 2026-11-29): DEC-LANDQ-1 env -C
bridge (3.3; superseded: #1537 S2 removed it),
-2 a resubmit while landing refused (2.3), -3 a `full` ticket alone (6.1),
-4 the growth flag and budgets (9.3), -5 the adaptive batch (9.4), -6 a
landing stays on `super` (7.4), -7 append-only resolution (5), -8 and -9
`lease run` holds a lane's lease, a long job is flagged, never stopped
(7.6, 7.2), -10 two queued land together (6.1), -11 the weekly report in
notes/landq-reports (9.5), -12 growth series in landing, lane and nightly
only (9.2), -13 the flag backlog triaged once at the switch-over (9.3).

## 12. Finishing a slice: `tools/finish_slice.sh`

A lane's last steps used to be six hand-run commands in an order that
mattered (a rebase after the ladder rebased the ladder away; a generated file
regenerated after review was never reviewed; a lane that stopped between the
ladder and the submit left a green tree nobody landed). The script fixes the
order, regenerate, review, ladder, commit, submit, in two phases because the
review is an agent step.

```
finish_slice.sh prep [--no-build] [--no-census]
   (the lane runs velo-reviewer on the prepared tree and fixes findings)
finish_slice.sh land <msgfile> [--tier land|full] [--issue N] [--who NAME]
```

`prep` fetches the pushed master (`tools/lane_fetch.sh`), rebases the branch
onto it (`--autostash` carries an uncommitted diff; a real conflict, or a
conflict popping the autostash, stops with exit 1), builds through
`tools/capped_build.sh`, regenerates every derived file
(`check_docgen_fresh.sh --fix`), runs each census CHECK
(`ast_census.sh`, `rewind_census.sh`: a regression stops prep, to be fixed or
re-baselined by hand with a reason) and then regenerates its baseline
(`docs/reports/ast-opaque-baseline.txt`, `tools/rewind_baseline.txt`), printing
what moved so the commit message can give the reason. It checks that the
`R<n>` rows of `docs/lang/naming.md` and `naming-rulings*.md` are unique, prints the next free one, and
records the master it prepared against in `$VELO_SCRATCH/finish/<clone>/`.

`land` refuses (exit 3) a tree that was not prepared or whose master moved
since (rerun `prep`: the regeneration is the part that goes stale). It then
runs DETACHED (`setsid nohup`, log `land.log`; `--foreground` stays attached):
the full ladder under the landq lease (the command of `notes/lane-common.txt`,
through the main repo's `tools/landq.sh`), a check that the ladder left its
green stamp, `git add -A` and `git commit -F <msgfile>`, `landq submit` of every
commit of the branch above the prepared master (`--tier` is the submit's tier,
default `land`), and prints `TICKET <n>`. `result` is `running`, then `green
commit=<sha> ticket=<n>`, `red` (nothing committed or submitted) or
`submit-failed`; `finish_slice.sh status` prints it with the prepared master.

`tools/finish_slice_selftest.sh` (ctest `finish_slice_tooling`) runs both phases
over a fake main repo and a clone, with the build, docgen, census, ladder,
stamp check and submit replaced by the script's `FINISH_SLICE_*` seams (test-only).
