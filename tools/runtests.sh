#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.
#
# runtests.sh - boot a KTEST=1 AV6 kernel and judge the KTRF it prints
#
# AV6 never halts, so the kernel's own "done" line is the completion marker
# rather than the exit of qemu.
#
#   ktest: ktrf 1                       format and version
#   ktest: count 5                      how many results follow
#   ktest: run 3 kmsg_wrap              emitted BEFORE the case
#   ktest: run 1 panic_wedge noreturn   no result is coming
#   ktest: expect 1 PANIC: 1 CPUs       what the log must contain instead
#   ktest: pass 3 kmsg_wrap checks=9 us=41
#   ktest: bad 3 file.c:71 detail       one per failed check
#   ktest: done count=5 pass=5 ...      the run finished
#
# A count with no matching done means the run was cut short, and the last
# "run" line names the case that did it. That is why run comes first.
#
# Usage:
#
#   tools/runtests.sh [--el2] [--scenario NAME] [--ram LIST] [--reserve LIST]
#                     [--without PART] <kernel.bin> [cpus] [mem_GiB]
#   make check
#
# Exit: 0 everything passed
#       1 the kernel worked and a test failed
#       2 the kernel never got a fair run (bad image, missing qemu, hang,
#         crash before the tests)
#
# Note:
#   --scenario NAME makes the kernel panic. --el2 enters it at EL2.
#   --ram LIST replaces mem_GiB with a list of banks, size@address, such as
#     1G@1G,1G@544G. The first one starts at 1G and holds the kernel. Needs dtc.
#   --reserve LIST puts reserved memory into the device tree, kind:size@address.
#     header: an entry of the memory reservation block
#     keep:   a range of the /reserved-memory region "keep"
#     no-map: a range of the /reserved-memory region "no-map", which must not
#             be mapped
#     Each one is filled with a pattern, which must survive the run. A no-map
#     range over the kernel or the device tree must stop the kernel.
#   --without gicv3 or --without mte leaves out a part AV6 needs. The kernel
#     must name it and stop.

set -u -o pipefail

BOLD=$'\033[1m' RST=$'\033[0m'
RED=$'\033[31m' GRN=$'\033[32m'

QEMU=${QEMU:-qemu-system-aarch64}
DEADLINE=100                # 100 * 0.1s : POLLING, more for each GiB
BANNER='AV6 \[AArch64\] booting'

SCENARIO=""
EL2=""
BIN=""
CPUS=4
MEM=1
RAM=""
RESERVE=""
WITHOUT=""
COMPLAINT=""
DTB=""
RAMFILE=""
LOG=""
QEMU_PID=""

declare -a FAILURES=()
declare -a BROKEN=()                # harness problem, not test failures

log() { printf '%s\n' "$*"; }
info() { log "${BOLD}[ktest]${RST} $*"; }
ok() { log "${GRN}[ OK ]${RST} $*"; }
err() { log "${RED}[FAIL]${RST} $*"; }

fail() { FAILURES+=("$1"); err "$1"; }      # the code is wrong
broke() { BROKEN+=("$1"); err "$1"; }       # the run was not fair
die() { broke "$1"; verdict; }

evidence() { grep -v '^ktest: ' "$LOG" || true; }
panicked() { evidence | grep -q 'PANIC (cpu'; }

usage() { sed -e '1d' -e '/^[^#]/,$d' -e 's/^# \{0,1\}//' "$0"; }

stop_qemu() {
    [[ -n $QEMU_PID ]] || return 0
    kill "$QEMU_PID" 2>/dev/null
    wait "$QEMU_PID" 2>/dev/null
    QEMU_PID=""
}

cleanup() {
    stop_qemu
    [[ -n $DTB ]] && rm -f "$DTB" "$DTB.dts"
    [[ -n $RAMFILE ]] && rm -f "$RAMFILE"
    return 0
}
trap cleanup EXIT
trap 'err "interrupted"; exit 130' INT TERM

