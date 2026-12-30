# GHX v5 explicit WR profile

Use the bundled GXT2 reader and Python 3.9 or later.

    python tools/ghx_explicit.py input.json song.wr.gxt.ghx
    python tools/ghx_explicit.py input.json song.wr.gxt.ghx --verify

Keep the full suffix. Verification compares each decompressed 40-byte record
with the supplied source in order, including identical rows. Blocks use
standard zlib DEFLATE without a note-specific transform. Classic charts support 1 to 1024 keys per side. Set song.keyCount
(default 4). Raw lanes range from 0 to twice the key count minus one.
Strict playback honours the chart key count even with extra keys disabled.
There is no ten-million-note cutoff. The resident reader still requires
enough RAM, 32-bit section offsets and a GXT2 file smaller than 4 GiB. Use positive BPM values and
nonnegative timestamps. Hold lengths must survive conversion to float32.

Song fields: song, keyCount, bpm, speed, needsVoices and notes. Section fields:
sectionNotes, mustHitSection, lengthInSteps, sectionBeats, changeBPM, bpm,
altAnim and gfSection. Unknown fields, events, custom note types and extra
note fields fail export. The engine independently validates the stored profile
and disables note multiplication and jack generation for this suffix.

A local profile is not leaderboard approval. Use an unmodified game without
external scripts and retain the original chart, exported file and playback
video with a visible note counter. The exporter cannot establish authorship,
musical alignment, the absence of generation before export, or compliance
with an external list's interpretation of compressed spam. Renaming GHX5D or
Maximum v4 does not convert it to this profile.

## Sequential archive (.ghx5wr)

Full GHX builds load this profile in Freeplay. Put song.ghx5wr beside
Inst.wav in songs/song/. Keep notes globally ordered by time. Equal times
are allowed. Opening verifies the complete stream before playback and
indexes compressed frames. Section and page indexes can spill to disk.
The file does not declare a total. Gameplay uses 64-bit note ordinals and
32-bit section indexes, and still enforces active-window memory budgets.
An explicit GHX_MAX_NOTES setting is respected. Each JSONL line is a song header, a section object or
a single note belonging to the current section. Example:

    {"song":"probe","keyCount":1024,"bpm":120}
    {"mustHitSection":true}
    [100,2047,0]
    [100,2047,0]
    {"changeBPM":true,"bpm":180}
    [200,0,0]

    python tools/ghx_wr_stream.py song.ghx5wr --source song.jsonl --create
    python tools/ghx_wr_stream.py song.ghx5wr --source song.jsonl

The file starts with GHX5WR01. Each zlib frame has a one-byte tag
(H song, S section, N notes), then two little-endian uint32 byte sizes
(raw, compressed). Note frames store up to 8192 consecutive binary64
timestamps, uint16 raw lanes and binary64 durations as interleaved triples.
E with zero sizes ends the stream followed by SHA-256 over the magic and
every nonterminal frame header and its uncompressed payload. No count,
back-reference between frames or note generator is used.
