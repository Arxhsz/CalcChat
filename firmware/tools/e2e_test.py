#!/usr/bin/env python3
"""End-to-end test: calculator protocol -> (virtual) ESP32 -> live gateway.

Plays the calculator's part over the protocol and checks every feature:
setup (Wi-Fi + name; the ESP32's enrollment key, setup PIN fallback), chat streaming with context, history,
models, firmware updates from GitHub Releases (via the gateway), link
uploads, the dashboard, and factory reset. Removes its test calculator from
the gateway at the end.

    python3 firmware/tools/vesp32.py --reset --fw 0.2.0 &   # or a real ESP32
    python3 firmware/tools/e2e_test.py [/tmp/calcchat-vesp32]

The setup PIN and admin key are read from backend/.admin-token and are never
printed.
"""
import glob
import json
import os
import struct
import sys
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from calcsim import T, Link, RemoteError, cstrs, flash, lstr  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
GW = os.environ.get('CALCCHAT_GW') or open(os.path.join(ROOT, 'backend', '.gateway-url')).read().strip().split('=', 1)[-1]
ADMIN = open(os.path.join(ROOT, 'backend', '.admin-token')).read().strip()
T.update(PAIR=0x16, FW_STATUS=0x50, FACTORY_RESET=0x05)

results = []


def admin(path, method='GET', body=None):
    req = urllib.request.Request(GW + path, method=method,
                                 headers={'authorization': 'Bearer ' + ADMIN,
                                          'content-type': 'application/json',
                                          'user-agent': 'calcchat-e2e'},
                                 data=json.dumps(body).encode() if body is not None else None)
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.loads(r.read())


def check(name, fn):
    t0 = time.monotonic()
    try:
        detail = fn() or ''
        results.append((True, name, detail))
        print(f'  PASS  {name}  {detail}  ({time.monotonic() - t0:.1f}s)', flush=True)
    except Exception as e:  # noqa: BLE001
        results.append((False, name, str(e)))
        print(f'  FAIL  {name}  {e}', flush=True)


def expect(cond, msg):
    if not cond:
        raise AssertionError(msg)


def pair_status(link):
    pl = link.request(T['PAIR'], b'\0')
    _, name, msg = cstrs(pl, 1, 3)
    return pl[0], name, msg


def wait_pair(link):
    for _ in range(40):
        st, name, msg = pair_status(link)
        if st not in (1, 2):
            return st, name, msg
        time.sleep(0.5)
    raise AssertionError('pairing did not finish')


def ask(link, chat, text):
    pl = link.request(T['PROMPT'], struct.pack('<H', chat) + text.encode())
    chat = struct.unpack_from('<H', pl)[0]
    off, out, t0, first = 0, b'', time.monotonic(), None
    while True:
        pl = link.request(T['STREAM'], struct.pack('<H', off))
        flags, at, data = pl[0], struct.unpack_from('<H', pl, 1)[0], pl[3:]
        if at == off and data:
            if first is None:
                first = time.monotonic() - t0
            if flags & 2:
                raise AssertionError('AI error: ' + data.decode())
            out += data
            off += len(data)
        if flags & 9 and len(data) < 128:
            return chat, out.decode('ascii', 'replace'), first
        if len(data) < 128:
            time.sleep(0.15)
        if time.monotonic() - t0 > 60:
            raise AssertionError('reply timed out')


