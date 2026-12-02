#!/usr/bin/env python3
"""Virtual ESP32: the CalcChat firmware's protocol server, running on a Mac.

It answers protocol v1 exactly like the real firmware (same messages, same
retry/replay rule) on a virtual serial port, and talks to your real gateway
for setup (name + PIN), chat streaming, models and firmware updates.
Use it to test the Mac app, calcsim, and calculator emulators before any
hardware exists.

    python3 firmware/tools/vesp32.py                 # -> /tmp/calcchat-vesp32
    python3 firmware/tools/vesp32.py --reset          # forget Wi-Fi/pairing/chats

Wi-Fi is simulated (networks below); the Mac's own internet is used.
State lives in ~/.calcchat-vesp32/ (device id, token, chats).
"""
import argparse
import hashlib
import http.client
import json
import os
import pty
import secrets
import shutil
import ssl
import struct
import sys
import termios
import threading
import time
import tty
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from calcsim import Parser, encode  # noqa: E402  (same codec as the C code)

FW_VERSION = (0, 2, 2)
VARIANT = 'calc'
LINK_PATH = '/tmp/calcchat-vesp32'
HOME = os.path.expanduser('~/.calcchat-vesp32')
NETWORKS = [  # ssid, rssi, secure, password
    ('HomeNet-2G', -48, 1, 'calcchat'),
    ('CoffeeShop', -67, 0, ''),
    ('Neighbor-WiFi', -80, 1, 'unknown'),
]

T = dict(HELLO=0x01, PING=0x02, SLEEP=0x03, SYSINFO=0x04, FACTORY_RESET=0x05,
         NET_STATUS=0x10, NET_SCAN=0x11, NET_SAVED=0x12, NET_FORGET=0x13, NET_CONNECT=0x15, PAIR=0x16,
         CHAT_LIST=0x20, CHAT_READ=0x21, CHAT_RENAME=0x22, CHAT_DELETE=0x23,
         PROMPT=0x30, STREAM=0x31, CANCEL=0x32, SETTING_GET=0x40, SETTING_SET=0x41,
         FW_STATUS=0x50, FW_BEGIN=0x52, FW_DATA=0x53, FW_END=0x54, FW_ABORT=0x55, ERROR=0xFF)
CAPS = 0x0001 | 0x0002 | 0x0004 | 0x0010 | 0x0020 | 0x0040
W_OFF, W_NOPROFILE, W_CONNECTING, W_CONNECTED, W_FAILED = 0, 1, 2, 3, 4
P_NONE, P_REQUEST, P_WAITING, P_PAIRED, P_FAILED = 0, 1, 2, 3, 4
FW_IDLE, FW_CHECKING, FW_CURRENT, FW_AVAILABLE, FW_DOWNLOADING, FW_READY, FW_FAILED, FW_STAGED = range(8)
ERR = dict(BAD_PAYLOAD=3, BUSY=4, NO_WIFI=5, AI=6, NOT_FOUND=8, NOT_PAIRED=11, UPDATE=12)
ROLE_USER, ROLE_AI = 1, 2
MAX_RESPONSE = 4000


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


class GwError(Exception):
    """An error reply from the gateway, with its error code."""
    def __init__(self, code, msg):
        super().__init__(msg)
        self.code = code


class Remote(Exception):
    def __init__(self, code, msg):
        super().__init__(msg)
        self.code = code


class Reader:
    def __init__(self, b):
        self.b, self.i = b, 0

    def u8(self):
        if self.i >= len(self.b):
            raise Remote(ERR['BAD_PAYLOAD'], 'Bad payload.')
        self.i += 1
        return self.b[self.i - 1]

    def u16(self):
        return self.u8() | self.u8() << 8

    def u32(self):
        return self.u16() | self.u16() << 16

    def lstr(self):
        n = self.u8()
        s = self.b[self.i:self.i + n]
        if len(s) != n:
            raise Remote(ERR['BAD_PAYLOAD'], 'Bad payload.')
        self.i += n
        return s.decode('ascii', 'replace')

    def rest(self):
        r = self.b[self.i:]
        self.i = len(self.b)
        return r


