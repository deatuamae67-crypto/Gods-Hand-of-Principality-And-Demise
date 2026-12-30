# GHX in Pulseforge Rewrite 3.0.9

## GHX5WR note and timing copies

In the chart editor, use **Export GHX5WR (notes and timing)** to create a
separate `-WR.ghx5wr` difficulty. Keep your original project for characters,
stage, scripts and custom gameplay metadata. The copy contains the song name,
speed, voice flag, key count, tempo, section focus, animation flags, section
lengths and individual normal notes. AutoChart, stacks, events, typed notes
and unsupported section fields are refused. Each lane is relative to the
side focused by the section. A BPM change starts a new section. Duplicates
must still exist as individual records when exporting.

For larger sources use one UTF-8 JSON object or array per line. Start with
the song object, then a section and its chronological [ms, lane, duration]
records. Use a new destination. A duration must round-trip through float32.

```jsonl
{"song":"demo","keyCount":4,"bpm":120,"speed":1}
{"mustHitSection":true,"lengthInSteps":16}
[100,0,0]
[100,3,0]
{"changeBPM":true,"bpm":180,"mustHitSection":false}
[2000,2,0]
```

```sh
godshand --convert demo.jsonl demo-hard.ghx5wr
python3 tools/ghx_wr_stream.py demo-hard.ghx5wr --source demo.jsonl
```

`--create-ghxwr` is the equivalent dedicated command. Freeplay uses paged
playback. The ordinary editor and JSON import materialize at most 10 million
records. The editor builds an in-memory snapshot. Large sources should use
the streaming command. Do not rename a Maximum v4 file to convert it.

### Abode of the Dead

The chart requests pack already supplies **Every Note** and **Every Note Max**
in Maximum v4. Keep both original filenames alongside **Max**, **Googol**
and **GHX**. These are separate selections. No new pack is required for 3.0.9.
The counts on the older stacked difficulties do not establish WR eligibility.

## Earlier GHX formats


Every build (Windows, Linux, macOS, Android and iOS) reads and writes GHX:
resident and paged playback at any size, GHXS v10 playback, the GHX
editor for an existing `.ghx` and verified export to a fresh file. Place a
`.ghx` next to the song's audio and normal Psych metadata. The loader reads
it directly.

These builds run the GHX library on the engine's own libraries: miniz for
zlib, the bundled zstd (with its compressor), the engine's SHA-256 and its
bzip2 and LZMA decoders, plus RapidJSON's headers, which CMake downloads.
They read every GHX codec. They do not compress blocks with bzip2, XZ or
LZMA2: the writer picks the smallest of the other codecs, so a file can be a
little larger, and every build reads it. GHXS files compressed with Brotli
are refused, as in a full build without Brotli. `-DGH_GHX_PORTABLE_FULL=OFF`
leaves only resident playback and creating ordinary GHX files from the Song
tab; `-DGH_GHX_PORTABLE_READER=OFF` removes those too.

The full desktop build (`-DGH_ENABLE_GHX=ON`) uses the system libraries. It
also compresses with bzip2, XZ and LZMA2 (and Brotli when found) and builds
the command-line tools (`ghx-edit`, `ghx-pages`, `ghx-paged-play`,
`ghx-scale-generate`). It takes precedence over the portable options.

```sh
sudo apt-get install cmake ninja-build zlib1g-dev libbz2-dev liblzma-dev libssl-dev libbrotli-dev rapidjson-dev
cmake -S . -B build/ghx -G Ninja -DGH_ENABLE_GHX=ON
cmake --build build/ghx
```

The existing zstd library is reused. On Windows, equivalent CMake-visible
ZLIB, BZip2, LibLZMA, OpenSSL and RapidJSON packages are required. The full
build exports individual records. It rejects implicit multipliers and
keeps the original source intact.

## The split layout (3.0.5)

