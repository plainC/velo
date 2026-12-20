#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The shell side of the loop board, apps-velo/loopboard.velo (gitea #1350).
#
#   board.sh init <writer-id> [orchestrator|user|box]  mint a writer's token
#   board.sh start --port N [--bind-all] [--gitea URL]  build and start the board
#                                    (--gitea defaults to $BOARD_GITEA)
#   board.sh stop | status
#   board.sh backup <out.db>                        a consistent snapshot of board.db
#   board.sh dec <id> <issue> <question> <recommendation> [<option>...]
#   board.sh ruling <id>                            the ruling, or "open"
#   board.sh lane name=X state=working|ladder-waiting|held|done issue=N
#                 model=M clone=PATH branch=B report=TEXT [brief=NAME]
#                 [box=NAME[,NAME]]      the box(es) it runs on (kept when
#                                        omitted, `box=-` clears it)
#   board.sh lane-remove <name>
#   board.sh milestone name=0.1.4 [state=open|closed] [due=YYYY-MM-DD] [pos=N]
#                 made, or updated by the orchestrator that made it (a field
#                 left out is kept; due= clears the date)
#   board.sh epic [id=N] title=TEXT [source=gitea|board] [issue=N]
#                 [milestone=NAME] [state=queued|parked|done] [brief=NAME]
#                 [reason=TEXT]   (id 0 adds; a gitea issue already mirrored
#                                  is updated; a field left out is kept)
#   board.sh epic-queue epic=N lane=X pos=M         the epic to place M of X's queue
#   board.sh epic-move epic=N pos=M                 ... of its own lane's queue
#   board.sh epic-advance lane=X     X's current epic done, its first queued one
#                                    current (a parked one is passed over)
#   board.sh slice [id=N] epic=N pos=N issue=N title=TEXT model=M
#                 [state=planned|active|landed] [brief=NAME]  (id 0 adds)
#   board.sh slice-move id=N pos=M                  the slice to place M of its epic
#   board.sh plan / plan-move      the slice commands' former names, kept as
#                 aliases for now: `plan lane=X` (no epic) puts the slice in
#                 X's current epic, else its first queued one, else a new
#                 board epic named X
#   board.sh queue [id=N] lane=X issue=N commits=H... state=queued|landing|...
#                  [note=TEXT]                     (id 0, the default, adds)
#   board.sh landing queue_id=N hash=H issue=N ladder=LINE review=LINE ok=1|0
#                 [subject=TEXT]         the commit's subject line
#   board.sh issue-sync N [N...]    copy gitea issue N (title, state, body, the
#                 last 20 comments) onto the board, as /issue/N: read with the
#                 gitea token, posted by BOARD_WRITER; the board never holds
#                 the gitea token. Run by `slice state=active` and `landing`
#                 for their issue (a failure there only warns).
#   board.sh signout-all                            end every browser sign-in
#   board.sh box name=ID cores=N load=X memfree_gb=X pressure=normal|warn|critical|unknown
#                disk_gb=X ladders=N slots=N nightly_rc=N nightly_age_s=N
#                [role=control|work]                (work unless it was set)
#                [host=HOSTNAME platform=TEXT]      the row's real name and
#                                                   platform (kept when omitted)
#                a box writer's own row (-1: none)
#
# The gitea token for issue-sync is read from $BOARD_GITEA_TOKEN_FILE (default
# $BOARD_SECRETS/gitea-token) and handed to curl on stdin, never put on a command
# line or printed; the API is $BOARD_GITEA_API (default a placeholder on
# localhost: a real deployment sets it, and BOARD_GITEA for the issue links, in
# the environment or in ~/.config/velo/board.env).
#
# A brief NAME (a-z, 0-9, -) links the row to /brief/NAME, which shows
# $BOARD_NOTES/brief-NAME.txt (default $VELO_SCRATCH/notes); the page also
# lists $BOARD_BENCH (default $VELO_SCRATCH/idle-bench) and the release
# reports under $BOARD_REPORTS (default docs/reports), and refuses to show a
# file that holds a token from the secrets dir below.
#
# The board reads the rest itself every BOARD_SCAN_PERIOD seconds (default
# 600) through tools/board_scan.sh: the landings (the origin/master log of
# landq's worktree, $BOARD_SCAN_LANDED_REPO to name another repo; else the
# main repo's), the landing queue (notes/land-*.out, LANDING.lock) and
# the lanes (a manifest each in $BOARD_NOTES/lanes, written by
# tools/lane.sh, with each clone's own git state and green stamp), and the
# merge queue's tickets, leases, measurements and flags from $BOARD_LANDQ
# (default $VELO_SCRATCH/landq; tools/landq.sh) with its weekly reports
# from $BOARD_NOTES/landq-reports. An
# orchestrator posts DECs and runs lane.sh; `lane` and `landing` below still
# work and a manifest and a posted lane of one name are one lane, the newer
# write's fields.
#
# The page's box section reads this box live (BOARD_PROC, default /proc; the
# Windows nightly's verdict, which tools/windows_nightly.sh leaves at
# $VELO_SCRATCH/nightly-win/latest.verdict; the
# LANDING.lock at $BOARD_NOTES/LANDING.lock; tools/box_probe.sh every 30 s
# for the lane ladders and the scratch volume's free space) and shows each
# box writer's pushed row (tools/macos/box_report.sh and
# tools/windows/box_report.ps1, whose headers say how to install them) and the backups' age from $BOARD_BACKUP_STATUS
# (default $VELO_SCRATCH/backup/status.tsv). A box writer may write its own
# row and nothing else; a retired box's row stays (red) until it is deleted
# from the `box` table of board.db with the board stopped.
#
# A token lives in ~/.config/velo/board-<writer-id>.secret (mode 0600), with
# its Authorization header line beside it in board-<writer-id>.header (0600),
# and is never printed or put on a command line: the board stores its sha1
# only, and curl reads the header from that file. Writes name their writer
# with BOARD_WRITER=<writer-id>. With --bind-all a token crosses the LAN in
# cleartext: use it on a trusted network only. The user signs in once per
# browser at /signin with the user token; the board keeps that browser's
# session in a cookie, and signout-all (an orchestrator) ends every session.
#
# State: $VELO_SCRATCH/board/ (board.db, the native binary, board.pid,
# board.port, board.log). The board binds 127.0.0.1 unless --bind-all; the
# port is the caller's choice, there is no default. BOARD_URL overrides the
# address writes and reads go to. board.pid is only a record: status and stop
# act on the board server that LISTENS on board.port (lsof, else ss), and
# start refuses a port that already answers.
#
# Exit: 0 done; 1 the command failed; 2 usage.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
# shellcheck source=tools/scratch_root.sh
. "$root/tools/scratch_root.sh"
state=${BOARD_STATE:-$VELO_SCRATCH/board}
build=${BOARD_BUILD:-$root/build}
velo=$build/src/velo
secrets=${BOARD_SECRETS:-$HOME/.config/velo}

