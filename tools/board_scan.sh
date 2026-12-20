#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# What the loop board (apps-velo/loopboard.velo) reads from git and from
# files on a poll of its own, instead of being told: the landings, the
# landing queue and the lanes with each clone's state. The board has no git
# and no readlink, so this script does it and the board parses the answer.
#
#   board_scan.sh [--proc DIR] --main DIR --notes DIR [--lane-days N]
#                 [--landq DIR] [--clone PATH]...
#
# Prints tab-separated rows (a field's tabs and newlines are spaces), times
# in UTC ISO 8601:
#   landing  hash  time  issue  subject
#       the newest 300 commits of origin/master (what the git host has) as
#       landq's landing worktree sees it: landq pushes from there, so its
#       origin/master moves with every landing, while the main repo's only
#       moves when someone fetches (so: as of landq's last fetch or push).
#       The repo is $BOARD_SCAN_LANDED_REPO (an error if it has no
#       origin/master), else <landq DIR>/wt (else $VELO_SCRATCH/landq/wt when
#       --landq is not given) if it has an origin/master, else --main (a box
#       without landq). Never fetches.
#       issue is the `(gitea #N)` of the subject, 0 for none
#   queue  batch  state  time  clone  commits  note
#       from $notes/land-<batch>.out: state `queued` or `landing` (the batch
#       $notes/LANDING.lock names) for a run with no verdict that was written
#       to in the last 6 hours, `failed` for a STOP or a nonzero `land rc=`
#       within the last 12 hours and not followed by a push from
#       the same clone; a landed batch is a landing, not a row
#   lane  name orch issue model clone branch box brief state started updated
#         report gbranch ahead dirty headtime stamp ladder
#       one per manifest of $notes/lanes (tools/lane.sh; a done lane only for
#       --lane-days days, default 7) with its clone's own state: the branch
#       checked out, commits ahead of gitea/master (else origin/master), the
#       count of modified tracked files, the last commit's time, the time of
#       build/.velo-green-stamp, and `running`/`waiting` for a tools/verify.sh
#       or ladder_wait.sh whose cwd is the clone; a field it cannot read is
#       empty
#   clone  path gbranch ahead dirty headtime stamp ladder
#       the same state of each --clone PATH (the board passes the clones of
#       the lanes that were posted, which have no manifest)
# and with --landq DIR, the merge queue's own files (apps-velo/landq.velo,
# docs/landq-design.md section 8), which the board reads with landq's code:
#   lqticket  number  <ticket's lines>...  --  <state's lines>...
#       each ticket not archived, every `key value` line of its two files a
#       field
#   lqrequest  number  <request's lines>...  --  <state's lines>...
#       each request that is waiting or granted
#   lqbox  <the 17 cells of a boxes.tsv row>
#   lqjob  <the cells of a measure.tsv row>   the rows of the last 26 hours
#   lqflag  name  <the flag's lines>...      each flag not in flags/done/
#   lqladder  line                           where a tier's ladders stand
#       against their budget (trend/ladders.status, `landq measure`)
#   lqdaemon  time                           the daemon's last heartbeat
#   lqreport  week                           the newest weekly report,
#       $notes/landq-reports/<week>.md
#   lqdiff  number  files  added  deleted    a landed ticket's diff: the
#       net `git diff --numstat` over its commits as the lane submitted them,
#       before landq's pick (a binary file's lines count 0); none when a
#       commit is not in the repo
# Reads git with optional locks off and writes nothing: a lane's own git
# commands never wait on it.
#
# Exit: 0; 2 usage.
set -u

proc=/proc
main=""
notes=""
lane_days=7
landq=""
clones=""
while [ $# -gt 0 ]; do
    case $1 in
    --proc) [ $# -ge 2 ] || exit 2; proc=$2; shift 2 ;;
    --main) [ $# -ge 2 ] || exit 2; main=$2; shift 2 ;;
    --notes) [ $# -ge 2 ] || exit 2; notes=$2; shift 2 ;;
    --lane-days) [ $# -ge 2 ] || exit 2; lane_days=$2; shift 2 ;;
    --landq) [ $# -ge 2 ] || exit 2; landq=$2; shift 2 ;;
    --clone) [ $# -ge 2 ] || exit 2; clones="$clones$2
"; shift 2 ;;
    *) echo "usage: board_scan.sh [--proc DIR] --main DIR --notes DIR [--lane-days N] [--landq DIR] [--clone PATH]..." >&2; exit 2 ;;
    esac