def cstr(s):
    return s.encode('ascii', 'replace') + b'\0'


def lstr(s):
    b = s.encode('ascii', 'replace')[:255]
    return bytes([len(b)]) + b


class Gateway:
    """Minimal HTTPS client for the CalcChat gateway API."""

    def __init__(self, url):
        u = urllib.parse.urlparse(url)
        self.host, self.tls = u.hostname, u.scheme == 'https'
        self.port = u.port or (443 if self.tls else 80)

    def _conn(self, timeout=30):
        if self.tls:
            return http.client.HTTPSConnection(self.host, self.port, timeout=timeout,
                                               context=ssl.create_default_context())
        return http.client.HTTPConnection(self.host, self.port, timeout=timeout)

    def call(self, method, path, body=None, token=None, timeout=30):
        c = self._conn(timeout)
        h = {'user-agent': 'CalcChat-vESP32/%d.%d.%d' % FW_VERSION, 'accept': 'application/json'}
        if token:
            h['authorization'] = 'Bearer ' + token
        data = None
        if body is not None:
            data = json.dumps(body).encode()
            h['content-type'] = 'application/json'
        c.request(method, path, body=data, headers=h)
        return c, c.getresponse()

    def json(self, method, path, body=None, token=None):
        c, r = self.call(method, path, body, token)
        raw = r.read()
        c.close()
        try:
            j = json.loads(raw.decode().strip().splitlines()[-1]) if raw.strip() else {}
        except (ValueError, IndexError):
            j = {}
        if r.status != 200:
            raise GwError(j.get('code', ''), (j.get('message') or f'Gateway error HTTP {r.status}')[:90])
        return j


