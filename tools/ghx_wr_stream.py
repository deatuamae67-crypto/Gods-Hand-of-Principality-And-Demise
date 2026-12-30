"""GHX v5 sequential WR archive. No global row, block or section index."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import zlib

from ghx_explicit import strict_fields, unique, require

MAGIC = b"GHX5WR01"
FRAME = struct.Struct("<cII")
ROW = struct.Struct("<dHd")
LIMIT = 1 << 20
ROWS = 8192


def valid(t, lane, length, keys):
    require(type(lane) is int and 0 <= lane < 2*keys, "lane")
    for x in (t, length):
        require(type(x) in (float, int) and math.isfinite(x) and float(x) == x and x >= 0, "time")
    require(struct.unpack("<f", struct.pack("<f", length))[0] == length, "duration")


def frames(source):
    # JSONL: song object, then section objects and [time, lane, duration] lines.
    keys = None
    section = False
    rows = bytearray()
    while True:
        line = source.readline(LIMIT+1)
        if not line:
            break
        require(len(line) <= LIMIT, "oversize line")
        obj = json.loads(line.decode("utf8"), object_pairs_hook=unique)
        if isinstance(obj, dict):
            if rows:
                yield b"N", bytes(rows)
                rows.clear()
            section = keys is not None
            strict_fields(obj, section)
            if not section:
                keys = obj.get("keyCount", 4)
            yield (b"S" if section else b"H"), line
        else:
            require(section and type(obj) is list and len(obj) == 3, "expected note")
            valid(*obj, keys)
            rows.extend(ROW.pack(*obj))
            if len(rows) == ROW.size*ROWS:
                yield b"N", bytes(rows)
                rows.clear()
    if rows:
        yield b"N", bytes(rows)


def write(items, out):
    out.write(MAGIC)
    digest = hashlib.sha256(MAGIC)
    for tag, raw in items:
        packed = zlib.compress(raw)
        header = FRAME.pack(tag, len(raw), len(packed))
        out.write(header)
        out.write(packed)
        digest.update(header)
        digest.update(raw)
    out.write(FRAME.pack(b"E", 0, 0))
    out.write(digest.digest())


def verify(stream, expected=None):
    require(stream.read(len(MAGIC)) == MAGIC, "magic")
    digest = hashlib.sha256(MAGIC)
    keys = None
    section = False
    count = 0
    while True:
        header = stream.read(FRAME.size)
        require(len(header) == FRAME.size, "missing trailer")
        tag, size, stored = FRAME.unpack(header)
        if tag == b"E":
            require(size == stored == 0 and count > 0, "bad trailer or empty chart")
            require(stream.read(32) == digest.digest() and not stream.read(1), "digest or trailing bytes")
            require(expected is None or next(expected, None) is None, "missing source data")
            return count
        require(0 < size <= LIMIT and 0 < stored <= LIMIT+1024, "frame size")
        data = stream.read(stored)
        require(len(data) == stored, "truncated frame")
        decoder = zlib.decompressobj()
        raw = decoder.decompress(data, size+1)
        require(len(raw) == size and decoder.eof and not decoder.unused_data, "bad compression")
        digest.update(header)
        digest.update(raw)
        if expected is not None:
            require(next(expected, None) == (tag, raw), "source mismatch")
        if tag == b"N":
            require(section and size % ROW.size == 0 and size <= ROWS*ROW.size, "invalid note block")
            for row in ROW.iter_unpack(raw):
                valid(*row, keys)
                count += 1
        else:
            require(tag == (b"H" if keys is None else b"S"), "invalid metadata order")
            obj = json.loads(raw.decode("utf8"), object_pairs_hook=unique)
            require(type(obj) is dict, "metadata")
            section = keys is not None
            strict_fields(obj, section)
            if not section:
                keys = obj.get("keyCount", 4)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--source", type=Path)
    parser.add_argument("--create", action="store_true")
    args = parser.parse_args()
    require(args.archive.name.endswith(".ghx5wr"), "use .ghx5wr")
    if args.create:
        require(args.source is not None, "provide --source chart.jsonl")
        with args.source.open("rb") as src, args.archive.open("xb") as out:
            try:
                write(frames(src), out)
                out.close()
                src.seek(0)
                with args.archive.open("rb") as f:
                    print(verify(f, frames(src)), "records verified")
            except BaseException:
                out.close()
                args.archive.unlink()
                raise
    else:
        with args.archive.open("rb") as f:
            if args.source:
                with args.source.open("rb") as src:
                    print(verify(f, frames(src)), "records verified")
            else:
                print(verify(f), "records verified")
