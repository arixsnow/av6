#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.
#
# check_style.sh - check the files of the project against the style rules
#
# clang-format checks the layout of C code, check_make.awk the language of the
# make files, and check_style.awk the rest.
#
# Usage:
#
#   tools/check_style.sh
#   make check-style
#
# Exit: 0 all files follow the rules
#       1 a file does not, or clang-format is missing

set -u

CLANG_FORMAT=${CLANG_FORMAT:-clang-format}
clang_format_major=23

cd "$(git rev-parse --show-toplevel)" || exit 1

major=$("$CLANG_FORMAT" --version 2>/dev/null |
    sed -n 's/.*version \([0-9][0-9]*\)\..*/\1/p')
if [ "$major" != "$clang_format_major" ]; then
    echo "check-style: needs clang-format $clang_format_major," \
        "found ${major:-none}" >&2
    exit 1
fi

# Tracked files, and new ones that git does not ignore. git also lists files
# that were moved or deleted, until the change is staged. ls leaves them out.
files() {
    git ls-files -z -c -o --exclude-standard -- "$@" |
        xargs -0 ls -d 2>/dev/null | tr '\n' '\0'
}

status=0
files '*.c' '*.h' | xargs -0 "$CLANG_FORMAT" --dry-run --Werror || status=1
files '*Makefile' '*.mk' | xargs -0 awk -f tools/check_make.awk || status=1
files | LC_ALL=C xargs -0 awk -f tools/check_style.awk || status=1
exit $status
