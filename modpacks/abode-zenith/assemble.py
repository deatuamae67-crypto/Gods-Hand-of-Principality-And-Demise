"""Reassemble the exact chart from Git transport parts, never from note counts."""
from pathlib import Path
import hashlib

root = Path(__file__).resolve().parent
chart = root / 'data/abode-of-the-dead/abode-of-the-dead-every-note-zenith.ghx'
data = b''.join((root / 'parts' / f'zenith.part{i:02d}').read_bytes() for i in range(13))
if hashlib.sha256(data).hexdigest() != 'a94aef86b9e1e3fad04676422af3abd1ea2457558d37e7aad24c465b27215f1d':
    raise ValueError('GHX6ABS1 archive digest mismatch')
chart.parent.mkdir(parents=True, exist_ok=True)
chart.write_bytes(data)
print(chart)
