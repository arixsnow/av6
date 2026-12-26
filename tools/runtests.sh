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
#   --without PART   Leave out gicv3 or mte. The kernel must say so and stop.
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
*) die "--without takes gicv3 or mte, not $without" ;;
esac

regions=$(echo "$reserve" | tr , ' ')
for region in $regions; do
    case $region in
    header:*@* | keep:*@* | no-map:*@*) ;;
    *) die "--reserve takes header:, keep: or no-map:, not $region" ;;
    esac
done
[ -z "$reserve" ] || ram=${ram:-${mem}G@1G}

for tool in "$QEMU" timeout ${ram:+dtc}; do
    command -v "$tool" >/dev/null || die "$tool not found in PATH"
done
[ -s "$bin" ] || die "kernel image is missing or empty: $bin"

newer=$(find "$tools/../src" -name '*.[chs]' -newer "$bin" | head -n 1)
[ -z "$newer" ] ||
    die "kernel image is older than $newer: the build did not complete"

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
region_inside() { [ $(($1 >= $3 && $1 + $2 <= $3 + $4)) -eq 1 ]; }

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

# Print QEMU's device tree with the banks and the reserved regions added, and
# with two more regions to test the kernel. It must ignore "off", which is
# disabled and lies over the kernel, and report "later", which has no address.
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

    echo "/ { memory@40000000 { reg = <$reg>; }; };"
    [ -n "$reserve" ] || return 0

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
    "$QEMU" -M "$machine,dumpdtb=$tmp/qemu.dtb" "$@" >/dev/null 2>&1
    write_tree >"$tmp/av6.dts"
    dtc -q -I dts -O dtb -o "$tmp/av6.dtb" "$tmp/av6.dts" ||
        die "cannot write the memory map into QEMU's device tree"

    # Machine code for the last step of a boot loader: set x0 to the device
    # tree and x1 to x3 to 0, and jump to the kernel.
    set -- "$@" -device "loader,file=$bin,addr=$kernel_at,force-raw=on" \
        -device "loader,file=$tmp/av6.dtb,addr=$dtb_at,force-raw=on" \
        -device "loader,addr=$start_at,cpu-num=0"
    at=$start_at
    for code in 0xaa1f03e1d2a90000 0xaa1f03e3aa1f03e2 0xd61f0080d2a80404; do
        set -- "$@" -device "loader,addr=$at,data=$code,data-len=8"
        at=$((at + 8))
    done
else
    set -- "$@" -kernel "$bin"
fi

pattern() {
    awk -v size="$1" 'BEGIN {
        text = "reserved by the firmware\n"
        while (length(text) < 65536)
            text = text text
        for (; size > 0; size -= length(text))
            printf "%s", substr(text, 1, size)
    }'
}

# Fill each reserved region with a pattern, to see later whether the kernel
# wrote to it. Leave out a region where QEMU has no memory, and one that lies
# over the kernel or the device tree.
if [ -n "$reserve" ]; then
    # The Image header contains the size of the kernel in memory.
    kernel_size=$(od -A n -t u8 -j 16 -N 8 "$bin")
    dtb_size=$(wc -c <"$tmp/av6.dtb")
fi
for region in $regions; do
    split_region "$region"
    over=''

    if regions_overlap "$base" "$size" "$ram_at" $((1 << 20)) ||
        regions_overlap "$base" "$size" "$start_at" 24; then
        die "$(printf 'QEMU itself writes to the region at %#x' "$base")"
    elif regions_overlap "$base" "$size" "$kernel_at" "$kernel_size"; then
        over=$(printf 'the kernel at %#x' "$kernel_at")
    elif regions_overlap "$base" "$size" "$dtb_at" "$dtb_size"; then
        over=$(printf 'the device tree at %#x' "$dtb_at")
    elif region_inside "$base" "$size" "$ram_at" $((mem << 30)); then
        pattern "$size" >"$tmp/$base"
        set -- "$@" -device "loader,file=$tmp/$base,addr=$base,force-raw=on"
    fi

    if [ -n "$over" ] && [ "$kind" = no-map ] && [ -z "$complaint" ]; then
        complaint="dtb: no-map region no-map overlaps $over"
    fi
done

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
timeout -k 5 $((deadline + mem / 5)) "$QEMU" -M "$machine" "$@" \
    >"$tmp/console" 2>&1 </dev/null &
qemu_pid=$!

# AV6 cannot power off, so stop QEMU when the tests are done or the kernel
# panicked. After a panic, read on for a moment: another CPU may panic too.
while IFS= read -r line || [ -n "$line" ]; do
    printf '%s\n' "$line"
    case $line in
    'ktest: done '*) break ;;
    *'PANIC (cpu'*) timeout 0.5 cat; break ;;
    esac
done <"$tmp/console" >>"$logfile"

stop_qemu

# Put a problem into the log, where runtests.awk finds it. The first newline is
# there because the last line of the kernel can be incomplete.
fail() { printf '\n# failed: %s\n' "$1" >>"$logfile"; }

# Is the check $1 true for the region and a range that the kernel lists as $2?
any_range() {
    ranges=$(sed -n "s/.*physmem: $2: \(0x[0-9a-f]*-0x[0-9a-f]*\) .*/\1/p" \
        "$logfile")
    for range in $ranges; do
        first=${range%-*}
        ! "$1" "$base" "$size" "$first" $((${range#*-} - first)) || return 0
    done
    return 1
}

check_regions() {
    for region in $regions; do
        split_region "$region"
        what=$(printf '%s memory at %#x' "$kind" "$base")

        ! any_range regions_overlap 'seg [0-9]*' || fail "kalloc owns $what"
        [ "$kind" != no-map ] || any_range region_inside 'not mapped' ||
            fail "the kernel does not list $what as not mapped"

        [ ! -f "$tmp/$base" ] ||
            tail -c +$((base - ram_at + 1)) "$tmp/ram" | head -c "$size" |
            cmp -s - "$tmp/$base" ||
            fail "the kernel wrote to $what"
    done

    grep -qF 'reserved region later has no address, skipped' "$logfile" ||
        fail "the region without an address was not reported"
}

[ -z "$reserve" ] || [ -n "$complaint" ] || check_regions

awk -f "$tools/runtests.awk" -v banner="$banner" -v complaint="$complaint" \
    -v scenario="$scenario" -v hung="$hung" -v ok_tag="$ok_tag" \
    -v fail_tag="$fail_tag" "$logfile"
status=$?

[ $status -eq 0 ] || log "log: $logfile"
exit $status
