#!/usr/bin/env python3
"""On the MiSTer: python3 launch_on_board.py [-s SECONDS] [-o FOLDER] [TITLE...]

Starts each installed title of ports/hng64 from Pinedra Collection, looks at its picture, and leaves it by the
OSD's Quit to Pinedra Collection. The hand-off is Pinedra Collection's own (/tmp/pinedra_next, then its program ends),
so the daemon picks the entry (.mra or .mgl), loads it and starts the game as for Play. Only the press of Play
is left out. Quit is pressed with keys, through MiSTer Remote.

Exit status: the number of titles that failed. FOLDER gets TITLE.png, the last picture of each.
"""
import argparse, mmap, os, struct, subprocess, sys, time, urllib.request, zlib

PND = '/media/fat/pinedra'
HOME = 'Pinedra Collection'
KEYS = 'http://127.0.0.1:8182/api/controls/keyboard-raw/%d'
F12, ENTER = 88, 28
LOG = '/tmp/pinedra_launch.log'
BUFFERS = {0x30000000: (640, 480, 2560), 0x3f400000: (512, 448, 2048), 0x3f500000: (512, 448, 2048),
           0x3f600000: (512, 448, 2048)}


def text(path):
    try:
        with open(path, errors='replace') as f:
            return f.read().strip('\n\0')
    except OSError:
        return ''


def core():
    return text('/tmp/CORENAME')


def running(exe):
    for p in filter(str.isdigit, os.listdir('/proc')):
        try:
            if os.readlink('/proc/%s/exe' % p).split(' (deleted)')[0].endswith('/' + exe):
                return int(p)
        except OSError:
            pass
    return 0