# The tracker's address comes from the environment, else from the keys
# BOARD_GITEA (the issue-link base) and BOARD_GITEA_API of $BOARD_ENV_FILE
# (default ~/.config/velo/board.env, KEY=value lines, outside the repository);
# with neither, the placeholder on localhost is used and a command that needs
# the tracker says so on stderr. The file is read, never executed.
board_env=${BOARD_ENV_FILE:-$HOME/.config/velo/board.env}
if [ -r "$board_env" ]; then
    for key in BOARD_GITEA BOARD_GITEA_API; do
        eval "set_already=\${$key+x}"
        if [ -z "$set_already" ]; then
            val=$(sed -n "s/^$key=//p" "$board_env" | tail -n 1)
            if [ -n "$val" ]; then
                eval "$key=\$val"
                export "$key"
            fi
        fi
    done
fi
board_note_placeholder() {
    echo "board.sh: $1 is not set (environment or $board_env): using the localhost placeholder" >&2
}
db=$state/board.db
bin=$state/loopboard

usage() {
    sed -n '5,50p' "$0" | sed 's/^# \{0,1\}//' >&2
    exit 2
}

die() {
    echo "board: $*" >&2
    exit 1
}

# The process name of the board's server (BOARD_COMM names a stand-in).
comm=${BOARD_COMM:-loopboard}

is_board() {
    [ "$(basename "$(ps -p "$1" -o comm= 2>/dev/null || :)")" = "$comm" ]
}

# The pids listening on TCP port $1 (lsof, else ss).
listeners() {
    if command -v lsof >/dev/null 2>&1; then
        lsof -nP "-iTCP:$1" -sTCP:LISTEN -t 2>/dev/null || :
    elif command -v ss >/dev/null 2>&1; then
        ss -Htlnp "sport = :$1" 2>/dev/null | sed -n 's/.*pid=\([0-9][0-9]*\).*/\1/p'
    fi
}

