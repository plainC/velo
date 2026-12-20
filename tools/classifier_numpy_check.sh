#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/classifier_numpy_check.sh -- the ctest case `classifier_numpy_crosscheck`:
# a model trained by examples/classifier_train.velo (hidden 0 and hidden 6, the
# vendored SMS sample, seed 7) is replayed in NumPy by
# tools/classifier_numpy_check.py, and its probabilities must equal what velo
# itself answers (tests/system/scripts/classifier_probe.velo) for a fixed list
# of messages. A second implementation of the file format, the tokenizer, the
# vocabulary mapping and the forward pass: a bug common to velo's writer and
# reader cannot hide from it.
#
#   classifier_numpy_check.sh <velo> <repo-root>
#
# Exit 77 (skip) without python3, NumPy or a memory cage.
set -eu

[ $# -eq 2 ] || {
    echo "classifier_numpy_check: usage: classifier_numpy_check.sh <velo>" \
        "<repo-root>" >&2
    exit 2
}
velo=$1
root=$2
case $velo in /*) ;; *) velo=$(pwd)/$velo ;; esac
case $root in /*) ;; *) root=$(cd "$root" && pwd) ;; esac

if ! command -v python3 >/dev/null 2>&1; then
    echo "classifier_numpy_check: SKIP -- no python3" >&2
    exit 77
fi
if ! python3 -c 'import numpy' >/dev/null 2>&1; then
    echo "classifier_numpy_check: SKIP -- python3 has no numpy" \
        "(apt: python3-numpy)" >&2
    exit 77
fi

. "$root/tools/memcap.sh"
if ! velo_memcap_have_cage; then
    echo "classifier_numpy_check: SKIP -- no memory cage" >&2
    exit 77
fi
velo_memcap_guard_binary "$velo"

. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_classifier_numpy_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

# The messages: mixed case, punctuation, a word the vocabulary lacks, an empty
# line and a repeated word, beside plain spam and ham.
cat >"$tmp/texts.txt" <<'TEXTS'
free prize call now
WIN CASH free!!
see you at lunch
OK, thanks bye
zzz unknown words only

FREE free Free
TEXTS
# A non-ASCII word and a CR line ending (bytes the tokenizer must split on).
printf 'caf\303\251 FREE\r\n' >>"$tmp/texts.txt"

caged() {
    # caged <what> <command-string>
    _what=$1
    _rc=0
    velo_memcap_run_capped "$tmp/.rc" 4194304 600 "$2" >"$tmp/$_what.out" \
        2>"$tmp/$_what.err" || _rc=$?
    if [ "$_rc" -ne 0 ]; then
        echo "classifier_numpy_check: $_what failed (exit $_rc):" >&2
        head -20 "$tmp/$_what.out" "$tmp/$_what.err" >&2
        exit 1
    fi
}

fail=0
for hidden in 0 6; do
    model=$tmp/model_h$hidden.safetensors
    caged "train$hidden" "cd '$tmp' && exec '$velo' --quiet \
'$root/examples/classifier_train.velo' '$root/examples/data/sms_sample.tsv' \
--out '$model' --seed 7 --hidden $hidden"
    caged "probe$hidden" "cd '$tmp' && exec '$velo' --quiet \
'$root/tests/system/scripts/classifier_probe.velo' '$model' '$tmp/texts.txt'"
    if python3 -I "$root/tools/classifier_numpy_check.py" "$model" \
        "$tmp/texts.txt" "$tmp/probe$hidden.out"; then
        :
    else
        fail=1
    fi
done
exit $fail
