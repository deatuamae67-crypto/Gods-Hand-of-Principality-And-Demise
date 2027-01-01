#!/usr/bin/env python3
"""Builds the mod packs listed in modpacks/packs.txt and uploads them to the
"mods" release (run by .github/workflows/mod-packs.yml): the missing ones, and
those whose folder changed in the source repository since they were built (a
song added or removed, an asset changed: the game's MOD PACKS screen shows
players what changed, to install or remove). A pack whose line goes from
packs.txt is taken off the release.

Needs git, git-lfs and an authenticated gh. Run with --local <dir> [<out>] to
only pack a folder that is already on disk (used for testing; a folder of
modpacks/ with its make.txt done).

Five kinds of packs:
  preserve <folder>                 keep prior assets, never build from a counted source
  <folder>                          mods/<folder> of the "source" repository (Git LFS)
  drive <folder> <zip>=<id> ...     zips already built (by this script's --local mode) and
                                    shared on Google Drive with a public link; they are
                                    copied to the release as they are (quote a folder
                                    name with spaces: drive "My Mod" ...)
  local <folder>                    modpacks/<folder> of this repository: charts made with
                                    the game itself (local "charts made in sniff")
  archive <folder> <id>             a mod as its author shares it on Google Drive (public
                                    link): a .7z or .zip of a Codename Engine or Psych build;
                                    downloaded, checked (no path out of it), unpacked, and
                                    its mod's folder (mods/<name>/) packed as the others -
                                    the build's programs, libraries and its own assets/
                                    are left out (issue #264)

A local pack's folder can have a make.txt (not put in the zip) for what the
repository cannot hold, made when the pack is built, one step a line:
  copy "<from>" <to>                a file or folder of modpacks/ (another pack's songs)
  convert "<chart>" <to>            a chart of modpacks/ converted by the game, built here
                                    for it (or GH_GAME=<the game>): a .ghx of gigabytes
<to> is the path in the pack. The pack is built again when its folder or what
the steps take changes."""
import os, re, shlex, shutil, subprocess, sys, zipfile, zlib

LIMIT = int(os.environ.get('GH_PACK_LIMIT', 1_900_000_000))  # GitHub allows 2 GiB per release file
STORED = {'.png', '.jpg', '.jpeg', '.ogg', '.mp3', '.flac', '.opus', '.webm', '.mp4', '.mpg', '.mpeg', '.zip', '.7z', '.flp', '.wav', '.ttf', '.otf'}
TAG = 'mods'
STATE = 'mod-packs-state.txt'  # folder -> what it was built from (the source folder's git tree, or the Drive files)
HERE = os.path.dirname(os.path.abspath(__file__))


def packed_ghx(path):
    """A .ghx packed with the engine's context mixing ("GHXB", versions 3 and 4)
    or nested Zstd containers ("GHX5".."GHX7") packs no smaller: stored, read where it is."""
    if not path.lower().endswith('.ghx'):
        return False
    try:
        with open(path, 'rb') as f:
            head = f.read(5)
        return len(head) >= 5 and ((head[:4] == b'GHXB' and head[4] in (3, 4)) or head[:4] in (b'GHX5', b'GHX6', b'GHX7', b'GHXL'))
    except OSError:
        return False

def run(*cmd, check=True, capture=False, cwd=None, env=None):
    print('+', ' '.join(cmd), flush=True)
    r = subprocess.run(cmd, check=check, cwd=cwd, env=env, text=True,
                       stdout=subprocess.PIPE if capture else None)
    return r.stdout if capture else r.returncode


def slug(name):
    s = re.sub(r'[^a-z0-9]+', '-', name.lower()).strip('-')
    return s or 'mod'


def read_list():
    source, commit, folders, drive, local, archive = None, None, [], {}, set(), {}
    preserved = set()
    for line in open(os.path.join(HERE, 'packs.txt'), encoding='utf-8'):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        if line.startswith('source '):
            _, source, commit = line.split()
        elif line.startswith('drive '):
            _, folder, *zips = shlex.split(line)  # a folder name with spaces is quoted
            drive[folder] = [tuple(z.split('=', 1)) for z in zips]
            folders.append(folder)
        elif line.startswith('archive '):
            _, folder, file_id = shlex.split(line)
            if not re.fullmatch(r'[A-Za-z0-9_-]{10,}', file_id):
                raise SystemExit('not a Drive file id: ' + line)
            archive[folder] = file_id
            folders.append(folder)
        elif line.startswith('preserve '):
            _, folder = shlex.split(line)
            preserved.add(folder)
            folders.append(folder)
        elif line.startswith('local '):
            _, folder = shlex.split(line)
            if not os.path.isdir(os.path.join(HERE, folder)):
                raise SystemExit('no folder modpacks/%s for: %s' % (folder, line))
            local.add(folder)
            folders.append(folder)
        else:
            folders.append(line)
    if any(folders.count(f) != 1 for f in preserved):
        raise SystemExit('preserved packs must not also be scheduled')
    return source, commit, folders, drive, local, archive, preserved


