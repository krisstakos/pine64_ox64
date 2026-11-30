#!/bin/sh
# Board side of npu-layer-test.py: run the prepared layer on the NPU
# through the bflb-npu debugfs files (cached scratch, scratch_kb >= 2048).
#   sh npu-layer-run.sh DIR
set -e
J=$1
. $J/job.sh
D=$(ls -d /sys/kernel/debug/bflb-npu/*)
P=$D/poke
echo reset > $D/control
dd if=/dev/zero of=$D/scratch bs=65536 count=32 2>/dev/null
dd if=$J/input.bin of=$D/scratch bs=$PATCH seek=$IN_SLOT conv=notrunc 2>/dev/null
dd if=$J/inst.bin of=$D/scratch bs=4096 seek=448 conv=notrunc 2>/dev/null
dd if=$J/bias.bin of=$D/scratch bs=4096 seek=449 conv=notrunc 2>/dev/null
dd if=$J/weights.bin of=$D/scratch bs=4096 seek=450 conv=notrunc 2>/dev/null
echo "0x18 scratch+0x1c0000" > $P
echo "0x14 scratch+0x1c1000" > $P
echo "0x10 scratch+0x1c2000" > $P
echo "0x1c scratch+0" > $P
echo "0x20 $PATCH" > $P
echo "0x00 ${GCFG:-0x07050000}" > $P     # bit 0: unsigned input
echo "0x04 ${ICFG:-0}" > $P              # relu_n in [20:16]
echo "0x24 0" > $P              # not TFLite
echo start > $D/control
echo wait > $D/control 2>/dev/null || { echo "no interrupt within 1 s"; sleep 0.5; }
# busybox dd gave wrong data reading the slot back; seek and read in Python
python3 -c "import sys; f=open(sys.argv[1],'rb'); f.seek(int(sys.argv[2])); open(sys.argv[4],'wb').write(f.read(int(sys.argv[3])))" \
	$D/scratch $((OUT_SLOT * PATCH)) $OUT_BYTES $J/output.bin
grep -E "irq_count|start_to" $D/status
