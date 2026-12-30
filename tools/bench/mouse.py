#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A virtual mouse or touch surface for the C64, over USB serial or TCP.

    mouse.py [--tcp HOST] move DX DY        move by DX, DY USB mouse counts
    mouse.py [--tcp HOST] click [left|right|middle]
    mouse.py [--tcp HOST] wheel NOTCHES
    mouse.py [--tcp HOST] circle [RADIUS]   a lap of a circle, to see it work
    mouse.py [--tcp HOST] drag X Y X Y ...  a touch held through absolute points, 0-65535 each way
    mouse.py [--tcp HOST] stdin             one command a line, for a bridge program to pipe in

The input lands in the TR USB mouse's registers at $DF30 (docs/TR_USB_Mouse.md),
added to a USB mouse's if one is plugged in, so software with a TeensyROM mouse
driver sees it: GEOS, Minesweeper, the TR menu's USB Mouse Test. The board refuses
it unless the Special IO running carries those registers, except that on a TR+ a
touch (drag, abs) is a USB touch screen's report under any Special IO: it holds
the USB Light Pen down, taps the TR menu, and a swipe up from the bottom edge
resets to the menu (docs/ControlComms.md, Mouse Input).

stdin lines, for a program that reads a Bluetooth mouse or an iPad's touches:
    rel DX DY [BUTTONS [WHEEL]]     a mouse's movement, buttons as a bit mask (1 left, 2 right, 4 middle)
    abs X Y CONTACT [BUTTONS [WHEEL]]   a touch point; CONTACT 1 while a finger is down
Each line is one MouseInput command; the reply is printed when it is a refusal.

