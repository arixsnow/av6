# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.
#
# check_style.awk - check files against the style rules that clang-format does
# not know
#
# Prints every mistake as "file:line: what is wrong" and exits with 1 if there
# is one.

function report(file, line, what) {
    printf "%s:%d: %s\n", file, line, what
    bad = 1
}

function complain(what) { report(FILENAME, FNR, what) }

# The license header that a file must have, with p in front of each line
function license(start, p) {
    return start "\n" \
        p "Copyright (c) YEAR, NAME. All rights reserved.\n" \
        p "Use of this source code is governed by a BSD-style license that\n" \
        p "can be found in the LICENSE file.\n"
}

function start_file() {
    path = name = FILENAME
    sub(/.*\//, "", name)

    makefile = name ~ /^Makefile$|\.mk$/
    header = ""
    if (name ~ /\.(c|h|s|ld|lds)$/) {
        header = "block"
    } else if (makefile || name ~ /\.(sh|awk)$/) {
        header = "hash"
    } else if (name !~ /^(LICENSE|README\.md|\.git.*|\.clang.*|\.editor.*)$/) {
        complain("no rule for this kind of file")
    }

    # clang-format checks the indent of C.
    indent4 = name ~ /\.(s|sh|awk|ld|lds)$/
    incomment = 0
    code = ""
    top = ""
    left = size[header]
}

function finish_file() {
    sub(/\(c\) [0-9]{4}(-[0-9]{4})?, [^ \n][^\n]*\. All/,
        "(c) YEAR, NAME. All", top)
    if (header != "" && top != want[header]) {
        report(path, 1, "license header is wrong or missing")
    }
    if (last == "") {
        report(path, lines[path], "blank line at end of file")
    }
}

# Does the line end in a string that starts in column 80 or before?
function ends_in_string() {
    return header == "block" && !/^ *(\/\*|\*|\/\/)/ && \
        match($0, /"([^"\\]|\\.)*" *(,|\)?;)? *$/) && RSTART <= 80
}

# The width of a line, with a tab stop every 8 columns. i is a local variable.
function columns(s,  i) {
    while ((i = index(s, "\t")) > 0) {
        s = substr(s, 1, i - 1) substr("        ", (i - 1) % 8 + 1) \
            substr(s, i + 1)
    }
    return length(s)
}

BEGIN {
    spdx = "SPDX-License-Identifier: BSD-3-Clause"
    want["block"] = license("/* " spdx " */\n/*", " * ") " */\n"
    want["hash"] = license("# " spdx "\n#", "# ")
    size["block"] = 6
    size["hash"] = 5
}

FNR == 1 {
    if (NR > 1) {
        finish_file()
    }
    start_file()
}

{ last = $0; lines[path] = FNR }

left > 0 && !(FNR == 1 && /^#!/) { top = top $0 "\n"; left-- }

/\r$/ { complain("CRLF line ending"); next }
/[^\t -~]/ { complain("a character that is not printable ASCII") }
/[ \t]$/ { complain("trailing whitespace") }
/\t/ && !makefile { complain("tab outside a make file") }
makefile && /^ +[^ ]/ { complain("make file line indented with spaces") }

# The sources that a make file lists
makefile && !/^#/ {
    for (i = 1; i <= NF; i++) {
        listed["src/" $i] = 1
    }
}

indent4 {
    comment = incomment || /^ *\/\*/
    incomment = comment && !/\*\//
    if (!comment && match($0, /^ +/) && RLENGTH % 4) {
        complain("indent is not a multiple of 4")
    }
}

# The same rule as in C: if, else, for, while and do always have braces.
name ~ /\.awk$/ {
    code = code $0
    if (!sub(/\\$/, "", code)) {
        if (code ~ /^ *(if|for|while|do|(} )?else)([ (]|$)/ && \
            code !~ /[{]$/) {
            complain("no { at the end of the line")
        }
        code = ""
    }
}

# A line has at most 80 columns. One exception: a string at the end of a C or
# assembly line may go past column 80, because grep cannot find a message that
# is split over two lines.
columns($0) > 80 && header != "" && !ends_in_string() {
    complain(columns($0) " columns" (/\t/ ? ", a tab counts as 8" : ""))
}

# The rules above cannot see whether the last line ends with a newline. With
# this RS, getline reads a whole file at once and keeps the newlines.
END {
    if (NR > 0) {
        finish_file()
    }

    RS = "\001"
    for (i = 1; i < ARGC; i++) {
        text = ""
        getline text < ARGV[i]
        close(ARGV[i])
        if (text == "") {
            report(ARGV[i], 1, "empty file")
        } else if (text !~ /\n$/) {
            report(ARGV[i], lines[ARGV[i]], "no newline at end of file")
        }
        if (ARGV[i] ~ /^src\/.*\.[cs]$/ && !(ARGV[i] in listed)) {
            report(ARGV[i], 1, "no make file lists it, so it is not built")
        }
    }
    exit bad
}
