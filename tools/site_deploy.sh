#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# site_deploy.sh: deploy velolang.org (apps-velo/site, the server) from this
# checkout, with the site's content from its own repository.
#
#   tools/site_deploy.sh provision           install the unit and commands
#                                            on the box (idempotent)
#   tools/site_deploy.sh deploy              build, ship, switch, check;
#                                            rolls back by itself on failure
#   tools/site_deploy.sh rollback            back to the previous release
#   tools/site_deploy.sh status              current release and health
#   tools/site_deploy.sh issue-cert [--dry-run] EMAIL
#                                            the first certificate (DNS
#                                            must already point at the box)
#
# THE BOX is never named in the repository: $VELO_SITE_SSH (user@host), else
# the line `VELO_SITE_SSH=user@host` of ${XDG_CONFIG_HOME:-~/.config}/velo/
# site.conf. The ssh user needs passwordless sudo there.
#
# THE CONTENT lives in a repository of its own, never named in the velo
# repository either: $VELO_SITE_CONTENT (the absolute path of its checkout's
# top), else the line `VELO_SITE_CONTENT=<dir>` of the same site.conf. Its
# www/ ships as the release's static files; a checkout without
# www/index.html is refused.
#
# THE BUILD happens here, never on the box: a Release velo in $VELO_SITE_BUILD
# (default $VELO_SCRATCH/site-build, configured with -DVELO_TENSOR_ACCEL=OFF
# so the program links no BLAS) through tools/capped_build.sh, then
# `velo --emit-exe --profile=hardened` in the memory cage. A release is
# named after both HEADs' short hashes, <velo>-c<content>; uncommitted
# changes in either checkout (untracked or ignored files under the
# content's www/ included) are refused unless VELO_SITE_ALLOW_DIRTY=1 (the name then says
# -dirty and a time).
# The box side is apps-velo/site/deploy/velo-site-release; VELO_SITE_KEEP
# (default 5) releases are kept there.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
site_dir=$repo/apps-velo/site

die() {
    echo "site_deploy: $*" >&2
    exit 1
}

ssh_target() {
    t=${VELO_SITE_SSH:-}
    conf=${XDG_CONFIG_HOME:-$HOME/.config}/velo/site.conf
    if [ -z "$t" ] && [ -r "$conf" ]; then
        t=$(sed -n 's/^VELO_SITE_SSH=//p' "$conf" | tail -n 1)
    fi
    [ -n "$t" ] || die "no box: set VELO_SITE_SSH=user@host or write it to $conf"
    echo "$t"
}