# The board server listening on port $1: its pid, "" for none. The recorded
# pid is only a record: a server started another way, or one that took over
# the port, is the one that answers.
serving_pid() {
    for c in $(listeners "$1"); do
        if is_board "$c"; then
            echo "$c"
            return 0
        fi
    done
}

answers() {
    curl -s --max-time 2 -o /dev/null "http://127.0.0.1:$1/lanes.json"
}

board_url() {
    if [ -n "${BOARD_URL:-}" ]; then
        printf '%s\n' "$BOARD_URL"
    elif [ -f "$state/board.port" ]; then
        printf 'http://127.0.0.1:%s\n' "$(cat "$state/board.port")"
    else
        die "no board is running here (board.sh start) and BOARD_URL is unset"
    fi
}

# The native board, rebuilt when a source or the velo binary is newer.
build_board() {
    src=$root/apps-velo/loopboard.velo
    [ -x "$velo" ] || die "no velo binary at $velo (cmake --build build)"
    fresh=1
    [ -x "$bin" ] && [ "$bin" -nt "$velo" ] || fresh=0
    for f in "$root"/apps-velo/loopboard*.velo; do
        case $f in *_selftest.velo | *_test.velo) continue ;; esac # not the board
        [ "$fresh" -eq 1 ] && [ "$bin" -nt "$f" ] || fresh=0
    done
    [ "$fresh" -eq 0 ] || return 0
    "$velo" --emit-c "$src" >"$state/loopboard.c" ||
        die "velo --emit-c failed for $src"
    # The same entry point the parity harness links: it passes argv through.
    cat "$root/tests/system/codegen_driver.c" >>"$state/loopboard.c"
    libs=$(sh "$root/tools/runtime_archives.sh" --link "$build")
    [ -n "$libs" ] || die "no runtime archives under $build"
    extra=$("$velo" --link-libs "$src" | tr '\n' ' ')
    # shellcheck disable=SC2086
    ${CC:-cc} -std=c11 -O2 -I "$root/include" "$state/loopboard.c" \
        $libs -lm -lpthread $extra -o "$bin" ||
        die "cannot compile the board"
}

# Sends a write: POST <path> with the JSON body on stdin, as $BOARD_WRITER.
# Prints the board's answer; a refused write (an HTTP error) exits 1.
post() {
    writer=${BOARD_WRITER:-}
    [ -n "$writer" ] || die "set BOARD_WRITER to your writer id"
    hdr=$secrets/board-$writer.header
    [ -r "$hdr" ] || die "no token for $writer ($hdr; board.sh init)"
    url=$(board_url)
    rc=0
    curl -sS --fail-with-body --max-time 10 -H @"$hdr" \
        -H 'Content-Type: application/json' --data-binary @- "$url$1" || rc=$?
    echo
    [ "$rc" -eq 0 ] || exit 1
}

# A JSON object of key=value arguments: the keys in $1 (comma-separated) are
# integers, those in $2 booleans (1/0), those in $3 floats, the rest strings;
# $4... the pairs.
kv_json() {
    python3 -I -c 'import json, sys
ints, bools, floats = (set(a.split(",")) for a in sys.argv[1:4])
out = {}
for kv in sys.argv[4:]:
    k, sep, v = kv.partition("=")
    if not sep:
        sys.exit("board: not key=value: " + kv)
    try:
        out[k] = int(v) if k in ints else (v == "1") if k in bools else float(v) if k in floats else v
    except ValueError:
        sys.exit("board: not a number: " + kv)
print(json.dumps(out))' "$@"
}

# A JSON string literal of $1.
json_str() {
    python3 -I -c 'import json, sys; print(json.dumps(sys.argv[1]))' "$1"
}

# GET $1 into file $2 with the gitea token, which curl reads from stdin.
gitea_get() {
    printf 'header = "Authorization: token %s"\n' "$(tr -d '\n' <"$tokfile")" |
        curl -K - -sS --fail --max-time 20 "$1" -o "$2"
}

