#!/usr/bin/env python3
"""Generate a 16x16 monochrome display resource from OFL Noto CJK (Pillow 11+).
Input OTF stays outside project. Font bitmap embeds no private or runtime data.
Source: https://github.com/notofonts/noto-cjk, Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf
"""
import argparse
import hashlib
import json
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, __version__
p = argparse.ArgumentParser()
p.add_argument('font', type=Path)
a = p.parse_args()
root = Path(__file__).resolve().parent.parent
ranges = [(0x20, 0x7e), (0x25a1, 0x25a1), (0x3000, 0x303f), (0x4e00, 0x9fff), (0xff00, 0xffef)]
font = ImageFont.truetype(str(a.font), 16)
bits = bytearray()
for lo, hi in ranges:
    for code in range(lo, hi+1):
        cell = 8 if code < 128 else 16
        ch = chr(code)
        box = font.getbbox(ch)
        w, h = max(1, box[2]-box[0]), max(1, box[3]-box[1])
        im = Image.new('L', (w, h))
        ImageDraw.Draw(im).text((-box[0], -box[1]), ch, font=font, fill=255)
        if w > cell or h > 16:
            scale = min(cell / w, 16 / h)
            im = im.resize((max(1, round(w*scale)), max(1, round(h*scale))), Image.Resampling.LANCZOS)
        canvas = Image.new('L', (16, 16))
        canvas.paste(im, ((cell-im.width)//2, (16-im.height)//2))
        for y in range(16):
            row = sum(1 << (15-x) for x in range(16) if canvas.getpixel((x, y)) >= 100)
            bits.extend(row.to_bytes(2, 'big'))
(root/'main/font16.bin').write_bytes(bits)
metadata = {'font': 'Noto Sans CJK SC Regular', 'license': 'SIL OFL 1.1',
            'source_url': 'https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf',
            'source_sha256': hashlib.sha256(a.font.read_bytes()).hexdigest(),
            'pillow_version': __version__, 'size':16, 'threshold':100,
            'ranges': ranges, 'glyph_count':len(bits)//32,
            'bitmap_sha256':hashlib.sha256(bits).hexdigest()}
(root/'main/font16.json').write_text(json.dumps(metadata, indent=2)+'\n')
print('Font glyphs:',len(bits)//32, 'bytes:',len(bits))
