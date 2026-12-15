# GHX reader (vendored)

The `.ghx` chart reader of the GHX repository
(deatuamae67-crypto/ghx---gods-hand-extreme-chart, "GHX — God's Hand Extreme
Chart"), by the same owner as this engine. Pulseforge Rewrite reads every
`.ghx` with it and writes its own `.ghx` files in `src/ghx_chart.cpp`
(issue #114).

- **Commit**: `11fc0bfc8ffcf9180f19bd7326f20017dc11cd09` (2026-12-12).
  Upstream's main at `c629638` (2026-12-14, "GHX v10": GHXS compression,
  individual-note verification and a bounded ordinal lookup) changes none
  of the files here: its changes are in the opt-in research readers
  (`explicit_lookup.hpp`, `explicit_id_research.*`, `ordinal_research.*`),
  left out below. Nothing written by the engine needs them.
- **From** `native/` of that repository: `include/ghx/` and `src/` below.

## Files

| Here | Upstream (`native/`) | Changed |
|---|---|---|
| `include/ghx/codec.hpp` | `include/ghx/codec.hpp` | no |
| `include/ghx/reader.hpp` | `include/ghx/reader.hpp` | two accessors (below) |
| `include/ghx/temporal.hpp` | `include/ghx/temporal.hpp` | trimmed (below) |
| `include/ghx/binary_entropy_research.hpp` | the same | decoder only (below) |
| `src/codec.cpp` | `src/codec.cpp` | records restored in place (below) |
| `src/reader.cpp` | `src/reader.cpp` | its own JSON parser only, plain notes checked in place (below) |
| `src/temporal.cpp` | `src/temporal.cpp` | trimmed (below) |
| `src/binary_entropy_research.cpp` | the same | decoder only (below) |
| `src/context_model.hpp`, `cross_model.hpp`, `ieee.hpp`, `limits.hpp`, `predictor_model.hpp`, `preset_model.hpp`, `raw_lzma.hpp` | the same | no |

Left out: the writing side of upstream's `ghx_native` library
(`encoder.cpp`, `writer.cpp`, `import.cpp`, `checkpoint.cpp`,
`stage_index.cpp`), its command-line tool (`main.cpp`), the research code
built only into upstream's research tests (`compact_*.cpp`,
`explicit_id_research.cpp`, `explicit_lookup.hpp`, `indexed_entropy_research.cpp`,
`mapped_payload_research.cpp`, `ordinal_research.cpp`), the Python tools
and the tests.

## Changes

- **`src/reader.cpp`**: RapidJSON is not used. The reader's own JSON parser
  (already there as RapidJSON's fallback for numbers too big for it) is the
  only one; numbers stay their exact tokens, and strings are now decoded
  (`\"`, `\\`, `\/`, `\b`, `\f`, `\n`, `\r`, `\t`, `\uXXXX` with surrogate
  pairs) and checked as strict UTF-8 (RFC 3629: no overlong forms, no
  surrogates, nothing past U+10FFFF), as RapidJSON's
  `kParseValidateEncodingFlag` checked them.
- **`src/reader.cpp`, speed**: a plain note (an array of numbers, strings
  and `true`/`false`/`null`, as nearly every note is) is checked where it
  lies, building nothing (`plain_note_shape`); it accepts only what the
  parser and `note_shape`'s checks accept, and anything else goes through
  them as before, so the same notes are refused with the same errors. This
  was 40% of a block's reading time.
- **`src/codec.cpp`, speed**: the column transform's records (`restore`)
  are written straight into the block (`Predictor::decode_into`,
  `put_scaled`) instead of being built from temporary strings; the numbers
  are spelt exactly as before.
- **`include/ghx/reader.hpp`**: `block_start(i)` (where block `i` starts
  in the file) and `block_end()` (where the block region ends), so the
  engine can read a chart of more than a billion notes frame by frame
  (issue #124) and check that the frames lie back to back.
- **`temporal.hpp` / `temporal.cpp`**: only what the reader calls (the block
  time bounds it checks). The streaming reader, its cache and the hierarchy
  index (GHXH) are left out, with their OpenSSL, `<future>` and `<random>`
  uses.
- **`binary_entropy_research.*`**: the codec 40 decoder only; its encoder
  needed `ghx/encoder.hpp`, which is left out.

## Writing

The engine's `.ghx` files are written by `src/ghx_chart.cpp`, from the
format as this reader reads it (none of upstream's writer is used):
revision 1 up to a billion notes; past a billion (issue #124) revision 3,
every note still a record of its own, the blocks found through a paged
directory (`GHP3`: pages of 4096 block offsets, gaps in LEB128), and a run
of the same note written as codec 35 blocks (the record once, its ids in
bits) repeated as many times as the run needs. Reading such a file checks
every block's SHA-256 and that each frame starts where the directory says.

## Libraries (`shim/`)

Upstream links zlib, bzip2, liblzma, Zstandard, OpenSSL and RapidJSON. Here:

| Upstream | Here |
|---|---|
| zlib | `shim/zlib.h`: miniz's zlib-compatible names (`third_party/miniz`) |
| bzip2 | `shim/bzlib.h`, `shim/bzip2.cpp`: an own decoder of whole `.bz2` streams from memory, written from the format as libbzip2 1.0.8 reads it (Huffman-coded MTF/RLE2 symbols, the inverse Burrows-Wheeler transform, the initial run-length coding, both CRCs); bzip2 0.9.0's randomised blocks are refused |
| liblzma | `shim/lzma.h`, `shim/lzma.cpp`: the calls the reader makes, on the engine's LZMA2 and `.xz` decoder (`src/lzma_dec.cpp`, written from the formats' specifications) |
| Zstandard | the engine's Zstandard v1.5.6 decoder (`third_party/zstd`) |
| OpenSSL | `shim/openssl/*.h`, `shim/openssl.cpp`: SHA-256, one-shot and through EVP digests, on the engine's SHA-256 (`src/sha256.cpp`, with the processor's SHA instructions where it has them) |
| RapidJSON | none (see `src/reader.cpp` above) |

The build (`CMakeLists.txt`, "GHX") compiles these as the `gh_ghx` object
library, the shims first on the include path.

## Checked

`tests/ghx_tests.cpp` reads reference files made by the GHX repository's own
packers from one chart (revisions 1, 2, 3, 4, 6 and 8, profiles max,
absolute and gzip, indexed, paged and sectioned layouts:
`tests/ghx_vectors.inc`) and checks that each reads as the chart's JSON does,
that a changed byte or a cut file is refused, and that the engine's own
`.ghx` files read back the same.

## Updating

Copy the files above from a newer commit, apply the changes again (the
diff against upstream is small: `reader.cpp`'s JSON strings and plain
notes, `codec.cpp`'s `restore`, `reader.hpp`'s two accessors, the trimmed
`temporal.*` and `binary_entropy_research.*`), update the commit here, and run `gh_tests`. New reference files: pack `tests/ghx_vectors.inc`'s chart
with the new revisions and add them to `kGhxVectors`.
