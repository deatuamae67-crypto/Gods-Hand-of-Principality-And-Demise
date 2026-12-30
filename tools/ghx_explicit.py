"""GHX v5 explicit profile over GXT2. Python 3, standard library.
python ghx_explicit.py input.json output.gxt.ghx [--verify]
Classic FNF sections only. Verify against the original JSON without the engine.
"""
import argparse
import hashlib
import io
import json
import math
from pathlib import Path
import struct
import zipfile
import zlib

WIDTH = 1280
ROW = struct.Struct("<dQdQQ")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def unique(pairs):
    result = dict(pairs)
    require(len(result) == len(pairs), "duplicate JSON key")
    return result


def strict_fields(obj, section):
    numbers = {"bpm", "lengthInSteps", "sectionBeats"} if section else {"bpm", "speed"}
    flags = {"mustHitSection", "changeBPM", "altAnim", "gfSection"} if section else {"needsVoices"}
    if not section:
        require(type(obj.get("song")) is str and obj["song"], "missing title")
    if not section or obj.get("changeBPM"):
        require("bpm" in obj, "missing bpm")
    for key, value in obj.items():
        if not section and key == "keyCount":
            require(type(value) is int and 1 <= value <= 1024, key)
        elif key in numbers:
            require(type(value) in (float, int) and math.isfinite(value) and value > 0, key)
        elif key in flags:
            require(type(value) is bool, key)
        else:
            require(not section and key == "song", "unsupported WR field: "+key)


def source(path, strict=False):
    root = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique)
    require(isinstance(root, dict) and set(root) == {"song"}, "expected classic song wrapper")
    song = root["song"]
    require(isinstance(song, dict), "expected song object")
    def check_keys(obj):
        for key in obj:
            normalized = key.lower().replace("_", "")
            require(normalized not in {"count", "stack", "stackcount", "repeat", "repeats",
                    "multiplier", "notemultiplier", "repeatcount", "compressedspam",
                    "ghstream", "notecounts"}, "unsupported count or generator field")
    check_keys(song)
    sections = song.pop("notes")
    if strict:
        strict_fields(song, False)
        keys = song.get("keyCount", 4)
    require(isinstance(sections, list), "expected sections")
    types = {}
    raw = bytearray(b"GXNOTES1")
    for section, obj in enumerate(sections):
        require(isinstance(obj, dict), "invalid section")
        check_keys(obj)
        notes = obj.pop("sectionNotes")
        if strict:
            strict_fields(obj, True)
        require(isinstance(notes, list), "expected explicit note array")
        for i, note in enumerate(notes):
            where = f"section {section}, note {i}"
            require(isinstance(note, list) and len(note) in (3, 4), where)
            t, lane, length = note[:3]
            kind = note[3] if len(note) == 4 else ""
            require(type(lane) is int and 0 <= lane < 2048 and isinstance(kind, str), where)
            for x in (t, length):
                require(type(x) in (float, int) and math.isfinite(x) and float(x) == x, where)
            require(length >= 0 and struct.unpack("<f", struct.pack("<f", length))[0] == length, where)
            if strict:
                require(t >= 0 and lane < 2*keys and not kind, where)
            tid = types.setdefault(kind, len(types)+1) if kind else 0
            require(tid <= 4095, "too many note types")
            raw.extend(ROW.pack(t, lane, length, section, tid))
    if strict:
        require(len(raw) > 8, "empty chart")
    meta = {k+".json": json.dumps(v, allow_nan=False, separators=(",", ":")).encode()
            for k, v in (("song", song), ("sections", sections), ("types", list(types)))}
    require(sum(map(len, meta.values())) <= 8 << 20, "metadata too large")
    return raw, meta


def digest(i, block):
    return hashlib.sha256(b"GHX-trial-block\0"+struct.pack("<QQ", i, len(block))+block).digest()


def encode(raw, meta):
    width = WIDTH
    while width < 65536 and len(raw) > width*8*65536:
        width = min(65536, width*2)
    require(len(raw) <= 8+0xffffffff*ROW.size, "section index exceeds uint32")
    payload, hashes, offsets = bytearray(), bytearray(), [0]
    for i, start in enumerate(range(0, len(raw), width*8)):
        chunk = raw[start:start+width*8]
        block = struct.pack("<BBI", 0, 0, len(chunk)//8)+zlib.compress(chunk, 9)
        hashes.extend(digest(i, block))
        payload.extend(block)
        offsets.append(len(payload))
    directory = struct.pack("<BI", 0, len(offsets)-1)+struct.pack(f"<{len(offsets)}Q", *offsets)
    header = struct.pack("<4sIQQI", b"GXT2", width, len(raw)//8, len(payload), len(directory))
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", allowZip64=False) as archive:
        archive.writestr("GXNOTES1.gxt", header+payload+directory+hashes)
        for key, value in meta.items():
            archive.writestr(key, value)
    return data.getvalue()


def verify(data, raw, meta):
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        require(archive.namelist() == ["GXNOTES1.gxt", *meta], "unexpected members")
        for key, value in meta.items():
            require(archive.read(key) == value, key)
        entry = archive.getinfo("GXNOTES1.gxt")
        require(entry.compress_type == zipfile.ZIP_STORED, "wrong container")
        b = archive.read(entry)
    magic, width, words, size, ds = struct.unpack_from("<4sIQQI", b)
    require(magic == b"GXT2" and 0 < width <= 65536 and words*8 == len(raw), "header")
    n = (words+width-1)//width
    end = 28+size
    require(n <= 0xffffffff and ds == 5+8*(n+1) and len(b) == end+ds+32*n, "layout")
    require(struct.unpack_from("<BIQ", b, end) == (0, n, 0), "directory")
    pos = 0
    for i in range(n):
        stop = struct.unpack_from("<Q", b, end+13+i*8)[0]
        require(pos+6 < stop <= size, "block bounds")
        block = b[28+pos:28+stop]
        h = end+ds+32*i
        require(digest(i, block) == b[h:h+32], "block checksum")
        expected = raw[i*width*8:(i+1)*width*8]
        require(struct.unpack_from("<BBI", block) == (0, 0, len(expected)//8), "codec")
        decoder = zlib.decompressobj()
        require(decoder.decompress(block[6:], len(expected)+1) == expected
                and decoder.eof and not decoder.unused_data, "explicit records differ")
        pos = stop
    require(pos == size, "trailing bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--verify", action="store_true")
    args = parser.parse_args()
    require(args.output.name.endswith(".gxt.ghx"), "use .gxt.ghx")
    raw, meta = source(args.source, args.output.name.lower().endswith(".wr.gxt.ghx"))
    if not args.verify:
        data = encode(raw, meta)
        verify(data, raw, meta)
        with args.output.open("xb") as out:
            out.write(data)
    verify(args.output.read_bytes(), raw, meta)
    print((len(raw)-8)//ROW.size, "explicit records verified")