class VirtualEsp32:
    def __init__(self, gw_url):
        os.makedirs(HOME, exist_ok=True)
        self.state_path = os.path.join(HOME, 'state.json')
        self.st = self._load()
        self.gw = Gateway(self.st.get('gw_url') or gw_url)
        self.lock = threading.Lock()
        self.last_key = None
        self.last_reply = b''
        self.wifi = W_CONNECTED if self.st['profiles'] else W_NOPROFILE
        self.ssid = self.st['profiles'][0] if self.st['profiles'] else ''
        self.scan_done_at = 0
        self.pair = (P_PAIRED if self.st.get('token') else P_NONE, '')
        self.models, self.default_model = [], ''
        # generation
        self.gen_text, self.gen_state, self.gen_err, self.gen_chat = '', 'idle', '', 0
        self.gen_cancel = False
        # firmware
        self.fw = dict(state=FW_IDLE, pct=0, avail='', msg='', manifest=None)
        self.upload = None
        self.enroll = ''
        self.kick = 0          # CC_PAIR_FLAG_REMOVED (2) / BLOCKED (4) / NAME_TAKEN (8)
        self.boot = time.time()
        if self.st.get('token'):
            threading.Thread(target=self.load_models, daemon=True).start()
        # Like the firmware: check GitHub releases (via the gateway) on its
        # own, first CHECK_FIRST s after boot/setup, then every 10 minutes.
        self.check_first, self.last_check = 60, 0.0
        threading.Thread(target=self._auto_check, daemon=True).start()

    def _auto_check(self):
        while True:
            time.sleep(2)
            if not self.st.get('token') or self.wifi != W_CONNECTED:
                continue
            if self.fw['state'] in (FW_CHECKING, FW_DOWNLOADING, FW_READY) or self.upload:
                continue
            due = self.check_first if not self.last_check else 600
            since = time.time() - (self.last_check or max(self.boot, self.st.get('setup_at', 0)))
            if since >= due:
                self.last_check = time.time()
                self.do_fw_check(silent=True)
                log(f'auto update check: {self.fw["msg"]}')

    # ---- persistence ------------------------------------------------------
    def _load(self):
        try:
            with open(self.state_path) as f:
                st = json.load(f)
        except (OSError, ValueError):
            st = {}
        st.setdefault('device_id', secrets.token_hex(16))
        st.setdefault('profiles', [])
        st.setdefault('chats', {})
        st.setdefault('next_chat', 1)
        st.setdefault('settings', {'stream': '1', 'sleep_min': '5', 'model': ''})
        st.setdefault('fw', '%d.%d.%d' % FW_VERSION)
        return st

    def save(self):
        with open(self.state_path, 'w') as f:
            json.dump(self.st, f, indent=1)

    def fw_tuple(self):
        return tuple(int(x) for x in self.st['fw'].split('.'))

    # ---- background work ---------------------------------------------------
    def load_models(self):
        try:
            j = self.gw.json('GET', '/v1/models', token=self.st.get('token'))
            self.models = j.get('models', [])
            self.default_model = j.get('default') or ''
            log('models:', ', '.join(m['label'] for m in self.models))
        except Exception as e:  # noqa: BLE001
            if isinstance(e, GwError):
                self.check_kicked(e.code, str(e))
            log('models failed:', e)

    def do_register(self, name, pin):
        app_model = self.st.get('calc_app', '').partition(' ')[0]
        model = {'CE': 'virtual-ti84-plus-ce', 'SE': 'virtual-ti84-plus-se'}.get(
            app_model, 'virtual-esp32')
        body = {'device_id': self.st['device_id'], 'name': name,
                'model': model, 'firmware': self.st['fw']}
        if pin:
            body['pin'] = pin                 # fallback: owner's setup PIN
        else:
            body['key'] = self.enroll         # normal: just Wi-Fi + a name
        try:
            j = self.gw.json('POST', '/v1/pair/register', body)
            self.st['token'], self.st['name'] = j['token'], j.get('name', name)
            self.st['setup_at'] = time.time()
            self.save()
            self.pair, self.kick = (P_PAIRED, 'Paired.'), 0
            log(f'registered as "{self.st["name"]}"')
            self.load_models()
        except Remote as e:
            self.pair = (P_FAILED, str(e))
            log('register failed:', e)
        except GwError as e:
            self.kick = {'blocked': 4, 'name_taken': 8}.get(e.code, 0)
            self.pair = (P_FAILED, str(e))
            log('register failed:', e)
        except Exception as e:  # noqa: BLE001
            self.pair = (P_FAILED, 'Could not reach the gateway.')
            log('register error:', e)

    def check_kicked(self, code, msg):
        """The owner removed or blocked this calculator: forget the token
        (like the firmware), so the calculator shows its Rejoin screen."""
        if code not in ('removed', 'blocked'):
            return
        self.st.pop('token', None)
        self.save()
        self.kick = 4 if code == 'blocked' else 2
        self.pair = (P_NONE, msg[:90])
        log(f'{code} by the server owner')

    def do_chat(self, chat_id, body):
        self.gen_text, self.gen_err, self.gen_state = '', '', 'running'
        try:
            c, r = self.gw.call('POST', '/v1/chat', body, token=self.st.get('token'), timeout=60)
            if r.status != 200:
                raw = r.read().decode(errors='replace').strip().splitlines()
                j = json.loads(raw[-1]) if raw else {}
                self.check_kicked(j.get('code', ''), j.get('message', ''))
                raise Remote(ERR['AI'], j.get('message') or f'Gateway error HTTP {r.status}')
            buf = b''
            while not self.gen_cancel:
                chunk = r.read1(256) if hasattr(r, 'read1') else r.read(256)
                if not chunk:
                    break
                buf += chunk
                while b'\n' in buf:
                    line, buf = buf.split(b'\n', 1)
                    if not line.strip():
                        continue
                    ev = json.loads(line)
                    if ev.get('type') == 'delta':
                        with self.lock:
                            self.gen_text = (self.gen_text + ev['text'])[:MAX_RESPONSE]
                    elif ev.get('type') == 'error':
                        raise Remote(ERR['AI'], ev.get('message', 'AI error.'))
            c.close()
            self.gen_state = 'cancelled' if self.gen_cancel else 'done'
        except Remote as e:
            self.gen_err, self.gen_state = str(e)[:90], 'error'
        except Exception as e:  # noqa: BLE001
            self.gen_err, self.gen_state = f'Gateway error: {e}'[:90], 'error'
        text = self.gen_text + (' [stopped]' if self.gen_state == 'cancelled' else '')
        if text and str(chat_id) in self.st['chats']:
            self.st['chats'][str(chat_id)]['t'] += chr(ROLE_AI) + text
            self.save()
        log(f'chat {chat_id}: {self.gen_state}, {len(self.gen_text)} chars')

    def do_fw_check(self, install=False, silent=False):
        try:
            self.fw.update(state=FW_CHECKING, msg='Checking...')
            m = self.gw.json('GET', f'/v1/firmware/latest?variant={VARIANT}', token=self.st.get('token'))
            self.fw['manifest'] = m
            newer = tuple(int(x) for x in m['version'].split('.')) > self.fw_tuple()
            if newer and silent and self.st.get('fw_skip') == m['version']:
                self.fw.update(avail=m['version'], state=FW_CURRENT,
                               msg=f'Version {m["version"]} was skipped. Check to install it anyway.')
                return
            self.fw.update(avail=m['version'], state=FW_AVAILABLE if newer else FW_CURRENT,
                           msg=f'Version {m["version"]} is available.' if newer else 'Up to date.')
            if install and newer:
                self.do_fw_install()
        except Exception as e:  # noqa: BLE001
            if isinstance(e, GwError):
                self.check_kicked(e.code, str(e))
            self.fw.update(state=FW_FAILED, msg=str(e)[:90])

    def do_fw_install(self):
        m = self.fw['manifest']
        self.fw.update(state=FW_DOWNLOADING, pct=0, msg='Downloading...')
        try:
            c, r = self.gw.call('GET', m['path'], token=self.st.get('token'), timeout=60)
            if r.status != 200:
                raise Remote(ERR['UPDATE'], f'Download failed (HTTP {r.status})')
            h, got = hashlib.sha256(), 0
            while True:
                chunk = r.read(16384)
                if not chunk:
                    break
                h.update(chunk)
                got += len(chunk)
                self.fw['pct'] = min(99, got * 100 // m['size'])
            c.close()
            if got != m['size'] or h.hexdigest() != m['sha256']:
                raise Remote(ERR['UPDATE'], 'Checksum mismatch; update discarded.')
            log(f'firmware {m["version"]}: {got} bytes, SHA-256 verified')
            self.fw.update(state=FW_READY, pct=100, msg='Installed. Restarting...')
            time.sleep(1.5)
            self.reboot(m['version'])
        except Exception as e:  # noqa: BLE001
            self.fw.update(state=FW_FAILED, msg=str(e)[:90])

    def reboot(self, version=None):
        if version:
            self.st['fw'] = version
            self.save()
        log('rebooting' + (f' into {version}' if version else ''))
        self.last_key, self.boot, self.last_check = None, time.time(), 0.0
        self.fw.update(state=FW_IDLE, pct=0)

    # ---- protocol ---------------------------------------------------------
    def flags(self):
        return 1 if self.fw['state'] in (FW_AVAILABLE, FW_STAGED) else 0

    def handle(self, typ, pl):
        r = Reader(pl)
        out = bytearray()
        if typ == T['HELLO']:
            if r.u8() != 1:
                raise Remote(10, 'Protocol version mismatch. Update the app.')
            v = self.fw_tuple()
            out += bytes([1, *v]) + struct.pack('<H', CAPS) + bytes([self.wifi, self.flags()])
            model = r.u8()
            if model in (1, 2):
                rest = pl[2:].split(b'\0')[0].decode('ascii', 'replace')
                if rest:
                    self.st['calc_app'] = ('CE ' if model == 1 else 'SE ') + rest
            log('HELLO from model', model, self.st.get('calc_app', ''))
        elif typ == T['PING']:
            out += bytes([self.wifi, 1 if self.gen_state == 'running' else 0, self.flags()])
        elif typ == T['SLEEP']:
            log('SLEEP (ignored by the virtual board)')
        elif typ == T['SYSINFO']:
            info = [('Firmware', self.st['fw'] + ' (virtual)'), ('Board', 'Virtual ESP32 on this Mac'),
                    *([('Calc app', self.st['calc_app'])] if self.st.get('calc_app') else []),
                    ('Uptime', f'{int(time.time() - self.boot)}s'),
                    ('Wi-Fi', self.ssid if self.wifi == W_CONNECTED else 'not connected'),
                    ('Gateway', self.gw.host), ('Paired', self.st.get('name', 'no') if self.st.get('token') else 'no'),
                    ('Device ID', self.st['device_id'][:12]), ('Chats', f'{len(self.st["chats"])}/20')]
            out += ''.join(f'{k}\t{v}\n' for k, v in info).encode()
        elif typ == T['FACTORY_RESET']:
            if r.rest() != b'ERASE':
                raise Remote(ERR['BAD_PAYLOAD'], 'Confirmation word missing.')
            shutil.rmtree(HOME, ignore_errors=True)
            os.makedirs(HOME, exist_ok=True)
            threading.Timer(0.3, self._after_reset).start()
            log('factory reset')
        elif typ == T['NET_STATUS']:
            if self.wifi == W_CONNECTING and time.time() > self.connect_at:
                self.wifi = W_CONNECTED if self.connect_ok else W_FAILED
                if self.connect_ok and self.ssid not in self.st['profiles']:
                    self.st['profiles'].insert(0, self.ssid)
                    self.save()
            out += bytes([self.wifi]) + struct.pack('b', -48 if self.wifi == W_CONNECTED else 0)
            out += cstr(self.ssid if self.wifi in (W_CONNECTED, W_CONNECTING) else '')
            out += cstr('192.168.1.77' if self.wifi == W_CONNECTED else '')
        elif typ == T['NET_SCAN']:
            if r.u8():
                self.scan_done_at = time.time() + 1.2
            if time.time() < self.scan_done_at:
                out += bytes([1, 0])
            else:
                out += bytes([0, len(NETWORKS)])
                for ssid, rssi, sec, _ in NETWORKS:
                    out += struct.pack('bB', rssi, sec) + lstr(ssid)
        elif typ == T['NET_SAVED']:
            out += bytes([len(self.st['profiles'])])
            for i, s in enumerate(self.st['profiles']):
                out += bytes([i, i + 1]) + lstr(s)
        elif typ == T['NET_FORGET']:
            i = r.u8()
            if i >= len(self.st['profiles']):
                raise Remote(ERR['NOT_FOUND'], 'No such network.')
            gone = self.st['profiles'].pop(i)
            self.save()
            if gone == self.ssid:
                self.wifi, self.ssid = W_NOPROFILE, ''
        elif typ == T['NET_CONNECT']:
            ssid, pw = r.lstr(), r.lstr()
            known = {n[0]: n for n in NETWORKS}
            n = known.get(ssid)
            self.ssid, self.wifi, self.connect_at = ssid, W_CONNECTING, time.time() + 2
            self.connect_ok = bool(n) and (not n[2] or pw == n[3])
            log(f'joining {ssid} (password {len(pw)} chars)')
        elif typ == T['PAIR']:
            act = r.u8()
            if act == 4:
                name, pin = r.lstr(), r.lstr()
                if not name:
                    raise Remote(ERR['BAD_PAYLOAD'], 'Need a name for this calculator.')
                if len(pin) != 8 and not (not pin and self.enroll):
                    raise Remote(ERR['BAD_PAYLOAD'], 'This ESP32 has no server key. Enter the setup PIN.')
                if self.wifi != W_CONNECTED:
                    raise Remote(ERR['NO_WIFI'], 'Connect to Wi-Fi first.')
                self.pair = (P_REQUEST, 'Setting up with the server...')
                threading.Thread(target=self.do_register, args=(name, pin), daemon=True).start()
            elif act == 3:
                self.st.pop('token', None)
                self.save()
                self.pair = (P_NONE, 'Token deleted.')
            out += bytes([self.pair[0]]) + cstr('') + cstr(self.st.get('name', ''))
            out += cstr(self.pair[1])
            out += bytes([(1 if self.enroll else 0) | self.kick])   # CC_PAIR_FLAG_*
        elif typ == T['CHAT_LIST']:
            page = r.u8()
            ids = sorted((int(k) for k in self.st['chats']), reverse=True)
            sel = ids[page * 8:page * 8 + 8]
            out += bytes([len(ids), page, len(sel)])
            for i in sel:
                out += struct.pack('<H', i) + lstr(self.st['chats'][str(i)]['title'])
        elif typ == T['CHAT_READ']:
            cid, off = r.u16(), r.u16()
            c = self.st['chats'].get(str(cid))
            if not c:
                raise Remote(ERR['NOT_FOUND'], 'Chat not found.')
            data = c['t'].encode('latin-1', 'replace')
            out += struct.pack('<HH', min(len(data), 0xFFFF), off) + data[off:off + 128]
        elif typ == T['CHAT_RENAME']:
            cid, title = r.u16(), r.lstr()
            if str(cid) not in self.st['chats']:
                raise Remote(ERR['NOT_FOUND'], 'Chat not found.')
            self.st['chats'][str(cid)]['title'] = title[:32]
            self.save()
        elif typ == T['CHAT_DELETE']:
            if self.st['chats'].pop(str(r.u16()), None) is None:
                raise Remote(ERR['NOT_FOUND'], 'Chat not found.')
            self.save()
        elif typ == T['PROMPT']:
            cid = r.u16()
            text = r.rest().decode('ascii', 'replace')
            if not text or len(text) > 512:
                raise Remote(ERR['BAD_PAYLOAD'], 'Bad prompt.')
            if self.gen_state == 'running':
                raise Remote(ERR['BUSY'], 'Still answering.')
            if self.wifi != W_CONNECTED:
                raise Remote(ERR['NO_WIFI'], 'Wi-Fi not connected. Open Networks.')
            if not self.st.get('token'):
                raise Remote(ERR['NOT_PAIRED'], 'Not set up. Open Settings > Set up again.')
            if str(cid) not in self.st['chats']:
                cid = self.st['next_chat']
                self.st['next_chat'] += 1
                self.st['chats'][str(cid)] = {'title': text[:24], 't': ''}
            chat = self.st['chats'][str(cid)]
            chat['t'] += chr(ROLE_USER) + text
            self.save()
            msgs = []
            for part in chat['t'].replace(chr(ROLE_AI), '\0' + chr(ROLE_AI)).replace(chr(ROLE_USER), '\0' + chr(ROLE_USER)).split('\0'):
                if part:
                    msgs.append({'role': 'user' if part[0] == chr(ROLE_USER) else 'assistant', 'content': part[1:]})
            body = {'messages': msgs[-20:], 'max_chars': MAX_RESPONSE}
            if self.st['settings'].get('model'):
                body['model'] = self.st['settings']['model']
            self.gen_cancel, self.gen_chat = False, cid
            self.gen_state = 'running'
            threading.Thread(target=self.do_chat, args=(cid, body), daemon=True).start()
            out += struct.pack('<H', cid)
            log(f'PROMPT chat {cid}: {text[:40]!r}')
        elif typ == T['STREAM']:
            off = r.u16()
            with self.lock:
                text = self.gen_text.encode('ascii', 'replace')
            flags = 0
            fin = self.gen_state != 'running'
            if self.gen_state == 'idle':
                flags = 8 | 1
                data = b''
            elif self.gen_state == 'running' and self.st['settings'].get('stream') == '0':
                data = b''
            elif off < len(text):
                data = text[off:off + 128]
                if fin and off + len(data) == len(text) and self.gen_state != 'error':
                    flags |= 1
            elif fin:
                data = self.gen_err.encode('ascii', 'replace')[:128] if self.gen_state == 'error' else b''
                flags |= 1 | (2 if self.gen_state == 'error' else 0)
            else:
                data = b''
            out += bytes([flags]) + struct.pack('<H', off) + data
        elif typ == T['CANCEL']:
            self.gen_cancel = True
        elif typ in (T['SETTING_GET'], T['SETTING_SET']):
            key = r.u8()
            val = r.rest().decode('ascii', 'replace')
            s = self.st['settings']
            labels = {m['label']: m['id'] for m in self.models}
            if typ == T['SETTING_SET']:
                if key == 1:
                    if val not in labels and val not in labels.values():
                        raise Remote(ERR['BAD_PAYLOAD'], 'Unknown model.')
                    s['model'] = labels.get(val, val)
                elif key == 3:
                    s['sleep_min'] = val
                elif key == 4:
                    s['stream'] = '1' if val == '1' else '0'
                self.save()
            cur = s.get('model') or self.default_model
            vals = {1: next((m['label'] for m in self.models if m['id'] == cur), cur),
                    2: '\n'.join(m['label'] for m in self.models),
                    3: s['sleep_min'], 4: s['stream']}
            if key not in vals:
                raise Remote(ERR['BAD_PAYLOAD'], 'Unknown setting.')
            out += bytes([key]) + vals[key].encode()
        elif typ == T['FW_STATUS']:
            act = r.u8()
            if act in (1, 2) and not self.st.get('token'):
                raise Remote(ERR['NOT_PAIRED'], 'Set up this calculator first.')
            if act == 1:
                threading.Thread(target=self.do_fw_check, daemon=True).start()
                self.fw.update(state=FW_CHECKING, msg='Checking...')
            elif act == 3:                       # skip this version
                if self.fw['state'] in (FW_AVAILABLE, FW_STAGED):
                    self.st['fw_skip'] = self.fw['avail']
                    self.save()
                    self.fw.update(state=FW_CURRENT, msg=f"Skipped {self.fw['avail']}. You'll hear about the next version.")
                    log(f"update {self.fw['avail']} skipped")
            elif act == 2:
                if self.fw['state'] not in (FW_AVAILABLE, FW_STAGED):
                    raise Remote(ERR['UPDATE'], 'Check for updates first.')
                threading.Thread(target=self.do_fw_install, daemon=True).start()
                self.fw.update(state=FW_DOWNLOADING, pct=0, msg='Starting download...')
            if self.upload:
                st, pct = FW_DOWNLOADING, self.upload['got'] * 100 // self.upload['size']
            else:
                st, pct = self.fw['state'], self.fw['pct']
            out += bytes([st, pct]) + cstr(self.st['fw']) + cstr(self.fw['avail']) + cstr(self.fw['msg'])
        elif typ == T['FW_BEGIN']:
            size = r.u32()
            sha = r.rest()
            if len(sha) != 32 or not (64 * 1024 <= size <= 0x180000):
                raise Remote(ERR['UPDATE'], 'Image size not valid for this board.')
            self.upload = dict(size=size, sha=sha, got=0, h=hashlib.sha256())
            log(f'link upload: {size} bytes')
        elif typ == T['FW_DATA']:
            off = r.u32()
            data = r.rest()
            u = self.upload
            if not u:
                raise Remote(ERR['UPDATE'], 'No link upload in progress.')
            if off == u['got']:
                u['h'].update(data)
                u['got'] += len(data)
            elif off + len(data) > u['got']:
                raise Remote(ERR['UPDATE'], 'Out-of-order block.')
            out += struct.pack('<I', u['got'])
        elif typ == T['FW_END']:
            u = self.upload
            if not u or u['got'] != u['size'] or u['h'].digest() != u['sha']:
                self.upload = None
                raise Remote(ERR['UPDATE'], 'Checksum mismatch; update discarded.')
            self.upload = None
            log('link upload verified')
            threading.Timer(0.5, self.reboot).start()
        elif typ == T['FW_ABORT']:
            self.upload = None
        else:
            raise Remote(2, 'Unknown request.')
        return bytes(out)

    def _after_reset(self):
        self.st = self._load()
        self.wifi, self.ssid, self.pair = W_NOPROFILE, '', (P_NONE, '')
        self.reboot()

    def on_frame(self, typ, seq, pl):
        key = (typ, seq)
        if typ != T['HELLO'] and key == self.last_key:
            return self.last_reply            # calculator retry: replay
        try:
            rtype, resp = typ | 0x80, self.handle(typ, pl)
        except Remote as e:
            rtype, resp = T['ERROR'], bytes([e.code]) + str(e).encode('ascii', 'replace')[:120]
        self.last_key, self.last_reply = key, encode(rtype, seq, resp)
        return self.last_reply


def serve(dev, fd_read, fd_write):
    p = Parser()
    while True:
        try:
            data = os.read(fd_read, 1024)
        except OSError:
            time.sleep(0.05)
            continue
        for b in data:
            f = p.feed(b)
            if f:
                os.write(fd_write, dev.on_frame(*f))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--gateway', help='gateway URL (default: backend/.gateway-url)')
    ap.add_argument('--reset', action='store_true', help='forget Wi-Fi, pairing and chats first')
    ap.add_argument('--fw', help='pretend to run this firmware version, e.g. 0.2.0')
    ap.add_argument('--check-after', type=int, default=60,
                    help='seconds after boot/setup before the first automatic update check (firmware: 60)')
    ap.add_argument('--no-key', action='store_true',
                    help='act like a board without the enrollment key (setup asks for the PIN)')
    a = ap.parse_args()
    url = a.gateway
    if not url:
        p = os.path.join(os.path.dirname(__file__), '..', '..', 'backend', '.gateway-url')
        url = open(p).read().strip().split('=', 1)[-1]
    if a.reset:
        shutil.rmtree(HOME, ignore_errors=True)
    dev = VirtualEsp32(url)
    # Like an own firmware build: backend/.enroll-key is "baked in".
    kp = os.path.join(os.path.dirname(__file__), '..', '..', 'backend', '.enroll-key')
    if not a.no_key and os.path.exists(kp):
        dev.enroll = open(kp).read().strip().lower()
    log('enrollment key: ' + ('yes (setup = Wi-Fi + name)' if dev.enroll else 'none (setup asks for the PIN)'))
    dev.check_first = a.check_after
    if a.fw:
        dev.st['fw'] = a.fw
        dev.save()

    master, slave = pty.openpty()
    tty.setraw(slave)
    attrs = termios.tcgetattr(slave)
    attrs[3] &= ~termios.ECHO
    termios.tcsetattr(slave, termios.TCSANOW, attrs)
    name = os.ttyname(slave)
    try:
        os.unlink(LINK_PATH)
    except FileNotFoundError:
        pass
    os.symlink(name, LINK_PATH)
    log(f'virtual ESP32 {dev.st["fw"]} on {LINK_PATH} -> {name}; gateway {dev.gw.host}')
    log(f'Wi-Fi networks: {", ".join(n[0] for n in NETWORKS)} (HomeNet-2G password: calcchat)')
    try:
        serve(dev, master, master)
    except KeyboardInterrupt:
        pass
    finally:
        try:
            os.unlink(LINK_PATH)
        except FileNotFoundError:
            pass


if __name__ == '__main__':
    main()