verdict() {
    echo
    if [[ ${#BROKEN[@]} -gt 0 ]]; then
        err "${#BROKEN[@]} harness problem(s):"
        printf '    %s\n' "${BROKEN[@]}"
        [[ -n $LOG && -f $LOG ]] && log "    log: $LOG"
        exit 2
    fi
    if [[ ${#FAILURES[@]} -gt 0 ]]; then
        err "${#FAILURES[@]} failure(s):"
        printf '    %s\n' "${FAILURES[@]}"
        log "    log: $LOG"
        exit 1
    fi
    exit 0
}

# arguments
need_value() { [[ -n ${2:-} ]] || die "$1 needs a value (see --help)"; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --scenario) need_value "$@"; SCENARIO="$2"; shift 2 ;;
        --ram) need_value "$@"; RAM="$2"; shift 2 ;;
        --reserve) need_value "$@"; RESERVE="$2"; shift 2 ;;
        --without) need_value "$@"; WITHOUT="$2"; shift 2 ;;
        --el2) EL2=",virtualization=on"; shift ;;
        -h|--help) usage; exit 0 ;;
        -*) die "unknown flag: $1 (see --help)" ;;
        *) break ;;
    esac
done

[[ $# -gt 0 ]] || die "no kernel image given (see --help)"
BIN="$1"
CPUS="${2:-4}"
MEM="${3:-1}"

GIC=3
MTE=on
case "$WITHOUT" in
    "") ;;
    gicv3) GIC=2; COMPLAINT="dtb: no GICv3 in device tree" ;;
    mte) MTE=off; COMPLAINT="mte_init: CPU does not implement FEAT_MTE2" ;;
    *) die "--without takes gicv3 or mte, not $WITHOUT" ;;
esac

# preflight
command -v "$QEMU" >/dev/null || die "$QEMU not found in PATH"
[[ -f $BIN ]] || die "kernel image not found: $BIN"
[[ -s $BIN ]] || die "kernel image is empty: $BIN"

newest=$(find "$(dirname "$0")/../src" -name '*.[chs]' -newer "$BIN" \
    -print -quit 2>/dev/null)
[[ -z $newest ]] \
    || die "kernel image is older than $newest : the build did not complete"

"$QEMU" -machine help 2>/dev/null | grep -q '^virt ' \
    || die "$QEMU has no 'virt' machine"
"$QEMU" -cpu help 2>/dev/null | grep -qw 'neoverse-n2' \
    || die "$QEMU has no 'neoverse-n2' cpu"

LOG="${BIN%.bin}".ktrf.log

# RAM banks. QEMU has one bank at 1 GB. This gives it enough memory for the
# highest bank and writes the list into its device tree. A bank that ends above
# 1 TB is only described, nothing is behind it.
bytes() {
    case "$1" in
        *T) echo $((${1%T} << 40)) ;;
        *G) echo $((${1%G} << 30)) ;;
        *M) echo $((${1%M} << 20)) ;;
        *K) echo $((${1%K} << 10)) ;;
        *) echo $(($1)) ;;
    esac
}

# A 64-bit number as two device tree cells
cells() {
    printf '%#x %#x' $(($1 >> 32)) $(($1 & 0xffffffff))
}

# Each region is an address and a size.
regions_overlap() {
    (($1 < $3 + $4 && $3 < $1 + $2))
}

RAM_AT=$((1 << 30))
KERNEL_AT=$((0x40200000))
DTB_AT=$((0x48000000))
START_AT=$((0x48400000))

declare -a LOAD=(-kernel "$BIN") RSV_KIND=() RSV_BASE=() RSV_SIZE=()
REG=""
[[ -z $RESERVE || -n $RAM ]] || RAM="${MEM}G@1G"

if [[ -n $RAM ]]; then
    command -v dtc >/dev/null \
        || die "dtc not found in PATH, --ram and --reserve need it"

    MEM=1
    IFS=, read -ra BANKS <<<"$RAM"
    for bank in "${BANKS[@]}"; do
        size=$(bytes "${bank%@*}")
        base=$(bytes "${bank#*@}")
        REG+=" $(cells "$base") $(cells "$size")"
        top=$((((base + size - 1) >> 30) + 1))
        [[ $top -le 1024 && $((top - 1)) -gt $MEM ]] && MEM=$((top - 1))
    done
fi

