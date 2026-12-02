#!/usr/bin/env python3
"""Put a Flash app (.8xk) into a copy of a TI-84 Plus SE ROM image, the way
sending it would: its pages go into the first free app slot (apps grow down
from page 0x69), replacing an app of the same name.

    python3 tools/emu/se_rom_app.py ti84se.rom calculator-se/bin/CALCHAT.8xk out.rom
"""
import sys

PAGE = 0x4000
FIRST_APP_PAGE = 0x69


def app_pages(path):
    data = open(path, 'rb').read()
    if not data.startswith(b'**TIFL**'):
        raise SystemExit('not a .8xk file')
    pages, page = {}, 0
    for line in data[78:].decode('ascii', 'replace').splitlines():
        line = line.strip()
        if not line.startswith(':'):
            continue
        rec = bytes.fromhex(line[1:])
        n, addr, typ, body = rec[0], rec[1] << 8 | rec[2], rec[3], rec[4:4 + rec[0]]
        if typ == 0x02:                       # page select
            page = body[0] << 8 | body[1]
        elif typ == 0x00:
            buf = pages.setdefault(page, bytearray(b'\xff' * PAGE))
            off = addr - 0x4000
            buf[off:off + n] = body
        elif typ == 0x01:
            break
    return [pages[k] for k in sorted(pages)]


def app_name(page):
    i = page.find(b'\x80\x48')                # name field
    return bytes(page[i + 2:i + 10]).rstrip(b' \0') if 0 <= i < 128 else b''


def main():
    rom = bytearray(open(sys.argv[1], 'rb').read())
    new = app_pages(sys.argv[2])
    name = app_name(new[0])
    p = FIRST_APP_PAGE
    while p > 8:
        head = rom[p * PAGE:p * PAGE + 2]
        if head != b'\x80\x0f':
            break                              # first free slot
        if app_name(rom[p * PAGE:(p + 1) * PAGE]) == name:
            break                              # same app: replace it
        n = rom[p * PAGE + 0x1C] if rom[p * PAGE + 0x1B] == 0x81 else 1
        p -= max(1, n)
    for i, pg in enumerate(new):
        rom[(p - i) * PAGE:(p - i + 1) * PAGE] = pg
    open(sys.argv[3], 'wb').write(rom)
    print(f'{name.decode()}: {len(new)} page(s) at page 0x{p:02x}')


if __name__ == '__main__':
    main()
