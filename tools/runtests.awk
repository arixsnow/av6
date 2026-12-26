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
# runtests.sh sets these variables:
#
#   banner     the first message of the kernel
#   complaint  the panic message that is expected instead of the tests
#   scenario   the test that must panic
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
    for (i = nmessages > 5 ? nmessages - 4 : 1; i <= nmessages; i++)
        print message[i]
    print fail_tag " " what
    exit 2
}

function logged(text,  i) {
    for (i = 1; i <= nmessages; i++)
        if (index(message[i], text))
            return 1
    return 0
}

function expected(line,  i) {
    for (i = 1; i <= nwanted; i++)
        if (index(line, wanted[i]))
            return 1
    return 0
}

function judge_messages(  i) {
    for (i = 1; i <= nmessages; i++)
        if (message[i] ~ /unhandled|did not stop/ && !expected(message[i]))
            fail("unexpected in the log: " message[i])
}

# The setup is broken on purpose. The kernel must name the problem and stop.
function judge_complaint() {
    if (!logged("PANIC (cpu0): " complaint))
        fail("expected in the log: PANIC (cpu0): " complaint)
    if (npanic_lines != 1)
        fail((npanic_lines + 0) " lines with PANIC, expected 1")
    return "reported: " complaint
}

function judge_scenario(  i) {
    if (name != scenario || !noreturn)
        fail("scenario " scenario " never started, or is not KTEST_NORETURN")
    if (done != "")
        fail("scenario " scenario " returned")
    for (i = 1; i <= nwanted; i++)
        if (!logged(wanted[i]))
            fail("expected in the log: " wanted[i])
    if (npanics != 1)
        fail((npanics + 0) " CPUs panicked, expected 1")

    print "panic output:"
    for (i = 1; i <= npanic_lines; i++)
        print "    " panic_line[i]
    return "scenario " scenario " behaved"
}

function judge_tests(  where, totals) {
    if (done == "") {
        where = name == "" ? "" : " in test " previous " " name
        if (npanics)
            fail("the kernel panicked" where ": " reason)
        else
            fail("the kernel " (hung ? "hung" : "stopped early") where)
        return ""
    }

    totals = sprintf("count=%d pass=%d fail=%d skip=%d", nresults,
        results["pass"], results["fail"], results["skip"])
    sub(/ us=[0-9]+$/, "", done)

    if (running)
        fail("test " running " has no result")
    if (nresults + 0 != promised + 0)
        fail("the kernel promised " promised + 0 " tests, " \
            nresults + 0 " have a result")
    else if (done != totals)
        fail("the kernel counted " done ", the log shows " totals)
    if (nresults == 0)
        fail("no test ran")
    return sprintf("%d passed, %d skipped, 0 failed", results["pass"],
        results["skip"])
}

index($0, banner) { booted = 1 }

# A problem that runtests.sh found
/^# failed: / { fail(substr($0, 11)) }
/^# / { next }

# The console says that messages were lost only when it prints the next message.
# It never says so twice in a row.
/messages dropped/ {
    if (dropped && dropped == NR - 1)
        fail("the console reported dropped messages twice in a row")
    dropped = NR
}

/^ktest: ktrf / { began = 1 }
/^ktest: count / { promised = $3 }

/^ktest: run / {
    if (running)
        fail("test " running " has no result")
    if ($3 != previous + 1)
        fail("test " $3 " started after test " previous + 0)
    running = previous = $3
    name = $4
    noreturn = $5 == "noreturn"
    broken = 0
}

/^ktest: expect / {
    sub(/^ktest: expect [0-9]+ /, "")
    wanted[++nwanted] = $0
    next
}

/^ktest: bad / { print; broken = 1 }

/^ktest: (pass|fail|skip) / {
    print
    results[$2]++
    nresults++
    if ($3 != running)
        fail("test " $3 " has a result, but did not start")
    if ($2 == "fail")
        fail("test " $3 " " $4 " failed")
    else if (broken)
        fail("test " $3 " " $4 " has a failed check, but the result is " $2)
    previous = $3
    running = broken = 0
}

/^ktest: done / { done = substr($0, 13) }
/^ktest: / { next }

# All other lines are messages of the kernel, or of QEMU.
{ message[++nmessages] = $0 }

# Two CPUs that panic together can write into the same line.
/PANIC/ {
    panic_line[++npanic_lines] = $0
    while (match($0, /PANIC \(cpu[0-9]+\): /)) {
        cpu = substr($0, RSTART, RLENGTH)
        $0 = substr($0, RSTART + RLENGTH)
        if (npanics == 0)
            reason = $0
        if (!(cpu in panicked))
            npanics++
        panicked[cpu] = 1
    }
}

END {
    if (!booted)
        unfair("the kernel never printed its boot banner")
    if (complaint == "" && !began)
        unfair(npanics ? "the kernel panicked before the tests" : \
            "no test output: built without KTEST=1, or hung")

    if (complaint != "") {
        verdict = judge_complaint()
    } else {
        judge_messages()
        verdict = scenario != "" ? judge_scenario() : judge_tests()
    }

    for (i = 1; i <= nproblems; i++)
        print fail_tag " " problem[i]
    if (nproblems)
        exit 1
    print ok_tag " " verdict
}
