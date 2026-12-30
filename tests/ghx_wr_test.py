"""Exercise the WR profile at export and again in the engine."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from ghx_explicit import source, encode, verify

reader = Path(sys.argv[1]).resolve()
base = json.loads(Path(sys.argv[2]).read_text())
with tempfile.TemporaryDirectory() as work:
    src = Path(work)/"input.json"
    dest = Path(work)/"case.wr.gxt.ghx"
    base["song"]["notes"].extend([
        {"changeBPM": True, "bpm": 180, "sectionNotes": []},
        {"sectionNotes": [[500.125, 3, 0]]}
    ])
    for key in ["ok", "events", "repeat", "lane", "type", "missingBPM", "negative"]:
        chart = copy.deepcopy(base)
        song = chart["song"]
        row = song["notes"][0]["sectionNotes"][0]
        if key == "events": song["events"] = [[0, [["Change Note Multiplier","2",""]]]]
        if key == "repeat": song["repeat"] = 2
        if key == "lane": row[1] = 8
        if key == "type": row.append("custom")
        if key == "missingBPM": del song["notes"][1]["bpm"]
        if key == "negative": row[0] = -1
        src.write_text(json.dumps(chart))
        try:
            raw, meta = source(src, strict=True)
        except ValueError:
            assert key != "ok"
            song.pop("repeat", None)
            src.write_text(json.dumps(chart))
            raw, meta = source(src)
            if key == "repeat":
                meta["song.json"] = b'{"song":"probe","bpm":120,"repeat":2}'
        else:
            assert key == "ok"
        data = encode(raw, meta)
        verify(data, raw, meta)
        dest.write_bytes(data)
        code = subprocess.run([reader, dest, "4"]).returncode
        assert code == (0 if key == "ok" else 7), (key,code)

    for keys in (1, 4, 1024, 0, 1025, 1.5):
        chart = copy.deepcopy(base)
        chart["song"]["keyCount"] = keys
        valid = keys in (1, 4, 1024)
        for section in chart["song"]["notes"]:
            for note in section["sectionNotes"]:
                note[1] = 2*keys-1 if valid else 0
        src.write_text(json.dumps(chart))
        try:
            raw, meta = source(src, strict=True)
        except ValueError:
            assert not valid
            raw, meta = source(src)
        else:
            assert valid
        data = encode(raw, meta)
        verify(data, raw, meta)
        dest.write_bytes(data)
        code = subprocess.run([reader, dest, "4"]).returncode
        assert code == (0 if valid else 7), (keys, code)
