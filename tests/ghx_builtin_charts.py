"""Check ordinary and strict desktop playback on the game's own song difficulties."""
import json
from pathlib import Path
import sys
import tempfile

from ghx_production_codecs import run


def benchmark(engine, upstream):
    totals = dict.fromkeys(("json", "thr", "ghc", "ghb", "ghn", "ghx", "ghxs"), 0)
    cases = notes = 0
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / "charts"
        run(engine/"ghx-builtin-charts", root)
        sources = sorted(root.glob("*.json"))
        for src in sources:
            document = json.loads(src.read_bytes())
            count = sum(len(s["sectionNotes"]) for s in document["song"]["notes"])
            assert count > 0
            strict = src.with_suffix(".ghxs")
            data = json.loads(run(sys.executable, upstream/"strict_storage_research.py",
                                  "build", src, strict, "--engine-v10", "--max-notes", count))
            assert data["ghxs_version"] == 10 and data["outer_mode"] in (0, 2, 4)
            assert data["occurrence_conformance"]["source_occurrences_compared"] == count
            ordinary = src.with_suffix(".ghx")
            repacked = src.with_suffix(".repacked.ghxs")
            original = ordinary.read_bytes()
            report = json.loads(run(sys.executable, upstream/"strict_storage_research.py",
                                    "build", ordinary, repacked, "--engine-v10", "--max-notes", count))
            assert report["ghxs_version"] == 10 and report["explicit_ids"] == count
            assert ordinary.read_bytes() == original
            events = []
            for archive in (ordinary, strict, repacked):
                before = archive.read_bytes()
                restored = archive.with_suffix(archive.suffix + ".json")
                run(engine/"ghx-edit", archive, "export-json", restored)
                assert json.loads(restored.read_bytes()) == document, src.name
                play = json.loads(run(engine/"ghx-paged-play", archive, "--max-notes", count,
                                      "--page-records", 97, "--stream-events", "--event-digest"))
                assert int(play["verified_notes"]) == int(play["loaded_notes"]) == count, src.name
                assert int(play["judged"]) + int(play["opponent_hits"]) == count, src.name
                assert int(play["skipped_notes"]) == int(play["misses"]) == 0, src.name
                assert archive.read_bytes() == before
                events.append((play["event_sha256"], play["score"]))
            assert events[0] == events[1] == events[2], src.name
            sizes = {k: src.with_suffix("." + k).stat().st_size for k in totals}
            print(src.stem, count, sizes)
            for k, size in sizes.items():
                totals[k] += size
            cases += 1
            notes += count
    assert cases >= 14 and notes > 0
    print(json.dumps({"difficulties": cases, "notes": notes, "bytes": totals}, sort_keys=True))


if __name__ == "__main__":
    benchmark(*map(Path, sys.argv[1:]))
