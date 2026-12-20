#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen

# Find the directory where this script lives, then find the project root
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# Change into the project root directory so git/cmake commands resolve correctly
cd "$PROJECT_ROOT" || exit 1

# Verify compile_commands.json exists before starting
if [ ! -f "build/compile_commands.json" ] && [ ! -f "compile_commands.json" ]; then
    echo "Error: compile_commands.json not found! Please configure your build system first."
    exit 1
fi

# Loop over all C source and header files in the project
# (Adjust 'src/' to include other directories like 'velo/' if needed)
for file in $(find src/ -name "*.c" -o -name "*.h"); do

    # 1. Run linter and formatter silently on this single file
    clang-tidy -p build/ -fix "$file" -- > /dev/null 2>&1
    clang-format -i "$file"

    # 2. Check if the file actually changed.
    # git diff --quiet returns 0 if NO changes, 1 if changes exist.
    if git diff --quiet "$file"; then
        # File is perfectly clean. Skip silently and move to next file.
        continue
    fi

    # 3. If changes exist, present them to the user for review
    echo "========================================================"
    echo " Modified File Detected: $file"
    echo "========================================================"

    git diff "$file"

    echo "--------------------------------------------------------"
    read -p "Accept these changes for $file? (y/n): " choice
    echo ""

    if [ "$choice" = "y" ] || [ "$choice" = "Y" ]; then
        git add "$file"
        echo "--> Staged."
    else
        git checkout -- "$file"
        echo "--> Discarded changes."
    fi
    echo ""
done

echo "Workflow complete!"
