#!/usr/bin/env python3
"""Live CalcChat emulator: CEmu + virtual ESP32 in your browser, with stats.

    python3 tools/emu/live.py [--model ce|se] [--rom CE.rom] [--se-rom SE.rom] [--port 8791] [--keep]

Open http://localhost:8791. The page shows the emulated TI-84 Plus CE screen
with a clickable keypad (your keyboard works too) and a stats panel: link
traffic, the virtual ESP32's state and log, and the gateway dashboard numbers.

The admin key stays in this process; the page only gets the numbers. Everything
listens on 127.0.0.1 only.
"""
import argparse
import glob
import json
import os
import queue
import subprocess
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
HEADLESS = os.path.expanduser('~/CE-UART/cemu/tests/autotester/cemu-headless')
SE_HEADLESS = os.path.expanduser('~/CE-UART/tilem/se-headless')
ROMS = {'ce': os.path.expanduser('~/CE-UART/emu/ce.rom'),
        'se': os.path.expanduser('~/Downloads/ti84se.rom')}
LAUNCH = {'ce': ['clear', 'prgm', 'alpha', 'prgm', 'enter', 'enter'],   # PRGM, jump to C, run
          'se': ['clear', 'apps', '2']}                                  # APPS, CALCHAT
# The SE redraws at 6 MHz: type at human speed or keys are missed.
KEY_GAP_MS = {'ce': 45, 'se': 300}
CLIBS = os.path.expanduser('~/CE-UART/clibs')
PORT_PATH = '/tmp/calcchat-vesp32'
VSTATE = os.path.expanduser('~/.calcchat-vesp32/state.json')
RUNDIR = os.path.join(HERE, 'live-run')
FRAME_MS = 33

KEYS = {
    'graph', 'trace', 'zoom', 'window', 'yequ', '2nd', 'mode', 'del', 'on', 'sto', 'ln',
    'log', 'sq', 'inv', 'math', 'alpha', '0', '1', '2', '3', '4', '5', '6', '7', '8', '9',
    'comma', 'sin', 'apps', 'xton', 'dot', 'lpar', 'cos', 'prgm', 'stat', 'neg', 'rpar',
    'tan', 'vars', 'enter', 'add', 'sub', 'mul', 'div', 'pow', 'clear', 'down', 'left',
    'right', 'up',
}


GATEWAY = None   # --gateway; default backend/.gateway-url (the live server)


def gateway_conf():
    gw = GATEWAY or open(os.path.join(ROOT, 'backend/.gateway-url')).read().strip().split('=', 1)[-1]
    tok = open(os.path.join(ROOT, 'backend/.admin-token')).read().strip()
    return gw, tok


def admin(path, method='GET', body=None):
    gw, tok = gateway_conf()
    req = urllib.request.Request(gw + path, method=method,
                                 headers={'authorization': 'Bearer ' + tok,
                                          'content-type': 'application/json',
                                          'user-agent': 'calcchat-live-emu'},
                                 data=json.dumps(body).encode() if body is not None else None)
    with urllib.request.urlopen(req, timeout=20) as r:
        return json.loads(r.read())


# How the CalcChat text field types each character (calculator-ce/src/input.c).
# Modes cycle with [alpha]: abc -> ABC -> 123 -> abc.
LETTER_KEYS = ['math', 'apps', 'prgm', 'inv', 'sin', 'cos', 'tan', 'pow', 'sq', 'comma', 'lpar',
               'rpar', 'div', 'log', '7', '8', '9', 'mul', 'ln', '4', '5', '6', 'sub', 'sto', '1', '2']
LETTER_PUNCT = {"'": '3', '"': 'add', ':': 'dot', '?': 'neg', '.': 'vars', ',': 'stat'}
NUM_CHARS = {**{str(d): str(d) for d in range(10)}, '.': 'dot', '-': 'sub', '+': 'add', '*': 'mul',
             '/': 'div', '^': 'pow', '(': 'lpar', ')': 'rpar', ',': 'comma', '=': 'math', '<': 'apps',
             '>': 'prgm', '!': 'inv', '?': 'sin', "'": 'cos', '"': 'tan', '%': 'sq', '#': 'log',
             '&': 'ln', '@': 'sto', '_': 'vars', ';': 'stat'}
MODES = ('abc', 'ABC', '123')


