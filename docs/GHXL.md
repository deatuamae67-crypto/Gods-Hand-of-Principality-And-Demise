# GHXL0001 experimental transport

A separate experimental profile for loose files named *-layered.ghx. It does not change GHX1. Each block contains Zstandard frames without requiring external tools.

All fields are little endian. Eight ASCII magic bytes GHXL0001 precede a uint32 JSON byte length (up to 64 MiB) and UTF-8 manifest. The root holds a types string array and a Psych song object with notes sections. Each sectionNotes is a single object in an array with __gh_stream equal to the zero-based section index. No total is declared. Verify an external digest for the complete file since truncation on a block boundary can leave a valid shorter stream.

Blocks through EOF have a packed <HBHId header (section uint16, width uint8, depth uint16, compressed byte size uint32, anchor ms binary64) then one Zstandard frame. Sections are nondecreasing; zero-note files with valid sections are accepted. Each intermediate result is a concatenation of 1–32 complete byte-identical frames. Check every byte before sharing decoding work. No dictionary, repeat field, pointer or note generator. Max 512 levels, 1 MiB per frame output (compressed size up to Zstd bound), 600000 aggregate levels. Never expand a full nested chart. Native limits also include 64 GiB cumulative frame decoding work and one million decoded rows after grouping.

Width 1 uses the high five bits for a delta in 1/1024 ms ticks from the preceding time (block starts at anchor). Bit 2 selects the section-relative side and bits 1–0 the lane. A nested block must decode to identical zero-delta taps. Width 16 is flat <dBfBBB (ms, noteData 0–255, hold ms, type index starting at 1 or 0 for none, alt, zero). Every decoded entry has a separate ordinal. For random lookup binary search cumulative ends. Peak NPS includes both sides, counts heads only and uses half-open 1000 ms windows.

The engine adapter groups identical entries into Count values for playback while preserving individual note timings and short holds. It does not execute individual judgements at astronomical rates. This is an experimental reader, without leaderboard approval.