done
[ -n "$main" ] && [ -n "$notes" ] || {
    echo "usage: board_scan.sh [--proc DIR] --main DIR --notes DIR [--lane-days N] [--landq DIR] [--clone PATH]..." >&2
    exit 2
}
case $lane_days in "" | *[!0-9]*) exit 2 ;; esac

GIT_OPTIONAL_LOCKS=0
export GIT_OPTIONAL_LOCKS

iso() {
    case $1 in
    "" | *[!0-9]*) printf '' ;;
    *) date -u -d "@$1" +%Y-%m-%dT%H:%M:%SZ 2>/dev/null ;;
    esac
}

clean() {
    printf '%s' "$1" | tr '\t\n\r' '   '
}

tab=$(printf '\t')

landed=""
if [ -n "${BOARD_SCAN_LANDED_REPO:-}" ]; then
    landed=$BOARD_SCAN_LANDED_REPO
elif [ -n "$landq" ]; then
    cand=$landq/wt
elif [ -n "${VELO_SCRATCH:-}" ]; then
    cand=$VELO_SCRATCH/landq/wt
fi
if [ -z "$landed" ] && [ -n "${cand:-}" ] &&
    git -C "$cand" rev-parse -q --verify origin/master >/dev/null 2>&1; then
    landed=$cand
fi
[ -n "$landed" ] || landed=$main
git -C "$landed" rev-parse -q --verify origin/master >/dev/null 2>&1 || {
    echo "board_scan: no origin/master in $landed" >&2
    exit 1
}

# --- landings -----------------------------------------------------------------
git -C "$landed" log origin/master -n 300 --format='%h%x09%ct%x09%s' 2>/dev/null |
    while IFS=$tab read -r h ct subj; do
        issue=$(printf '%s' "$subj" | sed -n 's/.*gitea #\([0-9][0-9]*\).*/\1/p' | tail -n 1)
        printf 'landing\t%s\t%s\t%s\t%s\n' "$h" "$(iso "$ct")" "${issue:-0}" "$(clean "$subj")"
    done

# --- the queue ----------------------------------------------------------------
# A land-*.out holds one or more batches, each opened by a `== <time> batch
# <tag> (<tier>) from <clone>: <commits>` line and closed by a PUSHED or STOP
# line (or by neither while it runs). Per batch: tag, state (pushed, failed,
# open), clone, commits, note.
batches() {
    awk -F'\n' '
    function flush() { if (tag != "") printf "%s\t%s\t%s\t%s\t%s\n", tag, st, clone, commits, note; tag = "" }
    /^== [^ ]+ batch [^ ]+ \([a-z]+\) from / {
        flush()
        line = $0
        sub(/^== [^ ]+ batch /, "", line)
        tag = line; sub(/ .*/, "", tag)
        sub(/^[^ ]+ \([a-z]+\) from /, "", line)
        clone = line; sub(/: [^:]*$/, "", clone)
        commits = line; sub(/^.*: /, "", commits)
        st = "open"; note = ""
        next
    }
    /^== batch [^ ]+ PUSHED/ { if (tag != "") st = "pushed"; next }
    /^STOP/ { if (tag != "" && st == "open") { st = "failed"; note = $0 } next }
    /^land rc=/ { rc = $0; sub(/^land rc=/, "", rc); if (tag != "" && st == "open" && rc != "0") { st = "failed"; note = "land rc=" rc } next }
    /^verify:/ { if (tag != "" && st == "open") note = substr($0, 1, 120); next }
    END { flush() }' "$1" 2>/dev/null
}

lock_pid=$(head -n 1 "$notes/LANDING.lock" 2>/dev/null | tr -d '\n')
holder=""
if [ -n "$lock_pid" ] && kill -0 "$lock_pid" 2>/dev/null; then
    holder=$(tail -n 1 "$notes/LANDING.lock" 2>/dev/null | sed -n 's/^[^ ]* //p' | tr -d '\n')
