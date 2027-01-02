#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
#
# Copyright (c) 2026, Arka Mondal. All rights reserved.
# Use of this source code is governed by a BSD-style license that
# can be found in the LICENSE file.
#
# runtests.sh - boot a test kernel (KTEST=1) in QEMU and judge its output
#
# Usage:
#
#   tools/runtests.sh [--el2] [--scenario NAME] [--ram LIST] [--reserve LIST]
#                     [--without PART] <kernel.bin> [cpus] [mem_GiB]
#   make check
#
# Options:
#
#   --el2            Enter the kernel at EL2, as most firmware does.
#   --scenario NAME  Expect the test NAME, which makes the kernel panic.
#   --ram LIST       Give the kernel these banks of RAM, size@address, such as
#                    1G@1G,1G@544G, instead of mem_GiB. The first bank starts at
#                    1G and holds the kernel. Needs dtc.
#   --reserve LIST   Reserve these regions, kind:size@address. The kernel must
#                    not use them. Needs dtc. The kind says how the device tree
#                    describes the region:
#                    header  in the memory reservation block
#                    keep    in /reserved-memory
#                    no-map  in /reserved-memory, and must not be mapped. If it
#                            lies over the kernel or the device tree, the kernel
#                            must stop.
#   --without PART   Leave out a part of the machine. Without gicv3 or mte, the
#                    kernel must say so and stop. Without cntfrq, the firmware
#                    does not set the frequency of the timer. The kernel must
#                    read it from the device tree. Needs dtc for cntfrq.
#
# Exit: 0 all tests passed
#       1 a test failed, or the kernel stopped during the tests
#       2 the tests did not run: a tool is missing, the image is bad, or the
#         kernel stopped before the tests

set -u

QEMU=${QEMU:-qemu-system-aarch64}

tools=$(dirname "$0")
banner='AV6 [AArch64] booting'
deadline=10

ram_at=$((0x40000000))
kernel_at=$((0x40200000))
dtb_at=$((0x48000000))
start_at=$((0x48400000))
dtb_size=$((2 << 20)) # of our own tree, the largest that the kernel accepts
uart_clk=24000000     # in QEMU's tree

scenario='' el2='' ram='' reserve='' without=''
complaint='' logfile='' tmp='' qemu_pid='' hung=''

info_tag='[ktest]' ok_tag='[ OK ]' fail_tag='[FAIL]'
if [ -t 1 ]; then
    info_tag=$(printf '\033[1m%s\033[0m' "$info_tag")
    ok_tag=$(printf '\033[32m%s\033[0m' "$ok_tag")
    fail_tag=$(printf '\033[31m%s\033[0m' "$fail_tag")
fi

log() { printf '%s\n' "$*"; }

# The tests cannot run.
die() {
    log "$fail_tag $1"
    exit 2
}

usage() { sed -n '/^# runtests.sh/,/^$/s/^# \{0,1\}//p' "$0"; }

stop_qemu() {
    [ -n "$qemu_pid" ] || return 0
    kill "$qemu_pid" 2>/dev/null
    wait "$qemu_pid" 2>/dev/null
    case $? in
    124 | 137) hung=1 ;; # timeout(1) stopped QEMU
    esac
    qemu_pid=''
}

trap 'stop_qemu; [ -z "$tmp" ] || rm -rf "$tmp"' EXIT
trap 'log "$fail_tag interrupted" >&2; exit 130' HUP INT TERM

need_value() { [ -n "${2:-}" ] || die "$1 needs a value (see --help)"; }

while [ $# -gt 0 ]; do
    case $1 in
    --scenario) need_value "$@"; scenario=$2; shift 2 ;;
    --ram) need_value "$@"; ram=$2; shift 2 ;;
    --reserve) need_value "$@"; reserve=$2; shift 2 ;;
    --without) need_value "$@"; without=$2; shift 2 ;;
    --el2) el2=,virtualization=on; shift ;;
    -h | --help) usage; exit 0 ;;
    -*) die "unknown flag: $1 (see --help)" ;;
    *) break ;;
    esac
done

[ $# -gt 0 ] || die "no kernel image given (see --help)"
bin=$1
cpus=${2:-4}
mem=${3:-1}

gic=3 mte=on
case $without in
'') ;;
gicv3) gic=2 complaint='dtb: no GICv3 in device tree' ;;
mte) mte=off complaint='mte_init: CPU does not implement FEAT_MTE2' ;;
cntfrq) ram=${ram:-${mem}G@1G} ;;
*) die "--without takes gicv3, mte or cntfrq, not $without" ;;
esac

