from ghx5dedup import Archive, encode, U
import io
import struct
import random
import tempfile
from pathlib import Path

rng = random.Random(42)
with tempfile.TemporaryDirectory() as work:
    path = Path(work)/"test.ghx5d"
    for counts in [[], [1], [256, 256], [65536, 1],
                   [512], [256*11, 3],
                   [rng.randint(1, 900) for _ in range(150)]]:
        total = sum(counts)
        source = io.BytesIO(b"V4IN"+U.pack(total)+U.pack(0)*6+b"".join(
            struct.pack("<QdHfQHB", k, 100.125+i, i%4, 100.25, i, 2, 1)
            for i, k in enumerate(counts))+b"DONE")
        with path.open("wb") as out:
            encode(source, out)
        chart = Archive(path)
        assert chart.count == total
        start = 0
        for i,k in enumerate(counts):
            for j in (0,k//2,k-1,rng.randrange(k)):
                assert chart.at(start+j) == (100.125+i, i%4, 100.25, i, 2, 1)
            start += k
        print(total, path.stat().st_size)
    data = path.read_bytes()
    path.write_bytes(data[:-1]+bytes([data[-1]^1]))
    try:
        Archive(path)
    except ValueError:
        pass
    else:
        raise AssertionError("corruption accepted")

    # A valid digest must not legitimise two references to one leaf.
    import hashlib
    import zlib
    from ghx5dedup import MAGIC, HEAD, PAIR
    page = struct.pack("<dHfQHB", 100.125, 1, 0., 0, 0, 0)*256
    body = (U.pack(512)+U.pack(0)*6+HEAD.pack(0,len(page))+page+
            HEAD.pack(1,16)+PAIR.pack(1,1)+HEAD.pack(255,8)+U.pack(2))
    path.write_bytes(MAGIC+zlib.compress(body)+hashlib.sha256(body).digest())
    try:
        Archive(path)
    except ValueError:
        pass
    else:
        raise AssertionError("repeated page accepted")