# Copies gitea issue $1 onto the board (`POST /issue/N`). The gitea token goes
# to curl through a header file, never an argument.
issue_sync() {
    n=$1
    case $n in "" | *[!0-9]*) die "an issue number is digits" ;; esac
    [ -n "${BOARD_GITEA_API:-}" ] || board_note_placeholder BOARD_GITEA_API
    api=${BOARD_GITEA_API:-http://localhost:3000/api/v1/repos/owner/velo}
    tokfile=${BOARD_GITEA_TOKEN_FILE:-$secrets/gitea-token}
    [ -r "$tokfile" ] || die "no gitea token at $tokfile"
    tmp=$(umask 077 && mktemp -d "${TMPDIR:-/var/tmp}/board-sync.XXXXXX") ||
        die "cannot make a temp dir"
    [ -d "$tmp" ] || die "cannot make a temp dir"
    trap 'rm -rf "$tmp"' EXIT
    trap 'rm -rf "$tmp"; exit 1' HUP INT TERM
    # The token reaches curl on stdin only: never an argument, never a file.
    gitea_get "$api/issues/$n" "$tmp/issue.json" || die "cannot read gitea issue $n"
    gitea_get "$api/issues/$n/comments" "$tmp/comments.json" ||
        die "cannot read the comments of gitea issue $n"
    python3 -I -c 'import json, sys
i = json.load(open(sys.argv[1]))
c = json.load(open(sys.argv[2]))
print(json.dumps({"title": i["title"], "state": i["state"], "body": i.get("body") or "",
    "comments": [{"author": (x.get("user") or {}).get("login", ""), "created_at": x["created_at"],
                  "body": x.get("body") or ""} for x in c[-20:]]}))' \
        "$tmp/issue.json" "$tmp/comments.json" >"$tmp/post.json" ||
        die "gitea issue $n is not what the board expects"
    post "/issue/$n" <"$tmp/post.json"
}

# The issue= value among key=value arguments, "" when none; and whether
# state=active is among them.
arg_issue() {
    for kv in "$@"; do
        case $kv in issue=*) printf '%s\n' "${kv#issue=}" ;; esac
    done | tail -n 1
}
arg_active() {
    for kv in "$@"; do
        [ "$kv" = state=active ] && return 0
    done
    return 1
}

# Refreshes the copy of the issue a write names: best effort, a failure
# only warns (the write it follows has landed).
sync_after() {
    n=$(arg_issue "$@")
    case $n in "" | 0 | *[!0-9]*) return 0 ;; esac
    (issue_sync "$n" >/dev/null) ||
        echo "board: warning: the copy of issue $n was not refreshed" >&2
}

cmd=${1:-}
[ -n "$cmd" ] || usage
shift
mkdir -p "$state"

case $cmd in
init)
    [ $# -ge 1 ] || usage
    id=$1
    role=${2:-orchestrator}
    case $role in orchestrator | user | box) ;; *) usage ;; esac
    case $id in *[!A-Za-z0-9_-]* | "") die "a writer id is letters, digits, - and _" ;; esac
    (umask 077 && mkdir -p "$secrets")
    secret=$secrets/board-$id.secret
    if [ ! -f "$secret" ]; then
        (umask 077 && od -An -N32 -tx1 /dev/urandom | tr -d ' \n' >"$secret")
    fi
    chmod 600 "$secret"
    (umask 077 && printf 'Authorization: Bearer %s\n' "$(cat "$secret")" \
        >"$secrets/board-$id.header")
    chmod 600 "$secrets/board-$id.header"
    hash=$(tr -d '\n' <"$secret" | sha1sum | cut -d' ' -f1)
    build_board
    "$bin" add-writer --db "$db" --id "$id" --role "$role" --hash "$hash" \
        >"$state/add-writer.log" 2>&1 || {
        cat "$state/add-writer.log" >&2
        die "cannot register $id"
    }
    echo "board: writer $id ($role), token in $secret"
    ;;