regions=$(echo "$reserve" | tr , ' ')
for region in $regions; do
    case $region in
    header:*@* | keep:*@* | no-map:*@*) ;;
    *) die "--reserve takes header:, keep: or no-map:, not $region" ;;
    esac
done
[ -z "$reserve" ] || ram=${ram:-${mem}G@1G}

for tool in "$QEMU" timeout ${ram:+dtc} ${reserve:+dd}; do
    command -v "$tool" >/dev/null || die "$tool not found in PATH"
done
[ -s "$bin" ] || die "kernel image is missing or empty: $bin"

newer=$(find "$tools/../src" -name '*.[chs]' -newer "$bin" | head -n 1)
[ -z "$newer" ] ||
    die "kernel image is older than $newer: the build did not complete"

# The 64-bit number at an offset of the Image header
header_field() { od -A n -t u8 -j "$1" -N 8 "$bin" | tr -d ' '; }

kernel_size=$(header_field 16)

# LOADOFF= sets the place of the kernel in RAM. QEMU does not put a kernel into
# the first 4 KB.
offset=$(header_field 8)
[ "$offset" -lt 4096 ] || kernel_at=$((ram_at + offset))

logfile=${bin%.bin}.ktrf.log
tmp=${bin%.bin}.runtests
rm -rf "$tmp"
mkdir "$tmp" || die "cannot create $tmp"

bytes() {
    case $1 in
    *K) echo $((${1%K} << 10)) ;;
    *M) echo $((${1%M} << 20)) ;;
    *G) echo $((${1%G} << 30)) ;;
    *T) echo $((${1%T} << 40)) ;;
    *) echo $(($1)) ;;
    esac
}

# A 64-bit number as two device tree cells
cells() { printf '%#x %#x' $(($1 >> 32)) $(($1 & 0xffffffff)); }

# Two regions, each given as address and size
regions_overlap() { [ $(($1 < $3 + $4 && $3 < $1 + $2)) -eq 1 ]; }

