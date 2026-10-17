"""Reject an ESP32 firmware that links the ROM inflater instead of our ABI."""
from pathlib import Path
import struct
import sys


def verify_elf(path):
    data = Path(path).read_bytes()
    if len(data) < 52 or data[:6] != b'\x7fELF\x01\x01':
        raise ValueError('Expected a little-endian ELF32 firmware')
    header = struct.unpack_from('<16sHHIIIIIHHHHHH', data)
    if header[2] != 94:  # EM_XTENSA
        raise ValueError('Expected Xtensa firmware')
    offset, entry_size, count = header[6], header[11], header[12]
    if entry_size != 40 or not count or offset + count * entry_size > len(data):
        raise ValueError('Invalid ELF section table')
    sections = [struct.unpack_from('<IIIIIIIIII', data, offset + i * entry_size) for i in range(count)]
    for section in sections:
        if section[1] != 2:  # SHT_SYMTAB
            continue
        if section[6] >= len(sections) or section[9] != 16 or section[5] % 16 or section[4] + section[5] > len(data):
            raise ValueError('Invalid ELF symbol table')
        strings = sections[section[6]]
        if strings[4] + strings[5] > len(data):
            raise ValueError('Invalid ELF string table')
        names = data[strings[4]:strings[4] + strings[5]]
        for pos in range(section[4], section[4] + section[5], section[9]):
            name, value, size, info, _, index = struct.unpack_from('<IIIBBH', data, pos)
            end = names.find(b'\0', name)
            if name >= len(names) or end < 0:
                raise ValueError('Invalid ELF symbol name')
            if names[name:end] != b'chengge_tinfl_decompress':
                continue
            if info & 15 != 2 or index == 0 or index >= len(sections) or not size:
                raise ValueError('Project inflater must be a defined code function, not ROM/absolute')
            code = sections[index]
            if code[1] != 1 or not code[2] & 4 or not code[3] <= value or value + size > code[3] + code[5] or code[4] + code[5] > len(data):
                raise ValueError('Inflater is not inside a linked executable section')
            return {'symbol': 'chengge_tinfl_decompress', 'address': hex(value), 'size_bytes': size}
    raise ValueError('Missing project-private inflater implementation')


if __name__ == '__main__':
    print('PASS inflater link:', verify_elf(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / 'build/chengge_esp32_live.elf'))
