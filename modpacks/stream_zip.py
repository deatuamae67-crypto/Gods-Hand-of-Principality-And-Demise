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

--zst makes a .ghx.zst instead: a chart too big even zipped for a release
file (2 GiB at most; The System Failure Trap's .ghx is 2.5 TB and deflates to
about 10 GB) is compressed with Zstandard, which takes what repeats from much
further back than deflate's 32 KB. It is in the seekable format (zstd's
contrib/seekable_format): independent frames of 64 MiB, each with its own
checksum, then a seek table in a skippable frame, so the game knows how big the
chart is before unpacking it, and any zstd unpacks it (zstd -d):

  python3 stream_zip.py --zst big/<song>-GHX.ghx.part <song>-GHX.ghx.zst &

It needs Python's zstandard module (pip install zstandard).

--add puts files (the song's audio and video, the README) into a zip made so:
.ogg, .zst and the like stored, the rest deflated, as build_packs.py does."""
import hashlib, json, os, queue, struct, sys, threading, time, zipfile, zlib

STORED = {'.png', '.jpg', '.jpeg', '.ogg', '.mp3', '.flac', '.opus', '.webm', '.mp4', '.mpg', '.mpeg', '.zip', '.7z', '.zst', '.flp', '.wav', '.ttf', '.otf'}
ZST_FRAME = 64 << 20  # bytes of the chart a frame
ZST_LEVEL, ZST_WINDOW = 3, 23  # zstd's default level; 8 MiB back, what the game's unpacking keeps


def packed_ghx(path):
    """A split .ghx packed with the engine's own context mixing (3.0.5: "GHXB",
    version 3) packs no smaller: stored, read where it is."""
    if not path.lower().endswith('.ghx'):
        return False
    try:
        with open(path, 'rb') as f:
            head = f.read(5)
            return head in (b'GHXB\x03', b'GHXB\x04') or head[:4] in (b'GHX5', b'GHX6', b'GHX7', b'GHXL')
    except OSError:
        return False

def add(zip_path, pairs):
    with zipfile.ZipFile(zip_path, 'a', allowZip64=True) as zf:
        have = set(zf.namelist())
        for src, name in pairs:
            if name in have:
                raise SystemExit('already in the zip: ' + name)
            stored = os.path.splitext(src)[1].lower() in STORED or packed_ghx(src)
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
    check_footer(bytes(tail), n)


def stream_zst(pipe, out_path):
    """The chart from the pipe into out_path as seekable Zstandard (see --zst)."""
    import zstandard
    params = zstandard.ZstdCompressionParameters.from_level(ZST_LEVEL, window_log=ZST_WINDOW, write_checksum=1, write_content_size=1)
    frames = queue.Queue(maxsize=4)
    done = queue.Queue(maxsize=4)
    failed = []

    def read():  # the pipe, in frames
        try:
            with open(pipe, 'rb', buffering=0) as f:
                try:  # a 1 MiB pipe (Linux's most for anyone): fewer, larger reads
                    import fcntl
                    fcntl.fcntl(f.fileno(), 1031, 1 << 20)  # F_SETPIPE_SZ
                except (ImportError, OSError):
                    pass
                while True:  # straight into the frame (a read of a pipe brings 1 MiB at most)
                    buf = bytearray(ZST_FRAME)
                    view, got = memoryview(buf), 0
                    while got < ZST_FRAME:
                        k = f.readinto(view[got:])
                        if not k:
                            break
                        got += k
                    view.release()
                    if not got:
                        break
                    del buf[got:]
                    frames.put(buf)
                    if got < ZST_FRAME:
                        break
        except BaseException as e:  # noqa: BLE001 - reported below
            failed.append(e)
        frames.put(None)

    def pack():  # each frame on its own, with its checksum
        try:
            cctx = zstandard.ZstdCompressor(compression_params=params)
            while True:
                raw = frames.get()
                if raw is None:
                    break
                # Fed in pieces (three times as fast as one call for the whole frame).
                c, mv, out = cctx.compressobj(size=len(raw)), memoryview(raw), []
                for i in range(0, len(raw), 8 << 20):
                    out.append(c.compress(mv[i:i + (8 << 20)]))
                out.append(c.flush())
                done.put((raw, b''.join(out)))
        except BaseException as e:  # noqa: BLE001 - reported below
            failed.append(e)
        done.put(None)

    threads = [threading.Thread(target=read, daemon=True), threading.Thread(target=pack, daemon=True)]
    for th in threads:
        th.start()
    entries = []
    prev = last_raw = b''  # the last two frames: the chart's end, for its footer
    n = 0
    t0 = last = time.time()
    with open(out_path, 'wb') as out:
        while True:
            item = done.get()
            if item is None:
                break
            raw, packed = item
            out.write(packed)
            entries.append((len(packed), len(raw)))
            n += len(raw)
            prev, last_raw = last_raw, raw
            if time.time() - last >= 30:
                last = time.time()
                print('%5.0f s  %.2f GB  %.0f MB/s  %.1f MB packed' % (last - t0, n / 1e9, n / (last - t0) / 1e6, out.tell() / 1e6), flush=True)
        if failed:
            raise SystemExit('streaming the chart: %r' % failed[0])
        # The seek table: a skippable frame, last (Number_Of_Frames, no checksums, the seekable magic).
        table = b''.join(struct.pack('<II', c, d) for c, d in entries) + struct.pack('<IBI', len(entries), 0, 0x8F92EAB1)
        out.write(struct.pack('<II', 0x184D2A5E, len(table)) + table)
        size = out.tell()
    print('%s: %d bytes in %.0f s, %d frames, packed to %d' % (out_path, n, time.time() - t0, len(entries), size), flush=True)
    check_footer(prev + last_raw, n)


def zst_size(path):
    """The bytes a seekable .zst unpacks to, from its seek table."""
    with open(path, 'rb') as f:
        f.seek(-9, 2)
        frames, desc, magic = struct.unpack('<IBI', f.read(9))
        if magic != 0x8F92EAB1:
            raise SystemExit(path + ': no seek table')
        each = 12 if desc & 0x80 else 8
        f.seek(-9 - frames * each - 8, 2)
        skip, length = struct.unpack('<II', f.read(8))
        if skip != 0x184D2A5E or length != frames * each + 9:
            raise SystemExit(path + ': a damaged seek table')
        table = f.read(frames * each)
    return sum(struct.unpack_from('<I', table, i * each + 4)[0] for i in range(frames))


def check_footer(t, n):
    """The end of a .ghx of n bytes: its footer, and the manifest it points at."""
    if len(t) < 52:
        raise SystemExit('no chart came through the pipe')
    magic = t[-52:-48]
    at, size = struct.unpack('<QQ', t[-48:-32])
    # Revision 3 on (GHP3...GHP8: a listed chart, every note): the root, in
    # an envelope - deflated or not, its size, then it.
    paged = magic[:3] == b'GHP' and magic[3:4] in b'345678'
    if (magic not in (b'GHXE', b'GHXZ', b'GHXD') and not paged) or at + size != n - 52 or size > len(t) - 52:
        raise SystemExit('not a whole .ghx: footer %r, manifest at %d (%d bytes) of %d' % (magic, at, size, n))
    manifest = t[len(t) - 52 - size:len(t) - 52]
    if hashlib.sha256(manifest).digest() != t[-32:]:
        raise SystemExit('the manifest does not match its SHA-256')
    if paged:
        if len(manifest) < 10 or manifest[0] > 1:
            raise SystemExit('not a root envelope')
        (raw,) = struct.unpack('<Q', manifest[1:9])
        root = zlib.decompress(manifest[9:]) if manifest[0] == 1 else manifest[9:]
        if len(root) != raw:
            raise SystemExit('a root of %d bytes, its envelope says %d' % (len(root), raw))
        j = json.loads(root)
        print('root (%s): %s notes, %s blocks' % (magic.decode(), j.get('notes'), j.get('blocks')), flush=True)
        return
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
    elif len(a) == 3 and a[0] == '--zst':
        stream_zst(a[1], a[2])
    elif len(a) == 3:
        stream(*a)
    else:
        raise SystemExit(__doc__)
