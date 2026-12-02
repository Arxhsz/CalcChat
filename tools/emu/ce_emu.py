#!/usr/bin/env python3
"""Run CALCHAT for the TI-84 Plus CE in CEmu, wired to the virtual ESP32.

    python3 tools/emu/ce_emu.py --rom ~/CE-UART/emu/ce.rom [--gateway http://127.0.0.1:8790]

Needs: the patched cemu-headless (CEMU_UART_PORT support) at
~/CE-UART/cemu/tests/autotester/cemu-headless, a TI-84 Plus CE ROM image, and the CE C libraries
(~/CE-UART/clibs/*.8xv). Screenshots go to tools/emu/shots/ce-*.png.

Script: boot -> run CALCHAT -> splash -> setup wizard (Wi-Fi, name) -> menu
-> new chat -> ask -> streamed reply -> the ESP32 finds a GitHub release ->
install it from the menu -> history -> system info -> exit.
"""
import argparse
import glob
import os
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
HEADLESS = os.path.expanduser('~/CE-UART/cemu/tests/autotester/cemu-headless')
SHOTS = os.path.join(os.path.dirname(__file__), 'shots')
PORT = '/tmp/calcchat-vesp32'


class Emu:
    """Drives cemu-headless (CE) or se-headless (TilEm, SE) over stdin."""

    def __init__(self, rom, binary=HEADLESS, ready='CEMU_HEADLESS_READY', port_env='CEMU_UART_PORT',
                 prefix='ce'):
        env = dict(os.environ, **{port_env: PORT})
        self.prefix = prefix
        self.p = subprocess.Popen([binary, '--rom', rom], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                  text=True, env=env, bufsize=1)
        line = self.p.stdout.readline()
        if ready not in line:
            raise SystemExit(f'{binary} did not start: {line}')

    def cmd(self, c):
        self.p.stdin.write(c + '\n')
        self.p.stdin.flush()
        r = self.p.stdout.readline().strip()
        if not r.startswith('OK'):
            raise RuntimeError(f'{c}: {r}')
        return r

    def run(self, ms, realtime=True):
        self.cmd(f'{"run-realtime" if realtime else "run"} {ms}')

    def key(self, k, wait=250):
        self.cmd(f'key {k}')
        self.run(wait)

    def keys(self, seq, wait=250):
        for k in seq:
            self.key(k, wait)

    def shot(self, name, note=''):
        bmp = os.path.join(SHOTS, f'{self.prefix}-{name}.bmp')
        png = bmp[:-4] + '.png'
        self.cmd(f'screenshot {bmp}')
        subprocess.run(['sips', '-s', 'format', 'png', bmp, '--out', png], capture_output=True)
        os.remove(bmp)
        print(f'  shot {os.path.basename(png)}  {note}', flush=True)

    def quit(self):
        try:
            self.cmd('quit')
        except Exception:  # noqa: BLE001
            self.p.kill()


# Calculator keys that type each character in the CE app's letter modes.
LETTERS = ['math', 'apps', 'prgm', 'inv', 'sin', 'cos', 'tan', 'pow', 'sq',
           'comma', 'lpar', 'rpar', 'div', 'log', '7', '8', '9', 'mul', 'ln', '4', '5', '6',
           'sub', 'sto', '1', '2']
DIGITS = {str(i): str(i) for i in range(10)}


def type_text(emu, text, gap=120):
    """Types lowercase text and spaces (the app starts in abc mode)."""
    for ch in text:
        if ch == ' ':
            emu.key('xton', gap)
        elif 'a' <= ch <= 'z':
            emu.key(LETTERS[ord(ch) - 97], gap)
        elif ch == '?':
            emu.key('neg', gap)
        else:
            raise ValueError(ch)