content_dir() {
    c=${VELO_SITE_CONTENT:-}
    conf=${XDG_CONFIG_HOME:-$HOME/.config}/velo/site.conf
    if [ -z "$c" ] && [ -r "$conf" ]; then
        c=$(sed -n 's/^VELO_SITE_CONTENT=//p' "$conf" | tail -n 1)
    fi
    [ -n "$c" ] || die "no content: set VELO_SITE_CONTENT=<dir> or write it to $conf"
    case $c in
    /*) ;;
    *) die "content: $c must be an absolute path" ;;
    esac
    [ -d "$c" ] || die "content: $c is not a directory"
    [ -f "$c/www/index.html" ] || die "content: $c has no www/index.html"
    git -C "$c" rev-parse --verify -q HEAD >/dev/null 2>&1 ||
        die "content: $c is not a git checkout with a commit"
    top=$(git -C "$c" rev-parse --show-toplevel 2>/dev/null)
    real=$(CDPATH='' cd -- "$c" && pwd -P)
    [ "$top" = "$real" ] || die "content: $c is not the top of a git checkout"
    echo "$real"
}

on_box() {
    ssh -o BatchMode=yes -o ConnectTimeout=15 "$box" "$@"
}

# Copy the local directory $1 to the box's ~/velo-site-incoming/$2 and print
# the box-side path.
upload() {
    on_box "mkdir -p velo-site-incoming && rm -rf velo-site-incoming/$2"
    rsync -a --delete -e "ssh -o BatchMode=yes -o ConnectTimeout=15" \
        "$1/" "$box:velo-site-incoming/$2/" >&2
    on_box 'echo "$HOME"' | sed "s|\$|/velo-site-incoming/$2|"
}

release_name() {
    sha=$(git -C "$repo" rev-parse --short=12 HEAD)-c$(git -C "$content" rev-parse --short=12 HEAD)
    # Untracked and ignored files count under the content's www/, which
    # ships as is.
    if [ -n "$(git -C "$repo" status --porcelain --untracked-files=no)" ] ||
        [ -n "$(git -C "$content" status --porcelain --untracked-files=no)" ] ||
        [ -n "$(git -C "$content" status --porcelain --ignored -- www)" ]; then
        [ "${VELO_SITE_ALLOW_DIRTY:-0}" = 1 ] ||
            die "the velo or content checkout has uncommitted changes (VELO_SITE_ALLOW_DIRTY=1 deploys them)"
        sha="$sha-dirty-$(date +%Y%m%d%H%M%S)"
    fi
    echo "$sha"
}

build() {
    bdir=${VELO_SITE_BUILD:-$VELO_SCRATCH/site-build}
    if [ ! -f "$bdir/CMakeCache.txt" ]; then
        cmake -S "$repo" -B "$bdir" -DCMAKE_BUILD_TYPE=Release \
            -DVELO_TENSOR_ACCEL=OFF >&2
    fi
    grep -q '^CMAKE_BUILD_TYPE:STRING=Release$' "$bdir/CMakeCache.txt" ||
        die "$bdir is not a Release build"
    sh "$repo/tools/capped_build.sh" "$bdir" "" -- --target velo >&2
    velo=$bdir/src/velo
    [ -x "$velo" ] || die "no velo in $bdir"
    rm -rf "$stage"
    mkdir -p "$stage/bin"
    cp -R "$content/www" "$stage/www"
    # shellcheck source=tools/memcap.sh
    . "$repo/tools/memcap.sh"
    velo_memcap_guard_binary "$velo"
    rc=0
    velo_memcap_run_capped "$stage.rc" 4194304 600 \
        "'$velo' --emit-exe --profile=hardened -o '$stage/bin/site' '$site_dir/site.velo'" ||
        rc=$?
    rm -f "$stage.rc"
    [ "$rc" = 0 ] && [ -x "$stage/bin/site" ] ||
        die "velo --emit-exe failed (rc $rc)"
}

cmd=${1:-}
[ $# -gt 0 ] && shift
case $cmd in
provision | deploy | rollback | status | issue-cert) ;;
*)
    echo "usage: site_deploy.sh provision|deploy|rollback|status|issue-cert [--dry-run] EMAIL" >&2
    exit 2
    ;;
esac
box=$(ssh_target)

case $cmd in
provision)
    tmp=$(upload "$site_dir/deploy" provision)
    on_box "sudo sh '$tmp/provision.sh' && rm -rf '$tmp'"
    ;;
deploy)
    content=$(content_dir)
    rel=$(release_name)
    # shellcheck source=tools/scratch_root.sh
    . "$repo/tools/scratch_root.sh"
    stage=$VELO_SCRATCH/site-stage/$rel
    build
    echo "site_deploy: built release $rel ($(wc -c < "$stage/bin/site") bytes)"
    tmp=$(upload "$stage" "$rel")
    rc=0
    on_box "sudo VELO_SITE_KEEP=${VELO_SITE_KEEP:-5} velo-site-release activate '$rel' '$tmp'" || rc=$?
    on_box "rm -rf '$tmp'" || true
    rm -rf "$stage"
    [ $rc = 0 ] || die "deploy of $rel failed (the box rolled back)"
    ;;
rollback) on_box "sudo velo-site-release rollback" ;;
status) on_box "sudo velo-site-release status" ;;
issue-cert)
    for a in "$@"; do
        case $a in
        *[!A-Za-z0-9@._+-]*) die "issue-cert: unexpected characters in '$a'" ;;
        esac
    done
    case $# in
    1) on_box "sudo velo-site-issue-cert '$1'" ;;
    2) on_box "sudo velo-site-issue-cert '$1' '$2'" ;;
    *) die "usage: site_deploy.sh issue-cert [--dry-run] EMAIL" ;;
    esac
    ;;
esac
