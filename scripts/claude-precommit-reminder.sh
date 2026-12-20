#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Claude Code PreToolUse hook. When Claude is about to run a `git commit`, inject
# a non-blocking reminder to run the velo-reviewer subagent first. The hook can
# only prompt — it cannot invoke the subagent itself. Wired in .claude/settings.json.
input=$(cat)
cmd=$(printf '%s' "$input" |
    python3 -c 'import json,sys; print(json.load(sys.stdin).get("tool_input",{}).get("command",""))' \
        2>/dev/null || echo "")

case "$cmd" in
*"git commit"*)
    cat <<'EOF'
{"hookSpecificOutput":{"hookEventName":"PreToolUse","additionalContext":"Velo policy: before committing, run the velo-reviewer subagent on the staged diff and resolve any Blocker/Should-fix findings. Deterministic checks (format, header-weight, build, tests, clang-tidy) run automatically via the git pre-commit hook."}}
EOF
    ;;
esac
exit 0
