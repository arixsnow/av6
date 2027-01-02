# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.

# ccjson.awk - write compile_commands.json
#
# Reads the names of the C files below src/, one per line. The Makefile passes
# in the environment:
#
#   DIR  the directory the compiler runs in
#   CC   the compiler and its flags
#   B    the build directory

function quote(s) {
    gsub(/[\\"]/, "\\\\&", s)
    return "\"" s "\""
}

BEGIN { print "[" }

{
    src = "src/" $0
    obj = ENVIRON["B"] "/" substr($0, 1, length($0) - 1) "o"
    if (NR > 1) {
        print ","
    }
    printf "{\"directory\":%s,\"file\":%s,\"command\":%s}", \
        quote(ENVIRON["DIR"]), quote(src), \
        quote(ENVIRON["CC"] " -o " obj " -c " src)
}

END { print "\n]" }