def until(what, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        v = what()
        if v:
            return v
        time.sleep(0.2)
    return None


def load(path):
    with open('/dev/MiSTer_cmd', 'w') as f:
        f.write('load_core %s\n' % path)


def key(code):
    urllib.request.urlopen(urllib.request.Request(KEYS % code, method='POST', data=b''), timeout=10).read()


def log_size():
    return os.path.getsize(LOG) if os.path.exists(LOG) else 0


def drawn(since):
    """Pinedra Collection has shown its first picture, by its line in the log after the byte SINCE. Before that a
    SIGTERM ends it with 143 and the daemon goes to MiSTer's menu"""
    with open(LOG, 'rb') as f:
        f.seek(since)
        return b'to the first frame' in f.read()


def home(since=0):
    """Pinedra Collection, loaded and ready"""
    if core() != HOME or not running('pinedra-config'):
        since = log_size()
        load('%s/config/%s.rbf' % (PND, HOME))
    if not until(lambda: core() == HOME and running('pinedra-config'), 30):
        return False
    if not until(lambda: drawn(since), 30):
        return False
    time.sleep(3)
    return True


class Screen:
    def __init__(self):
        f = os.open('/dev/mem', os.O_RDONLY | os.O_SYNC)
        self.control = mmap.mmap(f, 0x9000, mmap.MAP_SHARED, mmap.PROT_READ, offset=0x31000000)
        self.f = f

    def word(self, at):
        return struct.unpack_from('<I', self.control, at)[0]

    def frames(self):
        return self.word(0x8000) & 0xffff

    def picture(self):
        """(width, height, rows of RGB) of the buffer the screen shows"""
        a = self.word(0x200c)
        if a not in BUFFERS:
            return None
        w, h, stride = BUFFERS[a]
        size = h * stride
        m = mmap.mmap(self.f, size, mmap.MAP_SHARED, mmap.PROT_READ, offset=a)
        d = m[:]
        m.close()
        rows = []
        for y in range(h):
            r = d[y * stride:y * stride + w * 4]
            p = bytearray(w * 3)
            p[0::3], p[1::3], p[2::3] = r[2::4], r[1::4], r[0::4]
            rows.append(bytes(p))
        return w, h, rows


def lit(picture):
    """the share of bytes that are not near black, in %"""
    rows = picture[2]
    dark = bytes(range(16))
    n = sum(len(r) for r in rows)
    return 100.0 * sum(len(r.translate(None, dark)) for r in rows) / n


def png(path, picture):
    w, h, rows = picture

    def part(t, b):
        return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + part(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                part(b'IDAT', zlib.compress(b''.join(b'\0' + r for r in rows), 1)) + part(b'IEND', b''))


def try_title(title, seconds, folder):
    with open('/tmp/pinedra_next', 'w') as f:
        f.write('%s run\n' % title)
    os.kill(running('pinedra-config'), 15)
    name = until(lambda: core() not in (HOME, '') and core(), 20)
    if not name:
        return 'no core was loaded'
    time.sleep(1)
    # (only an .mra entry has the title's own button names)
    print('  core "%s" (%d characters), by %s' % (
        name, len(name), text('/media/fat/config/core.txt').splitlines()[-1]), flush=True)
    t = time.monotonic()
    if not until(lambda: running('hng64'), 30):
        return 'the core is loaded, but the daemon started no program'
    print('  program after %.1f s' % (time.monotonic() - t), flush=True)
    screen = Screen()
    time.sleep(seconds)
    seen, last, first = [], None, screen.frames()
    for _ in range(4):
        if not running('hng64'):
            return 'the program ended by itself: ' + text(LOG).splitlines()[-1]
        p = screen.picture()
        if p:
            share = lit(p)
            seen.append((round(share, 1), zlib.crc32(b''.join(p[2]))))
            if last is None or share >= lit(last):
                last = p
        time.sleep(3)
    done = (screen.frames() - first) & 0xffff
    if last:
        png('%s/%s.png' % (folder, title), last)
    print('  %d frames in about %d s, pictures: %s' % (
        done, 12, ', '.join('%.1f%% lit' % s for s, _ in seen)), flush=True)
    wrong = []
    if done < 500:
        wrong.append('only %d frames' % done)
    if not seen or max(s for s, _ in seen) < 2:
        wrong.append('the picture is black')
    if len(set(c for _, c in seen)) < 2:
        wrong.append('the picture does not change')
    since = log_size()
    # the OSD opens on its first line, which is Quit
    key(F12)
    time.sleep(1.5)
    key(ENTER)
    t = time.monotonic()
    if not until(lambda: core() == HOME and running('pinedra-config') and not running('hng64') and
                 drawn(since), 25):
        wrong.append('Quit to Pinedra Collection did not work (the core is "%s")' % core())
    else:
        print('  back in Pinedra Collection after %.1f s' % (time.monotonic() - t), flush=True)
    return '; '.join(wrong)


def main():
    a = argparse.ArgumentParser()
    a.add_argument('-s', type=int, default=25, help='seconds from the program\'s start to the first picture')
    a.add_argument('-o', default='/tmp')
    a.add_argument('titles', nargs='*')
    o = a.parse_args()
    # the daemon puts every other program into SCHED_IDLE while a game runs: not a real-time one
    os.sched_setscheduler(0, os.SCHED_FIFO, os.sched_param(1))
    titles = o.titles
    if not titles:
        for line in text(PND + '/cores.txt').splitlines():
            f = line.split('|')
            if len(f) == 4 and 'hng64core' in f[3] and f[1] not in titles and \
                    os.path.exists('/media/fat/games/pinedra/%s/prg.bin' % f[1]):
                titles.append(f[1])
    os.makedirs(o.o, exist_ok=True)
    bad = since = 0
    for t in titles:
        print(t, flush=True)
        try:
            wrong = try_title(t, o.s, o.o) if home(since) else 'Pinedra Collection did not start'
            since = log_size() if wrong else 0
        except Exception as e:
            wrong = 'the test itself failed: %r' % e
        bad += bool(wrong)
        print('  %s' % ('FAILED: ' + wrong if wrong else 'ok'), flush=True)
    home()
    print('%d of %d ok' % (len(titles) - bad, len(titles)), flush=True)
    return bad


sys.exit(main())