**Options → GHX layout** chooses how the game writes `.ghx` and `.ghx.zst`
charts - the chart editor, the converter, SNIFF, merging, AutoChart:
**Split** (the default) or **Records** (GHX's own layout, a record for each
note, as up to 3.0.4, byte for byte). Every build reads both, whatever the
option says. On the command line `--ghx-layout split` or `--ghx-layout
records` chooses for that run (`godshand --ghx-layout records --convert
song.json song.ghx`).

A split `.ghx` holds the chart in files of its own:

| File | What it holds |
|---|---|
| `song.json` | the song's own fields: name, BPM, speed, needsVoices... |
| `stage.json` | its background: stage, player1, player2, player3, gfVersion |
| `sections.json` | the sections (mustHitSection, lengthInSteps, BPM changes...), each sectionNotes array's place in the notes, and what in it is not a note, as it was |
| `events.json` | the song's events, when it has them |
| `chart.json` | the chart's keys outside `song`, when it has them |
| `types.json` | the note types' names |
| `channels.bin` | the kinds of note: lane, hold length (to the bit, an endless one too), type, alt animation |
| `rows.bin` | the times the notes are at, to the bit (-0 apart from 0): the second differences of their keys, zeros for notes on a grid |
| `notes.bin` | the notes alone: each note a bit (**GHX notes → Bits**) or a record (**Records**) of its own |

### Every note its own entry

The Biggest FNF Charts List's rules (and the leaderboards' before them) ask
that every note counted has its own entry in the chart data, with at least
its own time and lane; that no count, multiplier, stack value or repeat
counter makes one note stand for more than one; and they allow lossless
compression (zip, zstd, LZMA...) only if unpacking gives back every note's
entry. A split `.ghx` keeps to all of it, with its notes in either form of
**Options → GHX notes** (`--ghx-notes bits|records`):

- **Bits** (the default; version 1): `notes.bin` is the notes as a matrix
  of 0s and 1s - its rows the times of `rows.bin`, its columns the kinds of
  note (`channels.bin`: lane, hold, type, alt) - and each note is a 1 of its
  own at its time and lane. A bitmap frame gives each place one bit (1, a
  note; 0, none); where notes stack, a unary frame gives a place a 1 for
  each of its notes and a 0 to end it, so a stack of 700 notes is 700 1s;
  where a chart is sparse, a list frame names each note's kind instead (a
  byte each, a 0 to end a time). About a bit a note on a dense chart.
