#!/bin/sh
# Write the NPU scratch buffer 64 KiB at a time at increasing offsets,
# logging each physical address to the kernel log first, to find the
# address range whose writes hang the board.
#   sh scratch-walk.sh [scratch_kb]
KB=${1:-2048}
log() { echo "npu-walk: $*" > /dev/kmsg; sleep 0.3; }
mount | grep -q debugfs || mount -t debugfs none /sys/kernel/debug
rmmod bflb_npu 2>/dev/null
insmod /root/bflb-npu.ko scratch_kb=$KB || exit 1
D=$(ls -d /sys/kernel/debug/bflb-npu/*)
base=$(sed -n 's/^scratch_dma: //p' $D/status)
log "scratch at $base, $KB KiB"
i=0
while [ $i -lt $((KB / 64)) ]; do
    log "write 64 KiB at $(printf 0x%x $((base + i * 65536)))"
    dd if=/dev/zero of=$D/scratch bs=65536 seek=$i count=1 conv=notrunc 2>/dev/null
    i=$((i + 1))
done
log "done, all $KB KiB written"
