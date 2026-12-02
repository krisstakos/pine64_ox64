#!/bin/sh
set -eu
cd "$(dirname "$0")"
for fd in /proc/[0-9]*/fd/*; do
	case "$(readlink "$fd" 2>/dev/null || true)" in
		/dev/video*|/dev/media*) echo "Camera device in use"; exit 1 ;;
	esac
done
state=/sys/class/watchdog/watchdog0/state
[ "$(cat "$state")" = inactive ]
watchdog -F -T 20 -t 2 /dev/watchdog0 > /dev/null 2>&1 &
wpid=$!
cleanup() {
	rmmod video_probe 2>/dev/null || true
	rmmod video_overlay 2>/dev/null || true
	kill "$wpid" 2>/dev/null || true
	wait "$wpid" 2>/dev/null || true
}
trap cleanup EXIT
sleep 1
[ "$(cat "$state")" = active ] && kill -0 "$wpid"
insmod video-overlay.ko
insmod video-probe.ko
dmesg | grep 'bl808-dsi-video-probe' | tail -15
test -L /sys/bus/platform/devices/soc:dsi-video-probe/driver