ZIP_SIG, SEVEN_SIG = b'PK\x03\x04', b'7z\xbc\xaf\x27\x1c'


def fetch_drive(file_id, out, kinds=(ZIP_SIG,)):
    """Downloads a publicly shared Google Drive file (large files skip the virus-scan page)."""
    url = 'https://drive.usercontent.google.com/download?id=%s&export=download&confirm=t' % file_id
    run('curl', '-sS', '-f', '-L', '--retry', '5', '--retry-all-errors', '-o', out, url)
    with open(out, 'rb') as fh:
        head = fh.read(6)
    if not any(head.startswith(k) for k in kinds):
        raise SystemExit('not a %s (is the Drive file shared with "anyone with the link"?): %s'
                         % (' or '.join('zip' if k == ZIP_SIG else '7z' for k in kinds), file_id))


def seven_zip():
    """7-Zip, for an archive pack (the runners have it; installed if not)."""
    tool = shutil.which('7z') or shutil.which('7za')
    if not tool:
        run(os.path.join(os.path.dirname(HERE), 'tools', 'ci_apt_install.sh'), 'p7zip-full')
        tool = shutil.which('7z') or shutil.which('7za')
    if not tool:
        raise SystemExit('7-Zip is needed for archive packs')
    return tool


def unpack_archive(path, out):
    """A mod's .7z or .zip unpacked into out, its entries checked first: none
    may go out of it (an absolute path, a drive letter, ..) or be a link."""
    tool = seven_zip()
    listing = run(tool, 'l', '-slt', '-ba', path, capture=True)
    names = []
    for block in listing.split('\n\n'):
        fields = dict(line.split(' = ', 1) for line in block.splitlines() if ' = ' in line)
        name = fields.get('Path')
        if not name:
            continue
        parts = name.replace('\\', '/').split('/')
        if name.startswith(('/', '\\')) or re.match(r'^[A-Za-z]:', name) or '..' in parts:
            raise SystemExit('archive entry outside the archive: %r' % name)
        attrs = fields.get('Attributes', '')
        if fields.get('Symbolic Link') or re.search(r'(^|\s)-?l[r-][w-]', attrs):  # a Unix mode "lrwx..."
            raise SystemExit('archive entry is a link: %r' % name)
        names.append(name)
    if not names:
        raise SystemExit('empty archive: ' + path)
    os.makedirs(out, exist_ok=True)
    run(tool, 'x', '-y', '-o' + out, path)
    for dp, dn, fn in os.walk(out):
        for n in dn + fn:
            p = os.path.join(dp, n)
            if os.path.islink(p):
                raise SystemExit('archive made a link: ' + p)


SKIPPED = {'.exe', '.dll', '.ndll', '.so', '.dylib', '.bat', '.cmd', '.sh', '.ps1', '.vbs', '.lnk', '.pdb'}


def archive_mod(top):
    """The mod's own folder in an unpacked build: mods/<name>/ with its songs
    or data (the first, by name, if there are several)."""
    found = []
    for dp, dn, fn in os.walk(top):
        dn.sort()
        if os.path.basename(dp).lower() == 'mods':
            for d in dn:
                root = os.path.join(dp, d)
                if any(os.path.isdir(os.path.join(root, s)) for s in ('songs', 'data')):
                    found.append(root)
            dn[:] = []
    if not found:
        raise SystemExit('no mods/<name>/ with songs or data in the archive')
    root = found[0]
    for dp, dn, fn in os.walk(root):  # what no mod needs: programs and libraries
        for f in fn:
            if os.path.splitext(f)[1].lower() in SKIPPED:
                os.remove(os.path.join(dp, f))
    return root


def deflated_size(path):
    """What zipfile's deflate (level 6) makes of this file, measured: a chart can
    deflate to far less than the quarter the split guesses (an 11 GB .ghx of
    repeated blocks becomes 149 MB)."""
    co, n = zlib.compressobj(6, zlib.DEFLATED, -15), 0
    with open(path, 'rb') as fh:
        for chunk in iter(lambda: fh.read(1 << 22), b''):
            n += len(co.compress(chunk))
    return n + len(co.flush())


