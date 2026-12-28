GHX v0.15 native reader and codecs 0–19, copied without changes from the owner's GHX repository commit `2d0c88ec596070b130b151f056557a972ff73270`.
https://github.com/deatuamae67-crypto/GHX---Gods-Hand-Extreme-Chart/tree/2d0c88ec596070b130b151f056557a972ff73270/native

The temporal reader from the same commit is now included. The fork adds `RecordAddress`, `PagePosition` and `TemporalReader::page` for bounded continuation inside a block. Other temporal functionality is retained.

Revision-3 reader and paged temporal directory support ported from upstream
5be9919434a2b5e5093eea6c80f769ebcd85fe73. Fork-specific verified-block
snapshots, exact editor transforms, JSON/event validation and resumable
physical record pages are retained. Codec extensions and paged writer
are separate integration tasks; this is not a complete upstream sync.

Codec implementation (IDs 0–23) synchronized verbatim with standalone
GHX ab5ee41be3e0247e4fc499251754a48de28f3f61: codec/encoder headers and
sources, raw_lzma.hpp and context_model.hpp. Fork-specific reader,
writer, temporal cursors and metadata/editor features are preserved.
The forced codec test independently constructs explicit raw records and
checks exact roundtrips for each supported ID, plus the absolute profile.

Codec implementation synchronized to standalone 71d28b8e5f2e875141fbee4934afc5461d2b5719. Forced standalone block roundtrips now cover IDs 0–26; the trained-model decoder (27) requires a manifest model bank and is not yet admitted by the fork's archive reader. Revision 4/5 header integration is separate.

Section-paged revision 6/7 reader synchronized to standalone ad9a3481154093d7457dc7775f7d1f236d0e448d. Retains the fork's addressed visits, verified raw buffers, SAX note validator and integer bounds. Separate section directory and one-page cache; full admission checks unused pages. Low-level temporal queries support 6/7, while resident import, gameplay and editor explicitly reject until their metadata adapters are implemented. No revision 6/7 writer yet.

Codec/encoder implementation and helper headers synchronized to standalone 1637184a80e2feee028666b51d3b86d7d9625417. Adds codec 30 exact higher-order predictors, upstream decoder entry bounds and checked training arithmetic. Compatibility aliases preserve existing fork callers. Standalone archive revision 8 grouped directories are NOT integrated by this codec-only change; existing fork reader/writer, section paging, temporal cursors and verified record visits remain intact. Codec-level tests cover polynomial/duplicate heads, previous Absolute profile and uint64 normalization limits.

Revision 8 grouped directory reading ported from standalone 1637184a80e2feee028666b51d3b86d7d9625417. Wire revision 8 is distinguished from base layout 4–7; full group-table SHA-256, every group payload and canonical page extent are checked at admission. Existing verified snapshots, addressed records and section-page validation remain. Native grouped output is not implemented in this change. Independent fixtures cover all base layouts and group widths, cross-group queries and corrupted last groups.

Security changes from standalone 3c6be034309e3eae16f16772c439699f59ff2d0b: validate the entire trained model bank on every direct trained decode; apply the upstream RapidJSON 1.1.0 stack-pointer compatibility fix to build-local headers. Dedicated Clang ASan/UBSan/libFuzzer workflow covers codec, model bank, archive and JSON input with bounded corpora. Fork-specific archive and JSON harnesses use the actual reader APIs, not unsupported standalone hierarchy/edit-plan interfaces. Fuzz results from the standalone repository do not certify the fork.

## Selective engine upstream port (2026-12-16)

Compared with engine upstream `dc109b5f999dc3353d086c4db71682d5464bc9c0` (integration commit `a4801a20`, Discord fix `ef5d4829`). Port the in-place column decoder and conservative allocation-free numeric-note validation while retaining the fork's SAX/DOM, event validation, GHXO research, temporal paging, writer and security checks. The engine's own SHA-256 implementation now has upstream runtime hardware dispatch with portable fallback; GHX's OpenSSL verification path is unchanged. The Discord startup regression test now waits for READY before publishing a status.

Do not import count-chart expansion, grouped gameplay scoring or automatic legacy conversion into individual-note verification. A file produced from a multiplier is not proof of independently saved original occurrences. The original engine's integrated save/converter UI and build shims require separate compatibility work; this port does not replace the fork's editor or enable GHXS v10. Test gates must pass before merging.