start)
    port=""
    bind=""
    gitea=""
    while [ $# -gt 0 ]; do
        case $1 in
        --port)
            [ $# -ge 2 ] || usage
            port=$2
            shift 2
            ;;
        --bind-all) bind=--bind-all; shift ;;
        --gitea)
            [ $# -ge 2 ] || usage
            gitea=$2
            shift 2
            ;;
        *) usage ;;
        esac
    done
    gitea=${gitea:-${BOARD_GITEA:-}}
    case $port in "" | *[!0-9]*) die "start needs --port N (there is no default)" ;; esac
    if [ -f "$state/board.pid" ] && kill -0 "$(cat "$state/board.pid")" 2>/dev/null; then
        die "already running (pid $(cat "$state/board.pid"))"
    fi
    if answers "$port"; then
        die "port $port is already served (pid $(serving_pid "$port")): board.sh stop first"
    fi
    build_board
    [ -n "$gitea" ] || board_note_placeholder BOARD_GITEA
    # shellcheck disable=SC2086
    nohup "$bin" serve --port "$port" --db "$db" $bind ${gitea:+--gitea "$gitea"} \
        --stats "${BOARD_STATS:-$VELO_SCRATCH/ladder-stats.tsv}" \
        --nightly "${BOARD_NIGHTLY:-$VELO_SCRATCH/nightly-wrapper.log}" \
        --notes "${BOARD_NOTES:-$VELO_SCRATCH/notes}" \
        --bench "${BOARD_BENCH:-$VELO_SCRATCH/idle-bench}" \
        --reports "${BOARD_REPORTS:-$root/docs/reports}" \
        --secrets "$secrets" \
        --proc "${BOARD_PROC:-/proc}" \
        --lock "${BOARD_NOTES:-$VELO_SCRATCH/notes}/LANDING.lock" \
        --backup-status "${BOARD_BACKUP_STATUS:-$VELO_SCRATCH/backup/status.tsv}" \
        --scratch "$VELO_SCRATCH" \
        --probe "$root/tools/box_probe.sh" \
        --main "${BOARD_MAIN:-$root}" \
        --scan "$root/tools/board_scan.sh" \
        --scan-period "${BOARD_SCAN_PERIOD:-600}" \
        --landq "${BOARD_LANDQ:-$VELO_SCRATCH/landq}" \
        --token-stats "${BOARD_TOKEN_STATS:-$VELO_SCRATCH/transcript-stats.tsv}" \
        >>"$state/board.log" 2>&1 </dev/null &
    pid=$!
    # Up only once it answers: a port in use leaves no pid behind.
    tries=0
    until curl -s --max-time 1 -o /dev/null "http://127.0.0.1:$port/lanes.json"; do
        tries=$((tries + 1))
        if [ "$tries" -ge 30 ] || ! kill -0 "$pid" 2>/dev/null; then
            kill "$pid" 2>/dev/null || :
            tail -5 "$state/board.log" >&2
            die "the board did not come up on port $port"
        fi
        sleep 0.2
    done
    echo "$pid" >"$state/board.pid"
    echo "$port" >"$state/board.port"
    echo "board: started (pid $pid, port $port${bind:+, every interface})"
    ;;
stop)
    [ -f "$state/board.pid" ] || [ -f "$state/board.port" ] || die "not running"
    targets=
    if [ -f "$state/board.pid" ]; then
        rec=$(cat "$state/board.pid")
        # Only the board itself: a stale pid may name another process by now.
        if is_board "$rec"; then
            targets=" $rec"
        fi
    fi
    # The server on the port is the real one, whatever pid was recorded.
    if [ -f "$state/board.port" ]; then
        live=$(serving_pid "$(cat "$state/board.port")")
        if [ -n "$live" ] && [ "$live" != "${targets# }" ]; then
            targets="$targets $live"
        fi
    fi
    for pid in $targets; do
        kill "$pid" 2>/dev/null || :
        tries=0
        while kill -0 "$pid" 2>/dev/null && [ "$tries" -lt 50 ]; do
            tries=$((tries + 1))
            sleep 0.1
        done
    done
    if [ -f "$state/board.port" ] && answers "$(cat "$state/board.port")"; then
        die "something still answers on port $(cat "$state/board.port") (not stopped)"
    fi
    rm -f "$state/board.pid" "$state/board.port"
    echo "board: stopped pid${targets:- none (nothing of the board was running)}"
    ;;
status)
    live=
    [ -f "$state/board.port" ] && live=$(serving_pid "$(cat "$state/board.port")")
    if [ -n "$live" ]; then
        echo "board: running, pid $live, $(board_url)"
    elif [ -f "$state/board.port" ] && answers "$(cat "$state/board.port")"; then
        echo "board: answering on $(board_url) (its process was not found)"
    else
        echo "board: not running"
        exit 1
    fi
    ;;
dec)
    [ $# -ge 4 ] || usage
    id=$1 issue=$2 question=$3 rec=$4
    shift 4
    case $issue in "" | *[!0-9]*) die "the issue is a number" ;; esac
    opts=""
    for o in "$@"; do
        opts="$opts${opts:+, }$(json_str "$o")"
    done
    printf '{"id": %s, "issue": %s, "question": %s, "options": [%s], "recommendation": %s}\n' \
        "$(json_str "$id")" "$issue" "$(json_str "$question")" "$opts" \
        "$(json_str "$rec")" | post /dec
    ;;
