#!/usr/bin/env python3
"""CalcChat calculator simulator: speaks protocol v1 to the ESP32 firmware
exactly like the TI-84 Plus CE app does (master, retries, STREAM polling).

  bench build (protocol on USB):   python3 tools/calcsim.py /dev/cu.usbmodem1101
  calc build via USB-UART adapter: python3 tools/calcsim.py /dev/cu.usbserial-XXXX
                                   (adapter TX->GPIO4, RX->GPIO5, GND->GND, 3.3 V logic)

The calc build also answers frames on its own USB port (shared with the
text console), so the first form works with either build.

Type a message to chat. Commands: /info /wifi /scan /join <n> /saved
/chats /open <id> /new /models /model <label> /ping /quit
/pair (get a code, wait for dashboard approval)   /unpair
/fw (check gateway)  /fwinstall  /flash <firmware.bin> (upload over this link)
/factory (erase everything on the ESP32)
Self-test of the codec (no hardware): python3 tools/calcsim.py --selftest
Uses pyserial if installed, otherwise plain termios (macOS/Linux).
"""
import hashlib
import os
import struct
import sys
import time

SOF, VER = 0xA5, 1
MAX_PAYLOAD = 600
T = dict(HELLO=0x01, PING=0x02, SLEEP=0x03, SYSINFO=0x04, NET_STATUS=0x10, NET_SCAN=0x11,
         FACTORY_RESET=0x05,
         NET_SAVED=0x12, NET_FORGET=0x13, NET_CONNECT=0x15, PAIR=0x16,
         CHAT_LIST=0x20, CHAT_READ=0x21, CHAT_RENAME=0x22, CHAT_DELETE=0x23,
         PROMPT=0x30, STREAM=0x31, CANCEL=0x32, SETTING_GET=0x40, SETTING_SET=0x41,
         FW_STATUS=0x50, FW_BEGIN=0x52, FW_DATA=0x53, FW_END=0x54, FW_ABORT=0x55, ERROR=0xFF)
PAIR_STATES = ['not paired', 'requesting', 'waiting', 'paired', 'failed']
FW_STATES = ['idle', 'checking', 'up to date', 'available', 'downloading', 'ready', 'failed', 'downloaded']
FW_BLOCK = 512
MODEL_HOST = 3
WIFI = ['off', 'not set up', 'connecting', 'connected', 'failed', 'setup mode (retired)']
DONE, ERR, TRUNC, IDLE = 1, 2, 4, 8


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def encode(typ: int, seq: int, payload: bytes = b'') -> bytes:
    assert len(payload) <= MAX_PAYLOAD
    body = bytes([VER, typ, seq]) + struct.pack('<H', len(payload)) + payload
    return bytes([SOF]) + body + struct.pack('<H', crc16(body))


class Parser:
    """Incremental receiver with SOF resync (mirrors shared/frame.c)."""

    def __init__(self):
        self.buf = bytearray()
        self.crc_errors = 0

    def feed(self, b: int):
        if not self.buf and b != SOF:
            return None
        self.buf.append(b)
        while True:
            if len(self.buf) < 2:
                return None
            if self.buf[1] != VER:
                self._resync()
                continue
            if len(self.buf) < 6:
                return None
            n = self.buf[4] | self.buf[5] << 8
            if n > MAX_PAYLOAD:
                self._resync()
                continue
            if len(self.buf) < 8 + n:
                return None
            if crc16(bytes(self.buf[1:6 + n])) == (self.buf[6 + n] | self.buf[7 + n] << 8):
                f = (self.buf[2], self.buf[3], bytes(self.buf[6:6 + n]))
                self.buf.clear()
                return f
            self.crc_errors += 1
            self._resync()

    def _resync(self):
        i = self.buf.find(SOF, 1)
        self.buf = bytearray() if i < 0 else self.buf[i:]


def lstr(s: str) -> bytes:
    b = s.encode('ascii', 'replace')[:255]
    return bytes([len(b)]) + b


