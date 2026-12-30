"""Reassemble the exact chart from Git transport parts, never from note counts."""
from pathlib import Path
import hashlib

root = Path(__file__).resolve().parent
chart = root / 'data/abode-of-the-dead/abode-of-the-dead-every-note-absolute.ghx'
data = b''.join((root / 'parts' / f'absolute.part{i:02d}').read_bytes() for i in range(11))
if hashlib.sha256(data).hexdigest() != '70eaea88e36aa67932adab1985f0cf9823001616b3bedfcef535d3454b303c6f':
    raise ValueError('GHX6ABS1 archive digest mismatch')
chart.parent.mkdir(parents=True, exist_ok=True)
chart.write_bytes(data)
print(chart)
