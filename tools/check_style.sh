#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.
#
# check_style.sh - fail on source layout the style rules reject
#
# A line over 80 columns passes only when it ends in a string that starts
# by column 80, so a message is never split and stays greppable.
#
# Usage:
#
#   tools/check_style.sh
#   make check-style
#
# Exit: 0 the tree is clean
#       1 a check failed

set -u

CLANG_FORMAT=${CLANG_FORMAT:-clang-format}
CLANG_FORMAT_MAJOR=23

cd "$(git rev-parse --show-toplevel)" || exit 1

major=$("$CLANG_FORMAT" --version 2>/dev/null |
    sed -n 's/.*version \([0-9][0-9]*\)\..*/\1/p')
if [ "$major" != "$CLANG_FORMAT_MAJOR" ]; then
    echo "check-style: needs clang-format $CLANG_FORMAT_MAJOR," \
        "found ${major:-none}" >&2
    exit 1
fi

status=0

git ls-files -z '*.c' '*.h' |
    xargs -0 -r "$CLANG_FORMAT" --dry-run --Werror || status=1

git grep -n -I "$(printf '\t')" -- . ':!Makefile' ':!*.mk'
case $? in
0)
    echo "check-style: tab outside a make file" >&2
    status=1
    ;;
1) ;;
*) status=1 ;;
esac

spdx='SPDX-License-Identifier: BSD-3-Clause'
copyright='Copyright [(]c[)] [0-9]{4}(-[0-9]{4})?, [^ ].* All rights reserved[.]$'
use1='Use of this source code is governed by a BSD-style license that'
use2='can be found in the LICENSE file.'

while IFS= read -r -d '' f; do
    case $f in
    LICENSE | README.md | .gitignore | .git-blame-ignore-revs) continue ;;
    .clang-format | .clang-tidy | */.clang-tidy | .editorconfig) continue ;;
    *.c | *.h | *.s | *.ld | *.lds) style='block' ;;
    *.sh | *.mk | Makefile) style='hash' ;;
    *)
        echo "$f: no license header rule for this kind of file" >&2
        status=1
        continue
        ;;
    esac
    awk -v style="$style" -v spdx="$spdx" -v copy="$copyright" \
        -v use1="$use1" -v use2="$use2" '
        NR == 1 && style == "hash" && /^#!/ { off = 1; next }
        { n = NR - off }
        style == "block" {
            if (n == 1) ok = ($0 == "/* " spdx " */")
            if (n == 2) ok = ok && ($0 == "/*")
            if (n == 3) ok = ok && ($0 ~ "^ [*] " copy)
            if (n == 4) ok = ok && ($0 == " * " use1)
            if (n == 5) ok = ok && ($0 == " * " use2)
            if (n == 6) { ok = ok && ($0 == " */"); done = 1; exit }
        }
        style == "hash" {
            if (n == 1) ok = ($0 == "# " spdx)
            if (n == 2) ok = ok && ($0 == "#")
            if (n == 3) ok = ok && ($0 ~ "^# " copy)
            if (n == 4) ok = ok && ($0 == "# " use1)
            if (n == 5) { ok = ok && ($0 == "# " use2); done = 1; exit }
        }
        END { exit !(ok && done) }' "$f" || {
        echo "$f: license header is not the SPDX and copyright block" >&2
        status=1
    }
done < <(git ls-files -z)

git grep -Ilz '' |
    LC_ALL=C xargs -0 -r awk '
    FNR == 1 {
        inc = 0
        indent4 = FILENAME ~ /\.(s|sh|ld|lds)$/
        tabs = FILENAME ~ /(^|\/)Makefile$|\.mk$/
    }
    /\r/ { printf "%s:%d: CRLF line ending\n", FILENAME, FNR; bad = 1; next }
    /[ \t]+$/ { printf "%s:%d: trailing whitespace\n", FILENAME, FNR; bad = 1 }
    indent4 {
        if ($0 ~ /^[ \t]*\/\*/)
            inc = 1
        c = inc
        if ($0 ~ /\*\//)
            inc = 0
        if (!c && match($0, /^ +[^ ]/) && (RLENGTH - 1) % 4) {
            printf "%s:%d: indent is not a multiple of 4\n", FILENAME, FNR
            bad = 1
        }
    }
    tabs && /^ +[^ ]/ {
        printf "%s:%d: make file line indented with spaces\n", FILENAME, FNR
        bad = 1
    }
    END { exit bad }' || status=1

utf8=$(git grep -Ilz '' | LC_ALL=C.UTF-8 xargs -0 -r grep -Hnaxv '.*')
if [ -n "$utf8" ]; then
    printf '%s\n' "$utf8" | sed 's/^\([^:]*:[0-9]*\):.*/\1: not UTF-8/'
    status=1
fi

while IFS= read -r -d '' f; do
    case $(tail -c 2 "$f" | od -An -tx1 | tr -d ' \n') in
    *0a0a) echo "$f: blank line at end of file" >&2; status=1 ;;
    *0a) ;;
    *) echo "$f: no newline at end of file" >&2; status=1 ;;
    esac
done < <(git grep -Ilz '')

git ls-files -z '*.c' '*.h' '*.s' '*.ld' '*.lds' |
    LC_ALL=C.UTF-8 xargs -0 -r awk '
    BEGIN { sq = "\047" }
    FNR == 1 { incomment = 0 }
    {
        n = length($0)
        sstart = send = 0
        i = 1
        while (i <= n) {
            if (incomment) {
                if (substr($0, i, 2) == "*/") {
                    incomment = 0
                    i += 2
                } else {
                    i++
                }
                continue
            }
            c = substr($0, i, 1)
            if (substr($0, i, 2) == "/*") {
                incomment = 1
                i += 2
            } else if (substr($0, i, 2) == "//") {
                break
            } else if (c == "\"" || c == sq) {
                j = i + 1
                while (j <= n && substr($0, j, 1) != c) {
                    if (substr($0, j, 1) == "\\")
                        j++
                    j++
                }
                if (c == "\"") {
                    sstart = i
                    send = j
                }
                i = j + 1
            } else {
                i++
            }
        }
        if (n <= 80)
            next
        if (sstart && sstart <= 80 && substr($0, send + 1) ~ /^ *(,|[)];)? *$/)
            next
        printf "%s:%d: %d columns\n", FILENAME, FNR, n
        bad = 1
    }
    END { exit bad }' || status=1

exit $status
