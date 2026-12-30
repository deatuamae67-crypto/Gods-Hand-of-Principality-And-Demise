from ghx5stream import CELL, U, WIDTH, FAN, write, verify, at
from io import BytesIO
from pathlib import Path
import tempfile
import struct
import time


def cell(n, t, lane, section):
    return struct.pack("<QdHfQHB", n, t, lane, 100.25, section, 2, 1)


def source(n):
    return BytesIO(b"V4IN"+U.pack(n)+U.pack(2)+b"{}"+U.pack(0)*5+
                   cell(n-1, 100.125, 3, 0)+cell(1, 100.25, 2, 2)+b"DONE")


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)/"test.ghx5s"
    n = WIDTH*FAN+3
    start = time.monotonic()
    with path.open("wb") as f:
        write(source(n), f)
    assert verify(path) == (n, n)
    print(n, "records", path.stat().st_size, "bytes", time.monotonic()-start, "seconds")
    for i in [0, WIDTH-1, WIDTH, WIDTH*FAN, n-2]:
        assert at(path, i) == (100.125, 3, 100.25, 0, 2, 1)
    assert at(path, n-1) == (100.25, 2, 100.25, 2, 2, 1)
    for i in [-1, n]:
        try:
            at(path, i)
        except IndexError:
            continue
        raise AssertionError("out of range")
    for n in [10617916831682878, 1038430035643584830]:
        with path.open("wb") as f:
            write(source(n), f, WIDTH+3)
        assert verify(path) == (WIDTH+3, n)
    with path.open("r+b") as f:
        f.seek(-1, 2)
        b = f.read(1)
        f.seek(-1, 2)
        f.write(bytes([b[0]^1]))
    try:
        verify(path)
    except ValueError:
        pass
    else:
        raise AssertionError("bad digest")
