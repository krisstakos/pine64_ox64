#!/bin/sh
# Find which scratch writes hang the board. Each step is logged to the
# kernel log first, so the serial console shows the last step reached.
#   sh scratch-probe.sh [scratch_kb]
KB=${1:-64}
log() { echo "npu-probe: $*" > /dev/kmsg; sleep 1; }
mount | grep -q debugfs || mount -t debugfs none /sys/kernel/debug
rmmod bflb_npu 2>/dev/null
log "insmod scratch_kb=$KB"
insmod /root/bflb-npu.ko scratch_kb=$KB || exit 1
D=$(ls -d /sys/kernel/debug/bflb-npu/*)
log "$(grep scratch_dma $D/status)"
log "read 4 KiB"; dd if=$D/scratch of=/dev/null bs=4096 count=1 2>/dev/null
log "write 4 bytes"; printf 'abcd' | dd of=$D/scratch conv=notrunc 2>/dev/null
log "write 4 KiB"; dd if=/dev/zero of=$D/scratch bs=4096 count=1 conv=notrunc 2>/dev/null
n=1
while [ $((n * 4)) -le $KB ]; do
    log "write $((n * 4)) KiB at offset 0"
    dd if=/dev/zero of=$D/scratch bs=4096 count=$n conv=notrunc 2>/dev/null
    n=$((n * 2))
done
log "done"
