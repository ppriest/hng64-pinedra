#!/usr/bin/env python3
"""On the MiSTer: python3 perf_on_board.py <set> <folder of port_on_board.sh> <core.rbf> <out folder> [clock in MHz] [vblanks: play from, end]

A title's frames in attract mode and then in play, in one run, as Pinedra Collection runs it: the game's thread alone on CPU 0, the
ARM at 1000 MHz. Play is tools/mame/play.lua's: coin and Start every 900 vblanks, random buttons, here as a keyboard that MiSTer
reads. OUT gets <set>.frames (a line a frame: hng64 -l), <set>.log and <set>-<vblank>.png. bench/perf_report.py reads them.
"""
import ctypes, fcntl, mmap, os, signal, struct, subprocess, sys, time

name, D, rbf, out = sys.argv[1:5]
MHZ = int(sys.argv[5]) if len(sys.argv) > 5 else 1000
PLAY, END = (int(x) for x in sys.argv[6:8]) if len(sys.argv) > 7 else (6000, 12000)
KEY = dict(coin=6, start=2, up=103, down=108, left=105, right=106, b1=29, b2=56, b3=57)      # 5, 1, arrows, Ctrl, Alt, Space
DRIVE = name in ('roadedge', 'xrally')
MASH = ['up', 'down', 'left', 'right', 'b1', 'b2', 'b3'] if not DRIVE else ['left', 'right']
os.makedirs(out, exist_ok=True)

u = os.open('/dev/uinput', os.O_WRONLY | os.O_NONBLOCK)
fcntl.ioctl(u, 0x40045564, 1)
for k in range(1, 120): fcntl.ioctl(u, 0x40045565, k)
os.write(u, struct.pack('80sHHHHI', b'bench keyboard', 3, 0x46d, 0xc31c, 0x110, 0) + bytes(1024))
fcntl.ioctl(u, 0x5501)
held = {}
def key(k, v):
    if held.get(k, 0) != v:
        held[k] = v
        os.write(u, struct.pack('llHHi', 0, 0, 1, KEY[k], v) + struct.pack('llHHi', 0, 0, 0, 0, 0))

gl = ctypes.CDLL('/media/fat/pinedra/lib/libGL.so.1')
was = gl.pnd_gl_cpu_mhz()
with open('/dev/MiSTer_cmd', 'w') as f: f.write('load_core %s\n' % rbf)
time.sleep(10)
if was != MHZ: gl.pnd_gl_cpu_set(MHZ)
log = open('%s/%s.log' % (out, name), 'w')
print('clock', gl.pnd_gl_cpu_mhz(), file=log, flush=True)
run = subprocess.Popen(['sh', D + '/port_on_board.sh', name, D, '-', '0'], stdout=log, stderr=log, stdin=subprocess.DEVNULL,
                       env=dict(os.environ, PND_SPLASH='0'))
c = mmap.mmap(os.open('/dev/mem', os.O_RDONLY | os.O_SYNC), 0x9000, mmap.MAP_SHARED, mmap.PROT_READ, offset=0x31000000)
word = lambda a: struct.unpack_from('<I', c, a)[0]
marks = []
try:
    while 'ROM images' not in open(log.name).read():
        if run.poll() is not None: sys.exit('the program ended at its start')
        time.sleep(.1)
    done = word(0x8000) & 0xffff
    while word(0x8000) & 0xffff == done: time.sleep(.002)
    v0 = word(0x2008) & 0xffff; n = last = 0; rng = 12345; step = -1
    shots = [PLAY // 2, PLAY - 300] + list(range(PLAY + 900, END, 850))
    while n < END and run.poll() is None:
        v = (word(0x2008) - v0) & 0xffff
        n += (v - last) & 0xffff; last = v
        if n >= PLAY:
            q = (n - PLAY) % 900
            key('coin', int(q < 4 or 30 <= q < 34)); key('start', int(90 <= q < 96 or 200 <= q < 206))
            if DRIVE: key('b1', 1)
            if n // 8 != step:
                step = n // 8
                for k in MASH:
                    rng = (rng * 1103515245 + 12345) & 0x7fffffff
                    key(k, int((rng >> 8) % 3 == 0))
        if shots and n >= shots[0]:
            shots.pop(0)
            subprocess.Popen(['python3', D + '/shot_on_board.py', '%s/%s-%05d.png' % (out, name, n)], stdout=subprocess.DEVNULL)
        time.sleep(.008)
    print('play from vblank', PLAY, 'to', n, file=log, flush=True)
finally:
    for k in list(held): key(k, 0)
    for p in filter(str.isdigit, os.listdir('/proc')):
        try:
            if os.readlink('/proc/%s/exe' % p) == D + '/hng64': os.kill(int(p), signal.SIGTERM)
        except OSError: pass
    run.wait()
    gl.pnd_gl_cpu_set(was)
    fcntl.ioctl(u, 0x5502)
if os.path.exists(D + '/frames.txt'): os.replace(D + '/frames.txt', '%s/%s.frames' % (out, name))
with open('/dev/MiSTer_cmd', 'w') as f: f.write('load_core /media/fat/menu.rbf\n')
