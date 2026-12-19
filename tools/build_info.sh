#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Writes the build date, git branch and commit (for Settings > About) to the header
# given, only when they changed, so a build with nothing new to compile
# doesn't recompile anything.
#   build_info.sh <header> <source checkout> [develop|release]
out="$1"
repo="${2:-.}"
type="${3:-develop}"
if [ "$type" != "release" ] && [ "$type" != "develop" ]; then
    echo "build_info.sh: BUILD_TYPE must be develop or release, not '$type'" >&2
    exit 1
fi
commit=$(git -C "$repo" rev-parse --short HEAD 2>/dev/null)
if [ -z "$commit" ]; then
    commit="Unknown"
elif [ -n "$(git -C "$repo" status --porcelain --untracked-files=no 2>/dev/null)" ]; then
    commit="Not Committed"  # built with changes that aren't committed
fi
branch=$(git -C "$repo" rev-parse --abbrev-ref HEAD 2>/dev/null)
if [ -z "$branch" ]; then
    branch="Unknown"
elif [ "$branch" = "HEAD" ]; then
    branch="Detached"  # a commit checked out on its own, no branch
fi
text="#define BUILD_DATE \"$(date '+%Y-%m-%d %H:%M')\"
#define BUILD_COMMIT \"$commit\"
#define BUILD_BRANCH \"$branch\"
#define BUILD_TYPE \"$type\""
if [ ! -f "$out" ] || [ "$(cat "$out")" != "$text" ]; then
    printf '%s\n' "$text" > "$out"
fi
