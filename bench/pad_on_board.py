# On the MiSTer: python3 pad_on_board.py <step ...>      a virtual Xbox 360 pad, so that MiSTer's own pad mapping is part of the test. A step is a button's name (lt and rt the triggers), a number of seconds to wait, "shot", "stick=x,y" (-128 to 127, held from then on), or "mouse=x,y[,buttons]" (counts, y down; buttons 1 left, 2 right, 4 middle, for 0.12 s), or "ring": prints the last event the core wrote
import fcntl, mmap, os, struct, sys, time
KEYS = dict(a=304, b=305, x=307, y=308, l=310, r=311, select=314, start=315, l3=317, r3=318); HAT = dict(left=(16, -1), right=(16, 1), up=(17, -1), down=(17, 1))
f = os.open('/dev/uinput', os.O_WRONLY | os.O_NONBLOCK)
for e in (1, 3): fcntl.ioctl(f, 0x40045564, e)
for k in list(KEYS.values()) + [316]: fcntl.ioctl(f, 0x40045565, k)
lo, hi = [0] * 64, [0] * 64
for a in (0, 1, 2, 3, 4, 5, 16, 17):
    fcntl.ioctl(f, 0x40045567, a); lo[a], hi[a] = (-1, 1) if a > 15 else (0, 255) if a in (2, 5) else (-32768, 32767)
os.write(f, struct.pack('80sHHHHI', b'Microsoft X-Box 360 pad', 3, 0x45e, 0x28e, 0x114, 0) + struct.pack('256i', *(hi + lo + [0] * 128)))
fcntl.ioctl(f, 0x5501)
def put(t, c, v, f=f): os.write(f, struct.pack('llHHi', 0, 0, t, c, v) + struct.pack('llHHi', 0, 0, 0, 0, 0))
m = None
if any(s.startswith('mouse=') for s in sys.argv):
    m = os.open('/dev/uinput', os.O_WRONLY | os.O_NONBLOCK)
    for e in (1, 2): fcntl.ioctl(m, 0x40045564, e)
    for k in (272, 273, 274): fcntl.ioctl(m, 0x40045565, k)
    for a in (0, 1): fcntl.ioctl(m, 0x40045566, a)
    os.write(m, struct.pack('80sHHHHI', b'bench mouse', 3, 0x46d, 0xc077, 0x111, 0) + bytes(1024)); fcntl.ioctl(m, 0x5501)
time.sleep(3)
for s in sys.argv[1:]:
    if s == 'shot': open('/dev/MiSTer_cmd', 'w').write('screenshot\n'); time.sleep(1.2)
    elif s == 'ring':
        c = mmap.mmap(os.open('/dev/mem', os.O_RDONLY | os.O_SYNC), 0x4000, mmap.MAP_SHARED, mmap.PROT_READ, offset=0x31000000); n, = struct.unpack('I', c[0x2000:0x2004]); e = 0x2800 + 8 * (n - 1 & 255)
        v, h = struct.unpack('II', c[e:e + 8]); print('type', h >> 12 & 15, '%08x' % v, *struct.unpack('bb', struct.pack('H', v & 0xffff)), flush=True)
    elif s in KEYS: put(1, KEYS[s], 1); time.sleep(.12); put(1, KEYS[s], 0); time.sleep(.4)
    elif s in ('lt', 'rt'): c = 2 if s == 'lt' else 5; put(3, c, 255); time.sleep(.12); put(3, c, 0); time.sleep(.4)
    elif s.startswith('stick='):
        for a, v in enumerate(s[6:].split(',')): put(3, a, max(-32768, min(32767, int(v) * 258)))
        time.sleep(.3)
    elif s.startswith('mouse='):
        v = [int(x) for x in s[6:].split(',')] + [0]
        for b in range(3):
            if v[2] >> b & 1: put(1, 272 + b, 1, m)
        for a in (0, 1):
            if v[a]: put(2, a, v[a], m)
        time.sleep(.12)
        for b in range(3):
            if v[2] >> b & 1: put(1, 272 + b, 0, m)
        time.sleep(.3)
    elif s in HAT: put(3, HAT[s][0], HAT[s][1]); time.sleep(.12); put(3, HAT[s][0], 0); time.sleep(.4)
    else: time.sleep(float(s))
fcntl.ioctl(f, 0x5502)
if m: fcntl.ioctl(m, 0x5502)
