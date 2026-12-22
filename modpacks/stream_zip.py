#!/usr/bin/env python3
"""Zips a chart as the game writes it, never keeping the chart whole on disk:
the pack "charts made in sniff - every note" holds .ghx charts bigger than the
disks that make them (Overflow Redemption's 85.0 GB, every one of its notes a
record, zips to 389 MB).

  mount -t tmpfs -o size=400G tmpfs big        # room the game sees, for a pipe
  mkfifo big/<song>-GHX.ghx.part
  python3 stream_zip.py big/<song>-GHX.ghx.part <zip> "<pack>/data/<song>/<song>-GHX.ghx" &
  godshand --convert <song>-GHC.ghc big/<song>-GHX.ghx
  python3 stream_zip.py --add <zip> <file> "<pack>/<name in the zip>" ...

The game writes a chart into <chart>.part and renames it when it is done, so
the pipe takes the .part's place; it first checks that the folder has room for
the chart, which a tmpfs of that size reports while holding only the pipe.
The entry is deflated at level 6 with ZIP64, as build_packs.py zips. At the
end the chart's footer is read: its manifest must end where the footer starts
and match the footer's SHA-256.

--add puts files (the song's audio and video, the README) into a zip made so:
.ogg and the like stored, the rest deflated, as build_packs.py does."""
import hashlib, json, os, struct, sys, time, zipfile, zlib

STORED = {'.png', '.jpg', '.jpeg', '.ogg', '.mp3', '.webm', '.mp4', '.zip', '.7z', '.flp', '.wav', '.ttf', '.otf'}


def add(zip_path, pairs):
    with zipfile.ZipFile(zip_path, 'a', allowZip64=True) as zf:
        have = set(zf.namelist())
        for src, name in pairs:
            if name in have:
                raise SystemExit('already in the zip: ' + name)
            stored = os.path.splitext(src)[1].lower() in STORED
            zf.write(src, name, compress_type=zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED, compresslevel=6)
            print(name, os.path.getsize(src), flush=True)


def stream(pipe, zip_path, name):
    keep = 64 << 20  # the end of the chart, for its footer and manifest
    tail = bytearray()
    n = 0
    t0 = last = time.time()
    with zipfile.ZipFile(zip_path, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6, allowZip64=True) as zf:
        with open(pipe, 'rb', buffering=0) as f, zf.open(name, 'w', force_zip64=True) as w:
            while True:
                b = f.read(8 << 20)
                if not b:
                    break
                w.write(b)
                n += len(b)
                tail += b
                if len(tail) > 2 * keep:
                    del tail[:len(tail) - keep]
                if time.time() - last >= 30:
                    last = time.time()
                    print('%5.0f s  %.2f GB  %.0f MB/s' % (last - t0, n / 1e9, n / (last - t0) / 1e6), flush=True)
    info = zipfile.ZipFile(zip_path).getinfo(name)
    print('%s: %d bytes in %.0f s, zipped to %d (crc %08x)' % (name, n, time.time() - t0, info.compress_size, info.CRC), flush=True)
    t = bytes(tail)
    if len(t) < 52:
        raise SystemExit('no chart came through the pipe')
    magic = t[-52:-48]
    at, size = struct.unpack('<QQ', t[-48:-32])
    if magic not in (b'GHXE', b'GHXZ') or at + size != n - 52 or size > len(t) - 52:
        raise SystemExit('not a whole .ghx: footer %r, manifest at %d (%d bytes) of %d' % (magic, at, size, n))
    manifest = t[len(t) - 52 - size:len(t) - 52]
    if hashlib.sha256(manifest).digest() != t[-32:]:
        raise SystemExit('the manifest does not match its SHA-256')
    for undo in (lambda x: x, zlib.decompress, lambda x: zlib.decompress(x, -15)):
        try:
            print('manifest: %s notes' % json.loads(undo(manifest)).get('notes'), flush=True)
            break
        except (ValueError, zlib.error):
            continue


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) >= 4 and a[0] == '--add' and len(a) % 2 == 0:
        add(a[1], list(zip(a[2::2], a[3::2])))
    elif len(a) == 3:
        stream(*a)
    else:
        raise SystemExit(__doc__)