def paste_keys(text, mode=0):
    """Key presses that type `text` into a CalcChat field now in `mode`
    (0 abc, 1 ABC, 2 123), ending back in that mode. Returns (keys, skipped)."""
    start, keys, skipped = mode, [], 0

    def ways(ch):
        w = {}
        if 'a' <= ch <= 'z':
            w[0] = LETTER_KEYS[ord(ch) - 97]
        if 'A' <= ch <= 'Z':
            w[1] = LETTER_KEYS[ord(ch) - 65]
        if ch in LETTER_PUNCT:
            w[0] = w[1] = LETTER_PUNCT[ch]
        if ch in NUM_CHARS:
            w[2] = NUM_CHARS[ch]
        return w

    for ch in text.replace('\r', '').replace('\n', ' ').replace('\t', ' '):
        if ch == ' ':
            keys.append('xton')            # space in every mode
            continue
        w = ways(ch)
        if not w:
            skipped += 1
            continue
        if mode not in w:                  # fewest [alpha] presses to a mode that has it
            target = min(w, key=lambda m: (m - mode) % 3)
            keys += ['alpha'] * ((target - mode) % 3)
            mode = target
        keys.append(w[mode])
    keys += ['alpha'] * ((start - mode) % 3)
    return keys, skipped


class Emulator:
    """Owns cemu-headless and the virtual ESP32; one thread drives both."""

    def __init__(self, model):
        self.model = model
        self.q = queue.Queue()
        self.frame = b''
        self.frame_no = 0
        self.status = 'starting'
        self.started = time.time()
        self.keys_pressed = 0
        self.pasting = 0
        self.fps = 0.0
        self.p = self.vesp = None
        self.lock = threading.Lock()
        os.makedirs(RUNDIR, exist_ok=True)
        self.vlog = os.path.join(RUNDIR, 'vesp32.log')

    # -- process control --------------------------------------------------
    def _cmd(self, c):
        self.p.stdin.write(c + '\n')
        self.p.stdin.flush()
        r = self.p.stdout.readline().strip()
        if not r.startswith('OK'):
            raise RuntimeError(f'{c}: {r or "emulator exited"}')
        return r

    def _start(self, fresh):
        self._stop()
        self.status = 'starting virtual ESP32'
        args = [sys.executable, os.path.join(ROOT, 'firmware/tools/vesp32.py'),
                '--gateway', gateway_conf()[0]]
        if fresh:
            args.append('--reset')
        if FW_AS:
            # Pretend to be older, and check 20 s after setup (firmware: 60 s)
            # so the GitHub update shows up quickly.
            args += ['--fw', FW_AS, '--check-after', '20']
        self.vesp = subprocess.Popen(args, stdout=open(self.vlog, 'w'), stderr=subprocess.STDOUT)
        for _ in range(50):
            if os.path.exists(PORT_PATH):
                break
            time.sleep(0.1)
        self.status = 'booting the calculator'
        if self.model == 'se':
            rom = os.path.join(RUNDIR, 'se-calchat.rom')
            subprocess.run([sys.executable, os.path.join(HERE, 'se_rom_app.py'), ROMS['se'],
                            os.path.join(ROOT, 'calculator-se/bin/CALCHAT.8xk'), rom],
                           check=True, capture_output=True)
            env = dict(os.environ, CALCCHAT_LINK_PORT=PORT_PATH)
            self.p = subprocess.Popen([SE_HEADLESS, '--rom', rom], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                      text=True, env=env, bufsize=1)
            if 'TILEM_HEADLESS_READY' not in self.p.stdout.readline():
                raise RuntimeError('se-headless did not start (tools/emu/build_se.sh)')
            self._cmd('run 4000')
            self._cmd('key on')
            self._cmd('run 1500')
            self._cmd('key clear')
        else:
            env = dict(os.environ, CEMU_UART_PORT=PORT_PATH)
            self.p = subprocess.Popen([HEADLESS, '--rom', ROMS['ce'], ], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                      text=True, env=env, bufsize=1)
            if 'CEMU_HEADLESS_READY' not in self.p.stdout.readline():
                raise RuntimeError('cemu-headless did not start')
            self._cmd('run 10000')
            self._cmd('key clear')
            self.status = 'installing CalcChat'
            for f in sorted(glob.glob(os.path.join(CLIBS, '*.8xv'))):
                self._cmd(f'send-file archive {f}')
            self._cmd(f'send-file archive {os.path.join(ROOT, "calculator-ce/bin/CALCHAT.8xp")}')
            self._cmd('run 1500')
        self.started = time.time()
        self.keys_pressed = 0
        self.status = 'running'

    def _stop(self):
        if self.p:
            try:
                self.p.stdin.write('quit\n')
                self.p.stdin.flush()
                self.p.wait(3)
            except Exception:  # noqa: BLE001
                self.p.kill()
            self.p = None
        if self.vesp:
            self.vesp.terminate()
            try:
                self.vesp.wait(3)
            except Exception:  # noqa: BLE001
                self.vesp.kill()
            self.vesp = None

    def _snap(self):
        path = os.path.join(RUNDIR, 'screen.bmp')
        self._cmd(f'screenshot {path}')
        with open(path, 'rb') as f:
            self.frame = f.read()
        self.frame_no += 1

    # -- driver thread ----------------------------------------------------
    def loop(self, fresh):
        try:
            self._start(fresh)
        except Exception as e:  # noqa: BLE001
            self.status = f'error: {e}'
            return
        t_fps, n_fps = time.time(), 0
        while True:
            try:
                job = self.q.get(timeout=0) if not self.q.empty() else None
                if job:
                    kind, arg = job
                    if kind == 'key':
                        self._cmd(f'key {arg} 90')
                        self.keys_pressed += 1
                    elif kind == 'keys':
                        for i, k in enumerate(arg):
                            self._cmd(f'key {k} 60')
                            self._cmd(f'run-realtime {KEY_GAP_MS[self.model]}')
                            self.keys_pressed += 1
                            if i % 8 == 7:             # keep the screen moving
                                self._snap()
                        self.pasting = 0
                    elif kind == 'restart':
                        self._start(arg)
                        continue
                    elif kind == 'model':
                        self.model = arg
                        self._start(True)
                        continue
                    elif kind == 'quit':
                        self._stop()
                        return
                self._cmd(f'run-realtime {FRAME_MS}')
                self._snap()
                n_fps += 1
                if time.time() - t_fps >= 1:
                    self.fps = n_fps / (time.time() - t_fps)
                    t_fps, n_fps = time.time(), 0
            except Exception as e:  # noqa: BLE001
                self.status = f'error: {e}'
                time.sleep(1)


