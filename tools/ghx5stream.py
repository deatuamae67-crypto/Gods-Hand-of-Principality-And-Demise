"""GHX5S experimental archive. Convert a v4 file with the ghx-v4-stream helper.
python ghx5stream.py source.ghx output.ghx5s --reader ./build/ghx-v4-stream
python ghx5stream.py output.ghx5s
"""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

U = struct.Struct("<Q")
HEADER = struct.Struct("<8sQQQ")
MAGIC = b"GHX5S01\0"
WIDTH, FAN = 65536, 256
# timestamp bits, raw lane, float length bits, section ordinal, type, alt
SIZES = (8, 2, 4, 8, 2, 1)
CELL = struct.Struct("<Q8s2s4s8s2s1s")


def check(ok):
    if not ok:
        raise ValueError("invalid or incomplete chart")


def take(f, n):
    b = f.read(n)
    check(len(b) == n)
    return b


def number(f):
    return U.unpack(take(f, 8))[0]


def patch(f, offset, value):
    pos = f.tell()
    f.seek(offset)
    f.write(U.pack(value))
    f.seek(pos)


def write(src, out, prefix=None):
    check(take(src, 4) == b"V4IN")
    total = number(src)
    n = total if prefix is None else min(total, prefix)
    check(0 <= n <= total)
    header = HEADER.pack(MAGIC, n, total, WIDTH)
    out.write(header)
    digest = hashlib.sha256(header)
    for _ in range(6):
        size = number(src)
        check(size <= 1 << 30)
        out.write(U.pack(size))
        digest.update(U.pack(size))
        while size:
            b = take(src, min(size, 65536))
            digest.update(b)
            out.write(b)
            size -= len(b)
    blocks = (n+WIDTH-1)//WIDTH
    root = out.tell()
    pages = (blocks+FAN-1)//FAN
    out.seek(pages*8, 1)
    left = seen = 0
    for i in range(blocks):
        if i % FAN == 0:
            page = out.tell()
            patch(out, root+8*(i//FAN), page)
            out.seek(min(FAN, blocks-i)*8, 1)
        patch(out, page+8*(i%FAN), out.tell())
        cols = [bytearray() for _ in SIZES]
        todo = min(WIDTH, n-i*WIDTH)
        while todo:
            if not left:
                left, *fields = CELL.unpack(take(src, CELL.size))
                check(0 < left <= total-seen)
                seen += left
            k = min(todo, left)
            for col, field in zip(cols, fields):
                col.extend(field*k)
            left -= k
            todo -= k
        for col in cols:
            digest.update(col)
            packed = zlib.compress(col, 6)
            out.write(U.pack(len(packed)))
            out.write(packed)
    # Even prefix exports require a complete, validated source stream.
    while seen < total:
        count = CELL.unpack(take(src, CELL.size))[0]
        check(0 < count <= total-seen)
        seen += count
    check(take(src, 4) == b"DONE" and not src.read(1))
    out.write(digest.digest())


def read_header(f, digest):
    header = take(f, HEADER.size)
    magic, n, total, width = HEADER.unpack(header)
    check(magic == MAGIC and n <= total and width == WIDTH)
    digest.update(header)
    for _ in range(6):
        size = number(f)
        check(size <= 1 << 30)
        digest.update(U.pack(size))
        while size:
            chunk = take(f, min(size, 65536))
            digest.update(chunk)
            size -= len(chunk)
    return n, total, f.tell()


def columns(f, rows):
    for size in SIZES:
        length = number(f)
        expected = size*rows
        check(0 < length <= expected+1024)
        d = zlib.decompressobj()
        col = d.decompress(take(f, length), expected+1)
        check(d.eof and not d.unused_data and len(col) == expected)
        yield col


def verify(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        n, total, root = read_header(f, digest)
        blocks = (n+WIDTH-1)//WIDTH
        pages = (blocks+FAN-1)//FAN
        pos = root+pages*8
        for p in range(pages):
            f.seek(root+p*8)
            check(number(f) == pos)
            f.seek(pos)
            page = [number(f) for _ in range(min(FAN, blocks-p*FAN))]
            for j, offset in enumerate(page):
                check(offset == f.tell())
                rows = min(WIDTH, n-(p*FAN+j)*WIDTH)
                for col in columns(f, rows):
                    digest.update(col)
            pos = f.tell()
        check(take(f, 32) == digest.digest() and not f.read(1))
    return n, total


def at(path, ordinal):
    """Read one record from a previously verified archive."""
    with open(path, "rb") as f:
        n, _, root = read_header(f, hashlib.sha256())
        if not 0 <= ordinal < n:
            raise IndexError(ordinal)
        block, row = divmod(ordinal, WIDTH)
        f.seek(root+8*(block//FAN))
        f.seek(number(f)+8*(block%FAN))
        f.seek(number(f))
        cols = columns(f, min(WIDTH, n-block*WIDTH))
        raw = b"".join(col[row*s:(row+1)*s] for s, col in zip(SIZES, cols))
        return struct.unpack("<dHfQHB", raw)


def convert(reader, source, dest, prefix=None):
    dest = Path(dest)
    if dest.exists():
        raise FileExistsError(dest)
    if prefix is not None and not dest.name.endswith(".partial.ghx5s"):
        raise ValueError("prefix exports require .partial.ghx5s")
    with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as tmp:
        name = tmp.name
    try:
        with subprocess.Popen([reader, source], stdout=subprocess.PIPE) as proc:
            try:
                with open(name, "wb") as out:
                    write(proc.stdout, out, prefix)
                check(proc.wait() == 0)
            except BaseException:
                proc.kill()
                raise
        result = verify(name)
        os.link(name, dest)
        return result
    finally:
        os.unlink(name)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("source")
    ap.add_argument("output", nargs="?")
    ap.add_argument("--reader", default="ghx-v4-stream")
    ap.add_argument("--prefix", type=int)
    a = ap.parse_args()
    n, total = convert(a.reader, a.source, a.output, a.prefix) if a.output else verify(a.source)
    print("complete" if n == total else "partial", n, "of", total)
