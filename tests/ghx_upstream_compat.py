"""Reopen real 2.8.0 listed output using the fork's editor and gameplay."""
import json
from pathlib import Path
import struct
import sys
import tempfile

from ghx_production_codecs import make_chart, run


def main(writer, engine):
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        count = 131073
        notes = [[100 + 4*(i//64), (i//64) % 4, 0] for i in range(count)]
        src, _ = make_chart(folder, "listed", notes)
        target, exported = folder/"listed.ghx", folder/"export.json"
        saved = run(writer, src, target)
        rows, blocks = map(int, saved.split())
        data = target.read_bytes()
        if (rows != count or blocks < 2 or data[:8] != b"GHX1\x03\0\0\0"
                or data[-52:-48] != b"GHP3" or data[8:13] != b"BLK1\x23"):
            raise RuntimeError(f"unexpected listed fixture {rows}, {blocks}, {data[:16]!r}")
        edit, play = engine/"ghx-edit", engine/"ghx-paged-play"
        run(edit, "--max-notes", count, target, "export-json", exported)
        sections = json.loads(exported.read_bytes())["song"]["notes"]
        restored = [note for section in sections for note in section["sectionNotes"]]
        if restored != notes:
            raise RuntimeError("listed occurrence mismatch")
        options = ["--max-notes", count, "--page-records", 127, "--stream-events", "--event-digest"]
        stats = json.loads(run(play, target, *options))
        for key in ("verified_notes", "loaded_notes", "judged", "individual_events"):
            if int(stats[key]) != count:
                raise RuntimeError(f"lost {key} in listed playback")
        if stats["skipped_notes"] or int(stats["misses"]):
            raise RuntimeError("listed tap skipped or missed")
        run(play, target, "--max-notes", count-1, reject=True)
        damaged = bytearray(data)
        # Flip a digest byte in the second physical BLK1 block.
        second = 8 + 52 + struct.unpack_from("<I", data, 8+16)[0]
        if data[second:second+4] != b"BLK1":
            raise RuntimeError("no second physical block")
        damaged[second+20] ^= 1
        bad = folder/"bad.ghx"
        bad.write_bytes(damaged)
        run(play, bad, *options, reject=True)
        if target.read_bytes() != data:
            raise RuntimeError("source changed")
        print(f"2.8.0 listed revision 3, codec 35, {blocks} blocks, {count} matched records and events, two clean refusals")


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