- **Records** (version 2): each note is one record, `varint(kind × 2 +
  next)`: its kind of note and its time - `next` 1 when the note is at the
  next time of `rows.bin` (the chart's first note too), 0 when at the same
  time as the note before it. About a byte a note. A time's notes go kind
  by kind, a kind's notes together.
- No field anywhere says how many notes there are at a place: a stack of
  700 notes at one time and lane is 700 1s, or 700 records. The note count
  at the start is a header (what the list calls metadata), checked against
  the notes.
- What makes a chart small is lossless compression of those bytes, chosen
  in **Options → GHX compression** (`--ghx-compression max|zstd|none`):

| GHX compression | Version | What is written |
|---|---|---|
| **Maximum** (default) | 4 (3 up to 3.0.6, read) | the whole chart, the same files and the same notes, as one stream of the engine's own context mixing (`ghx_cm.hpp`): each bit predicted from many contexts, mixed by weights it learns as it goes, then arithmetic-coded; a CRC-32 at its end. A place's notes go in blocks of 2^20 at most (a Zstandard block of 128 KiB as bits): the first block's notes as a number up to 2^20, then one decision for each block after it, so every block is in the file and reading goes through each one (about 1.8 ns a block); the last place is coded too. Version 3 (3.0.5 and 3.0.6) coded a place's notes as one number of any size - 2^80 notes in about 80 bits, a count in effect (issue #266): it is read as it was, each such place past 2^20 notes a count the file saves (WR mode counts it once), and never written again. Either form of GHX notes packs into the same file. Read in full, never past 2 GiB; a chart past 2^70 notes is not written. |
| **Zstandard** | 1 (Bits) or 2 (Records) | each file in frames, each frame packed as `zstd -19` packs it (or stored, when that is smaller), with its own SHA-256; each file with the chain of them; a directory and an end holding the directory's SHA-256. A place of a million notes or more goes on in frames of its own notes alone: 0xFF again and again (eight notes a byte), or one record again and again, which Zstandard packs as runs of the same byte (4 bytes for each 1,048,576 notes as bits, each 131,072 as records). |
| **None** | 1 or 2 | as Zstandard, nothing packed: every note's bit or record as it is, to check a chart by. |

`godshand --ghx-unpack chart.ghx unpacked.ghx` writes any split `.ghx` (of
any version, `.ghx.zst` too) with nothing packed - every note's bit or
record, as GHX notes (or `--ghx-notes`) says - and converting that back as
the first file was written gives the first file again, byte for byte (the
engine's tests check each of the 25 ways between the five: Maximum, and
Zstandard and None with bits and with records). Version 1 is also what the
first 3.0.5 pull-request builds wrote: the bits' writer of now writes the
same bytes.

A file is written beside its place (`.part`), read back in full - every
frame's SHA-256 or the CRC-32, every note against what was meant - and only
then put in place. A file changed in any byte is turned away.

The game reads up to ten million notes each one of its own; past them each
place is one note counting all of its notes, 64 million places at most, as a
records `.ghx` reads its runs. Paged playback and the GHX editor are for
records files: a split `.ghx` is read whole.

Sizes (the engine's tests; bytes):

| Chart | Notes | Maximum | Zstandard, bits | Zstandard, records | None, bits | None, records |
|---|---|---|---|---|---|---|
| a full 8-lane grid | 800,000 | 119 | 1,340 | 1,407 | 201,360 | 901,351 |
| the tests' song (holds, types, a stack of 700) | 1,024 | 454 | 2,016 | 1,972 | 3,786 | 3,851 |
| a trillion in one place (Zstandard: 300 billion) | 1,000,006,147,248 | 145 | 1,146,381 | 9,157,590 | - | - |
| 2^40 + 12,345 in a place, twice, and 2^20 + 2 more | 2,199,024,328,820 | 89 | - | - | - | - |
| 2^44 + 12,345 in a place, twice, and 2^20 + 2 more | 35,184,373,162,100 | 179 | - | - | - | - |
| 2^80 + 5 in a place, twice, and 3 more | 2,417,851,639,229,258,349,412,365 | not written (version 3: 70) | - | - | - | - |

The every-note packs' charts (the same notes, side by side; bits a note: the
file's bits over its notes):

| Chart | Notes | Records (3.0.4) | Split, Maximum | Bits a note | Split, Zstandard, bits (`.ghx.zst`) | Split, Zstandard, records |
|---|---|---|---|---|---|---|
| Abode of the Dead (3.0.5's: 1,000,000 and 10^12 BPM) | 1,038,194,295,406,872 | 67.9 MB | 50,812 bytes (version 3: 28,006) | 3.92 × 10^-10 | 3,021,163 bytes (2.33 × 10^-8 bits a note) | 5,618,782 bytes |
| Fast boot | 463,205,366,907,408 | 130.4 MB | 415,908 bytes (version 3: 414,507) | 7.18 × 10^-9 | 30,474,163 bytes | 32,480,306 bytes |
| Abode of the Dead, Every Note (3.0.7: 10^12 and 10^13 BPM) | 10,617,916,831,682,878 | - | 79,266 bytes | 5.97 × 10^-11 | - | - |
| Abode of the Dead, Every Note Max (10^12 and 10^15 BPM) | 1,038,430,035,643,584,830 | - | 2,778,532 bytes | 2.14 × 10^-11 | - | - |
| Abode of the Dead, GHX (3.0.6: 10^12 and 10^24 BPM; version 3, counts) | 1,038,194,059,406,176,570,297,028,926 | - | 93,016 bytes | (counts) | - | - |
| Abode of the Dead, Googol (10^12 and 10^97 BPM; version 3, counts) | 1.04 × 10^100 | - | 345,748 bytes | (counts) | - | - |
| Abode of the Dead, Max (10^305 BPM; version 3, counts) | 1.27 × 10^308 | - | 1,178,033 bytes | (counts) | - | - |

The charts of 3.0.6 were made with version 3, which coded each stack's
notes as one number: a count, not every note on its own (issue #266) - so
they were written in 0.3 s, 0.5 s and 0.9 s and read in 0.2 s, 0.2 s and
0.3 s, the file growing with the digits of each stack's count. Every note
on its own, they cannot be made: as records, or as bits packed by Zstandard
(about 3 EB for 10^27 notes), they would take more than any disk, and with
version 4's blocks some 60,000 years to code. Version 4 writes Every Note
(10^16 notes) in 43 s with its check and reads it in about 20 s, and Every
Note Max (10^18) in 59 minutes and about half an hour (29 minutes): each order of magnitude more
takes ten times as long.

With Maximum, 3.0.5's Abode of the Dead loads and is written again in 4.2 s
(0.8 s with version 3's counts).
Zstandard writes it in 16 s with the notes as bits (Fast boot in 21 s) -
the same bytes as the first 3.0.5 pull-request builds wrote - and in some
90 s as records.

## Creating a GHX in the chart editor

Open a song in Freeplay and press **7**. For a song without a chart,
place the audio in the songs folder first. The editor opens a blank grid
at 120 BPM. Set the tempo and place individual notes on the grid. In **Song → Save as** select **GHX .ghx**, then choose **Save (F2)**
or **Save and play**. The song list rescans the new file before a playtest.
A built-in song gets a copy in the songs folder. A custom chart keeps its
JSON. Higher-priority legacy binaries move to numbered backups. A separate
events file participates in the same save. Leave **Events in events.json**
enabled when an external events file was loaded. The editor checks the
loaded contents before replacing that file and checks for external events
in the chart and audio folders. Loose audio and built-in tracks are staged
before the GHX is published.

Each replaced file keeps its own numbered backup. If a save is interrupted,
close all editors and make a copy of the affected song folders. Inspect
`.gh-save-lock/recovery.txt` in each folder, compare the destination,
backup and staged files, and restore one consistent set before removing
the lock directory. A missing map can indicate an interruption before the
first rename or during cleanup. Never execute instructions from a mod.
Recovery is manual. A filesystem error during a live save triggers rollback.

Each note is sent directly to the writer in editor order. Its section,
length and complete JSON token contribute to an ordered SHA-256 digest.
The editor reopens the staged chart and checks that digest, the note
count and the metadata before committing. Further saves in the same
session check the previous file hash. An unrelated GHX or GHXS with
the same stem blocks a new save. The ordinary editor refuses empty
charts, grouped counts, AutoChart data, multipliers and events unsupported
by paged gameplay. For exact import of existing JSON containing coincident
notes, use the full converter before the ordinary editor groups them.

Portable builds write revision 1 with stored or DEFLATE blocks. Full
builds write indexed files and switch to paged directories above
32,768 notes. The full JSON converter selects a compressed flat index
for input files up to 256 KiB. Larger files keep paged directories.
Full builds write small charts with both the max and automatic profiles
and keep the smaller file, and larger ones with the automatic profile
(GHX's own default; since GHX 4cf43c6 it also tries Zstandard level 19,
and raw LZMA2 extreme, on the winning timestamp stream: about 13% smaller
on large mod charts, saving about 10% slower). Set `GHX_COMPRESSION` to
`fast`, `balanced`, `max`, `absolute` or `automatic` before launching the
game to override the compression search for new charts and conversions.
The absolute search can make saving substantially slower.
For predictive columns up to 256 KiB, max and absolute compare two extra
raw LZMA2 settings. Each candidate uses the existing codec 21 framing.
Both resident and paged playback read compact integer triples directly,
and (3.0.4) any note of three plain numbers - decimal times and exponents
too - with the game's JSON number reader alone, no document built for it:
the same values to the bit (the tests compare them). Notes with a type
use the game's JSON parser.
Reading still checks every block's SHA-256, framing, count, sections and
time bounds. When a block's decoder built every number from checked
coefficients (and its notes have no type, `null` or `0`), the second JSON
check of each note is skipped (GHX 4cf43c6): about half the notes of large
mod charts, a full read about 1.2 times faster.
All saves do a full verification pass.

Since 3.0.4 the blocks of a paged GHX (revision 3 and later) are checked on
up to four cores wherever a whole file is read - Freeplay's paged
admission, the GHX editor, a whole-chart load and the verification pass
of every save - with GHX's ordered parallel admission: each block's
decode, SHA-256, note shapes and time bounds on a worker, its records
still visited in order and its order, sections and counts checked as
before. A save encodes its blocks on up to four threads (the same bytes on
any number of them) and its JSON source is read 64 KiB at a time. On a
4-core Xeon at 2.1 GHz, a chart of 1.7 million notes: opened in Freeplay
in 0.19 s (was 0.48), loaded whole in 0.23 s (was 0.50) and saved in
0.87 s (was 1.74), the file byte for byte the one written before.
For automated
testing use `godshand --editor SONG Normal --editor-save-ghx` on a
chart without a same-stem GHX.

## Dense GHX lanes

Adaptive detail can draw identical coincident heads and matching hold
trails once per lane. Their IDs, input judgements and hold completions
remain separate. Full detail keeps individual sustain draws. Per-note
visual overrides disable the GHX sharing path. The Skipped display tracks
hits whose heads were never represented on screen. It does not report
records lost in decoding or missed judgements. Near neighbours at
different times can still be culled by the pixel gap.

## Converting physical notes

In a full build, use `godshand --convert song.thr song.ghx` or
`godshand --convert Chart.bin song.ghx` with a fresh destination.
The converter hashes the original file, stages each note in source order,
checks the source hash again and verifies the ordinary GHX against the
staging file before publication. Keep the original for provenance.

- FNC1 v2 and v3 columns are read in windows of 8,192 cells. V4 checks
  the three streams and their CRCs. Every cell must represent one note.
- THR reads one note file at a time, including filtered records and
  standard exact lengths. Select a bundled chart with `song.thr#2`.
  For legacy timed sections the next section start determines the beat length.
  Invalid timing, Haxe extras and inconsistent counts fail the export.
  Keep enough space for the staging JSON and final chart.
- No implicit title, offset, count or format substitution is performed.

## GHXS v10

For stronger compression after saving, the standalone GHX tools can take
the editor's ordinary file directly. Run
`python strict_storage_research.py build song.ghx game.ghxs --engine-v10`
with a fresh output name. Keep the editable GHX and use the read-only GHXS
for playback in a full desktop build.

From the [standalone GHX project](https://github.com/deatuamae67-crypto/GHX---Gods-Hand-Extreme-Chart)
with Python and its codec requirements installed, choose a fresh output name.
Use the desktop target because the unconstrained optimizer can choose an
earlier GHXS transport.

```sh
python strict_storage_research.py build song.json song.ghxs --engine-v10
python audit_explicit_ordinal.py song.ghxs --source-chart song.json --source-note-bytes
ghx-paged-play song.ghxs --stream-events --event-digest
```

The last command uses the full desktop tools. For Freeplay, put
`song.ghxs` beside the audio in `songs/song/`. Use a separate test folder
if a same-stem ordinary GHX or legacy chart would take precedence.

A full build opens a strict transport as read-only input. It stages the
verified projection, restores the records into a temporary GHX file and
uses the ordinary paged reader. Budget space for the projection and
cache while validating and two cache copies during delivery. Set
`GHX_MAX_ARCHIVE_BYTES` and `GHX_MAX_RECORD_BYTES` to tune the independent
archive and record limits, each 8 GiB by default. Brotli input requires
the Brotli decoder at build time. Keep the original GHXS as evidence.
Validation reads all notes once before gameplay begins.

### Built-in song comparison

The cross-reader workflow runs `tests/ghx_builtin_charts.py` on all
built-in difficulties, counting every input note. Both desktop formats
must produce the original JSON values, identical scores and event
digests, without skips or misses. The temporary legacy files provide
size references only. The test publishes no game charts.

Local run on 14 difficulties and 5,018 notes, including headers and metadata

| Format | Total bytes |
|---|---:|
| Psych JSON | 271,983 |
| THR | 28,400 |
| Ordinary GHX, default engine conversion | 20,302 |
| Ordinary GHX, absolute engine conversion | 16,635 |
| GHC | 14,504 |
| GHB | 13,368 |
| GHN | 11,583 |
| GHXS v10 from the desktop profile | 8,231 |

The previous paged engine export used 22,786 bytes for the same inputs.
The default and absolute runs both reproduced the JSON values and game
event digests, including after direct conversion from GHX to GHXS.
These are measurements for this corpus. Chart structure and compressor
versions affect sizes. The test checks playback and prints the current
sizes without making a size threshold a condition of correctness.

## Resident playback

Each validated raw note becomes one StreamedNote, then one gameplay Note.
The GHX-only flag bypasses both loading-time and finalization-time merging;
non-GHX charts retain the existing stacking behavior. The game still sorts
notes chronologically for play, maps raw lanes according to Psych rules
and uses double timestamps/float sustains. This is not arbitrary-precision
gameplay; the original GHX remains exact. Short positive sustains are kept
instead of the regular Psych threshold. Only arrays with three fields and
an optional string, boolean or null type are accepted; other extras, lanes
outside the engine range, and unrepresentable finite gameplay values are
rejected rather than silently dropping notes. A maximum of 10 million
resident records applies. Resident playback
holds note vectors in memory. All records are checked by hashes, framing
and counts. External record-list approval remains a separate step.

## Verified temporal page source (full build)

`GhxPageSource` in src/ghx_pages.hpp exposes exact raw records and stable
physical (block, row) identifiers. Opening scans the entire archive once,
checks all block hashes and record counts, and verifies embedded temporal
bounds instead of trusting them. It retains a bounded temporal index and
LRU decoded-block cache, not all note records. The default admission limit
is 1 billion records (configurable); index budget 64 MiB, cache 32 MiB.
This limit is not a tested capacity claim. The GHX manifest still has its
64 MiB decoded limit. Archive must remain immutable while open. A starts
query reads only each note's first number, and when both ends are whole
numbers it compares only the integer part of a plain decimal stamp
(GHX 4cf43c6); fractional ends, exponents and negatives keep the exact
decimal comparison.

```cpp
GhxPageSource source(path);
source.reset("1000", "2000", true); // starts in [1000,2000), or overlapping holds
source.prefetch(4); // explicit synchronous bounded lookahead
for (;;) {
    auto page = source.next(4096, 1u << 20);
    for (const auto& record : page.records) {
        // record.block, record.row, record.section, record.json
    }
    if (page.done) break;
}
```

Queries are exact decimal intervals, with exclusive end, in physical
archive order, not necessarily chronological order. Pagination continues
inside one block even for identical timestamps and notes. Each call accepts
at most 65,536 records and 8 MiB canonical raw record bytes; vector/string
allocation overhead and transient decompressor memory are separate from
this limit. Results own their bytes. Failed page reads leave the cursor
unchanged. Reset starts a fresh query. Prefetch decodes at most four
candidate blocks and does not advance the cursor. The reader is confined
to one calling thread. The full build has a separate paged playback path. The resident limit above applies to the in-memory loader.
The paging tests cover exact duplicates, unsorted blocks, overlap, corrupted
indices, cache eviction and record/byte budgets.

The `ghx-pages` executable is a diagnostic: for example `ghx-pages chart.ghx 0 60000 --overlaps --page-records 4096 --max-notes 1000000000` prints a JSON report of the verified global count, matched records, page counts, cache charges and elapsed times. It does not expand the chart to disk or judge gameplay. Byte continuation avoids rescanning earlier records in the same decoded block. CI includes a 100,000-record synthetic dense query with a 511-record page limit. Cache charge is not a process-wide RSS measurement.
