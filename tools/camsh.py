#!/usr/bin/env python3
"""camsh: keeps a service-mode session with the camera open and takes commands over a Unix socket, so that not
every command costs a mode change (each one sends the camera back through its USB screens to mass storage mode).

  camsh.py serve                 keep a session: wait for the camera on USB, switch it to service mode and log
                                 in (up to three attempts per plug-in: pmca gives the switch only 5 s), take
                                 commands; a lost session (unplugged, switched off, a battery swap, a USB error)
                                 is noticed within a second and started again once the camera is back. Commands
                                 meanwhile wait up to 60 s. Every change of state printed with its time
  camsh.py serve --updater       a session in updater mode (pmca's updatershell: a small system of its own, no
                                 Android, /android/data not mounted), once (no waiting, no reconnecting); quit
                                 ends it and the camera starts anew
  camsh.py sh 'COMMAND'          run COMMAND in the camera's shell (as root), print its output
  camsh.py pull REMOTE LOCAL     copy a file from the camera
  camsh.py push LOCAL REMOTE     copy a file to the camera (big ones to the SD card: /android/dev is RAM, ~4 MB free)
  camsh.py shot OUT.png          screenshot of the camera's screen as shown: Sony's OSD over the live view (the
                                 research binary's --screenshot into RAM, copied over, removed)
  camsh.py shot OSD.png LV.png OUT.png
                                 the same, plus the OSD and the live view each on its own (via the SD card: three
                                 PNGs don't fit in the camera's free RAM)
  camsh.py shot --android OUT.png
                                 Android's own frame instead (screencap into RAM), in full colour: the panel (and
                                 so shot without --android) gets it cut to 4 bits per channel (v >> 4, RGBA4444)
  camsh.py status                what serve is doing (ready, waiting for the camera, connecting ...) and since when
  camsh.py quit                  end the session and serve with it (before an install, say): pmca stops service
                                 mode (the camera goes back to mass storage), the terminal still on (see below)
  camsh.py quit --no-stop        the same without stopping service mode: the camera stays in it (a power switch off
                                 and on, or a replug, takes it back to mass storage)

shot re-encodes the PNGs it copied (lossless; the camera writes them uncompressed): with optipng when that's
installed, else with Python's zlib.

The terminal is switched on once and left on, also at the end: switching it off before pmca's stop of service
mode sometimes crashed the camera (Sony's usbg_sen.ko, at that stop: a NULL pointer, then the watchdog's warm
boot; 2026-12-11 to 12-18, with or without a pause in between), while with it on, 5 quits in a row didn't. Files
are read while it is on. serve uses pmca (Sony-PMCA-RE: the
folder in $PMCA_RE, else Sony-PMCA-RE next to this repo, else ~/Sony-PMCA-RE) as a library, since its own
terminal only ends on a real Ctrl+C: run it with the Python that has pmca's dependencies (its venv, say). The other commands only need Python. The socket is in $XDG_RUNTIME_DIR.

  camsh.py --help                this text

This help text was written by an LLM"""
import json, os, re, shutil, socket, struct, subprocess, sys, time, zlib

SOCK = os.path.join(os.environ.get('XDG_RUNTIME_DIR') or '/tmp', 'camsh.sock')


def pmca_path():
    """Sony-PMCA-RE's folder: $PMCA_RE, else next to this repo, else in the home folder."""
    here = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    for p in (os.environ.get('PMCA_RE'), os.path.join(here, 'Sony-PMCA-RE'), os.path.expanduser('~/Sony-PMCA-RE')):
        if p and os.path.isdir(os.path.join(p, 'pmca')):
            return p
    raise SystemExit('Sony-PMCA-RE not found: set PMCA_RE to its folder')
SHOT_REMOTE = '/android/dev/a7shot.png'      # /android/dev is tmpfs: RAM
SHOT = ('chroot /android /system/bin/sh -c "ANDROID_ROOT=/system ANDROID_DATA=/data '
        'LD_LIBRARY_PATH=/system/lib /system/bin/screencap -p /dev/a7shot.png"')
# --screenshot: the research binary's (a newer one can simply be pushed over it: nothing keeps it open), else the
# helper's (an install from before liba7research.so existed)
LIBDIR = '/android/data/lib/nl.peetz0r.a7hacks/lib/'
HELPER = ('h=%sliba7research.so; [ -x $h ] || h=%sliba7hacks.so; echo "($h)"; $h --screenshot' % (LIBDIR, LIBDIR))
SHOT3_REMOTE = ['/android/storage/sdcard0/A7SHOT_O.PNG', '/android/storage/sdcard0/A7SHOT_L.PNG',
                '/android/storage/sdcard0/A7SHOT_B.PNG']   # SD card (8.3 names), removed afterwards


