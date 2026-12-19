"""Cross-reader GHXO v6 gate using the pinned standalone GHX implementation."""
import argparse
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--upstream", type=Path, required=True)
    args = parser.parse_args()
    binary = args.engine.resolve() / "ghx-embedded-ordinal-research-test"
    sys.path.insert(0, str(args.upstream.resolve()))
    import ordinal_index_research as old
    import strict_storage_research as storage
    import explicit_ordinal_research as explicit

    def run(*argv, data=None, accepted=True):
        result = subprocess.run([str(binary), *map(str, argv)], input=data,
                                capture_output=True, text=True, timeout=120)
        if accepted:
            assert result.returncode == 0, (argv, result.stderr)
            return result.stdout.splitlines()
        assert result.returncode != 0, (argv, result.stdout)

    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        src, archive = root / "notes.json", root / "strict.ghxo"
        sections = [[b"[1.20,0,0]", b"[1.20,0,0]", b"[2,1,0]"] * 180,
                    [], [b"[5.000,2,0]", b"[6,3,0]"] * 260]
        expected = [(s, n) for s, group in enumerate(sections) for n in group]
        src.write_bytes(b'{"song":{"notes":[' + b','.join(
            b'{"sectionNotes":[' + b','.join(group) + b']}' for group in sections) + b']}}')
        count = len(expected)
        storage._json_candidate(src, archive, count, 256, "standard", old.signature_path(src))
        digest = hashlib.sha256()
        for sec, note in expected:
            digest.update(struct.pack("<II", sec, len(note)))
            digest.update(note)
        sha = digest.hexdigest()
        with explicit.View(archive) as view:
            audit = view.audit()
            assert audit["record_sha256"] == sha and audit["explicit_ids"] == count
        request = "".join(f"{i}\n" for i in list(range(count)) + list(reversed(range(count))))
        for auth in (0, 1 << 20):
            lines = run(archive, count, auth, data=request)
            assert lines[0].split() == ["6", str(count), sha]
            ordinals = list(range(count)) + list(reversed(range(count)))
            assert len(lines) == len(ordinals) + 1
            for line, i in zip(lines[1:], ordinals):
                block, first, n, headers, sec, note = line.split()
                assert int(first) <= i < int(first) + int(n)
                assert 1 <= int(headers) <= 4096
                assert (int(sec), bytes.fromhex(note)) == expected[i]
        proof = run("--verify-individual-notes", archive, count, sha)[0].split()
        assert proof[:4] == ["individual", "6", str(count), str(count)]
        run("--verify-individual-notes", archive, count, "0" * 64, accepted=False)
        run(archive, count - 1, accepted=False)

        original = archive.read_bytes()
        magic, version, prefix, index_bytes = struct.unpack("<4sIQQ", original[-24:])
        assert magic == b"GHXO" and version == 6 and prefix + index_bytes + 24 == len(original)
        index = original[prefix:-24]
        assert index[:4] == b"GHO3"
        # GHO3's three canonical varints precede both source bindings.
        pos = 5
        for _ in range(3):
            while index[pos] & 128:
                pos += 1
            pos += 1
        for label, offset, rehash in (("checksum", len(index)-1, False),
                                      ("prefix-binding", pos, True),
                                      ("record-binding", pos+32, True)):
            bad = bytearray(index)
            bad[offset] ^= 1
            if rehash:
                bad[-32:] = hashlib.sha256(bad[:-32]).digest()
            path = root / (label + ".ghxo")
            path.write_bytes(original[:prefix] + bad + original[-24:])
            run(path, count, accepted=False)
        bad = root / "wrong-version.ghxo"
        bad.write_bytes(original[:-20] + struct.pack("<IQQ", 5, prefix, index_bytes))
        run(bad, count, accepted=False)
        print(f"GHXO v6: {count} explicit occurrences, {4*count} ordinal comparisons, 6 refusal cases passed")

if __name__ == "__main__":
    main()
