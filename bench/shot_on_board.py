# On the MiSTer: python3 shot_on_board.py <file.png>      the picture HDMI shows, from the core's buffer: MiSTer's own screenshot reads the scaler's memory, which this framework does not use
import mmap, os, struct, sys, zlib
f = os.open('/dev/mem', os.O_RDONLY | os.O_SYNC)
def at(a, n): return mmap.mmap(f, n, mmap.MAP_SHARED, mmap.PROT_READ, offset=a)
c = at(0x31000000, 0x4000); word = lambda o: struct.unpack('I', c[o:o + 4])[0]; b = {a: at(a, n) for a, n in ((0x30000000, 1228800), (0x3f400000, 917504), (0x3f500000, 917504), (0x3f600000, 917504))}
# a buffer is written again from the frame after next on: a copy that took longer is made again
for i in range(50):
    n = word(0x200c); u = t = word(0x2008)
    while word(0x200c) == n and (t - u & 0xffff) < 3: t = word(0x2008)
    a = word(0x200c); v = word(0x2008); d = b[a][:]; k = word(0x2008) - v & 0xffff
    if k < 2: break
w, h, s = (640, 480, 2560) if a == 0x30000000 else (512, 448, 2048)
o = bytearray()
for y in range(h):
    r = d[y * s:y * s + w * 4]; p = bytearray(w * 3); p[0::3] = r[2::4]; p[1::3] = r[1::4]; p[2::3] = r[0::4]; o += b'\0' + p
def part(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
open(sys.argv[1], 'wb').write(b'\x89PNG\r\n\x1a\n' + part(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + part(b'IDAT', zlib.compress(bytes(o), 1)) + part(b'IEND', b''))
print('%s: %08x, vblank %d, %d vblanks to copy, try %d' % (sys.argv[1], a, v & 0xffff, k, i + 1))
