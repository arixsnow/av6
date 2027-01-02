# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.
#
# runtests.awk - read the log of a test kernel and say whether it passed
#
# The kernel prints one line for each event:
#
#   ktest: ktrf 1                       the tests begin, format version 1
#   ktest: count 5                      5 tests will run
#   ktest: run 3 kmsg_wrap              test 3 starts
#   ktest: run 1 panic_wedge noreturn   test 1 starts, and must panic
#   ktest: expect 1 PANIC: 1 CPUs       test 1 makes the kernel log this text
#   ktest: bad 3 file.c:71 wanted 1     a check in test 3 failed
#   ktest: note 3 used 7 of 9 words     information, not judged
#   ktest: pass 3 kmsg_wrap checks=9 us=41
#   ktest: fail 3 kmsg_wrap checks=9 bad=1 us=41
#   ktest: skip 3 kmsg_wrap reason
#   ktest: done count=5 pass=5 fail=0 skip=0 us=300
#
# "run" comes before the test, so it names the test in which a kernel stopped.
#
# After that, init starts utest, which runs the test programs:
#
#   utest: exec prot_test data          a program starts
#   utest: pass prot_test data          it ended as it should
#   utest: fail prot_test data
#   utest: done                         no more programs
#
# runtests.sh sets these variables:
#
#   banner     the first message of the kernel
#   complaint  the panic message that is expected instead of the tests
#   scenario   the test that must panic
#   programs   the names of all test programs
#   hung       1 if the kernel did not finish in time
#   ok_tag     what to print in front of a good result
#   fail_tag   what to print in front of a problem
#
# Exit: 0 passed
#       1 failed
#       2 the tests did not run

function fail(what) { problem[++nproblems] = what }

# The last messages often tell why the tests did not run.
# Here and below, parameters after two spaces are local variables.
function unfair(what,  i) {
    for (i = nmessages > 5 ? nmessages - 4 : 1; i <= nmessages; i++) {
        print message[i]
    }
    print fail_tag " " what
    exit 2
}

function logged(text,  i) {
    for (i = 1; i <= nmessages; i++) {
        if (index(message[i], text)) {
            return 1
        }
    }
    return 0
}

function expected(line,  i) {
    for (i = 1; i <= nwanted; i++) {
        if (index(line, wanted[i])) {
            return 1
        }
    }
    return 0
}

function judge_messages(  i) {
    for (i = 1; i <= nmessages; i++) {
        if (message[i] ~ /unhandled|did not stop/ && !expected(message[i])) {
            fail("unexpected in the log: " message[i])
        }
    }
    for (i = 1; i <= nwanted; i++) {
        if (!logged(wanted[i])) {
            fail("expected in the log: " wanted[i])
        }
    }
}

# One CPU must panic, and after that no CPU may print anything.
function judge_panic(  i) {
    for (i = 1; i <= nmessages; i++) {
        if (message[i] ~ /PANIC/ && !expected(message[i])) {
            fail("unexpected in the log: " message[i])
        }
    }
    if (npanics != 1) {
        fail((npanics + 0) " CPUs panicked, expected 1")
    }
    if (message[nmessages] !~ /PANIC/) {
        fail("printed after the panic: " message[nmessages])
    }
}

function judge_scenario(  i) {
    if (name != scenario) {
        fail("there is no scenario " scenario)
        return ""
    }
    if (done) {
        fail("scenario " scenario " returned")
    }
    judge_panic()

    print "panic output:"
    for (i = 1; i <= nmessages; i++) {
        if (message[i] ~ /PANIC/) {
            print "    " message[i]
        }
    }
    return "scenario " scenario " behaved"
}

function stopped(where) {
    if (npanics) {
        fail("the kernel panicked" where ": " reason)
    } else {
        fail("the kernel " (hung ? "hung" : "stopped early") where)
    }
}

function judge_tests(  i, n, list) {
    if (!done) {
        stopped(name == "" ? "" : " in test " name)
    } else if (nresults == 0 || nresults != promised) {
        fail("the kernel promised " promised + 0 " tests, " \
            nresults + 0 " have a result")
    } else if (!utest_done) {
        stopped(program == "" ? " before utest ran" : " in program " program)
    }

    n = split(programs, list)
    for (i = 1; i <= n && utest_done; i++) {
        if (!(list[i] in ran)) {
            fail("utest did not run the program " list[i])
        }
    }

    return sprintf("%d passed, %d skipped, 0 failed", \
        results["pass"] + nprograms, results["skip"])
}

BEGIN {
    # The setup is broken on purpose. The kernel must name the problem.
    if (complaint != "") {
        wanted[++nwanted] = "PANIC (cpu0): " complaint
    }
}

index($0, banner) { booted = 1 }

# A problem that runtests.sh found
/^# failed: / { fail(substr($0, 11)) }
/^# / { next }

# The console says that messages were lost only when it prints the next message.
# It never says so twice in a row.
/messages dropped/ {
    if (dropped && dropped == NR - 1) {
        fail("the console reported dropped messages twice in a row")
    }
    dropped = NR
}

/^ktest: ktrf / { began = 1 }
/^ktest: count / { promised = $3 }
/^ktest: run / { name = $4 }

/^ktest: expect / {
    sub(/^ktest: expect [0-9]+ /, "")
    wanted[++nwanted] = $0
    next
}

/^ktest: bad / { print; nbad++ }

/^ktest: (pass|fail|skip) / {
    print
    results[$2]++
    nresults++
    if ($2 == "fail") {
        fail("test " $4 " failed")
    }
}

/^ktest: done / { done = 1 }
/^ktest: / { next }

/^utest: exec / { program = substr($0, 13); ran[$3] = 1 }

/^utest: (pass|fail) / {
    print
    nprograms++
    if ($2 == "fail") {
        fail("program " substr($0, 13) " failed")
    }
}

/^utest: done$/ { utest_done = 1 }
/^utest: / { next }

# All other lines are messages of the kernel, or of QEMU.
NF { message[++nmessages] = $0 }

# Two CPUs that panic together can write into the same line.
/PANIC/ {
    while (match($0, /PANIC \(cpu[0-9]+\): /)) {
        cpu = substr($0, RSTART, RLENGTH)
        $0 = substr($0, RSTART + RLENGTH)
        if (npanics == 0) {
            reason = $0
        }
        if (!(cpu in panicked)) {
            npanics++
        }
        panicked[cpu] = 1
    }
}

END {
    if (!booted) {
        unfair("the kernel never printed its boot banner")
    }
    if (complaint == "" && !began) {
        unfair(npanics ? "the kernel panicked before the tests" : \
            "no test output: built without KTEST=1, or hung")
    }

    judge_messages()
    if (nbad && !results["fail"]) {
        fail("a check failed")
    }
    if (complaint != "") {
        judge_panic()
        verdict = "reported: " complaint
    } else {
        verdict = scenario != "" ? judge_scenario() : judge_tests()
    }

    for (i = 1; i <= nproblems; i++) {
        print fail_tag " " problem[i]
    }
    if (nproblems) {
        exit 1
    }
    print ok_tag " " verdict
}
