#!/usr/bin/env python3
"""Run CALCHAT for the TI-84 Plus Silver Edition in TilEm (se-headless),
wired through the emulated 2.5 mm link port to the virtual ESP32.

    python3 tools/emu/se_emu.py --rom ~/Downloads/ti84se.rom [--gateway URL]

Builds a ROM copy with calculator-se/bin/CALCHAT.8xk installed, starts a
factory-new virtual ESP32 (on 0.2.0, so the GitHub release is an update),
and screenshots every step to tools/emu/shots/se-*.png.
"""
import argparse
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ce_emu import PORT, ROOT, SHOTS, Emu, admin  # noqa: E402
from ce_emu import type_text as _type  # noqa: E402


def type_text(emu, text):
    _type(emu, text, gap=350)          # human speed: the SE redraws at 6 MHz

SE_HEADLESS = os.path.expanduser('~/CE-UART/tilem/se-headless')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom', required=True)
    ap.add_argument('--gateway')
    ap.add_argument('--probe', action='store_true', help='only boot and launch, many screenshots')
    a = ap.parse_args()
    os.makedirs(SHOTS, exist_ok=True)
    gw = a.gateway or open(os.path.join(ROOT, 'backend/.gateway-url')).read().strip().split('=', 1)[-1]

    rom = os.path.join(SHOTS, 'se-calchat.rom')
    subprocess.run([sys.executable, os.path.join(os.path.dirname(__file__), 'se_rom_app.py'), a.rom,
                    os.path.join(ROOT, 'calculator-se/bin/CALCHAT.8xk'), rom], check=True)
    log = os.path.join(SHOTS, 'se-vesp32.log')
    vesp = subprocess.Popen([sys.executable, os.path.join(ROOT, 'firmware/tools/vesp32.py'), '--reset',
                             '--gateway', gw, '--fw', '0.2.0', '--check-after', '15'],
                            stdout=open(log, 'w'), stderr=subprocess.STDOUT)
    for _ in range(50):
        if os.path.exists(PORT):
            break
        time.sleep(0.1)
    time.sleep(0.5)

    emu = Emu(rom, binary=SE_HEADLESS, ready='TILEM_HEADLESS_READY', port_env='CALCCHAT_LINK_PORT', prefix='se')
    try:
        emu.run(4000, realtime=False)
        emu.key('on', 300)
        emu.run(1500, realtime=False)
        emu.key('clear', 200)
        emu.key('apps', 600)
        emu.shot('00-apps', 'APPS menu with CALCHAT')
        emu.key('2', 300)                              # CALCHAT
        emu.run(1500)
        emu.shot('01-splash', 'splash')
        emu.run(3000)
        emu.shot('02-welcome', 'first-run setup: welcome')
        if a.probe:
            return
        emu.key('enter', 1500)
        emu.run(2500)
        emu.shot('03-wifi-list', 'setup 1/2: networks')
        emu.key('enter', 800)                          # HomeNet-2G
        emu.shot('04-wifi-password', 'password')
        type_text(emu, 'calcchat')
        emu.shot('04b-password-typed', 'password typed (masked)')
        emu.key('graph', 500)
        emu.run(6000)
        emu.shot('05-name', 'setup 2/2: name')
        for _ in range(6):
            emu.key('del', 300)                        # clear "My SE"
        emu.key('alpha', 300)
        type_text(emu, 'emu')
        emu.key('alpha', 300)
        emu.key('alpha', 300)
        type_text(emu, ' se')
        emu.shot('06-name-typed', 'name typed')
        emu.key('graph', 500)
        emu.run(4000)
        emu.shot('07-done', 'set up')
        emu.key('enter', 800)
        emu.shot('08-menu', 'main menu')
        emu.key('1', 800)
        emu.key('enter', 600)                          # start typing
        type_text(emu, 'what is seven times six')
        emu.key('neg', 350)
        emu.shot('09-typing', 'typing a question')
        emu.key('enter', 300)
        emu.run(8000)
        emu.shot('10-reply', 'reply')
        emu.key('yequ', 800)
        for _ in range(40):
            emu.run(1000)
            if 'auto update check' in open(log).read():
                break
        emu.run(3000)
        emu.shot('11-update-box', 'update box over the menu')
        emu.key('enter', 1500)                         # Install
        emu.run(1500)
        emu.shot('12-downloading', 'downloading')
        emu.run(12000)
        emu.shot('13-updated', 'updated')
        emu.key('enter', 800)
        emu.shot('14-menu-after', 'menu after the update')
        emu.key('5', 1500)
        emu.shot('15-info', 'system info')
    finally:
        emu.quit()
        vesp.terminate()
        try:
            for d in admin(gw, '/v1/admin/overview')['devices']:
                if d['name'] == 'EMU se':
                    admin(gw, f"/v1/admin/devices/{d['id']}/delete", 'POST', {})
                    print('removed the EMU se calculator from the gateway')
        except Exception as e:  # noqa: BLE001
            print('cleanup failed:', e)
    print('done; screenshots in', SHOTS)


if __name__ == '__main__':
    main()