class Stats:
    """Gateway numbers, refreshed every 30 s (each refresh is one Worker request)."""

    def __init__(self):
        self.data, self.err, self.at = None, None, 0
        self.kick = threading.Event()

    def loop(self):
        while True:
            try:
                self.data, self.err = admin('/v1/admin/overview'), None
            except Exception as e:  # noqa: BLE001
                self.err = str(e)
            self.at = time.time()
            self.kick.wait(30)
            self.kick.clear()


def vesp_state():
    try:
        st = json.load(open(VSTATE))
    except Exception:  # noqa: BLE001
        return {}
    return {
        'name': st.get('name') or '',
        'registered': bool(st.get('token')),
        'firmware': st.get('fw', ''),
        'wifi_saved': st.get('profiles', []),
        'chats': len(st.get('chats', {})),
        'model': (st.get('settings') or {}).get('model') or 'default',
        'has_key': os.path.exists(os.path.join(ROOT, 'backend/.enroll-key')),
    }


def vesp_log(n=60):
    try:
        with open(EMU.vlog, errors='replace') as f:
            lines = f.readlines()[-n:]
    except OSError:
        return []
    return [ln.rstrip('\n') for ln in lines]


def gateway_view():
    d = STATS.data
    if not d:
        return {'error': STATS.err or 'loading'}
    today = time.strftime('%Y-%m-%d', time.gmtime())
    day = next((x for x in d['usage']['byDay'] if x['day'] == today), {'requests': 0, 'errors': 0, 'tokens': 0})
    worker = next((x['count'] for x in d['usage'].get('worker', []) if x['day'] == today), 0)
    per_dev = {u['device']: u for u in d['usage']['byDevice']}
    return {
        'updated': int(STATS.at),
        'error': STATS.err,
        'today': day,
        'worker_today': worker,
        'worker_limit': d['free_limits'].get('workers_requests_per_day'),
        'device_daily_limit': d.get('device_daily_limit'),
        'devices': [{'id': x['id'], 'name': x['name'], 'status': x['status'],
                     'requests': per_dev.get(x['id'], {}).get('requests', 0)} for x in d['devices']],
        'limits': d['usage']['limits'],
        'models': d['usage']['byModel'],
        'week': d['usage']['byDay'][-7:],
    }


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype='application/json'):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header('content-type', ctype)
        self.send_header('cache-control', 'no-store')
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path.split('?')[0]
        if path == '/':
            return self._send(200, open(os.path.join(HERE, 'live.html'), 'rb').read(), 'text/html; charset=utf-8')
        if path == '/screen.bmp':
            return self._send(200, EMU.frame or b'', 'image/bmp')
        if path == '/api/state':
            log = vesp_log()
            # Refresh the server numbers right after setup or a chat finishes.
            marks = sum(1 for ln in log if 'registered as' in ln or ': done,' in ln)
            if marks != getattr(Handler, 'marks', 0):
                Handler.marks = marks
                STATS.kick.set()
            return self._send(200, {
                'emu': {'status': EMU.status, 'frame': EMU.frame_no, 'pasting': EMU.pasting,
                        'model': EMU.model, 'models': [m for m in ROMS if os.path.exists(ROMS[m])], 'fps': round(EMU.fps, 1),
                        'uptime': int(time.time() - EMU.started), 'keys': EMU.keys_pressed},
                'esp32': vesp_state(),
                'log': log,
            })
        if path == '/api/gateway':
            return self._send(200, gateway_view())
        if path == '/api/pin':
            try:
                return self._send(200, {'pin': admin('/v1/admin/setup-pin')['pin']})
            except Exception as e:  # noqa: BLE001
                return self._send(502, {'error': str(e)})
        return self._send(404, {'error': 'not found'})

    def do_POST(self):
        # Only accept requests from this page (blocks other sites posting to localhost).
        origin = self.headers.get('origin', '')
        if origin and not origin.startswith(('http://localhost:', 'http://127.0.0.1:')):
            return self._send(403, {'error': 'forbidden'})
        n = int(self.headers.get('content-length') or 0)
        body = json.loads(self.rfile.read(n) or b'{}')
        path = self.path.split('?')[0]
        if path == '/api/key':
            k = body.get('key')
            if k not in KEYS:
                return self._send(400, {'error': 'unknown key'})
            EMU.q.put(('key', k))
            return self._send(200, {'ok': True})
        if path == '/api/paste':
            text = str(body.get('text', ''))[:2000]
            mode = MODES.index(body.get('mode')) if body.get('mode') in MODES else 0
            keys, skipped = paste_keys(text, mode)
            if keys:
                EMU.pasting = len(keys)
                EMU.q.put(('keys', keys))
            return self._send(200, {'ok': True, 'keys': len(keys), 'skipped': skipped})
        if path == '/api/model':
            m = body.get('model')
            if m not in ROMS or not os.path.exists(ROMS[m]):
                return self._send(400, {'error': 'no ROM for that model'})
            EMU.status = f'switching to the {m.upper()}'
            EMU.q.put(('model', m))
            return self._send(200, {'ok': True})
        if path == '/api/launch':
            EMU.q.put(('keys', LAUNCH[EMU.model]))
            return self._send(200, {'ok': True})
        if path == '/api/restart':
            EMU.q.put(('restart', bool(body.get('fresh'))))
            EMU.status = 'restarting'
            return self._send(200, {'ok': True})
        if path == '/api/refresh':
            STATS.kick.set()
            return self._send(200, {'ok': True})
        if path == '/api/remove-device':
            dev = body.get('id', '')
            names = {d['id']: d['name'] for d in (STATS.data or {}).get('devices', [])}
            if dev not in names:
                return self._send(400, {'error': 'unknown device'})
            admin(f'/v1/admin/devices/{dev}/delete', 'POST', {})
            STATS.kick.set()
            return self._send(200, {'ok': True, 'removed': names[dev]})
        return self._send(404, {'error': 'not found'})


