"""GHX5D: deduplicated storage of fixed-size explicit rows. Not a WR certification."""
import argparse
import hashlib
import os
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path
from ghx5stream import CELL, U, take, number, check

MAGIC = b"GHX5D01\0"
ROW = struct.Struct("<dHfQHB")
PAGE = 256
PAIR = struct.Struct("<QQ")
HEAD = struct.Struct("<BI")


def encode(src, out):
    check(take(src, 4) == b"V4IN")
    total = number(src)
    compressor = zlib.compressobj(6)
    digest = hashlib.sha256()

    def emit(b):
        digest.update(b)
        out.write(compressor.compress(b))

    out.write(MAGIC)
    emit(U.pack(total))
    for _ in range(6):
        size = number(src)
        check(size <= 1 << 30)
        emit(U.pack(size))
        while size:
            part = take(src, min(65536, size))
            emit(part)
            size -= len(part)

    stack = {}
    next_id = 0

    def node(level, data):
        nonlocal next_id
        emit(HEAD.pack(level, len(data)))
        emit(data)
        next_id += 1
        return next_id

    def join(level, a, b):
        return node(level, PAIR.pack(a, b))

    def push(level, ref):
        while level in stack:
            ref = join(level+1, stack.pop(level), ref)
            level += 1
        stack[level] = ref

    pending = bytearray()
    seen = pages = 0
    while seen < total:
        count, *fields = CELL.unpack(take(src, CELL.size))
        check(0 < count <= total-seen)
        seen += count
        row = b"".join(fields)
        if pending:
            k = min(count, PAGE-len(pending)//ROW.size)
            pending.extend(row*k)
            count -= k
            if len(pending) == PAGE*ROW.size:
                push(0, node(0, pending))
                pages += 1
                pending.clear()
        full, tail = divmod(count, PAGE)
        if full:
            # Hash-cons equal byte pages and their complete binary subtrees.
            powers = [node(0, row*PAGE)]
            while full:
                level = full.bit_length()-1
                if pages:
                    level = min(level, (pages & -pages).bit_length()-1)
                while len(powers) <= level:
                    powers.append(join(len(powers), powers[-1], powers[-1]))
                push(level, powers[level])
                pages += 1 << level
                full -= 1 << level
        pending.extend(row*tail)
    check(take(src, 4) == b"DONE" and not src.read(1))
    if pending:
        push(0, node(0, pending))
    emit(HEAD.pack(255, len(stack)*8))
    for level in sorted(stack, reverse=True):
        emit(U.pack(stack[level]))
    out.write(compressor.flush())
    out.write(digest.digest())
    return total


def chunks(f):
    check(take(f, 8) == MAGIC)
    dec = zlib.decompressobj()
    h = hashlib.sha256()
    while not dec.eof:
        data = dec.unconsumed_tail or f.read(65536)
        check(data)
        b = dec.decompress(data, 65536)
        h.update(b)
        yield b
    check(dec.unused_data+f.read(33) == h.digest())


class Archive:
    """Validate physical nodes once and retain compressed leaves for ordinal access."""
    def __init__(self, path):
        with open(path, "rb") as f:
            it = chunks(f)
            buf = bytearray()

            def get(n):
                while len(buf) < n:
                    b = next(it, None)
                    check(b is not None)
                    buf.extend(b)
                data = bytes(buf[:n])
                del buf[:n]
                return data

            def u():
                return U.unpack(get(8))[0]

            self.count = u()
            self.metadata = []
            for _ in range(6):
                size = u()
                check(size <= 1 << 30)
                self.metadata.append(get(size))
            self.nodes = [None]
            sizes = [0]
            levels = [-1]
            while True:
                level, length = HEAD.unpack(get(HEAD.size))
                if level == 255:
                    break
                check(level <= 56)
                if level == 0:
                    check(0 < length <= PAGE*ROW.size and length % ROW.size == 0)
                    item = zlib.compress(get(length), 1)
                    size = length//ROW.size
                else:
                    check(length == 16)
                    item = a, b = PAIR.unpack(get(16))
                    check(0 < a < len(sizes) and 0 < b < len(sizes))
                    check(levels[a] == levels[b] == level-1 and sizes[a] == PAGE << (level-1))
                    size = sizes[a]+sizes[b]
                levels.append(level)
                sizes.append(size)
                self.nodes.append(item)
            pages = (self.count+PAGE-1)//PAGE
            self.roots = []
            left = self.count
            for level in reversed(range(pages.bit_length())):
                if pages & (1 << level):
                    ref = u()
                    check(0 < ref < len(sizes) and levels[ref] == level)
                    check(sizes[ref] == min(left, PAGE << level))
                    left -= sizes[ref]
                    self.roots.append((sizes[ref], ref))
            check(not left and length == 8*len(self.roots))
            check(not buf and not any(it))

    def at(self, i):
        if not 0 <= i < self.count:
            raise IndexError(i)
        for size, ref in self.roots:
            if i < size:
                break
            i -= size
        while isinstance(self.nodes[ref], tuple):
            half = PAGE << (((size-1)//PAGE).bit_length()-1)
            side = int(i >= half)
            ref = self.nodes[ref][side]
            if side:
                i -= half
                size -= half
            else:
                size = half
        return ROW.unpack_from(zlib.decompress(self.nodes[ref]), i*ROW.size)


def convert(reader, source, dest):
    dest = Path(dest)
    if dest.exists():
        raise FileExistsError(dest)
    with tempfile.NamedTemporaryFile(dir=dest.parent, delete=False) as tmp:
        name = tmp.name
    try:
        with subprocess.Popen([reader, source], stdout=subprocess.PIPE) as proc:
            try:
                with open(name, "wb") as out:
                    total = encode(proc.stdout, out)
                check(proc.wait() == 0)
            except BaseException:
                proc.kill()
                raise
        check(Archive(name).count == total)
        os.link(name, dest)
    finally:
        os.unlink(name)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("source")
    ap.add_argument("output", nargs="?")
    ap.add_argument("--reader", default="ghx-v4-stream")
    a = ap.parse_args()
    if a.output:
        convert(a.reader, a.source, a.output)
    chart = Archive(a.output or a.source)
    print("complete", chart.count)
