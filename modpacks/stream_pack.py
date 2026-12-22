#!/usr/bin/env python3
"""Builds the zips of a pack whose charts are bigger than a build runner's
disk, the ones the "mods" release lacks (run by mod-packs.yml after
build_packs.py, which keeps such a pack's zips as they are: packs.txt
preserve). The pack's make.txt lists them, one step a line:

  zip <name>.zip            a zip of the pack, built when the release lacks it
  stream "<chart>" <to>     a chart of modpacks/ that the game converts into a
                            pipe, zipped by stream_zip.py as it comes: the
                            chart is never whole on the disk (the zip's first
                            entry). A <to> ending in .zst (<chart>.ghx.zst):
                            packed by stream_zip.py --zst instead, in zstd's
                            seekable format, the game reading it where it is
                            (2.9.1), and stored in the zip as it is
  copy "<from>" <to>        a file or folder of modpacks/ (the song, the README)

<to> is the path in the pack. A zip is checked against the pack's README.txt
(its chart's size in bytes - a .zst's, what it unpacks to, on the line of
the .ghx - and its own in MB, where the README gives them) before it is
uploaded, and the pack's line of mod-packs.txt then lists it
after the zips it had. Needs git-lfs, an authenticated gh, Python's zstandard
for a .zst and, unless run as root, sudo (for the tmpfs the game writes
into)."""
import os, re, shlex, subprocess, sys, zipfile, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_packs as bp  # noqa: E402
import stream_zip  # noqa: E402


def read_zips(folder):
    """[(zip name, [[kind, from, to], ...]), ...] from the pack's make.txt."""
    path = os.path.join(bp.HERE, folder, bp.RECIPE)
    zips = []
    if not os.path.isfile(path):
        return zips
    for line in open(path, encoding='utf-8'):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        step = shlex.split(line)
        if len(step) == 2 and step[0] == 'zip' and step[1].endswith('.zip') and '/' not in step[1]:
            zips.append((step[1], []))
            continue
        ok = (len(step) == 3 and step[0] in ('stream', 'copy') and zips
              and '..' not in step[1].split('/') + step[2].split('/'))
        if ok and step[0] == 'stream' and zips[-1][1]:
            ok = False  # the stream is the zip's first entry
        if not ok:
            raise SystemExit('%s: not zip <name>.zip, stream "<chart>" <to> or copy "<from>" <to>: %s' % (path, line))
        if not os.path.exists(os.path.join(bp.HERE, step[1])):
            raise SystemExit('%s: no modpacks/%s' % (path, step[1]))
        zips[-1][1].append(step)
    return zips


def stated(readme, key):
    """The number the README gives on the line that starts with key: (n, 'bytes' or 'MB')."""
    if os.path.isfile(readme):
        for line in open(readme, encoding='utf-8'):
            s = line.strip()
            if s.startswith(key + ' '):
                m = re.search(r'([\d,]+) (bytes|MB)\b', s[len(key):])
                if m:
                    return int(m.group(1).replace(',', '')), m.group(2)
    return None


def as_root(*cmd, check=True):
    return bp.run(*(cmd if os.geteuid() == 0 else ('sudo',) + cmd), check=check)


def stream_chart(src, out, entry, big, room):
    """The game converts src into a pipe on a tmpfs (room it sees, holding only the pipe)
    that stream_zip.py zips into out as entry - or, for an entry ending in .zst,
    packs into out (a seekable .zst)."""
    game = bp.game()
    os.makedirs(big, exist_ok=True)
    packed = entry.endswith('.zst')
    as_root('mount', '-t', 'tmpfs', '-o', 'size=%dG,mode=1777' % room, 'tmpfs', big)
    try:
        chart = os.path.join(big, entry.rsplit('/', 1)[-1][:-4] if packed else entry.rsplit('/', 1)[-1])
        os.mkfifo(chart + '.part')  # the game writes <chart>.part, then renames it
        script = os.path.join(bp.HERE, 'stream_zip.py')
        zipper = subprocess.Popen([sys.executable, script, '--zst', chart + '.part', out] if packed
                                  else [sys.executable, script, chart + '.part', out, entry])
        print('+', game, '--convert', src, chart, flush=True)
        if subprocess.call([game, '--convert', src, chart]):
            zipper.kill()
            zipper.wait()
            raise SystemExit('the game could not convert ' + src)
        if zipper.wait():
            raise SystemExit('the chart did not come through the pipe whole: ' + src)
    finally:
        as_root('umount', big, check=False)


