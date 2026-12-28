"""Exercise ordinary chart saves through the game and a fresh library scan."""
import base64
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


# gh::convertChartToBigit(CHART) before the legacy writer was retired from the CLI.
# The 200 ms hold starts after a tempo change. It is below a step only at 60 BPM.
CHART = {"song": {"song": "Legacy", "bpm": 120, "speed": 1, "shortHolds": True, "notes": [
    {"mustHitSection": True, "lengthInSteps": 16, "sectionNotes": [[100, 0, 0]]},
    {"mustHitSection": True, "lengthInSteps": 16, "changeBPM": True, "bpm": 60,
     "sectionNotes": [[2100, 1, 200]]},
]}}
GHB = base64.b64decode(
    "R0hCRwEAAAACAAAAAAAAAAIAAAAAAAAAAQAAAAEAAAAAAAgAAQAAAAAAAAAAAAEAAAAAAACXAAAA"
    "AAAAAHjalY4xC8IwEIX/y80ZWocOHZ0qqAgdpYSYHkmhTUJyHSTkv3uodZVO9457976XIXlnoM3f"
    "CWc0Sj9BwCMs0NaHSkAKiCNrVtZH6vw8JmgprijAeUJe7hmWNVE3UY+aJu+2+4zOkD25njCwr244"
    "5OO4/j6lNFYmiqiYWJWhiB1p2ipn8Hi7bJ5376b6x6mZM5TyAqg5WEYCAAAAAAAAAAMAAAAAAAAA"
    "BgAAAAAAAAAAqhVUAAAaAAAAAAAAAAAAAAAAAAAAAADf//v+fXhAD7////+lrP5vievgacnMkyHA"
)


# The same chart via writeGhn with autoCharted set.
GHAC = base64.b64decode(
    "R0hBQwMAAAAAAAAAAQAAAEAAAAAAAAAA6gAAANsBAAA8Nk7jKgEAAAAAAAANAAAAm89hezcBAAAA"
    "AAAAQvDybnjanZG9TgMxDMffxfMN4YQY7gmQgE5siMHNOdeIfClxQFF1746vUVsEYumUv3/+do6w"
    "HAJMdwOwZUcwwTMtqBsMMFtjrK6Om9BdzB6d0JhSDBRYmFjJYaPc9WL6WxgX6vKDWoHpXpid6elk"
    "vKlBvQtIRPOpb4hMry3R5gMQF5NPUYyjjOTpRbgaYJ+8RI9qHa54VOrseVCrZJqoa/mdubWW1M1f"
    "SLON4U+Ir4UfrazEuVJfxKArItHxRe8JuW/z/zA3VerD06dcdRtNNFaO+oD5UqjfeSenkggYf/zD"
    "mSlhGb+uIes3lsOUygACEwABIRN4gISvXwAAgNCs8w4BAwAAAAAAgISvXwAA"
)


def check_chart(path, repeated=()):
    song = json.loads(path.read_text(encoding="utf-8"))["song"]
    assert song.get("shortHolds") is True, song
    notes = [n[:3] for sec in song["notes"] for n in sec["sectionNotes"]]
    assert notes == [[100, 0, 0], *repeated, [2100, 1, 200]], notes


