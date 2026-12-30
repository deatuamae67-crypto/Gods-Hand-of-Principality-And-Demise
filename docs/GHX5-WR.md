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