def build(folder, name, steps, work):
    """The zip, in work: its chart streamed, then what it copies."""
    root = os.path.dirname(bp.HERE)
    for kind, src, to in steps:  # the songs' media are in Git LFS (.gitattributes)
        if kind == 'copy':
            isfile = os.path.isfile(os.path.join(bp.HERE, src))
            bp.run('git', 'lfs', 'pull', '--include', 'modpacks/' + src + ('' if isfile else '/**'), cwd=root)
    out = os.path.join(work, name)
    if os.path.exists(out):
        os.remove(out)
    readme = os.path.join(bp.HERE, folder, 'README.txt')
    for kind, src, to in steps:
        src_path, entry = os.path.join(bp.HERE, src), folder + '/' + to
        if kind == 'stream':
            ghx = to[:-4] if to.endswith('.zst') else to
            want = stated(readme, ghx)
            # Room the game sees for the chart, in GiB (a tmpfs takes only
            # what is written to it, here a pipe): what the README says and a
            # quarter more - the game's estimate, which it checks against
            # the room, runs above it (2.5 TB for 2.44) - 400 GiB at least.
            room = max(400, ((want[0] * 5 // 4) >> 30) + 64) if want and want[1] == 'bytes' else 400
            if to.endswith('.zst'):
                packed = os.path.join(work, to.rsplit('/', 1)[-1])
                stream_chart(src_path, packed, entry, os.path.join(work, 'big'), room)
                size = stream_zip.zst_size(packed)
                stream_zip.add(out, [(packed, entry)])  # stored as it is: it is packed
                os.remove(packed)
            else:
                stream_chart(src_path, out, entry, os.path.join(work, 'big'), room)
                size = zipfile.ZipFile(out).getinfo(entry).file_size
            if want and want != (size, 'bytes'):
                raise SystemExit('%s: %d bytes, the README says %d' % (ghx, size, want[0]))
            continue
        pairs = []
        if os.path.isdir(src_path):
            for dp, dn, fn in os.walk(src_path):
                dn.sort()
                for f in sorted(fn):
                    p = os.path.join(dp, f)
                    pairs.append((p, entry + '/' + os.path.relpath(p, src_path).replace(os.sep, '/')))
        else:
            pairs.append((src_path, entry))
        for p, _ in pairs:
            with open(p, 'rb') as fh:
                if fh.read(24).startswith(b'version https://git-lfs'):
                    raise SystemExit('a Git LFS pointer, not the file: ' + p)
        stream_zip.add(out, pairs)
    # The small entries read back (the chart was checked as it was written).
    with zipfile.ZipFile(out) as zf:
        for info in zf.infolist():
            if info.file_size < 256 << 20 and zlib.crc32(zf.read(info)) & 0xffffffff != info.CRC:
                raise SystemExit('%s: %s does not read back' % (name, info.filename))
    mb = round(os.path.getsize(out) / 1e6)
    want = stated(readme, name)
    if want and want != (mb, 'MB'):
        raise SystemExit('%s: %d MB, the README says %d' % (name, mb, want[0]))
    print(name, os.path.getsize(out), flush=True)
    return out


def list_in_manifest(folder, names, work):
    """The pack's line of mod-packs.txt with these zips after the ones it had."""
    bp.run('gh', 'release', 'download', bp.TAG, '-p', 'mod-packs.txt', '-D', work, '--clobber')
    path = os.path.join(work, 'mod-packs.txt')
    lines = open(path, encoding='utf-8').read().splitlines(keepends=True)
    for i, line in enumerate(lines):
        if line.split('\t', 1)[0] == folder:
            had = line.rstrip('\n').split('\t', 1)[1].split()
            now = had + [n for n in names if n not in had]
            if now == had:
                return
            lines[i] = folder + '\t' + ' '.join(now) + '\n'
            break
    else:
        lines.append(folder + '\t' + ' '.join(names) + '\n')
    with open(path, 'w', encoding='utf-8') as fh:
        fh.write(''.join(lines))
    bp.run('gh', 'release', 'upload', bp.TAG, path, '--clobber')


def main():
    preserved = bp.read_list()[-1]
    work = os.path.abspath(os.path.join('modpack-work', 'stream'))
    os.makedirs(work, exist_ok=True)
    have = None
    for folder in sorted(preserved):
        zips = read_zips(folder)
        if not zips:
            continue
        if have is None:
            have = set(bp.run('gh', 'release', 'view', bp.TAG, '--json', 'assets', '-q', '.assets[].name', capture=True).split())
        for name, steps in zips:
            if name not in have:
                print('building', name, flush=True)
                out = build(folder, name, steps, work)
                bp.run('gh', 'release', 'upload', bp.TAG, out)
                have.add(name)
                os.remove(out)
        names = [n for n, _ in zips if n in have]
        if names:
            list_in_manifest(folder, names, work)
    print('streamed packs:', 'checked' if have is not None else 'none', flush=True)


if __name__ == '__main__':
    main()