def sh(cam, cmd, timeout=60):
    """runs cmd in the camera's shell; returns its output and exit status"""
    # markers around the output; the echoed command line has "__A7""BEG" (quotes) instead, so it never matches
    cam.dev.writeTerminal(('echo "__A7""BEG"; ' + cmd + '; echo "__A7""END $?"\n').encode())
    buf, until = b'', time.time() + timeout
    while True:
        m = re.search(rb'__A7BEG\r?\n(.*?)__A7END (\d+)', buf, re.S)
        if m:
            return m.group(1).decode('latin1').replace('\r\n', '\n'), int(m.group(2))
        if time.time() > until:
            raise Exception('no answer within %d s' % timeout)
        d = cam.dev.readTerminal()
        if d: buf += d
        else: time.sleep(0.05)


def ush(b, cmd, timeout=60):
    """updater mode: runs cmd in a shell of its own (one per command: while a shell is open the USB channel is
    busy, so pull and push can't run alongside); returns its output and exit status"""
    import threading
    a, c = socket.socketpair()
    t = threading.Thread(target=b.interactiveShell, args=(a,), daemon=True)
    t.start()
    c.sendall(('echo "__A7""BEG"; ' + cmd + '; echo "__A7""END $?"; exit\n').encode())
    c.settimeout(timeout)
    buf = b''
    try:
        while True:                                  # until the shell has gone (exit) and the bridge closes
            d = c.recv(65536)
            if not d:
                break
            buf += d
    except socket.timeout:
        raise Exception('no answer within %d s' % timeout)
    finally:
        c.close()
        t.join(10)
    m = re.search(rb'__A7BEG\r?\n(.*?)__A7END (\d+)', buf, re.S)
    if not m:
        raise Exception('no answer: %r' % buf[-200:])
    return m.group(1).decode('latin1').replace('\r\n', '\n'), int(m.group(2))


def serve_updater():
    sys.path.insert(0, pmca_path())
    from pmca.commands.usb import updaterShellCommand
    only_newest()
    from pmca.platform.backend.usb import UsbPlatformBackend

    def run(device):
        b = UsbPlatformBackend(device)
        b.start()
        try:
            if os.path.lexists(SOCK): os.remove(SOCK)
            srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            srv.bind(SOCK)
            srv.listen(1)
            print('ready (updater mode) on %s' % SOCK, flush=True)
            while True:
                conn, _ = srv.accept()
                with conn:
                    req = json.loads(conn.makefile().readline())
                    try:
                        if req[0] == 'quit':
                            conn.sendall(b'{"ok": "session ended"}\n')
                            return
                        if req[0] == 'sh':
                            out, rc = ush(b, req[1])
                            res = {'out': out, 'rc': rc}
                        elif req[0] == 'pull':
                            with open(req[2], 'wb') as f: b.readFile(req[1], f)
                            res = {'ok': '%d bytes to %s' % (os.path.getsize(req[2]), req[2])}
                        elif req[0] == 'push':
                            with open(req[1], 'rb') as f: b.writeFile(req[2], f)
                            res = {'ok': '%d bytes to %s' % (os.path.getsize(req[1]), req[2])}
                        else:
                            res = {'error': 'unknown command'}
                    except Exception as e:
                        res = {'error': repr(e)}
                    try:
                        conn.sendall((json.dumps(res) + '\n').encode())
                    except OSError:
                        pass
        finally:
            b.stop()                                 # leaves updater mode: the camera starts anew
            if os.path.lexists(SOCK): os.remove(SOCK)

    updaterShellCommand(complete=run)


MODES = {'07e1': 'mass storage', '0336': 'service', '06a8': 'app install'}
WAIT = 60                                    # how long a command waits for a session (s)


SYSFS = '/sys/bus/usb/devices'


