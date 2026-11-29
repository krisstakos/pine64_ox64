#!/bin/sh
# Drive the BL808 GPDAC channel A by hand (no driver) and read the pad back
# through ADC3: both are on GPIO11, header pin 29. Needs the GPADC driver
# for the read-back. Prints the GPDAC registers before and after, so the
# boot state of the DAC and its 512 kHz digital clock is visible too.
#   sh dac-devmem.sh [codes...]      default: 0 256 512 768 1023
GLB=0x20000000
GPIP=0x20002000
r() { devmem $(printf 0x%x $(($1))) 32; }
w() { devmem $(printf 0x%x $(($1))) 32 $(printf 0x%x $(($2))); }
dump() {
    echo "$1: ctrl $(r $GLB+0x120) a $(r $GLB+0x124) b $(r $GLB+0x128)" \
         "data $(r $GLB+0x12c) gpip_cfg $(r $GPIP+0x40) dma $(r $GPIP+0x44)" \
         "dig_clk $(r $GLB+0x250) cgen1 $(r $GLB+0x584)"
}
adc=$(grep -l bl808-gpadc /sys/bus/iio/devices/*/name | head -1)
adc=${adc%/name}
scale=$(cat $adc/in_voltage3_scale 2>/dev/null || cat $adc/in_voltage_scale)
mv() {
    s=0; for i in 1 2 3 4 5 6 7 8; do s=$((s + $(cat $adc/in_voltage3_raw))); done
    awk -v s=$s -v k=$scale 'BEGIN { printf "%.1f", s * k / 8 }'
}

dump before
echo "pad, DAC off: $(mv) mV"
ctrl=$(r $GLB+0x120)
w $GLB+0x120 "$ctrl & ~3"          # A/B analog reset
w $GLB+0x120 "($ctrl | 3) & ~0x100" # out of reset, internal reference
w $GPIP+0x44 0                      # no DMA
w $GPIP+0x40 1                      # GPDAC_EN, data from the GLB register
w $GLB+0x124 "$(r $GLB+0x124) | 3"  # A_EN | IOA_EN
for c in ${@:-0 256 512 768 1023}; do
    w $GLB+0x12c "($(r $GLB+0x12c) & ~0x3ff0000) | ($c << 16)"
    usleep 5000 2>/dev/null || sleep 1
    echo "code $c: $(mv) mV"
done
dump after
w $GLB+0x124 "$(r $GLB+0x124) & ~3"
w $GLB+0x12c "$(r $GLB+0x12c) & ~0x3ff0000"
echo "pad, DAC off again: $(mv) mV"