fi
now_s=$(date +%s)
all=""
for f in "$notes"/land-*.out; do
    [ -f "$f" ] || continue
    mt=$(stat -L -c %Y "$f" 2>/dev/null) || continue
    [ $((now_s - mt)) -le 172800 ] || continue
    all="$all$(batches "$f" | awk -F'\t' -v mt="$mt" '{ print mt "\t" $0 }')
"
done
# A failure of a clone before a later push of the same clone was retried.
printf '%s' "$all" | while IFS="$tab" read -r mt tag st clone commits note; do
    [ -n "$tag" ] || continue
    age=$((now_s - mt))
    case $st in
    pushed) continue ;;
    failed)
        [ "$age" -le 43200 ] || continue
        later=$(printf '%s' "$all" | awk -F'\t' -v c="$clone" -v t="$mt" '$4 == c && $3 == "pushed" && $1 > t { print "1"; exit }')
        [ -z "$later" ] || continue
        ;;
    *)
        [ "$age" -le 21600 ] || continue
        st=queued
        [ "$holder" = "$tag" ] && st=landing
        ;;
    esac
    printf 'queue\t%s\t%s\t%s\t%s\t%s\t%s\n' "$(clean "$tag")" "$st" "$(iso "$mt")" \
        "$(clean "$clone")" "$(clean "$commits")" "$(clean "$note")"
done

# --- lanes --------------------------------------------------------------------
# The cwd of every ladder process: `<kind> <cwd>` per line.
ladders=""
for d in "$proc"/[0-9]*; do
    a=$({ tr '\0' ' ' <"$d/cmdline"; } 2>/dev/null) || continue
    case $a in
    "sh tools/verify.sh"* | "/bin/sh tools/verify.sh"*) kind=running ;;
    "sh "*/ladder_wait.sh" "* | "/bin/sh "*/ladder_wait.sh" "*) kind=waiting ;;
    *) continue ;;
    esac
    ladders="$ladders$kind$tab$(readlink "$d/cwd" 2>/dev/null)
"
done

field() {
    sed -n "s/^$1=//p" "$2" 2>/dev/null | head -n 1
}

# The six tab-separated fields of a clone's state, empty ones when it is not a
# git clone: branch, commits ahead, modified files, last commit, green stamp,
# ladder.
clone_state() {
    c=$1
    gb="" ahead="" dirty="" ht="" stamp="" lad=""
    if [ -n "$c" ] && { [ -d "$c/.git" ] || [ -f "$c/.git" ]; }; then
        gb=$(git -C "$c" rev-parse --abbrev-ref HEAD 2>/dev/null)
        base=gitea/master
        git -C "$c" rev-parse -q --verify "$base" >/dev/null 2>&1 || base=origin/master
        ahead=$(git -C "$c" rev-list --count "$base..HEAD" 2>/dev/null)
        dirty=$(git -C "$c" status --porcelain --untracked-files=no 2>/dev/null | wc -l | tr -d ' ')
        ht=$(iso "$(git -C "$c" log -1 --format=%ct 2>/dev/null)")
        stamp=$(iso "$(stat -L -c %Y "$c/build/.velo-green-stamp" 2>/dev/null)")
        cc=$(cd "$c" 2>/dev/null && pwd -P)
        lad=$(printf '%s' "$ladders" | awk -F'\t' -v c="${cc:-$c}" '$2 == c { print $1 }' | sort | head -n 1)
    fi
    printf '%s\t%s\t%s\t%s\t%s\t%s' "$(clean "$gb")" "$ahead" "$dirty" "$ht" "$stamp" "$lad"
}

