#!/bin/sh
# First NPU run: meetkai_clf NPU stream, zero input, 4 patches of 256 KiB.
# Result on the Ox64 (scratch_kb=2048, cached scratch): IRQ 1.3 ms after
# START, slots 0/1 hold L0..L3 output; each clear+resume runs the next
# segment and raises the IRQ again (the CPU ops in between are not run).
set -e
D=$(ls -d /sys/kernel/debug/bflb-npu/*)
P=$D/poke
dd if=/dev/zero of=$D/scratch bs=65536 count=32 2>/dev/null
dd if=npu_inst.bin of=$D/scratch bs=4096 seek=256 conv=notrunc 2>/dev/null
dd if=npu_bias.bin of=$D/scratch bs=4096 seek=257 conv=notrunc 2>/dev/null
dd if=npu_weights.bin of=$D/scratch bs=4096 seek=260 conv=notrunc 2>/dev/null
echo "0x18 scratch+0x100000" > $P
echo "0x14 scratch+0x101000" > $P
echo "0x10 scratch+0x104000" > $P
echo "0x1c scratch+0" > $P
echo "0x20 0x40000" > $P
echo "0x00 0x07050000" > $P
echo "0x04 0" > $P
echo "0x24 0x80000000" > $P
echo start > $D/control
sleep 1
cat $D/status
grep -E 'GENERAL|INT_CFG|0x0[04]' $D/regs | head -4
# how much of the 4 patches changed (nonzero bytes per patch)
for i in 0 1 2 3; do printf "patch %d nonzero: " $i; dd if=$D/scratch bs=262144 skip=$i count=1 2>/dev/null | tr -d '\000' | wc -c; done