def sony_usb():
    """the Sony device on USB, from sysfs: (product id, 'bus-devnum'; a new number after every replug or mode
    switch), or None without one. A VM can keep dead entries of the camera (an unplug it missed) or get one the
    kernel can't configure: so the newest one with a configuration (by connection time: device
    numbers start again after 127)"""
    best = None
    for d in os.listdir(SYSFS):
        r = lambda n: open(os.path.join(SYSFS, d, n)).read().strip()
        try:
            if r('idVendor') != '054c' or not r('bConfigurationValue'):
                continue
            age = int(r('power/connected_duration'))
            if best is None or age < best[0]:
                best = age, r('idProduct'), '%s-%s' % (r('busnum'), r('devnum'))
        except (OSError, ValueError):
            continue
    return best and best[1:]


def only_newest():
    """make pmca see only the device sony_usb() picks: it takes the first one it finds, dead or not"""
    import usb.core
    real = usb.core.find
    def find(find_all=False, **k):
        dev = sony_usb()
        r = [d for d in real(find_all=True, **k) if dev and '%d-%d' % (d.bus, d.address) == dev[1]]
        return iter(r) if find_all else (r[0] if r else None)
    usb.core.find = find


class Lost(Exception):
    """the camera's session is gone (unplugged, switched off, back in mass storage mode, a USB error)"""


def serve():
    sys.path.insert(0, pmca_path())
    from pmca.commands.usb import senserShellCommand
    from pmca.platform.backend.senser import SenserPlatformBackend
    from pmca.usb.sony import SonySenserAuthDevice
    only_newest()
    end = {'how': None}                          # quit's option: None or '--no-stop'

    def log(msg):
        print('%s %s' % (time.strftime('%H:%M:%S'), msg), flush=True)

    # one serve at a time: a socket that answers belongs to a running one
    if os.path.lexists(SOCK):
        t = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            t.connect(SOCK)
            sys.exit('camsh serve already runs (%s)' % SOCK)
        except OSError:
            os.remove(SOCK)
        finally:
            t.close()
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(SOCK)
    srv.listen(8)
    srv.settimeout(1)
    state = {'text': 'waiting for the camera', 'since': time.time()}
    pending = []                                 # commands waiting for a session: (conn, request, arrived)

    def set_state(text):
        if text != state['text']:
            state['text'], state['since'] = text, time.time()
            log(text)

    def answer(conn, res):
        try:
            conn.sendall((json.dumps(res) + '\n').encode())
        except OSError:
            pass                                 # the client left before the answer
        conn.close()

    def take():
        """one client's request, or None after a second"""
        try:
            conn, _ = srv.accept()
        except socket.timeout:
            return None
        try:
            conn.settimeout(5)
            req = json.loads(conn.makefile().readline())
            conn.settimeout(None)
            return conn, req
        except (OSError, ValueError):
            conn.close()
            return None

    def status():
        return {'ok': '%s since %s' % (state['text'], time.strftime('%H:%M:%S', time.localtime(state['since'])))}

    def run(cam):
        key = sony_usb()
        b = SenserPlatformBackend(cam)
        b.start()
        cam.setTerminalEnable(False)
        cam.setTerminalEnable(True)
        time.sleep(1)
        while cam.dev.readTerminal(): pass   # the banner
        sh(cam, 'cd /')
        set_state('ready on %s' % SOCK)
        while True:
            if pending:
                conn, req, _ = pending.pop(0)
            else:
                c = take()
                if not c:                    # idle: still the same device (a replug or a mode switch: another)
                    if sony_usb() != key:
                        raise Lost('the camera left service mode (%s)' % (sony_usb() or 'unplugged'))
                    continue
                conn, req = c
            if req[0] == 'quit':
                end['how'] = req[1] if len(req) > 1 else None
                if end['how'] == '--no-stop':    # pmca's stop at the end (senserShellCommand) does nothing
                    SonySenserAuthDevice.stop = lambda self: None
                answer(conn, {'ok': 'session ended' + (' (%s)' % end['how'] if end['how'] else '')})
                return
            if req[0] == 'status':
                answer(conn, status())
                continue
            try:
                res = command(cam, b, req)
            except Exception as e:
                # a USB error, or the shell no longer answering: the session is gone, start a new one
                gone = sony_usb() != key
                if not gone:
                    try: sh(cam, 'true', 5)
                    except Exception: gone = True
                if gone:
                    answer(conn, {'error': '%r; the session was lost, camsh serve connects again' % e})
                    raise Lost(repr(e))
                res = {'error': repr(e)}
            answer(conn, res)

    tried = {}                                   # device -> failed connect attempts on it
    seen = {}                                    # device -> when it was first seen
    try:
        while True:
            # no session: answer status and quit, keep commands waiting (up to WAIT), connect when the camera is there
            c = take()
            if c:
                conn, req = c
                if req[0] == 'quit':
                    answer(conn, {'ok': 'serve ended (there was no session)'})
                    return
                if req[0] == 'status':
                    answer(conn, status())
                else:
                    pending.append((conn, req, time.time()))
            for p in [p for p in pending if time.time() - p[2] > WAIT]:
                pending.remove(p)
                answer(p[0], {'error': 'no camera session within %d s: %s' % (WAIT, status()['ok'])})
            dev = sony_usb()
            if not dev:
                set_state('waiting for the camera')
                continue
            mode = MODES.get(dev[0], dev[0])
            seen.setdefault(dev[1], time.time())
            if dev[0] not in ('07e1', '0336'):
                set_state('waiting: the camera is in %s mode' % mode)
                continue
            if tried.get(dev[1], 0) >= 3:
                set_state('no session after 3 attempts: replug the camera or switch it off and on')
                continue
            if dev[0] == '07e1' and time.time() - seen[dev[1]] < 3:
                continue                         # just arrived: give it a moment
            tried[dev[1]] = tried.get(dev[1], 0) + 1
            set_state('connecting (attempt %d of 3, %s mode)' % (tried[dev[1]], mode))
            up = [False]
            def session(cam):
                up[0] = True
                run(cam)
            try:
                # pmca waits only 5 s for the camera to come back in service mode after the switch; through a VM's
                # USB passthrough that is sometimes too short, while the camera does get there: then the next
                # attempt finds it in service mode right away
                senserShellCommand(complete=session)
                if up[0]:
                    return                       # quit
            except Exception as e:               # a lost session (pmca's own clean-up may fail too, then)
                if up[0]:
                    tried.clear()
                    seen.clear()
                    set_state('session lost: %s' % e)
                else:
                    log('connect failed: %r' % e)
            if not up[0]:
                time.sleep(2)
    finally:
        for conn, _, _ in pending:
            answer(conn, {'error': 'camsh serve ended'})
        srv.close()
        if os.path.lexists(SOCK): os.remove(SOCK)


