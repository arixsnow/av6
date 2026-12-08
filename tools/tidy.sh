#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.
#
# tidy.sh - run clang-tidy over the sources of one or more builds
#
# A finding in a header repeats for every file that includes it, so each
# finding prints once, sorted by file and line.
#
# Usage:
#
#   tools/tidy.sh <build dir>...
#   make tidy
#
# Exit: 0 no findings
#       1 a finding, or clang-tidy could not run

set -u

CLANG_TIDY=${CLANG_TIDY:-clang-tidy}
RUN_CLANG_TIDY=${RUN_CLANG_TIDY:-run-clang-tidy}
CLANG_TIDY_MAJOR=23

cd "$(git rev-parse --show-toplevel)" || exit 1

major=$("$CLANG_TIDY" --version 2>/dev/null |
    sed -n 's/.*version \([0-9][0-9]*\)\..*/\1/p')
if [ "$major" != "$CLANG_TIDY_MAJOR" ]; then
    echo "tidy: needs clang-tidy $CLANG_TIDY_MAJOR, found ${major:-none}" >&2
    exit 1
fi

if ! command -v "$RUN_CLANG_TIDY" >/dev/null; then
    echo "tidy: $RUN_CLANG_TIDY not found" >&2
    exit 1
fi

if [ $# -eq 0 ]; then
    echo "usage: tools/tidy.sh <build dir>..." >&2
    exit 1
fi

status=0
raw=

for dir in "$@"; do
    if [ ! -f "$dir/compile_commands.json" ]; then
        echo "tidy: no compile_commands.json in $dir" >&2
        status=1
        continue
    fi
    out=$("$RUN_CLANG_TIDY" -quiet -clang-tidy-binary "$CLANG_TIDY" \
        -p "$dir" 2>&1) || status=1
    raw+=$out$'\n'
done

findings=$(printf '%s' "$raw" | awk '
    /^Running clang-tidy in / || /^\[ *[0-9]+\/[0-9]+\]\[/ || /^$/ { next }
    /^[^ ]+:[0-9]+:[0-9]+: (warning|error): / {
        if (b != "")
            print b
        b = $0
        next
    }
    { b = (b == "") ? $0 : b "\036" $0 }
    END {
        if (b != "")
            print b
    }' | LC_ALL=C sort -t: -k1,1 -k2,2n -k3,3n -k4 | uniq)

if [ -n "$findings" ]; then
    printf '%s\n' "$findings" | tr '\036' '\n'
    status=1
fi

exit $status
