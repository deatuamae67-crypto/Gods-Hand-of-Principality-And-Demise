"""Rebuild the original chart without expanding its nested note data."""
import base64
import hashlib
import lzma
from pathlib import Path

root = Path(__file__).resolve().parent
source = base64.b64decode(b''.join((root / 'chart.xz.b64').read_bytes().split()), validate=True)
decoder = lzma.LZMADecompressor(memlimit=32 << 20)
chart = decoder.decompress(source, max_length=9774802)
if not decoder.eof or decoder.unused_data or hashlib.sha256(chart).hexdigest() != 'a61203ac9dd3d0b524938c2138cdc5aa3aaab5631cfb6b91fb574053e67f2a63':
    raise ValueError('Invalid Abode Layered chart source')
target = root / 'data/abode-of-the-dead/abode-of-the-dead-layered.ghx'
target.parent.mkdir(parents=True, exist_ok=True)
target.write_bytes(chart)