def admin(gw, path, method='GET', body=None):
    import json
    import urllib.request
    tok = open(os.path.join(ROOT, 'backend/.admin-token')).read().strip()
    req = urllib.request.Request(gw + path, method=method, data=json.dumps(body).encode() if body is not None else None,
                                 headers={'authorization': 'Bearer ' + tok, 'content-type': 'application/json',
                                          'user-agent': 'calcchat-emu'})
    return json.loads(urllib.request.urlopen(req, timeout=20).read())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom', required=True)
    ap.add_argument('--gateway', help='gateway URL (default: backend/.gateway-url)')
    a = ap.parse_args()
    os.makedirs(SHOTS, exist_ok=True)
    gw = a.gateway or open(os.path.join(ROOT, 'backend/.gateway-url')).read().strip().split('=', 1)[-1]

    # Factory-new virtual ESP32 on 0.2.0, so the GitHub release (0.2.1) is an
    # update; it checks on its own 15 s after setup (the firmware waits 60 s).
    vesp = subprocess.Popen([sys.executable, os.path.join(ROOT, 'firmware/tools/vesp32.py'), '--reset',
                             '--gateway', gw, '--fw', '0.2.0', '--check-after', '15'],
                            stdout=open(os.path.join(SHOTS, 'vesp32.log'), 'w'), stderr=subprocess.STDOUT)
    for _ in range(50):
        if os.path.exists(PORT):
            break
        time.sleep(0.1)

    emu = Emu(a.rom)
    try:
        print('booting', flush=True)
        emu.run(10000, realtime=False)
        emu.key('clear', 300)
        for f in sorted(glob.glob(os.path.expanduser('~/CE-UART/clibs/*.8xv'))):
            emu.cmd(f'send-file archive {f}')
        emu.cmd(f'send-file archive {os.path.join(ROOT, "calculator-ce/bin/CALCHAT.8xp")}')
        emu.run(1500, realtime=False)
        emu.key('clear')
        emu.shot('00-home', 'home screen after install')

        # PRGM, then alpha+C jumps to the first program starting with C
        emu.keys(['prgm', 'alpha', 'prgm', 'enter', 'enter'], 400)   # run CALCHAT
        emu.run(300)
        emu.shot('01-splash', 'splash + loading bar')
        emu.run(2500)
        emu.shot('02-welcome', 'first-run setup: welcome')

        emu.key('enter', 1500)                           # start -> Wi-Fi scan
        emu.run(2000)
        emu.shot('03-wifi-list', 'setup 1/2: networks')
        emu.key('enter', 600)                            # HomeNet-2G
        emu.shot('04-wifi-password', 'password prompt')
        type_text(emu, 'calcchat')
        emu.key('graph', 500)
        emu.run(4000)
        emu.shot('05-name', 'setup 2/2: name')
        emu.key('clear', 200)                            # clear "My CE"
        emu.key('alpha', 150)                            # ABC mode
        type_text(emu, 'emu')
        emu.key('alpha', 150)
        emu.key('alpha', 150)                            # back to abc
        type_text(emu, ' test')
        emu.shot('06-name-typed', 'name typed')
        emu.key('graph', 500)                            # OK: the ESP32 registers itself
        emu.run(3000)
        emu.shot('07-done', 'set up: no PIN, no website')
        emu.key('graph', 800)
        emu.shot('08-menu', 'main menu')

        emu.key('1', 800)                                # new chat
        type_text(emu, 'what is seven times six')
        emu.key('neg', 100)                              # '?'
        emu.shot('09-typing', 'typing a question')
        emu.key('enter', 300)
        emu.run(6000)
        emu.shot('10-reply', 'streamed AI reply')
        emu.key('yequ', 800)                             # back to the menu

        # The ESP32 checks GitHub releases on its own; the menu shows a note.
        for _ in range(40):
            emu.run(1000)
            log = open(os.path.join(SHOTS, 'vesp32.log')).read()
            if 'auto update check' in log:
                break
        emu.run(2500)
        emu.shot('11-update-box', 'update found on GitHub: the box over the menu')
        emu.key('enter', 600)                            # Install now
        emu.run(1500)
        emu.shot('12-downloading', 'downloading from GitHub via the gateway')
        emu.run(9000)
        emu.shot('13-updated', 'restarted on the new version')
        emu.key('yequ', 800)
        emu.shot('14-menu-after', 'menu after the update')

        # The owner kicks this calculator on the dashboard.
        dev = next(d for d in admin(gw, '/v1/admin/overview')['devices'] if d['name'] == 'EMU test')
        admin(gw, f"/v1/admin/devices/{dev['id']}/kick", 'POST', {})
        emu.key('1', 800)                                # new chat: the server refuses it
        type_text(emu, 'hi')
        emu.key('enter', 300)
        emu.run(4000)
        emu.shot('15-kicked-chat', 'chat after being kicked')
        emu.key('yequ', 1500)                            # back: Rejoin screen
        emu.shot('16-rejoin', 'Rejoin screen')
        emu.key('graph', 800)                            # Rejoin -> name (prefilled)
        emu.shot('17-rejoin-name', 'confirm the name')
        emu.key('graph', 500)
        emu.run(3000)
        emu.shot('18-rejoined', 'back on the server')
        emu.key('graph', 800)

        emu.key('2', 1500)                               # history
        emu.shot('19-history', 'chat history')
        emu.key('yequ', 500)
        emu.key('5', 1500)                               # system info
        emu.shot('20-info', 'system info')
        emu.key('yequ', 500)
        emu.key('yequ', 800)                             # quit
        emu.shot('21-exit', 'back on the home screen')
    finally:
        emu.quit()
        vesp.terminate()
        try:
            for d in admin(gw, '/v1/admin/overview')['devices']:
                if d['name'] == 'EMU test':
                    admin(gw, f"/v1/admin/devices/{d['id']}/delete", 'POST', {})
                    print('removed the EMU test calculator from the gateway')
        except Exception as e:  # noqa: BLE001
            print('cleanup failed:', e)
    print('done; screenshots in', SHOTS)


if __name__ == '__main__':
    main()