class RemoteError(Exception):
    def __init__(self, code, msg):
        super().__init__(f'ESP32 error {code}: {msg}')
        self.code = code


class _PosixSerial:
    """Tiny pyserial stand-in (raw termios), used when pyserial is missing."""

    def __init__(self, port):
        import termios
        import tty
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(self.fd)
        a = termios.tcgetattr(self.fd)
        a[4] = a[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, a)

    def write(self, b):
        view = memoryview(b)
        while view:
            try:
                n = os.write(self.fd, view)
                view = view[n:]
            except BlockingIOError:
                time.sleep(0.001)

    def read(self, n):
        import select
        r, _, _ = select.select([self.fd], [], [], 0.002)
        if not r:
            return b''
        try:
            return os.read(self.fd, n)
        except BlockingIOError:
            return b''

    def reset_input_buffer(self):
        import termios
        termios.tcflush(self.fd, termios.TCIFLUSH)


class Link:
    def __init__(self, port):
        try:
            import serial  # pyserial
            self.ser = serial.Serial(port, 115200, timeout=0)
        except ImportError:
            self.ser = _PosixSerial(port)
        self.seq = 0
        self.stats = dict(requests=0, retries=0, timeouts=0)

    def request(self, typ, payload=b'', timeout=0.4, retries=3):
        self.seq = (self.seq + 1) & 0xFF
        frame = encode(typ, self.seq, payload)
        self.stats['requests'] += 1
        for attempt in range(retries):
            if attempt:
                self.stats['retries'] += 1
            self.ser.reset_input_buffer()
            self.ser.write(frame)
            p = Parser()
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                data = self.ser.read(256)
                for b in data:
                    f = p.feed(b)
                    if f and f[1] == self.seq:
                        rtype, _, pl = f
                        if rtype == T['ERROR']:
                            raise RemoteError(pl[0] if pl else 0, pl[1:].decode('ascii', 'replace'))
                        if rtype != (typ | 0x80):
                            raise RuntimeError(f'unexpected reply type 0x{rtype:02x}')
                        return pl
                if not data:
                    time.sleep(0.002)
        self.stats['timeouts'] += 1
        raise TimeoutError('ESP32 not responding')

    def hello(self):
        last = None
        for _ in range(3):   # covers wake from deep sleep
            try:
                pl = self.request(T['HELLO'], bytes([1, MODEL_HOST]) + b'calcsim\0')
                proto, ma, mi, pa = pl[0], pl[1], pl[2], pl[3]
                caps = struct.unpack_from('<H', pl, 4)[0]
                return f'protocol v{proto}, firmware {ma}.{mi}.{pa}, caps 0x{caps:04x}, wifi {WIFI[pl[6]]}'
            except TimeoutError as e:
                last = e
        raise last


def cstrs(pl: bytes, start: int, count: int):
    out, i = [], start
    for _ in range(count):
        j = pl.index(0, i)
        out.append(pl[i:j].decode('ascii', 'replace'))
        i = j + 1
    return out


def pair_status(pl):
    code, name, msg = cstrs(pl, 1, 3)
    return PAIR_STATES[pl[0]], code, name, msg


def fw_status(pl):
    cur, avail, msg = cstrs(pl, 2, 3)
    return FW_STATES[pl[0]], pl[1], cur, avail, msg


def flash(link: Link, path: str):
    image = open(path, 'rb').read()
    digest = hashlib.sha256(image).digest()
    print(f'  {len(image)} bytes, sha256 {digest.hex()[:16]}...')
    link.request(T['FW_BEGIN'], struct.pack('<I', len(image)) + digest, timeout=3)
    t0, off = time.monotonic(), 0
    try:
        while off < len(image):
            block = image[off:off + FW_BLOCK]
            pl = link.request(T['FW_DATA'], struct.pack('<I', off) + block, timeout=1)
            off = struct.unpack_from('<I', pl)[0]
            if off // FW_BLOCK % 64 == 0:
                print(f'\r  {off * 100 // len(image):3d}%', end='', flush=True)
    except BaseException:
        try:
            link.request(T['FW_ABORT'])
        except Exception:
            pass
        raise
    link.request(T['FW_END'], timeout=5)
    print(f'\r  100% in {time.monotonic() - t0:.0f} s; verified, ESP32 is rebooting')


