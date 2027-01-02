# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.

# check_make.awk - find lines of a make file that not every make can read
#
# A make file may use only these parts of POSIX.1-2024:
#
#   NAME = value            also ?=, += and !=
#   target: prerequisites   with commands below it, each after a tab
#   include file            also -include
#   $(NAME) and $(NAME:old=new)
#   $@, $?, $* and their forms $(@D) and $(@F)
#
# Everything else is reported, for example ifdef, .if, $(wildcard *.c) and
# $(SRCS:T). So are $^ and ::=, which are in the standard, but not in every
# make yet. The one exception is .DELETE_ON_ERROR: it is allowed, although it
# is not in the standard.

function report(what) {
    printf "%s:%d: %s\n", FILENAME, first, what
    bad = 1
}

# s is a line together with its continuation lines. macro is a local variable.
function check(s,  macro) {
    if (s !~ /^\t/) {
        sub(/(^|[ \t])#.*/, "", s)
    }
    if (s ~ /^[ \t]*$/) {
        return
    }

    # Replace each macro by an x, the inner ones first. $$ is for the shell.
    gsub(/\$\$/, "", s)
    gsub(/\$[@?*]/, "x", s)
    while (match(s, /\$[({][^$(){}]*[)}]/)) {
        macro = substr(s, RSTART + 2, RLENGTH - 3)
        if (macro !~ /^([A-Za-z0-9_]+|[@?*][DF]?)(:[^=]*=.*)?$/ || \
            macro == "CURDIR") {
            report("not every make knows $(" macro ")")
        }
        s = substr(s, 1, RSTART - 1) "x" substr(s, RSTART + RLENGTH)
    }

    if (s ~ /\$/ || s !~ /^(\t|[A-Za-z0-9_]+ *[?+!]?=|-?include )/ && \
        s !~ /^[A-Za-z0-9_.\/ -]+:[A-Za-z0-9_.\/ -]*$/ || \
        s ~ /^\./ && s !~ special_target) {
        report("not every make knows this line")
    }
}

BEGIN {
    special_target = "^\\.(POSIX|SUFFIXES|SILENT|PHONY|PRECIOUS|IGNORE|" \
        "NOTPARALLEL|DELETE_ON_ERROR):"
}

FNR == 1 { line = "" }
line == "" { first = FNR }
{ line = line $0 }
sub(/\\$/, " ", line) { next }
{ check(line); line = "" }

END { exit bad }