## Ordinary GHX codec compatibility

The game uses the codec dispatcher from God's Hand 2.8.0 at
`dc109b5f999dc3353d086c4db71682d5464bc9c0`. It includes the record dictionary
(35) and binary record entropy (40). The existing binary decoder is shared
by the game and research targets. The optional selector can still try the
experimental tag 41. Ordinary GHX rejects 41. Neither of the two restored
decoders changes the strict GHXO frame allowlist, authoring policy, or how
many notes are credited.

The ordinary codec test uses fixed Python vectors with distinct section
numbers, repeated notes and exact decimal spellings. The cross-reader job
packs the original 20,000-note Absolute regression and compares the game
event streams for 4,097 taps with codecs 0, 35 and 40. The unordered
Absolute input exercises storage and export only.

## Portable playback in the fork

The compatibility headers and implementations under `shim/` come from
the original engine at `dc109b5f999dc3353d086c4db71682d5464bc9c0`.
Use the upstream lexical string handling in the portable configuration and
retain the fork's bounded numeric parsing and verification. Only the decoder
is linked in this configuration. The full desktop configuration keeps its
existing RapidJSON path, native compression libraries and writer.

## Pulseforge Rewrite 2.9.0 (2026-12-19)

`Reader::block_offset` is public: the engine's run reader
(`src/ghx_listed.cpp`) reads frames of revisions 1 to 3 itself, checking
each as `Reader::read_frame` does, so that a block repeated byte for byte
is checked once and a codec 35 block of one record is checked without
laying its records out. Nothing else here changed.

At the owner's request (2026-12-19: the "charts made in sniff" made into
GHX "so that they are real"), the engine writes a chart whose notes count
for more than one (stacks, a count chart's cells) with each of them a
record of its own (`src/ghx_listed.cpp`): no record counts for more than
the one note it is. A chart of unit notes keeps the verified writer.

## Standalone a027d54 (2026-12-22)

The standalone repository's work of December 9 to 22 (pull requests 13
to 20) was brought in selectively, as a full merge clashed with the
fork's own reader API in about 63 places:

- `src/codec.cpp` and `src/encoder.cpp` match `a027d54`, with the fork's
  `encodes_codec`, its portable-codec guard around raw LZMA and its
  `parse_ieee_token` fallback kept: the automatic profile
  (`CompressionProfile::automatic`), integer records decoded in one pass
  into a fixed buffer, the tuned Absolute candidates and codec 35
  dictionary records.
- `include/ghx/codec.hpp` and `include/ghx/encoder.hpp` are merged: the
  `automatic` profile and `manifest_dictionary` (byte for byte the
  standalone Python `MANIFEST_DICTIONARY`, 352 bytes).
- `src/note_shape.hpp` is new, copied from `a027d54`.
- The preset-dictionary manifest (footer `GHXD`) is read by every build:
  the full one through zlib's `inflateSetDictionary`, the portable one
  through miniz's `tinfl` with the dictionary laid in the output window
  first (its DICTID and Adler-32 checked). Only the full build writes it,
  as the standalone writer does: with the automatic profile, a manifest
  of at most 1 MiB, when it is smaller than `GHXZ`.
- `src/reader.cpp`, `src/writer.cpp` and `src/temporal.cpp` otherwise
  keep the fork's code.

