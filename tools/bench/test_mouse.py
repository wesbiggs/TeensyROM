# SPDX-License-Identifier: MIT
"""mouse.py's framing against a fake link: the bytes it sends, in order, and how
it reads the board's replies. No hardware."""
import unittest

import mouse
from protocol import ACK, FAIL, MOUSE_INPUT, to_board


def le(value):
    return bytes((value & 0xff, value >> 8))


class FakeLink:
    def __init__(self, replies):
        self.sent, self.replies = [], bytearray(replies)

    def wr(self, data):
        self.sent.append(bytes(data))

    def rd(self, n, timeout):
        got = bytes(self.replies[:n])
        del self.replies[:n]
        return got


class Framing(unittest.TestCase):
    def test_the_input_goes_only_after_the_first_ack(self):
        link = FakeLink(le(ACK) + le(ACK))
        mouse.MouseInput(link).send(mouse.ABSOLUTE | mouse.CONTACT, 0x05, 0x1234, 0xFFFF, -2)
        self.assertEqual(link.sent, [to_board(MOUSE_INPUT), bytes([0x03, 0x05, 0x12, 0x34, 0xFF, 0xFF, 0xFE])])

    def test_relative_moves_are_signed_and_split_past_16_bits(self):
        link = FakeLink((le(ACK) * 2) * 2)
        mouse.MouseInput(link).move(40000, -3)
        self.assertEqual(link.sent[1], bytes([0, 0, 0x7F, 0xFF, 0xFF, 0xFD, 0]))
        self.assertEqual(link.sent[3], bytes([0, 0, 0x1C, 0x41, 0, 0, 0]))

    def test_a_refusal_carries_the_boards_line(self):
        link = FakeLink(le(ACK) + le(FAIL) + b'No USB mouse under this Special IO\r\n')
        with self.assertRaisesRegex(mouse.Refused, 'No USB mouse under this Special IO'):
            mouse.MouseInput(link).send()

    def test_firmware_without_the_command_gets_no_input(self):
        link = FakeLink(b'Unk cmd: 0x64f7\n')
        with self.assertRaisesRegex(mouse.Refused, 'without the command'):
            mouse.MouseInput(link).send(x=0x65)
        self.assertEqual(link.sent, [to_board(MOUSE_INPUT)])

    def test_the_boards_own_lines_are_read_past(self):
        link = FakeLink(b'Loading IO handler: USB Mouse In\r\n' + le(ACK) + b'GeoRAM Size: 512K bytes\n' + le(ACK))
        mouse.MouseInput(link).send(0, 0, 1, 1)
        self.assertEqual(len(link.sent), 2)

    def test_out_of_range_values_are_refused_before_anything_is_sent(self):
        link = FakeLink(b'')
        with self.assertRaises(ValueError):
            mouse.MouseInput(link).send(mouse.ABSOLUTE, 0, 70000, 0)
        self.assertEqual(link.sent, [])


if __name__ == '__main__':
    unittest.main()