# Split kind:size@address into kind, base and size.
split_region() {
    kind=${1%%:*}
    size=${1#*:}
    base=$(bytes "${size#*@}")
    size=$(bytes "${size%@*}")
}

# QEMU has a single bank of RAM, which starts at 1 GB. For --ram, make it reach
# to the end of the highest bank. A bank that ends above 1 TB exists only in the
# device tree, QEMU has no memory there.
reg=''
[ -z "$ram" ] || mem=1
for bank in $(echo "$ram" | tr , ' '); do
    size=$(bytes "${bank%@*}")
    base=$(bytes "${bank#*@}")
    reg="$reg $(cells "$base") $(cells "$size")"
    last=$(((base + size - 1) >> 30))
    if [ "$last" -lt 1024 ] && [ "$last" -gt "$mem" ]; then
        mem=$last
    fi
done

backend=memory-backend-ram,id=ram,size=${mem}G,reserve=off
[ -z "$reserve" ] ||
    backend=memory-backend-file,id=ram,size=${mem}G,mem-path=$tmp/ram,share=on

machine=virt,mte=$mte,gic-version=$gic,memory-backend=ram$el2
set -- -cpu neoverse-n2 -smp "$cpus" -m "${mem}G" -nographic -object "$backend"

# All regions of one kind, as the value of a reg property
reg_of() {
    for region in $regions; do
        split_region "$region"
        [ "$kind" != "$1" ] || echo "$(cells "$base") $(cells "$size")"
    done
}

# Print QEMU's device tree with the banks and the reserved regions added. More
# changes test what the kernel does with a tree that is not from QEMU:
#   cpu@f00  is broken, and the reg of cpu@f01 is not the number of a CPU. The
#            kernel must not use them.
#   off      is a disabled region over the kernel. The kernel must ignore it.
#   later    is a region without an address. The kernel must report it.
# In QEMU's own tree, stdout-path is the path of the console. Here it is an
# alias with options behind it. Without --reserve, it does not end with a NUL
# and the kernel must use serial0 instead.
write_tree() {
    keep=$(reg_of keep)
    nomap=$(reg_of no-map)

    echo '/dts-v1/;'
    for region in $regions; do
        split_region "$region"
        [ "$kind" != header ] ||
            printf '/memreserve/ %#x %#x;\n' "$base" "$size"
    done

    dtc -q -I dtb -O dts "$tmp/qemu.dtb" | tail -n +2

    echo "/ { memory@40000000 { reg = <$reg>; };"
    echo "pl011@9000000 { clock-frequency = <$uart_clk>; };"
    echo 'timer { clock-frequency = <62500000>; };'
    echo 'cpus { #address-cells = <2>;'
    n=0
    while [ $n -lt "$cpus" ]; do
        echo "cpu@$n { reg = <0 $(((n >> 4 << 8) + (n & 15)))>; };"
        n=$((n + 1))
    done
    echo 'cpu@f00 { reg = <0 0xf00>; status = "fail"; };'
    echo 'cpu@f01 { reg = <0 0x1000f01>; }; }; };'

    path='[2f 70 73 63 69 58]' # "/psciX" without a NUL
    [ -z "$reserve" ] || path='"console:115200n8"'
    echo "/ { chosen { stdout-path = $path; };"
    echo 'aliases { console = "/pl011@9000000"; }; };'

    echo '/ { reserved-memory {'
    echo '#address-cells = <2>; #size-cells = <2>; ranges;'
    echo "off { reg = <$(cells "$kernel_at") 0 0x1000>; no-map;"
    echo 'status = "disabled"; };'
    echo 'later { size = <0 0x400000>; };'
    [ -z "$keep" ] || echo "keep { reg = <$keep>; };"
    [ -z "$nomap" ] || echo "no-map { reg = <$nomap>; no-map; };"
    echo '}; };'
}

if [ -n "$ram" ]; then
    uart_clk=48000000
    ! regions_overlap "$kernel_at" "$kernel_size" "$dtb_at" $((8 << 20)) ||
        die "$(printf 'the kernel lies over the device tree at %#x' "$dtb_at")"
    "$QEMU" -M "$machine,dumpdtb=$tmp/qemu.dtb" "$@" >/dev/null 2>&1
    write_tree >"$tmp/av6.dts"
    dtc -q -I dts -O dtb -S $dtb_size -o "$tmp/av6.dtb" "$tmp/av6.dts" ||
        die "cannot write the memory map into QEMU's device tree"

    # Machine code for the last step of a boot loader: set x0 to the device
    # tree, x1 to x3 to 0 and x4 to the kernel, and jump to x4. The code for
    # cntfrq sets CNTFRQ_EL0 to 0.
    set_x4=$(printf '%x' $((0xd2a00004 | kernel_at >> 16 << 5)))
    code="0xaa1f03e1d2a90000 0xaa1f03e3aa1f03e2 0xd61f0080$set_x4"
    [ "$without" != cntfrq ] || code="0xd503201fd51be01f $code"
    set -- "$@" -device "loader,file=$bin,addr=$kernel_at,force-raw=on" \
        -device "loader,file=$tmp/av6.dtb,addr=$dtb_at,force-raw=on" \
        -device "loader,addr=$start_at,cpu-num=0"
    at=$start_at
    for word in $code; do
        set -- "$@" -device "loader,addr=$at,data=$word,data-len=8"
        at=$((at + 8))
    done
else
    set -- "$@" -kernel "$bin"
fi

# Does a region lie over the kernel, the device tree, or the memory where QEMU
# itself writes?
region_is_used() {
    regions_overlap "$1" "$2" "$kernel_at" "$kernel_size" ||
        regions_overlap "$1" "$2" "$dtb_at" "$dtb_size" ||
        regions_overlap "$1" "$2" "$start_at" 32 ||
        regions_overlap "$1" "$2" "$ram_at" $((1 << 20))
}

# Fill pages of QEMU's RAM with the letter U, before QEMU starts. $1 is the
# first page, counted from the start of the RAM, and $2 the number of pages.
fill_pages() {
    dd if=/dev/zero bs=4096 count="$2" 2>/dev/null | tr '\0' U |
        dd of="$tmp/ram" bs=4096 seek="$1" conv=notrunc 2>/dev/null
}

# The reserved regions to check, as "first page:number of pages"
filled=''
for region in $regions; do
    split_region "$region"
    over=''
    if [ "$kind" != no-map ] || [ -n "$complaint" ]; then
        : # no complaint, or the first one is known
    elif regions_overlap "$base" "$size" "$kernel_at" "$kernel_size"; then
        over=$(printf 'the kernel at %#x' "$kernel_at")
    elif regions_overlap "$base" "$size" "$dtb_at" "$dtb_size"; then
        over=$(printf 'the device tree at %#x' "$dtb_at")
    fi
    [ -z "$over" ] || complaint="dtb: no-map region no-map overlaps $over"

    # The kernel reserves whole pages.
    end=$(((base + size + 4095) & ~4095))
    base=$((base & ~4095))
    if [ "$size" -gt 0 ] && [ "$base" -ge "$ram_at" ] &&
        [ "$end" -le $((ram_at + (mem << 30))) ] &&
        ! region_is_used "$base" $((end - base)); then
        filled="$filled $(((base - ram_at) >> 12)):$(((end - base) >> 12))"
    fi
done

if [ -n "$reserve" ]; then
    # RAM is not zero when a real machine starts. The kernel takes its first
    # memory from the end of the highest bank.
    fill_pages $(((mem << 18) - 4096)) 4096
    for pages in $filled; do
        fill_pages "${pages%:*}" "${pages#*:}"
    done
fi

setup="smp=$cpus mem=${ram:-${mem}G}${el2:+ el2}"
setup=$setup${scenario:+ scenario=$scenario}${without:+ without=$without}
setup=$setup${reserve:+ reserve=$reserve}

{
    echo "# runtests $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "# qemu: $("$QEMU" -version | head -n 1)"
    echo "# image: $bin, $(($(wc -c <"$bin"))) bytes"
    echo "# $setup"
} >"$logfile"

log "$info_tag booting $bin ($setup)"

mkfifo "$tmp/console" || die "cannot create $tmp/console"
timeout -k 5 $((deadline + mem / 2)) "$QEMU" -M "$machine" "$@" \
    >"$tmp/console" 2>&1 </dev/null &
qemu_pid=$!

# AV6 cannot power off, so stop QEMU after the last test program or a panic.
# After a panic, read on for a moment: another CPU may panic too.
while IFS= read -r line || [ -n "$line" ]; do
    printf '%s\n' "$line"
    case $line in
    'ktest: expect '*) ;; # the panic itself comes later
    'utest: done') break ;;
    *'PANIC (cpu'*) timeout 0.5 cat; break ;;
    esac