The engine now writes large charts with the automatic profile (the
standalone writer's default) and small ones with both maximum and
automatic, keeping the smaller file; `GHX_COMPRESSION` still picks one.

## Pulseforge Rewrite 2.9.1 (2026-12-22): charts read from a .zst

A local change, not upstream: `ghx::set_source_opener` in
`include/ghx/reader.hpp` and `src/reader.cpp`. Every `ghx::Reader` (the
`TemporalReader` prefetch workers too) asks the opener the engine set for
its file before opening it, and reads from the `std::streambuf` that comes
back when there is one, with `badbit` exceptions on, so that a damaged
frame stops the read with its own message. The engine's opener
(`src/ghx_chart.cpp`) answers for `<chart>.ghx.zst` only: zstd's seekable
format read in place, frame by frame, each frame's checksum checked
(`src/zst_file.cpp`), so a chart packed for a release is played without
being unpacked first. Anything else opens the file as before.

## Pulseforge Rewrite 2.9.1 (2026-12-22): note counts past 2^64

A local change, not upstream: the root's `"notes"` of a revision-3 file may
be a number past 2^64 (whole digits only, 4,096 at most; JSON keeps it as
text). `ghx::Reader` then gives `declared_notes()` as 2^64 - 1 and keeps the
number itself, every digit, in `declared_notes_text()`; any other number
reads as before. `src/writer.cpp` copies a file's count through
`declared_notes_text()`, so rewriting a file keeps it. The engine counts
the notes it reads with no top (`src/count.hpp`) and checks them against
that number: every note is still a record of its own, only the count is
longer than 64 bits.

## Standalone 4cf43c6 (2026-12-22)

The standalone repository's pull request 21 ("Shrink automatic GHX1 mod
charts and accelerate exact decimal reads", commits `2a0db26` and
`ea31af9`):

- `src/codec.cpp`, `src/encoder.cpp` and `src/note_shape.hpp` take its
  changes as they are: `detail::DecodedShape` (the outer decode says when
  every field of its records was built from checked numeric coefficients),
  a literal's tag and length written in one append, a bounded reservation
  for long decimal columns, and the automatic encoder's extra trials
  (Zstandard level 19, and raw LZMA2 extreme in the full build, for a
  winning timestamp stream; level 19 for a winning ID 8 packet). The fork's
  portable guard keeps raw LZMA out of the portable build.
- `src/reader.cpp` keeps the fork's code and takes the ideas: the compact
  note check accepts a fourth field of `null` or one digit, and
  `read_block` and the parallel validator skip `note_shape` for a block
  whose decode proved its JSON. A cache hit, a trained block and anything
  unproven are validated as before; hashes, framing, counts, sections,
  ordering and time bounds are checked for every record either way.
- `src/temporal.cpp` keeps the fork's accumulator and queries, with the
  ideas ported. `TemporalBoundsAccumulator` keeps nonnegative fixed-point
  taps (sustain spelled `0`) as their lowest and highest tokens until
  `finish()`, beside its int64 path and the exact path, and merges the
  three there. `query` and `page` in starts mode read only a note's first
  number (no sustain arithmetic), and with integer window ends only its
  integer part (`fixed_floor`, which also refuses a leading zero, so it
  takes exactly the spellings `Time::parse` takes without an exponent).
- A local addition: binary columns (IDs 16 to 26) also prove a packed
  sustain column, and a packed lane column whose values all have scale
  zero. Their literals are `NumberText::format` of range-checked integers,
  as the packed timestamp column's are upstream.

Ten mod charts (7.26 million notes, packed as the engine saves large
charts): 58% of the notes are in proven blocks, and verified full reads
took 2,225 ms instead of 2,699 (up to 1.83 times faster). Tests:
`tests/ghx_tests.cpp` (note shapes, exact time bounds) and
`tests/ghx_editor_test.cpp` (the proof per codec, a fractional lane still
validated; integer, fractional and exponent windows through `query` and
`page` against a count in quarter milliseconds).

## Local speed changes (Pulseforge Rewrite 3.0.4)

Not upstream; each is marked "Pulseforge Rewrite (a local change, not
upstream)" where it is. The bytes a writer makes are the same as before
(compared with `cmp` on a chart of 1.7 million notes and in the tests),
and every check a reader makes is still made.

- `include/ghx/reader.hpp`, `src/reader.cpp`: `Reader::summary(path)` - a
  file's revision, declared count and manifest from its header, footer and
  manifest alone (the manifest's hash checked, the page directory not
  read), for a song list's look at a huge `.ghx.zst`; and
  `block_offsets_step`, whether a run of blocks starts at evenly spaced
  offsets as the index says, checked page by page.
- `src/import.cpp`: the JSON source is read 64 KiB at a time (the parser
  took it a byte at a time through `std::istream`), and the writer's own
  verification of what it wrote checks the blocks on its workers (the
  temporal reader's `validation_workers`, or `visit_all_addressed_parallel`
  for an unindexed file of revision 3 and later), its records still visited
  in order.
- `src/temporal.cpp`: `validation_workers` above one on a file without a
  paged directory is admitted as before, one block at a time, instead of
  refused.