if [[ -n $RESERVE ]]; then
    IFS=, read -ra REGIONS <<<"$RESERVE"
    for region in "${REGIONS[@]}"; do
        range=${region#*:}
        case "${region%%:*}" in
            header|keep|no-map) RSV_KIND+=("${region%%:*}") ;;
            *) die "--reserve takes header:, keep: or no-map:, not $region" ;;
        esac
        RSV_SIZE+=("$(bytes "${range%@*}")")
        RSV_BASE+=("$(bytes "${range#*@}")")
    done
fi

BACKEND="memory-backend-ram,id=ram,size=${MEM}G,reserve=off"
if [[ -n $RESERVE ]]; then
    RAMFILE="${BIN%.bin}".ram
    BACKEND="memory-backend-file,id=ram,size=${MEM}G,mem-path=$RAMFILE,share=on"
fi

MACHINE="virt,mte=$MTE,gic-version=$GIC,memory-backend=ram$EL2"
declare -a VM=(-cpu neoverse-n2 -smp "$CPUS" -m "${MEM}G" -nographic
    -object "$BACKEND")

# The ranges of one kind, as a reg property
reg_of() {
    local i

    for i in "${!RSV_KIND[@]}"; do
        [[ ${RSV_KIND[i]} == "$1" ]] || continue
        printf '%s %s ' "$(cells "${RSV_BASE[i]}")" "$(cells "${RSV_SIZE[i]}")"
    done
}

# QEMU's device tree with the banks and the reserved regions written into it.
# The kernel must ignore "off", which is disabled and lies over the kernel, and
# report "later", which has no address.
write_tree() {
    local i keep nomap

    keep=$(reg_of keep)
    nomap=$(reg_of no-map)

    echo '/dts-v1/;'
    for i in "${!RSV_KIND[@]}"; do
        [[ ${RSV_KIND[i]} == header ]] || continue
        printf '/memreserve/ %#x %#x;\n' "${RSV_BASE[i]}" "${RSV_SIZE[i]}"
    done

    dtc -q -I dtb -O dts "$DTB" | tail -n +2

    echo "/ { memory@40000000 { reg = <$REG>; }; };"
    [[ -n $RESERVE ]] || return 0

    echo '/ { reserved-memory {'
    echo '#address-cells = <2>; #size-cells = <2>; ranges;'
    echo "off { reg = <$(cells "$KERNEL_AT") 0 0x1000>; no-map;"
    echo 'status = "disabled"; };'
    echo 'later { size = <0 0x400000>; };'
    [[ -z $keep ]] || echo "keep { reg = <$keep>; };"
    [[ -z $nomap ]] || echo "no-map { reg = <$nomap>; no-map; };"
    echo '}; };'
}

pattern() {
    head -c "$1" < <(yes 'reserved by the firmware')
}

if [[ -n $RAM ]]; then
    DTB="${BIN%.bin}".ram.dtb
    "$QEMU" -M "$MACHINE,dumpdtb=$DTB" "${VM[@]}" >/dev/null 2>&1
    write_tree >"$DTB.dts"
    dtc -q -I dts -O dtb -o "$DTB" "$DTB.dts" \
        || die "cannot write the memory map into QEMU's device tree"

    # The start code is what a boot loader does last: x0 = device tree,
    # x1 to x3 = 0, jump to the kernel.
    LOAD=(-device "loader,file=$BIN,addr=$KERNEL_AT,force-raw=on"
        -device "loader,file=$DTB,addr=$DTB_AT,force-raw=on"
        -device "loader,addr=$START_AT,cpu-num=0")
    at=$START_AT
    for code in 0xaa1f03e1d2a90000 0xaa1f03e3aa1f03e2 0xd61f0080d2a80404; do
        LOAD+=(-device "loader,addr=$at,data=$code,data-len=8")
        at=$((at + 8))
    done
fi

# Fill the reserved regions, as far as QEMU has memory for them. One that lies
# over the kernel or the device tree cannot be filled.
declare -a FILLED=()
if [[ -n $RESERVE ]]; then
    rm -f "$RAMFILE"
    truncate -s "${MEM}G" "$RAMFILE" || die "cannot create $RAMFILE"

    # The Image header says how much memory the kernel takes.
    kernel_size=$(od -An -t u8 -j 16 -N 8 "$BIN")
    dtb_size=$(stat -c %s "$DTB")

    for i in "${!RSV_KIND[@]}"; do
        base=${RSV_BASE[i]} size=${RSV_SIZE[i]} over=""

        ! regions_overlap "$base" "$size" "$RAM_AT" $((1 << 20)) \
            && ! regions_overlap "$base" "$size" "$START_AT" 24 \
            || die "$(printf 'QEMU itself writes to the region at %#x' "$base")"

        regions_overlap "$base" "$size" "$DTB_AT" "$dtb_size" \
            && over=$(printf 'the device tree at %#x' "$DTB_AT")
        regions_overlap "$base" "$size" "$KERNEL_AT" "$kernel_size" \
            && over=$(printf 'the kernel at %#x' "$KERNEL_AT")

        if [[ -n $over ]]; then
            [[ ${RSV_KIND[i]} != no-map || -n $COMPLAINT ]] \
                || COMPLAINT="dtb: no-map region no-map overlaps $over"
        elif ((base >= RAM_AT && base + size <= RAM_AT + (MEM << 30))); then
            pattern "$size" | dd of="$RAMFILE" bs=64K seek=$((base - RAM_AT)) \
                oflag=seek_bytes conv=notrunc status=none \
                || die "cannot write to $RAMFILE"
            FILLED+=("$i")
        fi
    done
fi

DEADLINE=$((DEADLINE + 2 * MEM))

SETUP="smp=$CPUS mem=${RAM:-${MEM}G}${EL2:+ el2}"
SETUP+="${SCENARIO:+ scenario=$SCENARIO}${WITHOUT:+ without=$WITHOUT}"
SETUP+="${RESERVE:+ reserve=$RESERVE}"

# boot
{
    echo "# runtests $(date -Is)"
    echo "# qemu: $("$QEMU" -version | head -1)"
    echo "# image: $BIN ($(stat -c '%s bytes, %y' "$BIN"))"
    echo "# $SETUP"
} >"$LOG"

info "booting $BIN ($SETUP)"

"$QEMU" -M "$MACHINE" "${VM[@]}" "${LOAD[@]}" >>"$LOG" 2>&1 </dev/null &
QEMU_PID=$!

# After a panic, wait until nothing was printed for half a second, so that a
# second CPU that panics is seen too.
alive=1
size=0
quiet=0
for ((i = 0; i < DEADLINE; i++)); do
    grep -q '^ktest: done ' "$LOG" 2>/dev/null && break
    if panicked; then
        now=$(stat -c %s "$LOG")
        quiet=$((now == size ? quiet + 1 : 0))
        size=$now
        [[ $quiet -ge 5 ]] && break
    fi
    kill -0 "$QEMU_PID" 2>/dev/null || { alive=0; break; }
    sleep 0.1
done

stop_qemu

grep -qE "$BANNER" "$LOG" \
    || die "kernel never reached its boot banner - qemu problem"

# The console reports a loss together with the next message it prints.
awk '/messages dropped/ { if (again) exit 1; again = 1; next }
    { again = 0 }' "$LOG" \
    || fail "the console reported dropped messages twice in a row"

if [[ -n $COMPLAINT ]]; then
    evidence | grep -Fq "PANIC (cpu0): $COMPLAINT" \
        || fail "expected in the log: PANIC (cpu0): $COMPLAINT"
    [[ $(evidence | grep -c 'PANIC') -eq 1 ]] \
        || fail "expected one line with PANIC in the log"
    [[ ${#FAILURES[@]} -eq 0 ]] && ok "reported: $COMPLAINT"
    verdict
fi

# Reserved memory: not kalloc's, unmapped if no-map, and never written to
ranges() {
    sed -n "s/.*physmem: $1: \(0x[0-9a-f]*\)-\(0x[0-9a-f]*\) .*/\1 \2/p" "$LOG"
}

for i in "${!RSV_KIND[@]}"; do
    base=${RSV_BASE[i]} size=${RSV_SIZE[i]}
    what=$(printf '%s memory at %#x' "${RSV_KIND[i]}" "$base")

    while read -r first last; do
        ! regions_overlap "$base" "$size" "$first" $((last - first)) \
            || fail "kalloc owns $what"
    done < <(ranges 'seg [0-9]*')

    [[ ${RSV_KIND[i]} == no-map ]] || continue
    unmapped=0
    while read -r first last; do
        ((base >= first && base + size <= last)) && unmapped=1
    done < <(ranges 'not mapped')
    [[ $unmapped -eq 1 ]] || fail "the kernel does not list $what as not mapped"
done

for i in "${FILLED[@]}"; do
    base=${RSV_BASE[i]} size=${RSV_SIZE[i]}
    what=$(printf '%s memory at %#x' "${RSV_KIND[i]}" "$base")

    pattern "$size" \
        | cmp -s -n "$size" -i "0:$((base - RAM_AT))" - "$RAMFILE" \
        || fail "the kernel wrote to $what"
done

[[ -z $RESERVE ]] \
    || evidence | grep -Fq 'reserved region later has no address, skipped' \
    || fail "the region without an address was not reported"

if ! grep -q '^ktest: ktrf ' "$LOG"; then
    if evidence | grep -q 'PANIC'; then
        die "kernel panicked before the tests ran"
    fi
    die "no KTRF output : is $BIN built with KTEST=1?"
fi

grep -E '^ktest: (pass|fail|skip|bad) ' "$LOG" || true

# scenario
if [[ -n $SCENARIO ]]; then
    grep -q "^ktest: run [0-9]* $SCENARIO noreturn\$" "$LOG" \
        || fail "scenario $SCENARIO never started, or is no KTEST_NORETURN case"
    ! grep -q '^ktest: done ' "$LOG" \
        || fail "scenario $SCENARIO returned"

    declare -a WANTED=()
    while IFS= read -r want; do
        WANTED+=("$want")
        evidence | grep -Fq "$want" || fail "expected in the log: $want"
    done < <(sed -n 's/^ktest: expect [0-9]* //p' "$LOG")

    panics=$(evidence | grep -o 'PANIC (cpu[0-9]*)' | sort -u | wc -l)
    [[ $panics -eq 1 ]] || fail "$panics CPUs panicked, expected 1"

    while IFS= read -r line; do
        for want in "${WANTED[@]}"; do
            [[ $line == *"$want"* ]] && continue 2
        done
        fail "undeclared distress: $line"
    done < <(evidence | grep -E 'unhandled|did not stop')

    echo
    info "panic output, for reading:"
    evidence | grep -E 'PANIC' | sed 's/^/    /'
    [[ ${#FAILURES[@]} -eq 0 ]] && ok "scenario $SCENARIO behaved"
    verdict
fi

done_line=$(grep '^ktest: done ' "$LOG" || true)
if [[ -z $done_line ]]; then
    last=$(grep '^ktest: run ' "$LOG" | tail -1)
    where=${last:+ in ${last#ktest: run }}
    if panicked; then
        why=$(evidence | sed -n 's/.*PANIC (cpu[0-9]*): //p' | head -1)
        fail "kernel panicked$where: $why"
    elif [[ $alive -eq 1 ]]; then
        fail "kernel hung$where"
    else
        fail "kernel stopped early$where"
    fi
    verdict
fi

promised=$(sed -n 's/^ktest: count \([0-9]*\).*/\1/p' "$LOG")
reported=${done_line#*count=}
reported=${reported%% *}
passed=${done_line#*pass=}
passed=${passed%% *}
failed=${done_line#*fail=}
failed=${failed%% *}
skipped=${done_line#*skip=}
skipped=${skipped%% *}

[[ $promised == "$reported" ]] \
    || fail "promised $promised cases, reported $reported"
[[ $((passed + failed + skipped)) -eq $reported ]]  \
    || fail "$passed + $failed + $skipped does not add up to $reported"
[[ $failed == 0 ]] \
    || fail "$failed of $reported cases failed"
[[ $reported -gt 0 || -n ${KTEST_ONLY:-} ]] \
    || fail "zero cases ran: nothing registered in .ktest"
[[ $skipped -eq 0 ]] || log "$skipped case(s) not applicable to this build"

bad_lines=$(grep -c '^ktest: bad ' "$LOG")
[[ $bad_lines -eq 0 || $failed != 0 ]]  \
    || fail "$bad_lines bad line(s), but the done line says fail=0"

expect=1
while read -r verb idx _; do
    case "$verb" in
        run)
            [[ $idx == "$expect" ]] \
                || fail "expected run $expect, got run $idx"
            ;;
        pass|fail|skip) expect=$((expect + 1)) ;;
    esac
done < <(sed -n 's/^ktest: \(run\|pass\|fail\|skip\) /\1 /p' "$LOG")

if evidence | grep -qE 'unhandled|did not stop'; then
    fail "kernel logged distress during the run:"
    evidence | grep -nE 'unhandled|did not stop' | sed 's/^/        /'
fi

[[ ${#FAILURES[@]} -eq 0 && ${#BROKEN[@]} -eq 0 ]] \
    && ok "$passed passed, $skipped skipped, $failed failed"
verdict
