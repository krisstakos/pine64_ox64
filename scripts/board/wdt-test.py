#!/usr/bin/env python3
# Watchdog test over /dev/watchdog (ioctls, no extra tools needed).
#   python3 wdt-test.py feed    feed it for 20 s at a 5 s timeout, then stop
#                               it with the magic close: the board stays up
#   python3 wdt-test.py starve  stop feeding: the board resets after ~5 s,
#                               and after the reboot bootstatus reads 32
import fcntl, os, struct, sys, time
WDIOC_GETSUPPORT=0x80285700; WDIOC_GETBOOTSTATUS=0x80045702; WDIOC_KEEPALIVE=0x80045705
WDIOC_SETTIMEOUT=0xc0045706; WDIOC_GETTIMEOUT=0x80045707; WDIOC_GETTIMELEFT=0x8004570a
def io(fd, req, v=0):
    b=bytearray(struct.pack('i', v)); fcntl.ioctl(fd, req, b); return struct.unpack('i', b)[0]
fd=os.open('/dev/watchdog', os.O_WRONLY)
info=bytearray(40); fcntl.ioctl(fd, WDIOC_GETSUPPORT, info)
print('identity', info[8:40].rstrip(b'\0').decode(), 'options %#x' % struct.unpack_from('I', info)[0])
print('bootstatus', io(fd, WDIOC_GETBOOTSTATUS))
print('set timeout 5 ->', io(fd, WDIOC_SETTIMEOUT, 5))
mode=sys.argv[1] if len(sys.argv)>1 else 'feed'
if mode=='feed':
    for i in range(10):
        time.sleep(2); left=io(fd, WDIOC_GETTIMELEFT); io(fd, WDIOC_KEEPALIVE)
        print(f'  t={2*(i+1)}s timeleft before feed {left}s', flush=True)
    os.write(fd, b'V'); os.close(fd); print('magic close done, watchdog stopped')
else:
    for i in range(12):
        print(f'  starving t={i}s timeleft {io(fd, WDIOC_GETTIMELEFT)}', flush=True); time.sleep(1)
    print('STILL ALIVE: watchdog did not fire')