done <"$tmp/console" >>"$logfile"

stop_qemu

# Put a problem into the log, where runtests.awk finds it. The first newline is
# there because the last line of the kernel can be incomplete.
fail() { printf '\n# failed: %s\n' "$1" >>"$logfile"; }

expect() {
    grep -qF "$1" "$logfile" || fail "expected in the log: $1"
}

# What no test in the kernel can see: a CPU that does not start, and wrong
# values for the console and the timer
check_machine() {
    limit=$(sed -n 's/.*dtb: more than \([0-9]*\) CPUs present.*/\1/p' \
        "$logfile")
    expect "smp: ${limit:-$cpus} of ${limit:-$cpus} CPUs are online"
    expect "uart=0x9000000 irq=33 clk=$uart_clk Hz"
    expect 'timer: freq=62500000 Hz'
    [ "$without" != cntfrq ] ||
        expect 'timer: CNTFRQ_EL0 unset, using DTB clock-frequency'
}

# The kernel must not write to a reserved region.
check_regions() {
    for pages in $filled; do
        changed=$(dd if="$tmp/ram" bs=4096 skip="${pages%:*}" \
            count="${pages#*:}" 2>/dev/null | tr -d U | wc -c)
        [ "$changed" -eq 0 ] || fail "the kernel wrote to the region at $(
            printf '%#x' $((ram_at + (${pages%:*} << 12))))"
    done
}

if [ -z "$complaint" ]; then
    check_machine
    check_regions
fi

programs=''
for file in "$tools"/../src/tests/user/*_test.s; do
    programs="$programs $(basename "$file" .s)"
done

awk -f "$tools/runtests.awk" -v banner="$banner" -v complaint="$complaint" \
    -v scenario="$scenario" -v programs="$programs" -v hung="$hung" \
    -v ok_tag="$ok_tag" -v fail_tag="$fail_tag" "$logfile"
status=$?

[ $status -eq 0 ] || log "log: $logfile"
exit $status