def main(build):
    game = build / "godshand"
    base = build / "fixtures"
    songs = base / "songs"

    def run(*args):
        print("Editor case", case, *args, flush=True)
        p = subprocess.run([game, "--base", base, *args], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, timeout=60)
        if p.returncode:
            raise RuntimeError(f"{case}: exit {p.returncode} from {p.args!r}\n{p.stdout}")
        return p.stdout

    for case in ("json", "ghc", "ghb", "failure", "conflict", "ghac", "precision",
                 "blank", "author", "block", "author-records", "block-records", "collision", "multiplier"):
        with tempfile.TemporaryDirectory(prefix="legacy-", dir=songs) as tmp:
            folder = Path(tmp)
            shutil.copyfile(songs / "ghx-fixture" / "Inst.wav", folder / "Inst.wav")
            # "chart" is a Normal difficulty whose stem differs from the folder.
            dest = folder / "chart.json"
            original = folder / "chart.GHB"
            args = ["--editor", "custom:songs/" + folder.name, "Normal", "--quit-after", "120"]
            if case == "blank":
                with tempfile.TemporaryDirectory() as output:
                    empty = Path(output) / "empty.json"
                    log = run(*args, "--editor-export", empty)
                    assert empty.is_file(), log
                    song = json.loads(empty.read_bytes())["song"]
                    assert song["bpm"] == 120 and not song.get("autochart")
                    assert song["notes"] and not any(s["sectionNotes"] for s in song["notes"])
                log = run(*args, "--editor-save-ghx")
                assert "individual unit notes" in log and not list(folder.glob("*.ghx")), log
                sidecar = folder / "Events.JSON"
                for raw, diagnostic in (
                    (b'{"song":{"events":[[0,[["Change Note Multiplier","3",""]]]]}}', "multipliers are forbidden"),
                    (b'{"song":', "cannot read external events.json"),
                    (b'{"song":{"events":[[0,[["Add Camera Zoom","1",""]]]]}}', "individual unit notes"),
                ):
                    sidecar.write_bytes(raw)
                    log = run(*args, "--editor-save-ghx")
                    assert diagnostic in log and sidecar.read_bytes() == raw, log
                    assert not list(folder.glob("*.ghx")) and not list(folder.glob("*.bak*"))
                continue
            if case in ("author", "block", "author-records", "block-records", "collision", "multiplier"):
                # "-records": Options > GHX layout's Records (GHX's own layout,
                # --ghx-layout records); otherwise the default, Split (3.0.5).
                records = case.endswith("-records")
                kind = case.removesuffix("-records")
                chart = json.loads(json.dumps(CHART))
                if kind == "block":
                    chart["song"]["notes"][0]["sectionNotes"].append([100, 0, 0])
                if case == "multiplier":
                    chart["song"]["events"] = [[0, [["Change Note Multiplier", "3", ""]]]]
                raw = json.dumps(chart).encode()
                dest.write_bytes(raw)
                ghx = folder / "chart.ghx"
                if case == "collision":
                    ghx.write_bytes(b"existing file")
                layout = ("--ghx-layout", "records") if records else ()
                log = run(*args, *layout, "--editor-save-ghx")
                assert dest.read_bytes() == raw and not list(folder.glob(".gh-save-*"))
                if case == "collision":
                    assert "already exists" in log and ghx.read_bytes() == b"existing file", log
                elif case == "multiplier":
                    assert not ghx.exists(), log
                    assert "multipliers are forbidden" in log, log
                else:
                    # Every note a record of its own (2.9.0: "every single note
                    # individually processed and saved"), the two at 100 ms of
                    # "block" too - never one note counting for both.
                    repeated = [[100, 0, 0]] if kind == "block" else []
                    assert "Saved chart.ghx" in log, log
                    if records:
                        assert ghx.read_bytes()[:4] == b"GHX1", log
                        with tempfile.TemporaryDirectory() as output:
                            exported = Path(output) / "restored.json"
                            subprocess.run([build / "ghx-edit", ghx, "export-json", exported], check=True, timeout=30)
                            check_chart(exported, repeated)
                        play = json.loads(subprocess.check_output([build / "ghx-paged-play", ghx,
                                          "--stream-events", "--event-digest"], timeout=30))
                        assert int(play["verified_notes"]) == int(play["loaded_notes"]) == 2 + len(repeated), play
                        assert int(play["misses"]) == int(play["skipped_notes"]) == 0, play
                    else:
                        # The split layout: the notes in a file of their own, a
                        # bit each. GHX's own tools read records alone, so the
                        # game reads it back, every note one of its own.
                        assert ghx.read_bytes()[:4] == b"GHXB", log
                        with tempfile.TemporaryDirectory() as output:
                            exported = Path(output) / "restored.json"
                            run("--convert", ghx, exported)
                            check_chart(exported, repeated)
                continue
            if case == "ghac":
                auto = folder / "Chart.GHAC"
                auto.write_bytes(GHAC)
                log = run(*args, "--editor-save")
                assert "Saved Chart.GHAC" in log, log
                assert auto.read_bytes().startswith(b"GHAC")
                assert (folder / "Chart.GHAC.bak").read_bytes() == GHAC
                assert [p for p in folder.iterdir() if p.suffix.lower() == ".ghac"] == [auto]
                assert not list(folder.glob("*.json"))
                continue
            if case == "precision":
                # The parsed float is above the tap threshold. Rounding it
                # to six decimals alone takes it just below the threshold.
                chart = {"song": {"song": "Rounding", "bpm": 120.00022, "notes": [
                    {"mustHitSection": True, "sectionNotes": [[100, 0, 124.87477111816406]]}]}}
                dest.write_text(json.dumps(chart), encoding="utf-8")
                log = run(*args, "--editor-save")
                assert "Saved chart.json" in log, log
                assert json.loads(dest.read_bytes())["song"]["shortHolds"] is True
                with tempfile.TemporaryDirectory() as output:
                    reopened = Path(output) / "reopened.json"
                    run(*args, "--editor-export", reopened)
                    song = json.loads(reopened.read_bytes())["song"]
                    assert song["notes"][0]["sectionNotes"][0][2] == 124.874771, song
                continue
            if case == "json":
                dest.write_text(json.dumps(CHART), encoding="utf-8")
            elif case == "ghc":
                source = folder / "source.txt"
                source.write_text(json.dumps(CHART), encoding="utf-8")
                run("--convert", source, folder / "chart.ghc")
            else:
                original.write_bytes(GHB)
                (folder / "chart.GHB.bak").write_bytes(b"first backup")
                (folder / "other.ghb").write_bytes(GHB)
                if case == "failure":
                    dest.mkdir()
                elif case == "conflict":
                    shutil.copyfile(base / "plain.ghx", folder / "chart.ghx")
                else:
                    dest.write_text('{"song":{"song":"Old","bpm":120,"notes":[]}}', encoding="utf-8")
            log = run(*args, "--editor-save")
            if case in ("failure", "conflict"):
                expected = "Could not save" if case == "failure" else "would hide this JSON"
                assert expected in log, log
                assert original.read_bytes() == GHB and not (folder / "chart.GHB.bak2").exists()
                if case == "conflict":
                    assert not dest.exists()
                    assert (folder / "chart.ghx").read_bytes() == (base / "plain.ghx").read_bytes()
                continue
            assert "Saved chart." in log, log
            if case == "ghb":
                assert not original.exists()
                assert (folder / "chart.GHB.bak").read_bytes() == b"first backup"
                assert (folder / "chart.GHB.bak2").read_bytes() == GHB
                assert (folder / "other.ghb").read_bytes() == GHB
                assert "Old" in (folder / "chart.json.bak").read_text(encoding="utf-8")
            if case == "ghc":
                assert (folder / "chart.ghc.bak").is_file() and not dest.exists()
            else:
                check_chart(dest)
            with tempfile.TemporaryDirectory() as output:
                reopened = Path(output) / "reopened.json"
                run(*args, "--editor-export", reopened)
                check_chart(reopened)
    print("Ordinary editor round trips, fallback precedence and failed saves passed")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