def stream_reply(link: Link):
    off, t0, first = 0, time.monotonic(), None
    while True:
        try:
            pl = link.request(T['STREAM'], struct.pack('<H', off))
        except KeyboardInterrupt:
            link.request(T['CANCEL'])
            print('\n[stopped]')
            return
        flags, roff = pl[0], struct.unpack_from('<H', pl, 1)[0]
        data = pl[3:]
        if roff == off and data:
            text = data.decode('ascii', 'replace')
            if flags & ERR:
                print(f'\n[error] {text}', end='')
            else:
                if first is None:
                    first = time.monotonic() - t0
                print(text, end='', flush=True)
            off += len(data)
        if flags & (DONE | IDLE) and len(data) < 128:
            break
        if len(data) < 128:
            time.sleep(0.15)   # same 150 ms poll interval as the CE app
    took = time.monotonic() - t0
    trunc = ' (truncated)' if flags & TRUNC else ''
    print(f"\n  [{off} chars, first text {first * 1000:.0f} ms, {took:.1f} s{trunc}]" if first else '')


def repl(port):
    link = Link(port)
    print(f'calcsim on {port}')
    print(' ', link.hello())
    chat_id = 0
    scan = []
    while True:
        try:
            line = input(f'chat {chat_id or "new"}> ').strip()
        except (EOFError, KeyboardInterrupt):
            break
        if not line:
            continue
        try:
            if line == '/quit':
                break
            elif line == '/ping':
                t = time.monotonic()
                pl = link.request(T['PING'])
                print(f'  pong in {(time.monotonic() - t) * 1000:.0f} ms, wifi {WIFI[pl[0]]}, busy {pl[1]}')
            elif line == '/info':
                print(link.request(T['SYSINFO']).decode('ascii', 'replace').replace('\t', ': '))
            elif line == '/wifi':
                pl = link.request(T['NET_STATUS'])
                ssid, ip = cstrs(pl, 2, 2)
                print(f'  {WIFI[pl[0]]} {ssid} {struct.unpack("b", pl[1:2])[0]} dBm {ip}')
            elif line == '/scan':
                pl = link.request(T['NET_SCAN'], b'\1')
                while pl[0] == 1:
                    time.sleep(0.4)
                    pl = link.request(T['NET_SCAN'], b'\0')
                scan, i = [], 2
                for k in range(pl[1]):
                    rssi, sec, n = struct.unpack('bBB', pl[i:i + 3])
                    ssid = pl[i + 3:i + 3 + n].decode('ascii', 'replace')
                    i += 3 + n
                    scan.append(ssid)
                    print(f'  {k}: {rssi:4d} dBm {"WPA " if sec else "open"} {ssid}')
            elif line.startswith('/join '):
                ssid = scan[int(line.split()[1])]
                import getpass
                pw = getpass.getpass(f'password for {ssid}: ')
                link.request(T['NET_CONNECT'], lstr(ssid) + lstr(pw))
                print('  connecting (check /wifi)')
            elif line == '/saved':
                pl = link.request(T['NET_SAVED'])
                i = 1
                for _ in range(pl[0]):
                    idx, n = pl[i], pl[i + 2]
                    print(f'  {idx}: {pl[i + 3:i + 3 + n].decode()}')
                    i += 3 + n
            elif line == '/pair':
                st = pair_status(link.request(T['PAIR'], b'\1'))
                shown = ''
                while st[0] in ('requesting', 'waiting'):
                    if st[1] and st[1] != shown:
                        shown = st[1]
                        print(f'  code {shown}: approve it on the dashboard (Ctrl+C stops)')
                    time.sleep(1)
                    st = pair_status(link.request(T['PAIR'], b'\0'))
                print(f'  {st[0]}: {st[3]} {st[2]}')
            elif line == '/unpair':
                print('  ', pair_status(link.request(T['PAIR'], b'\3'))[3])
            elif line in ('/fw', '/fwinstall'):
                st = fw_status(link.request(T['FW_STATUS'], b'\1' if line == '/fw' else b'\2'))
                while st[0] in ('checking', 'downloading'):
                    time.sleep(1)
                    st = fw_status(link.request(T['FW_STATUS'], b'\0'))
                    if st[0] == 'downloading':
                        print(f'\r  {st[1]:3d}%', end='', flush=True)
                print(f'\n  {st[0]}: running {st[2]}, latest {st[3] or "-"}. {st[4]}')
            elif line.startswith('/flash '):
                flash(link, line[7:].strip())
            elif line == '/factory':
                if input('  erase ALL settings, Wi-Fi, pairing and chats? type ERASE: ') == 'ERASE':
                    link.request(T['FACTORY_RESET'], b'ERASE')
                    print('  erasing; the ESP32 reboots')
            elif line == '/chats':
                pl = link.request(T['CHAT_LIST'], b'\0')
                i = 3
                for _ in range(pl[2]):
                    cid, n = struct.unpack_from('<HB', pl, i)
                    print(f'  {cid}: {pl[i + 3:i + 3 + n].decode()}')
                    i += 3 + n
                print(f'  ({pl[0]} total)')
            elif line.startswith('/open '):
                chat_id = int(line.split()[1])
                off, data = 0, b''
                while True:
                    pl = link.request(T['CHAT_READ'], struct.pack('<HH', chat_id, off))
                    total = struct.unpack_from('<H', pl)[0]
                    data += pl[4:]
                    off += len(pl) - 4
                    if off >= total or len(pl) == 4:
                        break
                for part in data.replace(b'\x02', b'\x00\x02').replace(b'\x01', b'\x00\x01').split(b'\x00'):
                    if part:
                        who = 'you' if part[0] == 1 else 'ai '
                        print(f'  {who}: {part[1:].decode("ascii", "replace")}')
            elif line == '/new':
                chat_id = 0
            elif line == '/models':
                pl = link.request(T['SETTING_GET'], bytes([2]))
                cur = link.request(T['SETTING_GET'], bytes([1]))[1:].decode()
                for m in pl[1:].decode().split('\n'):
                    print(f'  {"*" if m == cur else " "} {m}')
            elif line.startswith('/model '):
                pl = link.request(T['SETTING_SET'], bytes([1]) + line[7:].encode())
                print('  model ->', pl[1:].decode())
            elif line.startswith('/'):
                print(__doc__)
            else:
                text = line.encode('ascii', 'replace')[:512]
                pl = link.request(T['PROMPT'], struct.pack('<H', chat_id) + text)
                chat_id = struct.unpack_from('<H', pl)[0]
                stream_reply(link)
        except (RemoteError, TimeoutError, RuntimeError, ValueError, IndexError, OSError) as e:
            print(f'  {e}')
    try:
        link.request(T['SLEEP'])
    except Exception:
        pass
    print('  stats:', link.stats)


def selftest():
    assert crc16(b'123456789') == 0x29B1, 'CRC-16/CCITT-FALSE check value'
    f = encode(T['PING'], 7, b'hello')
    p = Parser()
    junk = bytes([0x00, 0xA5, 0x09, 0xA5, 0x01, 0xFF, 0xFF, 0x13])
    got = [r for b in junk + f if (r := p.feed(b))]
    assert got == [(T['PING'], 7, b'hello')], got
    bad = bytearray(f)
    bad[7] ^= 0x40
    p = Parser()
    assert not [r for b in bytes(bad) + f if (r := p.feed(b))][1:] and p.crc_errors == 1
    print('calcsim codec self-test OK')
    print('frame:', f.hex())


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--selftest':
        selftest()
    elif len(sys.argv) == 2:
        repl(sys.argv[1])
    else:
        print(__doc__)
        sys.exit(1)