def pack(folder_path, folder_name, out_dir):
    """Zips folder_path as <folder_name>/..., split into parts under LIMIT."""
    files = []
    for dp, dn, fn in os.walk(folder_path):
        dn.sort()
        for f in sorted(fn):
            p = os.path.join(dp, f)
            with open(p, 'rb') as fh:
                if fh.read(24).startswith(b'version https://git-lfs'):
                    raise SystemExit('LFS content missing for ' + p)
            files.append(p)
    parts, zf, fh, n = [], None, None, 0
    base = 'GodsHand-mod-' + slug(folder_name)

    def open_part():
        nonlocal zf, fh, n
        n += 1
        path = os.path.join(out_dir, '%s-part%d.zip' % (base, n))
        fh = open(path, 'wb')
        zf = zipfile.ZipFile(fh, 'w', allowZip64=True)
        parts.append(path)

    open_part()
    count = 0
    for p in files:
        size = os.path.getsize(p)
        ext = os.path.splitext(p)[1].lower()
        stored = ext in STORED or packed_ghx(p)
        estimate = size if stored else size // 4
        if count and fh.tell() + estimate > LIMIT and not stored:
            estimate = deflated_size(p)  # only a file that would start a part is measured
        if count and fh.tell() + estimate > LIMIT:
            zf.close(); fh.close()
            open_part()
            count = 0
        arc = folder_name + '/' + os.path.relpath(p, folder_path).replace(os.sep, '/')
        zf.write(p, arc, compress_type=zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED, compresslevel=6)
        count += 1
    zf.close(); fh.close()
    if len(parts) == 1:
        single = os.path.join(out_dir, base + '.zip')
        os.replace(parts[0], single)
        parts = [single]
    for p in parts:
        if os.path.getsize(p) > 2_147_000_000:
            raise SystemExit('pack too big: ' + p)
    return parts


NOTES = (
    "Mod packs for God's Hand. Download the zips you want and put them in the game's mods/ folder: "
    "the game unpacks them the next time it starts (or press R in Freeplay). Packs split into -part1, "
    "-part2... must all be downloaded.\n\n"
    "Not all of these mods are by deatuamae67-crypto: some are, and the others belong to their original "
    "creators, who keep every right to them. They are shared so they can be played in God's Hand, and "
    "they are not covered by the game's license.")


RECIPE = 'make.txt'


def read_recipe(folder):
    """The steps of a local pack's make.txt: [kind, from, to] (see the top of this file)."""
    path = os.path.join(HERE, folder, RECIPE)
    steps = []
    if os.path.isfile(path):
        for line in open(path, encoding='utf-8'):
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            step = shlex.split(line)
            if len(step) != 3 or step[0] not in ('copy', 'convert') or '..' in step[1].split('/') + step[2].split('/'):
                raise SystemExit('%s: not copy "<from>" <to> or convert "<chart>" <to>: %s' % (path, line))
            if not os.path.exists(os.path.join(HERE, step[1])):
                raise SystemExit('%s: no modpacks/%s' % (path, step[1]))
            steps.append(step)
    return steps


def link_or_copy(src, dst):
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)
    return dst


GAME = None


def game():
    """The game, for its chart converter: GH_GAME, or built here once (a Linux runner)."""
    global GAME
    if GAME is None:
        GAME = os.environ.get('GH_GAME', '')
        if not GAME:
            root = os.path.dirname(HERE)
            build = os.path.abspath(os.path.join('modpack-work', 'game'))
            run(os.path.join(root, 'tools', 'ci_apt_install.sh'), 'libx11-dev', 'libxrandr-dev', 'libxinerama-dev',
                'libxcursor-dev', 'libxi-dev', 'libgl1-mesa-dev', 'libasound2-dev')
            run('cmake', '-S', root, '-B', build, '-DCMAKE_BUILD_TYPE=Release', '-DGH_BUILD_TESTS=OFF')
            run('cmake', '--build', build, '--target', 'godshand', '--parallel')
            GAME = os.path.join(build, 'godshand')
    return GAME


def stage(folder, steps, work):
    """The pack as it is zipped: its folder (but make.txt) and what the steps make."""
    top = os.path.join(HERE, folder)
    out = os.path.join(work, 'stage', folder)
    shutil.rmtree(os.path.join(work, 'stage'), ignore_errors=True)
    shutil.copytree(top, out, ignore=lambda d, names: [RECIPE] if os.path.samefile(d, top) else [], copy_function=link_or_copy)
    for kind, src, to in steps:
        src, dst = os.path.join(HERE, src), os.path.join(out, to)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if kind == 'convert':
            run(game(), '--convert', src, dst)
        elif os.path.isdir(src):
            shutil.copytree(src, dst, copy_function=link_or_copy, dirs_exist_ok=True)
        else:
            link_or_copy(src, dst)
    return out