def command(cam, b, req):
    """one client's request in a session; the answer"""
    if req[0] == 'sh':
        out, rc = sh(cam, req[1])
        return {'out': out, 'rc': rc}
    if req[0] == 'pull':
        with open(req[2], 'wb') as f: b.readFile(req[1], f)
        return {'ok': '%d bytes to %s' % (os.path.getsize(req[2]), req[2])}
    if req[0] == 'push':
        with open(req[1], 'rb') as f: b.writeFile(req[2], f)
        return {'ok': '%d bytes to %s' % (os.path.getsize(req[1]), req[2])}
    if req[0] == 'shot' and req[1] == '--android':
        out, rc = sh(cam, 'rm -f %s; %s' % (SHOT_REMOTE, SHOT))
        if rc: raise Exception('screencap: rc %d %s' % (rc, out))
        with open(req[2], 'wb') as f: b.readFile(SHOT_REMOTE, f)
        sh(cam, 'rm -f ' + SHOT_REMOTE)
        return {'ok': '%d bytes to %s' % (os.path.getsize(req[2]), req[2])}
    if req[0] == 'shot':
        local = req[1:]
        remote = SHOT3_REMOTE if len(local) == 3 else [SHOT_REMOTE]
        out, rc = sh(cam, 'rm -f %s; %s %s' % (' '.join(remote), HELPER, ' '.join(remote)))
        try:
            if rc or 'written' not in out: raise Exception('screenshot: rc %d %s' % (rc, out.strip()))
            for r, l in zip(remote, local):
                with open(l, 'wb') as f: b.readFile(r, f)
        finally:
            sh(cam, 'rm -f ' + ' '.join(remote))
        return {'ok': out.strip().replace('\n', ' ') + '\n' +
                ', '.join('%d bytes to %s' % (os.path.getsize(l), l) for l in local)}
    return {'error': 'unknown command'}


def _chunk(t, d):
    return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)


def _paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    return a if pa <= pb and pa <= pc else b if pb <= pc else c


