"""Read real Python GHX archives through the ordinary editor and paged game."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
from unittest.mock import patch


def run(*args, reject=False):
    result = subprocess.run(list(map(str, args)), capture_output=True, timeout=180)
    if result.returncode != (1 if reject else 0):
        raise RuntimeError(f"{args} returned {result.returncode}: {result.stderr[-500:]}")
    return result.stdout


def make_chart(root, name, notes):
    file = root / (name + ".json")
    section = {"mustHitSection": True, "sectionNotes": notes}
    doc = {"song": {"song": name, "bpm": 120, "speed": 1, "keyCount": 4, "notes": [section]}}
    file.write_text(json.dumps(doc, separators=(",", ":")), encoding="utf-8")
    ordered = hashlib.sha256()
    for note in notes:
        data = json.dumps(note, separators=(",", ":")).encode()
        ordered.update(struct.pack("<II", 0, len(data)))
        ordered.update(data)
    return file, ordered.hexdigest()


def build(src, target, total, digest, tag=None):
    import ghx
    import ghx_binary_entropy
    import ghx_paged
    import ghx_record_dictionary
    import validate_paged

    def pack():
        ghx_paged.pack(src, target, "absolute", 8388608, 16, True, total, False, True)

    if tag is None:
        pack()  # The unmodified Absolute search from the original regression.
        tag = 40
    else:
        def choose(raw, profile):
            if tag == 0:
                return 0, raw
            encode = {35: ghx_record_dictionary.encode, 40: ghx_binary_entropy.encode}[tag]
            return tag, encode(raw)
        with patch.object(ghx, "compress", choose):
            pack()
    checked = validate_paged.validate(target, total)
    if checked["actual_notes"] != total or checked["record_sha256"] != digest:
        raise RuntimeError("archive differs from independently framed records")
    with ghx_paged.PagedReader(target) as reader:
        if reader.block_count != 1 or reader.block_payload(0)[0] != tag:
            raise RuntimeError(f"fixture did not exercise codec {tag}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--upstream", type=Path, required=True)
    args = parser.parse_args()
    sys.path.insert(0, str(args.upstream.resolve()))
    edit = args.engine.resolve() / "ghx-edit"
    play = args.engine.resolve() / "ghx-paged-play"
    rng = random.Random(921)

    def verify_copy(src, target, n):
        exported = target.with_suffix(".export.json")
        run(edit, "--max-notes", n, target, "export-json", exported)
        if json.loads(exported.read_bytes()) != json.loads(src.read_bytes()):
            raise RuntimeError("editor changed source metadata, order or notes")

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        # This nonchronological source is a storage test only.
        notes = [[int(rng.randrange(100) == 0), 1, 0] for _ in range(20000)]
        src, digest = make_chart(root, "absolute", notes)
        target = root / "absolute.ghx"
        build(src, target, len(notes), digest)
        verify_copy(src, target, len(notes))
        print(f"Absolute selected 40, all {len(notes)} records exported, {digest}", flush=True)

        # One tap per occurrence, including coincident heads and a partial last page.
        notes = [[100, rng.randrange(2), 0] for _ in range(4097)]
        src, digest = make_chart(root, "ordered", notes)
        baseline = None
        for tag in (0, 35, 40):
            target = root / f"codec-{tag}.ghx"
            build(src, target, len(notes), digest, tag)
            verify_copy(src, target, len(notes))
            args_play = ["--max-notes", len(notes), "--page-records", 127,
                         "--stream-events", "--event-digest"]
            stats = json.loads(run(play, target, *args_play))
            if (stats["verified_notes"] != len(notes) or stats["loaded_notes"] != len(notes)
                    or stats["skipped_notes"] or int(stats["judged"]) != len(notes)
                    or int(stats["misses"]) or stats["individual_events"] != len(notes)
                    or len(stats["event_sha256"]) != 64):
                raise RuntimeError(f"gameplay lost, grouped or duplicated taps: {stats}")
            if baseline is None:
                baseline = stats["event_sha256"]
            if stats["event_sha256"] != baseline:
                raise RuntimeError("event order or identity changed")
            bad = root / "damaged.ghx"
            data = bytearray(target.read_bytes())
            # Compact revision 4 starts at 8, followed by tag and two varints.
            pos = 9
            for _ in range(2):
                while data[pos] & 128:
                    pos += 1
                pos += 1
            data[pos] ^= 1
            bad.write_bytes(data)
            run(play, bad, *args_play, reject=True)
            print(f"codec {tag}: {len(notes)} independent tap events, {baseline}", flush=True)


if __name__ == "__main__":
    main()