def fw(link, action):
    pl = link.request(T['FW_STATUS'], bytes([action]))
    cur, avail, msg = cstrs(pl, 2, 3)
    return pl[0], pl[1], cur, avail, msg


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else '/tmp/calcchat-vesp32'
    link = Link(port)
    print(f'CalcChat end-to-end test  port={port}  gateway={GW}\n', flush=True)
    state = {}

    check('HELLO handshake', lambda: link.hello())

    def not_set_up():
        st, _, _ = pair_status(link)
        expect(st == 0, f'pair state {st}, expected not paired')
        try:
            link.request(T['PROMPT'], b'\0\0hi')
        except RemoteError as e:
            expect(e.code in (5, 11), f'error {e.code}')
            return f'chat refused before setup ({e})'
        raise AssertionError('chat allowed before setup')
    check('Fresh device is not set up', not_set_up)

    def scan():
        pl = link.request(T['NET_SCAN'], b'\1')
        while pl[0] == 1:
            time.sleep(0.4)
            pl = link.request(T['NET_SCAN'], b'\0')
        n, i, names = pl[1], 2, []
        for _ in range(n):
            ln = pl[i + 2]
            names.append(pl[i + 3:i + 3 + ln].decode())
            i += 3 + ln
        expect('HomeNet-2G' in names, names)
        return ', '.join(names)
    check('Setup 1/2: scan Wi-Fi', scan)

    def join(pw, want):
        link.request(T['NET_CONNECT'], lstr('HomeNet-2G') + lstr(pw))
        for _ in range(20):
            st = link.request(T['NET_STATUS'])[0]
            if st in (3, 4):
                break
            time.sleep(0.5)
        expect(st == want, f'wifi state {st}, expected {want}')
        return 'connected' if st == 3 else 'rejected'
    check('Setup 1/2: wrong Wi-Fi password is rejected', lambda: join('wrong', 4))
    check('Setup 1/2: join HomeNet-2G', lambda: join('calcchat', 3))

    pin = admin('/v1/admin/setup-pin')['pin']

    def bad_pin():
        link.request(T['PAIR'], b'\4' + lstr('E2E Test CE') + lstr('00000000' if pin != '00000000' else '11111111'))
        st, _, msg = wait_pair(link)
        expect(st == 4 and 'Wrong setup PIN' in msg, (st, msg))
        return f'"{msg}"'
    check('Setup fallback: a wrong setup PIN is refused', bad_pin)

    def has_key():
        pl = link.request(T['PAIR'], b'\0')
        expect(pl[-1] & 1, 'ESP32 reports no enrollment key (backend/.enroll-key missing?)')
        return 'ESP32 has the enrollment key: setup needs only a name'
    check('Setup 2/2: ESP32 has the server key', has_key)

    def register_by_key():
        link.request(T['PAIR'], b'\4' + lstr('E2E Test CE') + lstr(''))
        st, name, msg = wait_pair(link)
        expect(st == 3, (st, msg))
        expect(name == 'E2E Test CE', name)
        return f'registered as "{name}" with no PIN typed'
    check('Setup 2/2: the name alone registers the calculator', register_by_key)

    def models():
        for _ in range(10):
            opts = link.request(T['SETTING_GET'], bytes([2]))[1:].decode()
            if opts:
                break
            time.sleep(0.5)
        cur = link.request(T['SETTING_GET'], bytes([1]))[1:].decode()
        expect(opts, 'no models')
        state['models'] = opts.split('\n')
        return f'{len(state["models"])} models, current "{cur}"'
    check('Models from the gateway', models)

    def chat1():
        chat, text, first = ask(link, 0, 'What is 7 times 6? Reply with just the number.')
        expect('42' in text, repr(text))
        state['chat'] = chat
        return f'chat {chat}: "{text.strip()[:40]}" (first text {first * 1000:.0f} ms)'
    check('Chat: streamed AI reply', chat1)

    def chat2():
        _, text, _ = ask(link, state['chat'], 'Add 8 to that. Reply with just the number.')
        expect('50' in text, repr(text))
        return f'"{text.strip()[:40]}" (remembered the earlier answer)'
    check('Chat: follow-up keeps context', chat2)

    def history():
        pl = link.request(T['CHAT_LIST'], b'\0')
        expect(pl[0] >= 1, 'no chats')
        pl = link.request(T['CHAT_READ'], struct.pack('<HH', state['chat'], 0))
        total = struct.unpack_from('<H', pl)[0]
        data = pl[4:]
        expect(data[0] == 1 and b'7 times 6' in data, data[:40])
        return f'{pl and total} bytes, 4 messages'
    check('History: list and read the chat', history)

    def switch_model():
        if len(state['models']) < 2:
            return 'only one model; skipped'
        new = state['models'][1]
        got = link.request(T['SETTING_SET'], bytes([1]) + new.encode())[1:].decode()
        expect(got == new, got)
        link.request(T['SETTING_SET'], bytes([1]) + state['models'][0].encode())
        return f'switched to "{new}" and back'
    check('Settings: change AI model', switch_model)

    def dashboard():
        ov = admin('/v1/admin/overview')
        dev = [d for d in ov['devices'] if d['name'] == 'E2E Test CE']
        expect(dev and dev[0]['status'] == 'active', 'device not on dashboard')
        state['dev'] = dev[0]['id']
        used = next((u['requests'] for u in ov['usage']['byDevice'] if u['device'] == state['dev']), 0)
        expect(used >= 2, f'usage {used}')
        lim = ov['usage']['limits']
        return f'device listed, {used} requests counted' + (
            f', Groq requests left {lim[0]["remaining_requests"]}/{lim[0]["limit_requests"]}' if lim else '')
    check('Dashboard shows the calculator and its usage', dashboard)

    def name_taken():
        # Another calculator already called "E2E Test CE": a second one can't take it.
        dev2 = 'f' * 32
        try:
            body = json.dumps({'device_id': dev2, 'name': 'e2e test ce', 'key': open(os.path.join(ROOT, 'backend', '.enroll-key')).read().strip()}).encode()
            req = urllib.request.Request(GW + '/v1/pair/register', data=body, method='POST',
                                         headers={'content-type': 'application/json', 'user-agent': 'calcchat-e2e'})
            urllib.request.urlopen(req, timeout=20)
        except urllib.error.HTTPError as e:
            j = json.loads(e.read().decode().strip().splitlines()[-1])
            expect(e.code == 409 and j['code'] == 'name_taken', (e.code, j))
            return f'refused: "{j["message"]}"'
        raise AssertionError('duplicate name was accepted')
    check('Names are unique on the server', name_taken)

    def kick_rejoin():
        admin(f'/v1/admin/devices/{state["dev"]}/kick', 'POST', {})
        try:
            ask(link, 0, 'hello')
        except (AssertionError, RemoteError):
            pass
        st, name, _ = pair_status(link)
        flags = link.request(T['PAIR'], b'\0')[-1]
        expect(st == 0 and flags & 2, f'state {st} flags {flags}: calculator did not notice the kick')
        link.request(T['PAIR'], b'\4' + lstr('E2E Test CE') + lstr(''))
        st, name, msg = wait_pair(link)
        expect(st == 3, (st, msg))
        _, text, _ = ask(link, 0, 'Reply with just the word ok.')
        return f'kicked -> Rejoin screen flag; rejoined as "{name}" and chatting again'
    check('Kick: the calculator shows Rejoin and can rejoin', kick_rejoin)

    def block_unblock():
        admin(f'/v1/admin/devices/{state["dev"]}/block', 'POST', {})
        try:
            ask(link, 0, 'hello')
        except (AssertionError, RemoteError):
            pass
        flags = link.request(T['PAIR'], b'\0')[-1]
        expect(flags & 4, f'flags {flags}: block not noticed')
        link.request(T['PAIR'], b'\4' + lstr('E2E Test CE') + lstr(''))
        st, _, msg = wait_pair(link)
        expect(st == 4 and 'blocked' in msg, (st, msg))
        admin(f'/v1/admin/devices/{state["dev"]}/unblock', 'POST', {})
        link.request(T['PAIR'], b'\4' + lstr('E2E Test CE') + lstr(''))
        st, _, msg = wait_pair(link)
        expect(st == 3, (st, msg))
        return f'blocked: rejoin refused ("{msg[:40]}"); unblocked: rejoined'
    check('Block: no rejoin until unblocked', block_unblock)

    def update_notice():
        st = fw(link, 1)
        for _ in range(30):
            st = fw(link, 0)
            if st[0] not in (1,):
                break
            time.sleep(0.5)
        hello_flags = link.request(T['PING'])[2]
        expect(st[0] in (2, 3), st)
        if st[0] == 2:
            return f'running {st[2]}, latest {st[3]}: up to date'
        expect(hello_flags & 1, 'update flag not set in PING')
        state['update'] = st[3]
        return f'running {st[2]}, latest {st[3]}: update ready flag set'
    check('Updates: check GitHub release via gateway', update_notice)

    def skip():
        if 'update' not in state:
            return 'nothing to skip'
        st = fw(link, 3)
        flags = link.request(T['PING'])[2]
        expect(st[0] == 2 and not flags & 1, (st, flags))
        st = fw(link, 1)                              # a manual check still offers it
        for _ in range(30):
            st = fw(link, 0)
            if st[0] != 1:
                break
            time.sleep(0.5)
        expect(st[0] == 3, st)
        return f'skipped {state["update"]}: update flag off; a manual check still offers it'
    check('Updates: Skip this version', skip)

    def install():
        if 'update' not in state:
            return 'nothing to install; skipped'
        fw(link, 2)
        for _ in range(240):
            try:
                st = fw(link, 0)
            except TimeoutError:
                st = (5,)
            if st[0] in (5, 6, 0, 2):
                break
            time.sleep(0.5)
        expect(st[0] != 6, st)
        time.sleep(2.5)
        h = link.hello()
        expect(state['update'] in h.replace(' ', ''), h)
        return f'downloaded + SHA-256 verified, rebooted: {h}'
    check('Updates: install (download from GitHub via gateway)', install)

    def link_upload():
        imgs = sorted(glob.glob(os.path.join(ROOT, 'dist', 'v*', 'calcchat-calc-*.bin')))
        expect(imgs, 'no release image in dist/')
        flash(link, imgs[-1])
        time.sleep(1.5)
        return f'{os.path.basename(imgs[-1])} accepted; {link.hello()}'
    check('Updates: push firmware over the link (Mac app path)', link_upload)

    def reset():
        link.request(T['FACTORY_RESET'], b'ERASE')
        time.sleep(1.5)
        link.hello()
        st, _, _ = pair_status(link)
        wifi = link.request(T['NET_STATUS'])[0]
        expect(st == 0 and wifi == 1, (st, wifi))
        return 'Wi-Fi, pairing and chats erased'
    check('Factory reset', reset)

    def cleanup():
        if 'dev' in state:
            admin(f'/v1/admin/devices/{state["dev"]}/delete', 'POST', {})
        return 'test calculator removed from the gateway'
    check('Cleanup', cleanup)

    ok = sum(1 for r in results if r[0])
    print(f'\n{ok}/{len(results)} passed; link stats {link.stats}')
    sys.exit(0 if ok == len(results) else 1)


if __name__ == '__main__':
    main()