def repng_zlib(path):
    """re-encodes an 8-bit, non-interlaced PNG with the standard library: each row's filter chosen like libpng
    does (smallest sum of absolute values), zlib level 9; only IHDR, IDAT and IEND are kept"""
    b = open(path, 'rb').read()
    if b[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG')
    cs, i = [], 8
    while i < len(b):
        n, t = struct.unpack('>I4s', b[i:i + 8])
        cs.append((t, b[i + 8:i + 8 + n]))
        i += 12 + n
    ihdr = dict(cs)[b'IHDR']
    w, h, depth, ctype, _, _, inter = struct.unpack('>IIBBBBB', ihdr)
    if depth != 8 or inter or ctype not in (0, 2, 4, 6):
        raise ValueError('only 8-bit, non-interlaced, non-palette PNGs')
    bpp = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    stride = w * bpp
    raw = zlib.decompress(b''.join(d for t, d in cs if t == b'IDAT'))
    rows, prev = [], bytearray(stride)
    for y in range(h):                               # undo the file's filters
        f = raw[y * (stride + 1)]
        r = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = r[x - bpp] if x >= bpp else 0
            c = prev[x - bpp] if x >= bpp else 0
            r[x] = (r[x] + (0, a, prev[x], (a + prev[x]) >> 1, _paeth(a, prev[x], c))[f]) & 255
        rows.append(bytes(r))
        prev = r
    out, prev = bytearray(), bytes(stride)
    for r in rows:
        left, ul = bytes(bpp) + r[:-bpp], bytes(bpp) + prev[:-bpp]
        cands = (r,
                 bytes((a - b) & 255 for a, b in zip(r, left)),
                 bytes((a - b) & 255 for a, b in zip(r, prev)),
                 bytes((a - ((b + c) >> 1)) & 255 for a, b, c in zip(r, left, prev)),
                 bytes((x - _paeth(a, b, c)) & 255 for x, a, b, c in zip(r, left, prev, ul)))
        f, best = min(enumerate(cands), key=lambda t: sum(v if v < 128 else 256 - v for v in t[1]))
        out.append(f)
        out += best
        prev = r
    new = (b'\x89PNG\r\n\x1a\n' + _chunk(b'IHDR', ihdr) + _chunk(b'IDAT', zlib.compress(bytes(out), 9)) +
           _chunk(b'IEND', b''))
    if len(new) < len(b):
        with open(path + '.tmp', 'wb') as f:
            f.write(new)
        os.replace(path + '.tmp', path)


def repng(path):
    """smaller PNG, same pixels: optipng if it's installed, else repng_zlib; returns a note for the answer"""
    before = os.path.getsize(path)
    how = 'optipng'
    if shutil.which('optipng'):
        subprocess.run(['optipng', '-quiet', '-o2', path], check=True)
    else:
        how = 'zlib'
        repng_zlib(path)
    return '%s: %d -> %d bytes (%s)' % (path, before, os.path.getsize(path), how)


def client(args):
    if args[0] == 'pull':
        args = args[:-1] + [os.path.abspath(args[-1])]
    if args[0] == 'shot':
        args = args[:1] + [a if a == '--android' else os.path.abspath(a) for a in args[1:]]
    if args[0] == 'push':
        args = [args[0], os.path.abspath(args[1]), args[2]]
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        s.connect(SOCK)
    except OSError:
        sys.exit('no camsh serve running (%s)' % SOCK)
    s.sendall((json.dumps(args) + '\n').encode())
    res = json.loads(s.makefile().readline())
    if 'out' in res:
        sys.stdout.write(res['out'])
        return res['rc']
    print(res.get('ok') or 'error: ' + res.get('error', '?'), file=sys.stderr if 'error' in res else sys.stdout)
    if args[0] == 'shot' and 'error' not in res:
        for p in args[1:]:
            if p != '--android':
                print(repng(p))
    return 1 if 'error' in res else 0


if __name__ == '__main__':
    a = sys.argv[1:]
    if a in (['--help'], ['-h']):
        print(__doc__)
        sys.exit(0)
    usage = {'serve': 0, 'sh': 1, 'pull': 2, 'push': 2, 'shot': 1, 'quit': 0, 'status': 0}
    if a[:1] == ['quit'] and len(a) == 2 and a[1] == '--no-stop':
        sys.exit(client(a))
    shot = a[:1] == ['shot'] and (len(a) in (2, 4) and '--android' not in a or len(a) == 3 and a[1] == '--android')
    if not a or a[0] not in usage or (len(a) != usage[a[0]] + 1 and a != ['serve', '--updater'] and not shot) \
            or (a[0] == 'shot' and not shot):
        sys.exit(__doc__)
    sys.exit((serve_updater() if a[1:2] == ['--updater'] else serve()) if a[0] == 'serve' else client(a))