def main():
    if len(sys.argv) > 2 and sys.argv[1] == '--local':
        out = os.path.abspath(sys.argv[3] if len(sys.argv) > 3 else '.')
        path = os.path.abspath(sys.argv[2].rstrip('/'))
        name = os.path.basename(path)
        if os.path.dirname(path) == HERE and name in read_list()[-1]:  # preserved
            raise SystemExit('pack needs an explicit record source: ' + name)
        steps = read_recipe(name) if os.path.dirname(path) == HERE else []  # a folder of modpacks/: its make.txt too
        for p in pack(stage(name, steps, out) if steps else path, name, out):
            print(p, os.path.getsize(p))
        if steps:
            shutil.rmtree(os.path.join(out, 'stage'), ignore_errors=True)
        return
    source, commit, folders, drive, local, archive, preserved = read_list()
    scheduled = [f for f in folders if f not in preserved]
    work = os.path.abspath('modpack-work')
    os.makedirs(work, exist_ok=True)
    if run('gh', 'release', 'view', TAG, check=False) != 0:
        run('gh', 'release', 'create', TAG, '--title', "God's Hand - mod packs", '--latest=false',
            '--target', os.environ.get('GITHUB_SHA', 'HEAD'), '--notes', NOTES)
    else:
        run('gh', 'release', 'edit', TAG, '--notes', NOTES)  # the text follows this file
    have = set(run('gh', 'release', 'view', TAG, '--json', 'assets', '-q', '.assets[].name', capture=True).split())

    def read_tsv(name):
        table = {}
        if name in have:
            run('gh', 'release', 'download', TAG, '-p', name, '-D', work, '--clobber')
            for line in open(os.path.join(work, name), encoding='utf-8'):
                if '\t' in line:
                    key, value = line.rstrip('\n').split('\t', 1)
                    table[key] = value
        return table

    manifest = {k: v.split() for k, v in read_tsv('mod-packs.txt').items()}
    state = read_tsv(STATE)

    # What each pack is built from now: the source folder's git tree (no file
    # content is needed for it), its Drive files, or this repository's folder's tree.
    repo = os.path.join(work, 'src')
    env = dict(os.environ, GIT_LFS_SKIP_SMUDGE='1', GIT_TERMINAL_PROMPT='0')
    reachable = os.path.isdir(repo)
    if any(f not in drive and f not in local and f not in archive for f in scheduled) and not reachable:
        # The source repository can be private: the workflow's token reads this
        # repository only. Then the packs made from it stay as the release has
        # them, and the others (Drive, this repository's folders) are made.
        reachable = run('git', 'clone', '--filter=blob:none', '--no-checkout', 'https://github.com/%s.git' % source, repo,
                        env=env, check=False) == 0
        if reachable:
            run('git', 'sparse-checkout', 'init', '--no-cone', cwd=repo, env=env)
        else:
            shutil.rmtree(repo, ignore_errors=True)
            print('::warning::%s cannot be read (private, or gone): the packs made from it stay as they are' % source, flush=True)
    current = {}
    for f in scheduled:
        if f in drive:
            current[f] = 'drive:' + ' '.join('%s=%s' % z for z in drive[f])
        elif f in archive:
            current[f] = 'archive:' + archive[f]
        elif f in local:
            # The folder's git tree, and those of what its make.txt takes.
            trees = [(run('git', 'rev-parse', '--verify', '--quiet', 'HEAD:modpacks/' + p, capture=True, check=False, cwd=HERE) or '').strip()
                     for p in [f] + [step[1] for step in read_recipe(f)]]
            current[f] = 'local:' + ' '.join(trees) if all(trees) else ''
        elif reachable:
            tree = (run('git', 'rev-parse', '%s:mods/%s' % (commit, f), capture=True, check=False, cwd=repo) or '').strip()
            current[f] = 'git:' + tree if tree else ''
        else:
            current[f] = ''  # not known: a published pack is kept

    def published(f):
        return f in manifest and all(n in have for n in manifest[f])

    for f in scheduled:
        if published(f) and f not in state and current[f]:
            state[f] = current[f]  # built before the state was kept: as it is now
    todo = [f for f in scheduled if not published(f) or (current[f] and state.get(f) != current[f])]
    unreadable = [f for f in todo if f not in drive and f not in local and f not in archive and not reachable]
    todo = [f for f in todo if f not in unreadable]
    gone = [f for f in manifest if f not in folders]
    print('packs to build:', todo or 'none', flush=True)
    if unreadable:
        print('::warning::packs not made, their source cannot be read:', ' '.join(unreadable), flush=True)
    print('packs to take off the release:', gone or 'none', flush=True)

    def write_manifest():
        with open(os.path.join(work, 'mod-packs.txt'), 'w', encoding='utf-8') as m:
            for f in folders:
                if f in manifest:
                    m.write(f + '\t' + ' '.join(manifest[f]) + '\n')
        with open(os.path.join(work, STATE), 'w', encoding='utf-8') as m:
            for f in folders:
                if f in state and f in manifest:
                    m.write(f + '\t' + state[f] + '\n')
        run('gh', 'release', 'upload', TAG, os.path.join(work, 'mod-packs.txt'), os.path.join(work, STATE), '--clobber')

    def drop_unused(names):
        """Release files no pack lists any more (a pack split differently, or gone)."""
        used = {n for f in manifest for n in manifest[f]}
        for n in names:
            if n not in used and n in have:
                run('gh', 'release', 'delete-asset', TAG, n, '-y', check=False)
                have.discard(n)

    if gone:
        old = [n for f in gone for n in manifest[f]]
        for f in gone:
            del manifest[f]
            state.pop(f, None)
        write_manifest()
        drop_unused(old)

    for folder in [f for f in todo if f in drive]:
        names = []
        for name, file_id in drive[folder]:
            out = os.path.join(work, name)
            fetch_drive(file_id, out)
            run('gh', 'release', 'upload', TAG, out, '--clobber')
            have.add(name)
            os.remove(out)
            names.append(name)
        old = manifest.get(folder, [])
        manifest[folder] = names
        state[folder] = current[folder]
        write_manifest()
        drop_unused(old)
    for folder in [f for f in todo if f in archive]:
        got = os.path.join(work, 'archive.bin')
        unpacked = os.path.join(work, 'archive')
        shutil.rmtree(unpacked, ignore_errors=True)
        fetch_drive(archive[folder], got, kinds=(SEVEN_SIG, ZIP_SIG))
        unpack_archive(got, unpacked)
        os.remove(got)
        parts = pack(archive_mod(unpacked), folder, work)
        shutil.rmtree(unpacked, ignore_errors=True)
        for p in parts:
            run('gh', 'release', 'upload', TAG, p, '--clobber')
            have.add(os.path.basename(p))
            os.remove(p)
        old = manifest.get(folder, [])
        manifest[folder] = [os.path.basename(p) for p in parts]
        state[folder] = current[folder]
        write_manifest()
        drop_unused(old)
    for folder in [f for f in todo if f in local]:
        steps = read_recipe(folder)
        # Its media are in Git LFS (.gitattributes): the checkout has their pointers.
        for p in [folder] + [step[1] for step in steps]:
            run('git', 'lfs', 'pull', '--include', 'modpacks/' + p + ('' if os.path.isfile(os.path.join(HERE, p)) else '/**'),
                cwd=os.path.dirname(HERE))
        parts = pack(stage(folder, steps, work) if steps else os.path.join(HERE, folder), folder, work)
        shutil.rmtree(os.path.join(work, 'stage'), ignore_errors=True)
        for p in parts:
            run('gh', 'release', 'upload', TAG, p, '--clobber')
            have.add(os.path.basename(p))
            os.remove(p)
        old = manifest.get(folder, [])
        manifest[folder] = [os.path.basename(p) for p in parts]
        state[folder] = current[folder]
        write_manifest()
        drop_unused(old)
    todo = [f for f in todo if f not in drive and f not in local and f not in archive]
    if todo:
        for folder in todo:
            run('git', 'sparse-checkout', 'set', '--no-cone', '/mods/' + folder + '/', cwd=repo, env=env)
            run('git', 'checkout', '-q', commit, cwd=repo, env=env)
            run('git', 'lfs', 'pull', '--include', 'mods/' + folder + '/**', cwd=repo)
            parts = pack(os.path.join(repo, 'mods', folder), folder, work)
            for p in parts:
                run('gh', 'release', 'upload', TAG, p, '--clobber')
                have.add(os.path.basename(p))
                os.remove(p)
            old = manifest.get(folder, [])
            manifest[folder] = [os.path.basename(p) for p in parts]
            state[folder] = current[folder]
            write_manifest()
            drop_unused(old)
            # Free the disk before the next mod.
            shutil.rmtree(os.path.join(repo, 'mods', folder), ignore_errors=True)
            shutil.rmtree(os.path.join(repo, '.git', 'lfs', 'objects'), ignore_errors=True)
    if not todo and not gone and STATE not in have:
        write_manifest()  # the state, kept from now on


if __name__ == '__main__':
    main()
