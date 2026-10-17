"""Synthetic ELF regression checks: no serial, network or real board access."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from check_inflater_link import verify_elf


def elf(*, name='chengge_tinfl_decompress', machine=94, index=1, value=0x42000000,
        size=4, info=0x12, flags=6):
    strings = b'\0' + name.encode() + b'\0'
    text = b'\0' * 8
    symbol = struct.pack('<IIIBBH', 1, value, size, info, 0, index)
    shoff = 52 + len(text) + len(strings) + len(symbol)
    header = struct.pack('<16sHHIIIIIHHHHHH', b'\x7fELF\x01\x01\x01' + b'\0'*9,
                         2, machine, 1, 0, 0, shoff, 0, 52, 0, 0, 40, 4, 0)
    sections = [(0,)*10, (0,1,flags,0x42000000,52,len(text),0,0,4,0),
                (0,3,0,0,60,len(strings),0,0,1,0),
                (0,2,0,0,60+len(strings),len(symbol),2,0,4,16)]
    return header + text + strings + symbol + b''.join(struct.pack('<10I',*s) for s in sections)


class InflaterLinkTests(unittest.TestCase):
    def check(self, data):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'firmware.elf'
            path.write_bytes(data)
            return verify_elf(path)

    def test_private_code_accepted(self):
        self.assertEqual(self.check(elf())['address'], '0x42000000')

    def test_rom_and_bad_layout_rejected(self):
        cases = [dict(name='tinfl_decompress'), dict(index=0xfff1, value=0x40000828),
                 dict(index=0),dict(size=0),dict(info=0x11),dict(flags=2),
                 dict(value=0x40000828),dict(size=9),dict(machine=3)]
        for case in cases:
            with self.subTest(case=case), self.assertRaises(ValueError):
                self.check(elf(**case))

    def test_truncated_elf_rejected(self):
        for data in [b'', b'\x7fELF\x01\x01', elf()[:-1]]:
            with self.subTest(length=len(data)), self.assertRaises(ValueError):
                self.check(data)


if __name__ == '__main__':
    unittest.main()