def main():
    global EMU, STATS
    ap = argparse.ArgumentParser()
    ap.add_argument('--model', choices=['ce', 'se'], default='ce')
    ap.add_argument('--rom', help='CE ROM (default ~/CE-UART/emu/ce.rom)')
    ap.add_argument('--se-rom', help='TI-84 Plus SE ROM (default ~/Downloads/ti84se.rom)')
    ap.add_argument('--port', type=int, default=8791)
    ap.add_argument('--gateway', help='gateway URL (default: the live one in backend/.gateway-url)')
    ap.add_argument('--fw', help='virtual ESP32 pretends to run this version (e.g. 0.2.0) so a '
                    'GitHub update is offered')
    ap.add_argument('--keep', action='store_true',
                    help="keep the virtual ESP32's Wi-Fi/registration (default: start factory-new, from setup)")
    a = ap.parse_args()
    global GATEWAY, FW_AS
    GATEWAY, FW_AS = a.gateway, a.fw
    if a.rom:
        ROMS['ce'] = a.rom
    if a.se_rom:
        ROMS['se'] = a.se_rom
    EMU, STATS = Emulator(a.model), Stats()
    threading.Thread(target=EMU.loop, args=(not a.keep,), daemon=True).start()
    threading.Thread(target=STATS.loop, daemon=True).start()
    srv = ThreadingHTTPServer(('127.0.0.1', a.port), Handler)
    print(f'CalcChat live emulator on http://localhost:{a.port}', flush=True)
    try:
        srv.serve_forever()
    finally:
        EMU.q.put(('quit', None))
        time.sleep(1)


EMU = STATS = None
FW_AS = None

if __name__ == '__main__':
    main()