for f in "$notes"/lanes/*.lane; do
    [ -f "$f" ] || continue
    st=$(field state "$f")
    if [ "$st" = done ]; then
        mt=$(stat -L -c %Y "$f" 2>/dev/null) || continue
        [ $((now_s - mt)) -le $((lane_days * 86400)) ] || continue
    fi
    clone=$(field clone "$f")
    state=$(clone_state "$clone")
    printf 'lane'
    for k in name orch issue model clone branch box brief state started updated report; do
        printf '\t%s' "$(clean "$(field $k "$f")")"
    done
    printf '\t%s\n' "$state"
done

# --- the merge queue (landq) ---------------------------------------------------
# A `key value` file's lines as tab-separated fields (a value holds no tab).
kv() {
    tr '\t' ' ' <"$1" 2>/dev/null | awk 'NF { printf "\t%s", $0 }'
}

# lq_diff <ticket> <sha>...: the ticket's `lqdiff` row. The commits are a
# lane's chain as submitted (finish_slice.sh: prepared..HEAD), so the net
# `git diff --numstat` from the first one's parent to the last one is the
# diff (a rename one file); commits that are no chain are summed one by one.
# No row unless every commit is in the repo.
lq_diff() {
    t=$1
    shift
    for s in "$@"; do
        git -C "$landed" cat-file -e "$s^{commit}" 2>/dev/null || return 0
    done
    first=$1
    eval "last=\${$#}"
    if git -C "$landed" merge-base --is-ancestor "$first" "$last" 2>/dev/null &&
        git -C "$landed" rev-parse -q --verify "$first^" >/dev/null 2>&1; then
        git -C "$landed" diff --numstat "$first^" "$last" 2>/dev/null
    else
        for s in "$@"; do git -C "$landed" show --numstat --format= "$s" 2>/dev/null; done
    fi | awk -F'\t' -v n="$t" 'NF >= 3 { if ($1 ~ /^[0-9]+$/) a += $1; if ($2 ~ /^[0-9]+$/) d += $2; f[$3] = 1 }
        END { k = 0; for (x in f) k++; if (k > 0) printf "lqdiff\t%s\t%d\t%d\t%d\n", n, k, a, d }'
}

if [ -n "$landq" ] && [ -d "$landq" ]; then
    for d in "$landq"/tickets/*/; do
        n=$(basename "$d")
        case $n in "" | *[!0-9]*) continue ;; esac
        [ -f "$d/ticket" ] && [ -f "$d/state" ] || continue
        printf 'lqticket\t%s%s\t--%s\n' "$n" "$(kv "$d/ticket")" "$(kv "$d/state")"
        grep -qx 'state landed' "$d/state" 2>/dev/null || continue
        shas=$(sed -n 's/^shas //p' "$d/state" | tr ',' ' ')
        [ -n "$shas" ] || continue
        # shellcheck disable=SC2086 # the commits are words
        lq_diff "$n" $shas
    done
    for d in "$landq"/requests/*/; do
        n=$(basename "$d")
        case $n in "" | *[!0-9]*) continue ;; esac
        [ -f "$d/request" ] && [ -f "$d/state" ] || continue
        grep -qxE 'state (waiting|granted)' "$d/state" 2>/dev/null || continue
        printf 'lqrequest\t%s%s\t--%s\n' "$n" "$(kv "$d/request")" "$(kv "$d/state")"
    done
    awk -F'\t' 'NF >= 17 && $1 != "id" && $1 !~ /^#/ { printf "lqbox\t%s\n", $0 }' "$landq/boxes.tsv" 2>/dev/null
    since=$(iso $((now_s - 93600)))
    awk -F'\t' -v s="$since" 'NF >= 16 && $1 >= s { printf "lqjob\t%s\n", $0 }' "$landq/measure.tsv" 2>/dev/null
    for f in "$landq"/flags/*; do
        [ -f "$f" ] || continue
        printf 'lqflag\t%s%s\n' "$(clean "$(basename "$f")")" "$(kv "$f")"
    done
    awk 'NF { printf "lqladder\t%s\n", $0 }' "$landq/trend/ladders.status" 2>/dev/null
    beat=$(iso "$(stat -L -c %Y "$landq/daemon.lock/beat" 2>/dev/null)")
    [ -z "$beat" ] || printf 'lqdaemon\t%s\n' "$beat"
    week=$(ls "$notes"/landq-reports/*.md 2>/dev/null | sed 's#.*/##; s#\.md$##' | sort | tail -n 1)
    [ -z "$week" ] || printf 'lqreport\t%s\n' "$(clean "$week")"
fi

printf '%s' "$clones" | while IFS= read -r c; do
    [ -n "$c" ] || continue
    printf 'clone\t%s\t%s\n' "$(clean "$c")" "$(clone_state "$c")"
done
exit 0