Without --tcp it uses the USB serial port, as the other bench scripts do; --tcp
needs the TR's TCP listener on, and connects to port 2112.
"""
import argparse
import math
import socket
import struct
import sys
import time

from protocol import ACK, FAIL, MOUSE_INPUT, from_board, to_board

TCP_PORT = 2112
ABSOLUTE, CONTACT = 0x01, 0x02
BUTTONS = {'left': 0x01, 'right': 0x02, 'middle': 0x04}
REL_LIMIT = 32767          # X and Y are 16-bit signed in a relative command
REPLY_TIMEOUT = 2


def payload(flags, buttons, x, y, wheel):
    """The seven input bytes, most significant first."""
    if flags & ABSOLUTE:
        if not (0 <= x <= 0xffff and 0 <= y <= 0xffff):
            raise ValueError('absolute X and Y run 0 to 65535')
    elif not (-REL_LIMIT - 1 <= x <= REL_LIMIT and -REL_LIMIT - 1 <= y <= REL_LIMIT):
        raise ValueError('relative X and Y run -32768 to 32767')
    if not -128 <= wheel <= 127:
        raise ValueError('the wheel runs -128 to 127')
    return struct.pack('>BBHHb', flags, buttons, x & 0xffff, y & 0xffff, wheel)


class TcpLink:
    """The two calls MouseInput needs, over the TR's TCP listener."""
    def __init__(self, host, timeout=5):
        self.sock = socket.create_connection((host, TCP_PORT), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def wr(self, data):
        self.sock.sendall(data)

    def rd(self, n, timeout=REPLY_TIMEOUT):
        self.sock.settimeout(timeout)
        buf = b''
        try:
            while len(buf) < n:
                chunk = self.sock.recv(n - len(buf))
                if not chunk:
                    break
                buf += chunk
        except socket.timeout:
            pass
        return buf

    def close(self):
        self.sock.close()


class Refused(Exception):
    pass


class MouseInput:
    """Sends MouseInput commands. `link` has wr(bytes) and rd(n, timeout), as
    trlink.Link and TcpLink do."""
    def __init__(self, link):
        self.link = link

    def _reply(self, what):
        """The board also prints lines of its own over the same link (a handler starting,
        a file loading), so a reply is the first ACK or FAIL in what arrives, past any
        text: neither token's bytes are printable."""
        prev, text = None, b''
        end = time.time() + REPLY_TIMEOUT
        while time.time() < end:
            byte = self.link.rd(1, max(0.01, end - time.time()))
            if not byte:
                break
            if prev is not None:
                value = from_board(prev + byte)
                if value == ACK:
                    return
                if value == FAIL:
                    raise Refused(f'{what}: {self._line()}')
            prev, text = byte, text + byte
            if byte == b'\n' and b'Unk cmd' in text:
                break
        if b'Unk cmd' in text:
            raise Refused(f'{what}: {text.decode("latin1").strip()}; firmware without the command')
        raise Refused(f'{what}: no reply')

    def _line(self):
        text = b''
        while not text.endswith(b'\n'):
            byte = self.link.rd(1, 1)
            if not byte:
                break
            text += byte
        return text.decode('latin1').strip()

    def send(self, flags=0, buttons=0, x=0, y=0, wheel=0):
        data = payload(flags, buttons, x, y, wheel)
        self.link.wr(to_board(MOUSE_INPUT))
        # nothing more goes until this, so firmware that does not know the token never reads the input as commands
        self._reply('mouse input')
        self.link.wr(data)
        self._reply('mouse input')

    def move(self, dx, dy, buttons=0, wheel=0):
        """Relative, in USB mouse counts; a move too big for one command goes as several."""
        while True:
            sx = max(-REL_LIMIT, min(REL_LIMIT, dx))
            sy = max(-REL_LIMIT, min(REL_LIMIT, dy))
            self.send(0, buttons, sx, sy, wheel)
            dx, dy, wheel = dx - sx, dy - sy, 0
            if not dx and not dy:
                return

    def touch(self, x, y, contact, buttons=0, wheel=0):
        self.send(ABSOLUTE | (CONTACT if contact else 0), buttons, x, y, wheel)


def run_stdin(mouse):
    for line in sys.stdin:
        words = line.split()
        if not words:
            continue
        try:
            nums = [int(w, 0) for w in words[1:]]
            if words[0] == 'rel' and 2 <= len(nums) <= 4:
                mouse.move(*nums[:2], *nums[2:])
            elif words[0] == 'abs' and 3 <= len(nums) <= 5:
                mouse.touch(nums[0], nums[1], nums[2], *nums[3:])
            else:
                print(f'not a command: {line.strip()}', file=sys.stderr)
        except (ValueError, Refused) as err:
            print(err, file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--tcp', metavar='HOST', help="the TR's IP address, for its TCP listener")
    parser.add_argument('action', choices=['move', 'click', 'wheel', 'circle', 'drag', 'stdin'])
    parser.add_argument('args', nargs='*')
    opts = parser.parse_args()

    if opts.tcp:
        link = TcpLink(opts.tcp)
    else:
        from trlink import Link
        link = Link()
        link.drain(0.3)
    mouse = MouseInput(link)
    try:
        a = opts.args
        if opts.action == 'move':
            mouse.move(int(a[0]), int(a[1]))
        elif opts.action == 'click':
            button = BUTTONS[a[0] if a else 'left']
            mouse.send(buttons=button)
            time.sleep(0.1)    # a driver reads the buttons once a frame: hold the press for a few
            mouse.send(buttons=0)
        elif opts.action == 'wheel':
            mouse.send(wheel=int(a[0]))
        elif opts.action == 'circle':
            radius = int(a[0]) if a else 200
            last = (radius, 0)
            for step in range(1, 61):
                angle = 2 * math.pi * step / 60
                at = (round(radius * math.cos(angle)), round(radius * math.sin(angle)))
                mouse.move(at[0] - last[0], at[1] - last[1])
                last = at
                time.sleep(1 / 60)
        elif opts.action == 'drag':
            points = [int(v) for v in a]
            if len(points) < 2 or len(points) % 2:
                raise SystemExit('drag takes X Y pairs')
            for i in range(0, len(points), 2):
                mouse.touch(points[i], points[i + 1], True)
                time.sleep(1 / 60)
            mouse.touch(points[-2], points[-1], False)
        else:
            run_stdin(mouse)
    except Refused as err:
        raise SystemExit(str(err))
    finally:
        link.close()


if __name__ == '__main__':
    main()