lane)
    kv_json issue "" "" brief= "$@" | post /lane
    ;;
milestone)
    kv_json pos "" "" "$@" | post /milestone
    ;;
epic)
    kv_json id,issue "" "" id=0 "$@" | post /epic
    ;;
plan | slice)
    kv_json id,pos,issue,epic "" "" id=0 state=planned brief= "$@" | post "/$cmd"
    if arg_active "$@"; then
        sync_after "$@"
    fi
    ;;
plan-move | slice-move | epic-queue | epic-move)
    id="" pos="" lane=""
    for kv in "$@"; do
        case $cmd:$kv in
        plan-move:id=* | slice-move:id=*) id=${kv#id=} ;;
        epic-*:epic=*) id=${kv#epic=} ;;
        epic-queue:lane=*) lane=${kv#lane=} ;;
        *:pos=*) pos=${kv#pos=} ;;
        *) usage ;;
        esac
    done
    case $cmd in epic-*) key=epic ;; *) key=id ;; esac
    case $id in "" | *[!0-9]*) die "$cmd needs $key=N" ;; esac
    case $pos in "" | *[!0-9]*) die "$cmd needs pos=M" ;; esac
    case $cmd in
    epic-queue)
        [ -n "$lane" ] || die "epic-queue needs lane=X"
        printf '{"lane": %s, "pos": %s}\n' "$(json_str "$lane")" "$pos" | post "/epic/$id/queue"
        ;;
    epic-move) printf '{"pos": %s}\n' "$pos" | post "/epic/$id/queue" ;;
    *) printf '{"pos": %s}\n' "$pos" | post "/${cmd%-move}/$id/move" ;;
    esac
    ;;
epic-advance)
    [ $# -eq 1 ] || usage
    case $1 in lane=*) lane=${1#lane=} ;; *) usage ;; esac
    case $lane in "" | *[!A-Za-z0-9._-]*) die "a lane name is letters, digits, . _ -" ;; esac
    echo '{}' | post "/lane/$lane/advance"
    ;;
lane-remove)
    [ $# -eq 1 ] || usage
    case $1 in *[!A-Za-z0-9._-]* | "") die "a lane name is letters, digits, . _ -" ;; esac
    echo '{}' | post "/lane/$1/remove"
    ;;
queue)
    kv_json id,issue "" "" id=0 note= "$@" | post /queue
    ;;
landing)
    kv_json queue_id,issue ok "" queue_id=0 "$@" | post /landing
    sync_after "$@"
    ;;
issue-sync)
    [ $# -ge 1 ] || usage
    for n in "$@"; do
        (issue_sync "$n") || exit 1
    done
    ;;
box)
    kv_json cores,ladders,slots,nightly_rc,nightly_age_s "" load,memfree_gb,disk_gb \
        nightly_rc=-1 nightly_age_s=-1 "$@" | post /box
    ;;
signout-all)
    [ $# -eq 0 ] || usage
    echo '{}' | post /signout-all
    ;;
backup)
    # SQLite's VACUUM INTO through the board binary (there is no sqlite3 CLI
    # here): consistent while the board serves; a raw copy of the file is not.
    # It runs the binary the board was started from and never rebuilds it: a
    # backup does not change what it backs up.
    [ $# -eq 1 ] || usage
    [ -f "$db" ] || die "no board database at $db"
    [ -x "$bin" ] || die "no board binary at $bin (board.sh start builds it)"
    "$bin" backup --db "$db" --out "$1" >"$state/backup.log" 2>&1 || {
        cat "$state/backup.log" >&2
        die "the snapshot failed (a board built before \`backup\` existed: board.sh stop && board.sh start)"
    }
    ;;
ruling)
    [ $# -eq 1 ] || usage
    case $1 in *[!A-Za-z0-9._-]* | "") die "a DEC id is letters, digits, . _ -" ;; esac
    body=$(curl -sS --max-time 10 "$(board_url)/dec/$1") ||
        die "the board did not answer"
    printf '%s' "$body" | python3 -I -c 'import json, sys
d = json.load(sys.stdin)
if "ruling" not in d:
    sys.exit("board: " + d.get("message", "no such DEC"))
print(d["ruling"] or "open")'
    ;;
*)
    usage
    ;;
esac
