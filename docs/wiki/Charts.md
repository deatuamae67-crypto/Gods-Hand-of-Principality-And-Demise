# Charts

See also: [Editors](Editors.md), [Mods](Mods.md).

## Formats the game reads

| Format | Files |
|---|---|
| Psych Engine 0.4 to 0.7.3, JS Engine, Kade, the base game | `data/<song>/<song>-<difficulty>.json` (a `song` object with `notes` sections), `events.json` beside it; JS Engine's compressed JSON (its Save Compressed: no spaces or line breaks) too |
| Psych Engine 1.0 | the same, with `"format": "psych_v1"`; the song's `arrowSkin` (its note skin, [Mods: note types' own note skins](Mods.md#note-types-own-note-skins)), `splashSkin` (its note splashes, [Mods: note splashes](Mods.md#note-splashes)) and `disableNoteRGB` are read from both |
| V-Slice (FNF 0.3+) | `<song>-chart.json` with `<song>-metadata.json` |
| PulseForge | an exported `chart.json`, editor projects (`.pfchart.json`) and their autosaves |
| FL Studio (SNIFF) | `.flp` and `.fsc` projects in a mod: one difficulty per pattern; or dropped on the chart editor, several at once making one chart. MIDI files (SNIFF's own input, and what FL Studio Mobile's `.flm` songs export) the same way. A whole project, every note through its playlist: `song.flp#playlist` (below) |
| Pulseforge Rewrite | `.ghx`, the engine's own chart: every note a record, any number of them ([past a billion too](#past-a-billion-notes)) |
| The engine's old formats | God's Hand's `.ghc`, `.ghb`, `.ghn` and AutoChart's `.ghac`: played as they are, and written again when asked, every note listed ([below](#the-old-formats-ghc-ghb-ghn-ghac)) |
| Count charts | R-Slice's `.raid` and the iutk engine's `Chart.bin` (FNC1) (below) |
| Threadripper engine | `.thr`, as the strand engine reads it (below); `.thr.zst`, one packed with Zstandard (3.0.3) |
| ADR Engine | the Rust Editor's FNFEBIN `.bin` (1 to 5) and `.bin.zst`, `.adrc`, `.adrcbin`, `.adrcx`, `.adrcbinf` and `.adr` ([below](#adr-engine-charts)) |
| AutoChart | a `.ghx` marked as AutoChart's, saved by the AUTOCHART screen, with a shame watermark (below) |
| Audio only | a folder with a song and no chart: AutoChart makes one for every track of 30 s or more |

Charts can have 1 to 1024 keys a side (the chart editor makes them too): `keyCount` (up to 100), or `mania` (Dave & Bambi, Kade, Andromeda, Psych Extra Keys up to `mania` 17 for 18 keys, Shaggy), or Denpa Engine's `options.mania`. The notes decide which numbering a chart uses; a chart without either has 4 keys, as in Psych. Options → GAMEPLAY → Extra keys OFF plays everything with 4 keys.

- **10 to 18 keys** use the lane widths, arrow directions and keys of the extra keys scripts of JS Engine mods (18 keys: `Q W E R A S D F V N H J K L U I O P`). Options → CONTROLS → **Key bindings** changes the key of every lane, for each key count from 1 to 18 (a Bluetooth keyboard works on Android too).
- **19 to 1024 keys**: the lanes narrow to fit and take the keyboard's keys row by row (`1`–`0`, `Q`–`]`, `A`–`'`, `Z`–`/`: 43 keys); the bot plays the lanes past them for you. The chart editor scrolls sideways through charts wider than its grid (`Ctrl` + wheel, or the bar over the lanes).
- **Leather Engine** charts can give each side its own key count: `keyCount` is the opponent's and `playerKeyCount` the player's. A note's value belongs to the side the section is on when it is under that side's key count, and to the other side otherwise; its lane is the value modulo its side's keys, as in Leather.
- **Scripts that fake extra keys** in a 4-key engine (the "Extra Keys Script" of JS Engine mods, which builds its own arrows) do not run: the game plays the chart's keys itself.

## Huge charts

Charts of millions of notes load in seconds:

- From 8 MB on, a chart is streamed: one thread reads ahead while the sections are parsed on every core, and JSON's structural characters are found 64 bytes at a time with SIMD (SSE2 or NEON). A 200 MB chart loads in about 0.3 s; 1.5 GB / 25 million notes in about 5 s, with bounded memory.
- Big charts are kept in a cache (`cache/charts/` in the user's folder, up to 4 GB), so they load faster the second time. A `.ghx` of spam too (issue #120): one whose records stack into far fewer notes, kept as those notes once it took a tenth of a second or more to read — 100 million records in 40,000 runs load in 4.4 s the first time and 0.013 s after. A `.ghx` of notes apart is not kept (its cache would be as big as the time it saves), and a `.ghx` changed since is read again.
- Notes stacked on the same millisecond stay merged in memory, but each one counts for hits, combo, score and totals.

## .ghx, the engine's own chart

`.ghx` is Pulseforge Rewrite's own chart (issue #114), the format of the [GHX repository](https://github.com/deatuamae67-crypto/GHX---Gods-Hand-Extreme-Chart) ("God's Hand Extreme Chart"): **every note is a record of its own**. A note stacked on another, a run of the same note or a count chart's cell is written as the notes it is, one record each: no counts, runs, repeats or multipliers, so a `.ghx` holds no [compressed spam](#compressed-spam). It is the format the engine writes of its own unless another is asked for, whatever the number of notes: [past a billion too](#past-a-billion-notes), every one a record (issue #124). The game's [earlier formats](#the-old-formats-ghc-ghb-ghn-ghac) are played as they are and written again when asked, listing every note the same way.

- **How it is built**: the chart's JSON without its notes (each section keeps an empty `sectionNotes`), then the notes, each its JSON array as Psych writes it (`[time, lane, length]`, then its note type), in blocks of about 1 MiB. Each block is the smallest of the records as they are, deflated, or split into columns (times, lanes, lengths as changes from the note before) and deflated; every block and the list of blocks carry a SHA-256, so a changed or cut file is refused, never half read. Blocks are packed and unpacked on every core.
- **Nothing is lost or guessed**: a `.ghx` plays exactly as the JSON it came from when that is read as a stream (notes on one lane within 1 ms stacked as JSON's are).
- **Any number of notes**, each a record: up to a billion as revision 1, [past that](#past-a-billion-notes) as revision 3, as many as the file and the disk hold. The count (the root's `"notes"`) is kept with every digit, past 2^64 too (2.9.1), and the notes read are counted one by one against it; what stops a chart is the file (8 EiB at most: about 2.8 × 10^22 notes listed) and the disk. A chart the disk cannot hold listed is not written, and the message says why (how big the `.ghx` would be, against the disk's free space): no file the game writes keeps notes counting for more (2.9.0), so nothing else is written in its place.
- **Reading**: every revision (1 to 8) and codec of the GHX repository's reader (third_party/ghx, its `UPSTREAM.md` says which commit and what changed); written as revision 1, and revision 3 past a billion notes. The block checks use the processor's own SHA-256 instructions where it has them.
- **Sizes and loading** (4 cores; `.ghc` for comparison):

| Chart | JSON | `.ghx` | old `.ghc` | Loads as JSON / `.ghx` / `.ghc` |
|---|---|---|---|---|
| Milf (Hard), 674 notes | 41.5 KB | 1.9 KB | 2.0 KB | under 1 ms each |
| a generated chart of 388,500 varied notes | 7.36 MB | 1.16 MB | 0.97 MB | 89 / 72 / 51 ms |
| a spam chart of 300,000 notes repeating one pattern | 3.98 MB | 4.7 KB | 1.4 KB | 52 / 26 / 9 ms |

- **Making one**: the chart editor's Song tab (**Save as**: *Psych JSON*, *.ghx*, *Both*, *Compressed JSON*, *.ghc*, *.ghb*, *.ghn*, *.thr*, *iutk .bin* or *.ghx.zst*; the `.ghx` is written straight from the notes, so a chart too big for JSON can be kept as `.ghx` alone, past a billion notes too), SNIFF's **SAVE**, the **Chart Converter** (main menu `7`, see [the chart converter](Editors.md#chart-converter)), [JSON merging](#json-merging), `godshand --convert <chart> <out.ghx>` and `godshand --max-notes <out.ghx> ...` (10,000,000 notes unless `--notes` says otherwise), each of them as a `.ghx.zst` too ([packed](#packed-ghxzst)). The chart editor and SNIFF save one chart a name: a file of that name that would be played instead - one before it in the order below - is moved aside to `.bak` or, next to an older one, `.bak2`... (nothing is deleted); a JSON stays beside the `.ghx` saved with it (or after it). The chart editor never moves or saves over a `.ghx` or GHXS of the name that is not the chart's own (*A GHX or GHXS chart already exists here*), and does not save a JSON that such a `.ghx` would be played instead of (*A GHX chart would hide this JSON*).
- **Which file plays**: a `.ghx` alone is a chart like any JSON: `<song>-<difficulty>.ghx` (or `.ghx.zst`) in `data/<song>/`, `<song>.ghx` being Normal, is listed with no JSON beside it (2.9.2, issue #187), as are the ones in a mod's `songs/<song>/`, in a loose charts folder and beside a V-Slice chart (each a difficulty of its own; one of a difficulty the metadata names, saved more than 2 s after the V-Slice chart, plays in its place); press **R** in Freeplay to list what was added while the game runs. A song lists **one chart a name** (2.9.0): when a folder has several files of one name in the formats the game reads (`<chart>.json`, `.ghx`, `.ghx.zst`, `.ghc`, `.ghn`, `.ghb`, `.ghac`, `.thr`, `.bin`, `.raid`), Freeplay lists it once and plays the **newest** (saved within 2 s of each other, the game's formats of before first, as the GHX integration's library has them: `.ghn`, `.ghac`, `.ghc`, `.ghb`, then `.ghx` (packed or not), GHXS, `.json`, `.thr`, `.bin` and `.raid`). An iutk `.bin` or a `.raid` (four lanes a side, no holds) gives way to any other format of that name, and a `.thr` of several charts is listed as it is (each chart a difficulty). Keep the JSON if other engines should read the song: they do not know `.ghx`.
- <a id="packed-ghxzst"></a>**Packed** (2.9.1): a `.ghx` packed with Zstandard in its seekable format (`<chart>.ghx.zst`: frames of 64 MiB, each with its size and checksum, then the seek table) is listed, loaded and played as it is, never unpacked on the disk: each frame is read where it is, unpacked into memory and checked (zstd's checksum, then GHX's SHA-256 of each block). The game writes one wherever it writes a `.ghx` - the chart editor's **Save as** (a chart opened from a `.ghx.zst` is saved packed again), the Chart Converter (from the chart's `.ghx`, its bytes packed as they are, or from its JSON), JSON merging, SNIFF's **SAVE**, the GHX editor (`F2`/`SHIFT+F2`), `--convert` and `--max-notes` - packing the `.ghx` as it is written, so a chart past a billion notes is never whole on the disk. `godshand --convert x.ghx.zst x.ghx` unpacks one byte for byte. Versions before 2.9.1 do not play a `.ghx.zst`.

The engine's reading and writing are in `src/ghx_chart.cpp`.

### Past a billion notes

A chart of more than a billion notes is written note by note all the same (issue #124: "if they have trillions or quadrillions, then the charts should also have them, no matter what the final file size ends up being"): every note a record of the `.ghx`, holds and all, however big the file gets.

- **The file**: revision 3 of the format. Its blocks of 8 MiB, the largest GHX takes, are found through a paged directory, and a run of the same note fills blocks of its own: one block holding that note's record once and each of its copies as a bit (codec 35), and that block again for as many times as the run needs, each a block of the file with its own checks. **Amfoternost**, 3,560,023,825,730 notes: a `.ghx` of 1.80 GB (11,517,207 blocks), written in 273 s with 40 MB of memory (4 cores), in the "charts made in sniff - every note" mod pack (a 48 MB zip, which the game unpacks only when the disk has the room). With blocks of 1 MiB, as before 2.9.0, it was 11.0 GB (91,181,776 blocks; a 149 MB zip): each block's header, SHA-256 and directory entry now carry 8 times the notes.
- **Reading it**: every block is read and checked (its SHA-256, and that it starts where the directory says), and each run comes back as one note counting all of its records: Amfoternost loads in 240 s the first time, its SHA-256 checks most of that (about 2 TB of notes: each different block is checked whole, and a block of 8 MiB is 8 times the notes of one of 1 MiB; 38 s with blocks of 1 MiB), and from the [cache](#huge-charts) in 0.05 s after that. It plays as the `.ghc` it came from does, note for note (the same 627,826 runs, holds and all), and as no compressed spam: WR mode counts every note.
- **Writing it** takes a while for trillions of notes: SNIFF's **SAVE** and the chart editor write it on a thread of their own, showing how far (ESC stops it, and nothing is written: the file there stays as it was), in any format asked for; the chart converter and JSON merging already work on one. Before writing, the size is worked out (about, from the runs): when the disk would not hold it with 1 GiB to spare, nothing is written and the message says how big the `.ghx` would be.
- **Sizes**: a run costs about 120 bytes for each block of copies it fills, so a `.ghx` grows with the number of notes: Overflow Redemption's 170 trillion would take about 89 GB, The System Failure Trap's 5 quadrillion about 2.5 TB (`godshand --convert <its .ghc> <out.ghx>` makes them where the disk holds that), and 2^65,536 − 1 notes cannot be listed at all.

## The old formats (.ghc, .ghb, .ghn, .ghac)

God's Hand 1.9 to 2.8 wrote charts of its own: **`.ghc`** (notes in deflated columns), **`.ghb`** (the whole chart as one arithmetic-coded number, "bigits"), **`.ghn`** (blocks of notes with counts of any size) and AutoChart's **`.ghac`** (a `.ghn` of its own). Up to 2.8.0 they kept a run of the same note, however long, as one entry with its count (and before 2.5.0, counts outright: [compressed spam](#compressed-spam)). From 2.9.0 the game reads every one of them as it always has and **writes all four again**, each like a `.ghx`: **every note a note of its own** - no stack byte, count or repeat that stands for more.

- **Played as they are** (2.9.0): Freeplay lists an old chart and plays it as it is - every note counted, with its holds, as 2.7.0 played it - and makes no `.ghx` of it (2.8.0 made one of each when a song was listed). Its runs are notes the chart lists, so the game counts every note (issue #124); only one of 2^64 notes or more, or a count of before 2.5.0, is [compressed spam](#compressed-spam). But a run is saved as one note with how many, not every note of it one by one, so WR mode and Note multipliers OFF count each run once (3.0.5, as record lists count compressed spam), unless Options → **Counts saved in a file** says **Every note** (2.8.0 to 3.0.4's way; WR mode then says **WR Mode (counts)**). A `.ghx` of the chart lists every note: WR mode counts every one. A `.ghx` of its name made by 2.8.0's test builds (each run once) is never played beside one counting past a billion notes.
- **Written when asked** (issue #122): the chart editor's **Save as**, SNIFF's **SAVE**, the Chart Converter's `F`, JSON merging's **FORMAT**, and `godshand --convert <chart> <out.ghc|.ghb|.ghn>`, `--max-notes` and `--merge`: every note listed, a stack as that many notes, holds and all. A block of one note's notes the same as the block before it is packed once and written again, so four billion notes of one lane are about 20 MB as `.ghc`. A `.ghc`, `.ghb` or `.ghn` lists up to **4,294,967,295** notes (their 32-bit indices); past that nothing is written and the message says a `.ghx` lists any number. `.ghac` is AutoChart's alone: its charts are saved as `.ghac` or `.ghx` only, and nothing else as `.ghac`.
- **Read back**: notes one after another on the same lane within 1 ms are stacked again as JSON's are, so a chart listed note by note takes the memory it took before.
- **The chart editor** opens them, past a billion notes too, and saves each in the format it came in unless **Save as** chooses another (a `.raid` as `.ghx`; a `.ghb`, retired, as JSON when a JSON holds it, the `.ghb` moved aside), the earlier file kept as `.bak` (a hard link: no copy of gigabytes), with the tempo and the camera as they were (a chart whose sections start after the song does, as SNIFF's `.ghn` do, keeps the tempo and the camera before them). `godshand --editor <song> <difficulty> --editor-save` does the same from the command line.
- **Holds**: a hold shorter than a step is kept (issue #124): a chart the game writes with one marks itself `"shortHolds": true` in its song, so its JSON and `.ghx` keep it as a hold too; a Psych JSON without that mark plays it as a tap, as Psych does.

## Threadripper charts (.thr)

The [threadripper](https://github.com/buatedz/threadripper) engine's charts (buatedz's, which [strand](https://github.com/buatedz/strand) reads too), as it writes them now:

- a zip archive (zip64 too) with `<song>-metadata.json` (its "tbl" format) and `notes/<prefix>sections.bin`, `notes-00000.bin`...; entries stored, deflated, packed with Zstandard or with **LZMA** (ZIP method 14: the game decodes it itself, from the format's specification);
- 16-byte note records, with their byte planes and time differences undone ("filtered");
- **sections** as threadripper keeps them: the number of the section's first note, and Psych's `sectionBeats`, `bpm`, `changeBPM`, `mustHitSection`, `gfSection` and `altAnim` — the tempo, the sections and the camera come from them (God's Hand's own `.thr` of 2.3.0 and before, laid out otherwise, is still read);
- holds kept exactly apart (`lengths.bin`), notes too big for a record (`extras.bin`, Haxe-serialized), and events in `<song>-events.json`;
- **bundles**: a `.thr` holding several charts lists each one as a difficulty (`x.thr#2` is its second);
- `noteData` on the section's mustHit side, or the player's for `psych_v1`; note types through the same names as JSON charts (Hurt Note: a mine).

Song folders list `.thr` charts, and `--convert` reads them into any other format. The engine **makes `.thr` again** from 2.5.0 (2.4.1 made none): `godshand --convert <chart> <out.thr>` writes threadripper's own layout (deflated, filtered, Psych's section fields, the events in `<song>-events.json` too), every note a record of its own, 4,194,304 to a file. Threadripper numbers its notes in 64-bit floating point, so a `.thr` holds up to 9,007,199,254,740,992 (2^53) notes; a chart with more says so and writes nothing (a `.ghx` lists more). A `.thr` lists notes and never one worth more: a chart with [compressed spam](#compressed-spam) goes into one as the notes it counts, each a record (2.9.0), and a file of 4,194,304 records of one note is packed once and written again for as many files as the run fills.

**Packed whole with Zstandard** (`.thr.zst`, 3.0.3, issue #246): the `.thr` archive in zstd's seekable format, as a `.ghx.zst` packs a `.ghx` - read where it is, frame by frame, never unpacked on the disk (a bundle's charts are difficulties too: `x.thr.zst#2`). Every place that saves a chart writes one: SNIFF's SAVE, the chart editor's Save as, the Chart Converter, JSON merging, `--convert`, `--merge` and `--max-notes` (the `.thr` written beside it, every note a record, then packed and removed); a `.thr` converted to `.thr.zst` is packed byte for byte, every chart of a bundle kept. 100,000,000 notes: a `.thr` of 2.07 MB, a `.thr.zst` of 57 KB, written in 4.4 s.

Which of the two section layouts a file uses: threadripper's header (version 1 and the record's size) or any of Psych's fields say threadripper's; failing both, sections that start at the running note count say threadripper's too — unless each also ends where its own BPM and beats say (God's Hand's earlier layout), as in a chart of one note a millisecond.

KREMK, also asked for in issue #36, could not be found anywhere; a sample file would let the game read it.

## ADR Engine charts

Andre's ADR Engine (a Psych Engine fork) keeps its charts in formats of its own; the game reads them all with code of its own (3.0.1), told apart by their first bytes:

| Format | What it is |
|---|---|
| FNFEBIN 1 to 5 (`.bin`; `.bin.zst` packed with Zstandard) | The Rust Editor's binary chart, big-endian: the song's fields, then its sections (length in steps, `mustHitSection`, notes as a time, a lane and a hold: lanes 0 to keys - 1 the opponent's, the rest the player's, whatever the section says) and, from FNFEBIN 4, **compact patterns** - a number of notes on a lane spread over a section's rows - read as all of the notes they hold (ADR Engine plays at most 100,000 a lane and 50 million in all; the game has no such top) |
| `.adrc` | A zip of `Stuff.json` (the song), `Sections.json` and `Notes.json` (the notes and patterns, the lanes as FNFEBIN's) |
| `.adrcbin` | `ADRCBIN1`, a JSON header, then an FNFEBIN 5, packed with Zstandard or as it is |
| `.adrcx` | `ADRCX001` and a table of chunks (META, SECT, NOTE), each packed with Zstandard; NOTE is an FNFEBIN 5 |
| `.adrcbinf` | The ADRC Chart Bin Format: a Psych chart's JSON without its notes, then every note a record of its own (its time and lane as differences from the note before, its hold), arithmetic-coded, then a CRC-32 of it all |
| `.adr` (`.tbl`) | ADR Engine's packed chart: threadripper's `.thr` layout ([above](#threadripper-charts-thr)) with ADR's own marks |

They are listed in song folders as any chart (`<song>-<difficulty>.adrcbinf`, `<song>.adrcx` as Normal...), opened in the chart editor and read by the Chart Converter, JSON merging and `--convert`. **The game writes `.adrcbinf` and `.adr`** - the chart editor's Save as, the Chart Converter, JSON merging, SNIFF's Save as, `--convert`, `--merge` and `--max-notes` - every note a record of its own (a stack as that many records, never a pattern), up to 2^53 - 1 notes (ADR Engine counts them in 64-bit floating point); times and holds are kept to the ninth decimal place of a millisecond (fewer past 37 minutes).

## Count charts (.raid, iutk)

Some engines store a chart as **cells**: a time, a lane and how many notes are stacked there. The game plays these as its own charts: each cell is one note that counts as all of its notes (one press hits the stack, and score, combo, misses and every total count each note). Counts are exact at any size and have **no top**, in songs and in the editor alike: a number takes as many 64-bit words as it needs, as far as the memory goes (2^65,536 − 1, a number of 19,729 digits, takes 8 KB; 2^10,000,000 − 1 takes 1.2 MB); a note holds up to 4,294,967,295 itself, more go to a table of the chart, each different count kept once. A song folder with either of these files lists it as a difficulty.

| Format | Engine | What it holds |
|---|---|---|
| `.bin` (`FNC1`, versions 2, 3, 4) | [iutk engine](https://codeberg.org/IAmCyklus/iutk-engine) (`data/Chart.bin`) | 8 lanes (0–3 the opponent's, 4–7 the player's), times in whole milliseconds, a 64-bit count a cell. Version 4 packs times, lane masks and counts as run-length varint streams with a CRC-32 each. The iutk engine plays at 120 BPM, and so do its charts here. |
| `.raid` (versions 1, 2) | [R-Slice](https://github.com/TofpFL/R-Slice) (RAID Engine) | microsecond events with lengths, lanes, note types and a 16-bit stack, in deflated chunks of ops: literal runs, and patterns from a table repeated, moved in time and lane, grouped and clipped, or burst; the chart's fields in a JSON section; CRC-32s on everything. Charts of up to 419 million events load (more is refused, with the count). |

### Compressed spam

**Compressed spam** is a note of the file worth more than itself: an iutk cell counting 3 billion notes, a `.raid` event stacking 65,535, a count in the game's old `.ghn`, `.ghc` or `.ghb` made before 2.5.0 (issue #51), or a run of theirs in a chart of 2^64 notes or more, more than any `.ghx` lists (the max-notes charts; issues #114, #118 and #124). The game plays it as it always has, every note counted, but:

- **WR mode** and **Note multipliers OFF** (Freeplay's modifier, or the pause menu's Remove Note Multipliers) play it as if each note of the file were one note, as they play a chart's Change Note Multiplier events as if they were not there;
- **No file the game writes keeps it** (2.9.0): every format lists each note it counts as a note of its own - a `.ghx` any number ([past a billion](#past-a-billion-notes) as revision 3), a `.ghc`, `.ghb` or `.ghn` up to 4,294,967,295, a `.thr` up to 2^53, iutk's `.bin` up to 2,147,483,647 (a cell counting one each) and a JSON up to 2^31 - and a chart past what the format asked for lists is not written, saying so (one of 2^64 notes or more in none). Saved again, a chart of compressed spam is that many notes listed, and no longer compressed spam.

Notes the game stacks itself — the same lane within 1 ms, listed one by one in the file, as in JSON charts, `.ghx`, `.thr`, FL Studio projects and iutk's version 2 — were each a note of the file, so they are no compressed spam: such charts play in WR mode.

## A whole FL Studio project (song.flp#playlist)

SNIFF reads one pattern of a project charted for it (its keys C3–D#3 and C4–D#4); converting the whole song from its playlist is on SNIFF's own to-do list. The game does it (issue #36): `song.flp#playlist` is the whole project as one chart, every note of every channel, through every clip of the playlist.

- **Lanes**: SNIFF's keys C, C#, D and D# are left, down, up and right; the same keys of every octave give the same lanes (the pitch modulo 4), so no note is left out.
- **Sides**: a channel and its "(Alt)" twin are one instrument; the first instrument with notes in the channel rack plays the player's side, the next the opponent's.
- **Holds**, as SNIFF makes them: a note played softly (velocity under 64) or a beat long or more holds for its length less a step. **Alt Animation**: the notes of "(Alt)" channels, and portamento notes (as SNIFF's Rust version marks them).
- **The playlist**: each pattern clip plays its window of the pattern (FL Studio 20 and later keep it in whole ticks), at its place in the song. A project without a playlist plays its patterns one after another, a bar each at least (a playlist of audio clips alone plays no notes). Bars of four beats; the camera on the side with more notes in each.
- **The beat**: the tempo counts beats, and a beat is the PPQ times the time signature's *steps per beat* over 4 (Project → General settings): with FL Studio's 4 steps, a quarter note; with 16, four of them. Both FL Studio readers (one pattern, the whole song) and AutoChart time notes so.
- **Every note counted**: the project is read a piece at a time (it can be gigabytes); each pattern keeps its distinct notes with how many times each is there, and each clip adds its notes' counts to the chart's cells. Nothing is multiplied: each count is how many notes of the project are there. Notes on the same lane less than 1 ms apart are one note that counts as all of them, as in every chart the game plays. A project that ends before its data says it does (cut short while copying, say) is refused, not converted in part.
- **FL Studio 20 to 26**: playlist clips of 32, 60 and 88 bytes, and FL Studio 25's event 0xAC (a dword, then text a byte long).
- **Issue #36's song** (FL Studio 26.1.3.5570, 4.08 GB, 295 BPM, PPQ 768 with 16 steps a beat): 57 patterns, 168,623,461 note records, 50,056 clips — **3,560,023,825,730 notes** (1,780,028,092,421 the player's, 1,779,995,733,309 the opponent's) from 0:26 to 6:40 of its 7:10, in 627,826 runs of the chart, read in about 6 s. Every note is kept, each run counted, with its holds, by 2.8.0's `.ghc` (244 KB) and 2.7.0's `.ghn` (213 KB), and without them by the iutk engine's FNC1 (8.2 MB, its cells [compressed spam](#compressed-spam)): all three are in the "charts made in sniff" mod pack, with the song's audio and video. Every note a record of its own, it is a `.ghx` of 1.80 GB ([past a billion notes](#past-a-billion-notes): made in 273 s), in the "charts made in sniff - every note" mod pack (a 48 MB zip). A `.thr` would take terabytes (16 bytes a note), and `.raid` stacks 65,535 notes an event (55,725,072 events; the game reads `.raid` but does not write it). Until 2.8.0's test builds the pack had a `.ghx` of each run once (627,826 notes, 344 KB): 99.8% of the notes left out, so it is gone (issue #124).
- **Projects of any size**: FL Studio keeps a project's data length in 32 bits, so one past 4 GiB says its length less a multiple of 4 GiB; the game reads such a project to its end when the sizes agree so (a project cut short is still refused). The playlist is read a piece at a time too, and the same clip stacked on several tracks counts every time, held in 128 bits a cell.
- **From a pipe**: `-#playlist` reads the project from standard input, as a decompressor gives it, so a project too big to unpack streams straight through: `xz -dc song.flp.xz | godshand --convert "-#playlist" out.ghx --title "Song"`.
- **Placed on its audio**: a project holds no audio; `--offset <ms>` moves the whole chart to where its song starts, and `--bpm <bpm>` gives the song's tempo, as SNIFF asks for it, when the project keeps FL Studio's own 120 (as The System Failure Trap's does). The beats move with the notes: the time before them gets a tempo that makes a whole number of beats, so every note stays on its beat (Quant-Based colours, the camera's beat zoom, steps and sections), in every format.
- **The Explodationation charts** (issue #36), in the "charts made in sniff" mod pack with their videos:

| Song | Project | Notes | Made with |
|---|---|---|---|
| Overflow Redemption but spam is extremely amplified | 13.7 GB (zipped), FL Studio 26.1.4, 522 BPM | **170,924,744,927,807** | `unzip -p ... \| godshand --convert "-#playlist" ... --offset 14751` |
| The System Failure Trap but spam is extremely amplified | 467.2 GiB (156 MB as `.xz`), FL Studio 26.1.4, the song at 346 BPM | **5,083,738,807,776,480** | `xz -dc ... \| godshand --convert "-#playlist" ... --bpm 346 --offset 11088` |

- **Fast boot** (issue #211; FL Studio 26.1.4.5589, its vocals project of 15.25 GiB, 327 BPM, PPQ 960 with 16 steps a beat): 38 patterns with notes, 659,555,864 note records, 5,907,310 clips — **463,205,366,907,408 notes** (231,602,686,399,602 the player's, 231,602,680,507,806 the opponent's), every one FL Studio plays (`godshand --count-flp` counts the same). Made into a `.ghx.zst` at once (`godshand --convert "<the project>.flp#playlist" fast-boot-GHX.ghx.zst --title "Fast boot"`: 21 minutes on 4 cores, the project read in 23 s), a `.ghx` of 262 GB packed in 130 MB, never whole on the disk: in the "charts made in sniff - every note" mod pack, with the song's audio and video (its animation video's, "Fastboot - Vs. Mitu FNF ANIMATION": Fastboot is a song of the Vs. Mitu mod; both cut 5.909 s in, where the chart's beat 0 is, so every Fast boot chart, made with no offset, plays in time with them). The project's own sheet says 463,205,402,936,926: it takes 1,540 clips of each G4 pattern where the playlist has 1,520, and 33,556,062 notes for the patterns that play 39,469,584. Its light charts, each of its 1,164,176 runs once with its count (the longest 1,237,634,496 notes), are in the "charts made in sniff" mod pack: a `.ghc` of 775 KB and a `.ghn` of 649 KB, read in a fifth of a second, for weaker devices too (issue #246). Since 2.9.0 the game itself writes every note as a note of its own ([the old formats](#the-old-formats-ghc-ghb-ghn-ghac) too); these two were made once, at the owner's request, by a build of 3.0.3 with 2.8.0's `.ghc` writer and 2.7.0's `.ghn` (version 3), and hold the same notes as the `.ghx.zst`, run for run.

- **Abode of the Dead** (issue #251): the chart of "JS Bambi Fansong Charts" (505 BPM, 666,283 notes) with its spam at **1,000,000 BPM** from 1:00.832 to 1:46.455 (sections 128 to 223) and at **10^12 BPM** from 3:02.495 to 3:32.911 (sections 384 to 447), every section as long as it was (7,920.79 and 7,920,792,079.21 beats where it had 4) and the song back at 505 BPM after each. There each stack of spam – one lane's notes less than 1 ms apart, either side's – has its notes times the new BPM over 505, rounded (a stack of 64 at 1,000,000 BPM: 126,733 notes; one of 18 at 10^12: 35,643,564,356), a stream's note left alone in its millisecond counts as a stack of one, and the notes that are not spam stay one each: **1,038,194,295,406,872 notes** (519,097,147,957,830 the player's, 519,097,147,449,042 the opponent's), every one a record – a `.ghx` of 565 GB (3,696,694,766 blocks) packed in a `.ghx.zst` of 68 MB, written by the game's `.ghx` writer in 10 minutes on 4 cores, never whole on the disk. In the "chart requests" mod pack, with the same notes in light `.ghc` and `.ghn` charts (each run once with its count, made once at the owner's request as Fast boot's: the game itself writes no such chart), and the song's audio, stage, shader (TransparentLatticePhase2 on its background), characters, events, note type and scripts as "JS Bambi Fansong Charts" has them – its two scripts that count the song's steps at 505 BPM take each step at its time at 505 BPM, else the screen would stay black from 1:00 on and the bloom it puts on the game and the HUD over the spam at 10^12 BPM (3:02.495 to 3:32.911) would not come on. At such tempos the chart editor draws a beat line every so many beats, a few thousand lines at most, and does not fill a section of more than a million snaps (the chart editor of 3.0.3 and earlier stops answering on those sections).

- **Making one**: `godshand --convert "song.flp#playlist" <out.ghx|.json|.ghc|.ghb|.ghn|.thr|.bin>`; the chart loader reads `song.flp#playlist` too. Every note of a project is a note listed (each one a clip plays), so its charts are no compressed spam. Past a billion notes a `.ghx` lists every one as [revision 3](#past-a-billion-notes) — gigabytes: Overflow Redemption's would take about 89 GB, The System Failure Trap's about 2.5 TB (`godshand --convert <song>-GHC.ghc <song>-GHX.ghx` makes them where the disk holds that; with less room nothing is written, and it says so) —; the other formats list as many as they hold (a `.ghc`, `.ghb` or `.ghn` 4,294,967,295, a `.thr` 2^53, iutk's `.bin` 2,147,483,647), and none keeps them counted any more (2.9.0).

## Max-notes charts (--max-notes)

`godshand --max-notes <out> <from ms> <to ms> [bpm] [title] [--notes <total>]` makes a chart of **10,000,000 notes**, or of any other number `--notes` gives — there is no top in memory: digits, or a power and what is added or taken away (`--notes 10^100`, `--notes 2^65536-1`) —, all of them the player's, 4 keys: notes every millisecond on each lane from `from` to `to`, each run an equal share of the total, one note after another (the first one also the remainder, so that they add up exactly). Every format writes each of them as a note of its own (2.9.0; 2.8.0 made 2^65,536 − 1, a number of 19,729 digits, kept counted in a few kilobytes of `.ghc`): a `.ghx` lists up to 2^64 − 1 (as many bytes as notes and more), a `.ghc`, `.ghb` or `.ghn` 4,294,967,295, a `.thr` 2^53, a JSON 2^31 and iutk's `.bin` 2,147,483,647; a chart of more says so and writes nothing. The chart editor's counts take the same powers when typed (`2^65536-1`). The "charts made in sniff" mod pack has two, made for issue #36, of 2^65,536 − 1 notes each, as 2.8.0's `.ghc` and 2.7.0's `.ghn`, played as they are ([compressed spam](#compressed-spam): no `.ghx` lists them):

| Song | Part | Runs | Size (`.ghc` / `.ghn`) |
|---|---|---|---|
| Andromeda Galaxy (the omniverse) | 0:36 to 2:05 | 356,004 | 4.7 KB / 12.6 KB |
| Hopeless (Pixelified) (vs. redacted fantrack) | 2:22 to 3:40 | 312,004 | 5.7 KB / 17.1 KB |

The pack's songs play their own instrumentals with their videos as the background (no stage, no characters: see [Mods](Mods.md#a-songs-background-video)).

## SNIFF on the main menu

**SNIFF** on the main menu (on unless Options → INTERFACE → SNIFF is off) makes a song's chart from its **FL Studio projects** (`.flp`, `.fsc`) and **MIDI files** the way [SNIFF](https://github.com/JordanSantiagoYT/SNIFF) does — not AutoChart: nothing is guessed from the audio, every note comes from the files. Its song list opens a screen laid out as FL Studio, as AutoChart's is:

- the **channel rack**: the song's sounds (to listen to: LISTEN) and **every channel** of the projects and MIDI files (a MIDI file's tracks apart, named as their tracks), each with its **role** and **ALT**:
  - **SNIFF KEYS**: SNIFF's own chart — C3–D#3 the player's left, down, up and right, C4–D#4 the opponent's; F3 and F#3 point the camera at the player or the opponent from that section on, A3 and A#3 give that section's opponent or player notes their alt animation; any other key is left out (the status says how many);
  - **PLAYER** / **OPPONENT**: every note of the channel is that side's, its lane the key's place in C, C#, D, D# (every octave alike), as the [whole-song conversion](#a-whole-fl-studio-project-songflpplaylist) reads instruments - or as **OPTIONS** choose (below);
  - **OFF**: left out; **ALT**: every note of the channel with its alt animation.

  The roles start as SNIFF would read the file: the FPC channel with SNIFF's keys (or, with no FPC, the first channel in SNIFF's keys with camera or alt marks) is SNIFF KEYS and the rest off; a MIDI file all in SNIFF's keys is SNIFF KEYS on every track; anything else by instrument (the first the player's, the second the opponent's, the others the player's, an "(Alt)" channel alt).
- the **playlist**: each sound's waveform and each channel's notes where the song plays them, and a **tempo lane** whose BPM changes go at section starts (where a Psych chart keeps them): a click adds one, the wheel over one changes it, a right click removes it (the later ones stay on their sections' starts; a project too big to keep follows them too);
- **the chart** under them, with the camera's side along its top, following every change;
- along the top: the **difficulty** it is saved as, the **pattern** read (a SNIFF chart's pattern — the one named as the difficulty — or the whole song: the playlist's clips, or - with no playlist - the patterns one after another; a playlist of audio clips alone plays no notes, so its first pattern is read), the **BPM** (SNIFF asks for the song's; FILE BPM takes the file's again) and the **scroll speed** (SNIFF's, the BPM / 50, or as set).

Several files make one chart, overlaid or one after another (FILES: AUTO tells them apart as JSON merging does). **PLAY CHART** (ENTER) plays it over the song - a run that keeps no score and no replay, as it is not one of the song's charts - and **LISTEN** (SPACE) plays the sounds alone; the arrows choose a channel and its role (the letters are the screen's shortcuts); **SAVE** writes it beside the song's charts as `<song>-sniff-<difficulty>` — **Psych's JSON** (what SNIFF makes, read by every engine), **`.ghx`** (every note listed, [past a billion](#past-a-billion-notes) too, then on a thread with how far it got: ESC stops it; 2^64 notes or more, or more than the disk holds listed, is not written, and the status says so) or a format of before - **`.ghc`**, **`.ghb`**, **`.ghn`**, **`.thr`** or iutk's **`.bin`** (issue #122), every note listed in each too (2.9.0, [the old formats](#the-old-formats-ghc-ghb-ghn-ghac)) — the other files of that name moved aside (`.bak`: one chart a name), listed as "Sniff <difficulty>" of the song (a loose audio file in `songs/` gets a folder of its own, with its audio); **EDIT** opens it in the chart editor. No watermark: it is the song's chart, as SNIFF would make it. The song's FL Studio projects are found by themselves (its charts' projects, and the ones beside its charts or its audio, or in the mod's `data/<song>/`); **+ FLP / MIDI** adds others. A project too big to keep in memory (past 512 MB) is read as it converts, the whole song, with a progress bar. **COUNT** (C) counts the chosen project's notes as FL Studio plays them ([below](#counting-an-fl-studio-projects-notes-count)).

**OPTIONS** (`M`, or the button at the top right; 3.0.2, issue #235 - after MegaOllz's MIDI-to-chart converter) choose how the instruments' notes and MIDI files become a chart. Each first choice is SNIFF's own way (as before); the others light the button up and are kept in the settings. UP/DOWN chooses, LEFT/RIGHT changes (SHIFT by 10, CTRL by 100), BACKSPACE gives back SNIFF's way:

| Option | SNIFF's way | The others |
|---|---|---|
| **Instrument lanes** | a PLAYER or OPPONENT note's lane is its pitch modulo the lanes (C, C#, D, D#...) | **Balanced**: each side's pitches by how many notes they have, the most used first, each to the side's lane with the fewest notes yet (the lowest on a tie) |
| **Lanes a side** | 4 | 1 to 1024: the pitches go round them (SNIFF KEYS' four too, when fewer); Psych's JSON gets `keyCount` and `mania` |
| **Instrument holds** | a note played softly or a beat long holds for its length less a step | **Every note its length**; **None** (every note a tap). SNIFF KEYS keep SNIFF's: their velocity tells holds |
| **Notes at one tick** | kept together (a stack) | **Spread inside the tick**: notes on one lane of a side at one tick spread evenly inside it, the first on it, none reaching the next tick (closer than a millisecond they still play as one stack) |
| **Velocity cutoff** | none | PLAYER and OPPONENT notes softer than a MIDI velocity (1 to 127) left out; the status says how many |
| **Offset** | 0 ms | every note that much later or sooner (none before 0); camera and alt marks stay on their sections |
| **Empty sections** | with no F3/F#3 marks, a section with no notes goes to the player | **The camera stays** where it was |
| **Files' roles** | by instrument (the first the player's, the second the opponent's, the others the player's) | **A side a file**: every instrument of the first file the player's, of the second the opponent's (a P1 and a P2 MIDI file); a change gives every file's channels these roles again |
| **Tempo lane** | the file's (FILE BPM) | every BPM halved (LEFT) or doubled (RIGHT), its changes kept on their beats - for a MIDI file made at another tempo |

Every note is still listed (none standing for more). A project too big to keep in memory (read as it converts) keeps SNIFF's ways.

`godshand --sniff-studio <song id> [--diff <name>]` opens the screen for a song (ids: `--list-songs`); `--studio-count` counts its first file's notes once it is read.

## MIDI files (.mid)

From 3.0.2 (issue #233) the game **writes MIDI files** too: any chart it reads - Psych's JSON, `.ghx`, `.ghx.zst`, `.thr`, ADR Engine's, iutk's, the old formats - becomes a Standard MIDI File (format 1) at the **PPQ** chosen, **96 to 15630** ticks a beat (960 unless chosen; 96, 120, 192, 240, 384, 480, 768, 960, 1920, 3840, 7680, 15360 and 15630 as steps, or any value between).

- **Where**: the Chart Converter (main menu `7`: `F` to *.mid*, LEFT/RIGHT the PPQ - SHIFT one by one, CTRL a hundred; on touch screens **PPQ -** and **PPQ +**), JSON merging's **FORMAT**, SNIFF's **SAVE** (as `.mid`), the chart editor's Song tab (**MIDI PPQ** and **Export MIDI (.mid)**: `<chart>.mid` beside the chart, on a thread, ESC stops it and nothing is written) and `godshand --convert <chart> <out.mid> [--ppq <96..15630>]` (also for `--merge`).
- **What is in it**: a tempo track with the chart's name, 4/4 and **every tempo change** of the chart (its BPM changes, as SNIFF reads them back), then the notes, **every note a MIDI note of its own** - a stack of a thousand is a thousand note-ons, never a note counting for more. A chart of four keys a side or fewer is written in **SNIFF's keys**: the player's notes on C3-D#3, the opponent's on C4-D#4, and a track of section marks - F3 or F#3 at each section's start (the camera on the player or the opponent), A3 where a section has its alt animation - so SNIFF (and the game's own SNIFF screen) reads it back as the same chart. More keys: each lane its own key from C4 up (from C-1 past 68 lanes), lanes past 128 on further channels.
- **Holds**: a hold is a long note at velocity 50 (a tap is a short one, at 100), as SNIFF tells them apart, and holds that overlap on one key go on channels of their own (2 to 16), so each keeps its length.
- **Big charts**: the file is written as it is made, through a `.part` renamed at the end (nothing half-written is left), with how far it got (ESC stops it). A track is never past MIDI's 4 GB a chunk: the notes go on in a track after it ("Player (2)"...), up to 65,535 tracks; a chart of more notes than the disk holds as MIDI (about 8 bytes a note) is not written, and the message says so.
- **Reading back**: SNIFF reads every tempo change of a MIDI file (before 3.0.2 only the first), so a chart written here at any PPQ comes back with its tempo map, its notes on the same ticks, its holds and its sections.

## Counting an FL Studio project's notes (COUNT)

**COUNT** (C, or the COUNT button) in SNIFF counts the chosen FL Studio project's notes **as FL Studio plays its playlist**, not only those its patterns hold: the idea of twiddlefinger4734's [FLPBM Counter in Rust](https://github.com/twiddlefinger4734/FLPBM-Counter-in-RUST), written anew for the game (issue #97).

- **The arrangement FL Studio has open** (the first, when the project does not say).
- **A muted clip plays nothing.**
- **A pattern plays once at a time**: a clip of it that starts while an earlier clip of it still plays sounds only from where that one ends - nothing, when that one lasts past it. So the same clip stacked on several tracks plays once.
- **Each clip plays its window** of the pattern: from where it starts in the pattern, for its length. A clip longer than its pattern plays the pattern to its end.
- **Unique notes**: a stacked copy of a note - the same channel, key and length at the same tick - sounds as the note it covers, so the unique count takes each once.

The report gives the notes in the patterns, the playlist's clips (muted ones, ones under an earlier clip of their pattern, ones past its last bar), **the notes FL Studio plays**, the unique notes, what SNIFF's [whole-song conversion](#a-whole-fl-studio-project-songflpplaylist) counts when it differs (every clip whole, muted and stacked ones too, so a chart can count a stack of clips as often as it is stacked), the length in bars, the patterns with notes that never play and those played with no notes, then each pattern's own counts. A project with no playlist counts each pattern once, one after another. Only the clips are kept in memory, so a project of any size is counted in the memory its playlist takes: issue #36's 3.80 GiB project (FL Studio 26.1.3) plays **3,560,023,825,730 notes** in 492 bars - 10,067,826 unique - counted in about 3 seconds. The count runs on its own thread; closing the report stops it, and COPY puts the report on the clipboard. MIDI files have their notes in the channel rack.

From the command line: `godshand --count-flp <project.flp> [--with-muted] [--sha256] [--no-patterns]` prints the same report: `--with-muted` counts muted clips as if they played, `--sha256` adds the file's SHA-256 and `--no-patterns` leaves each pattern's line out.

## AutoChart

**Closed for now** (issue #114: its owner is rethinking it): the AUTOCHART screen and its two options are gone, `--autochart`, `--autochart-studio`, `--train-autochart` and `--state autochart-list` refuse to start, and a song with audio alone ("no chart yet" in Freeplay) is not charted by AutoChart as it starts — choosing it opens the chart editor on it (issue #133: `7` does too), or chart it in SNIFF. Charts AutoChart saved before still play. What follows is how it works when it opens again.

Options → INTERFACE → **AutoChart** puts **AUTOCHART** on the main menu. Its song list opens a screen laid out as FL Studio:

- the **channel rack**: each of the song's sounds (Inst, Voices, the other stems, or an FL Studio project's channels) with its role (player, opponent, both in turns, off), its lanes (by pitch, drums, in turn, or SNIFF's keys), its amount and a mute;
- the **playlist** with the waveforms and the FL channels' notes, and a **tempo lane**: BPM changes are found in the audio or given, added, changed with the wheel and removed;
- **GENERATE**, **PLAY CHART**, **SAVE** (`<song>-autochart-<difficulty>.ghx` beside the song), **TRAIN**, **+ AUDIO** and **+ FLP** (an FL Studio project's channels, where its playlist places them).

**Training** (optional; Options → **AutoChart training** uses it): a model learns from every charted song of the installed mods when a note comes, whose it is, its lane and how many notes a second a song this loud gets, from the instrumental and both voices split into bands and from the beat. Each song is learned once, it is saved as it goes and taken up again, and spam charts are skipped (`godshand --train-autochart` does the same).

AutoChart's charts are saved only as **`.ghx`** marked as AutoChart's (`"autochart": true` in its song) or as its own **`.ghac`** (what it saved until 2.7.0), which no other engine reads: `--convert` and the editors write them only as one of those two, keeping the mark, and the song list plays a `.ghac` as it is (2.9.0; 2.8.0 made it a `.ghx`). Saved AutoCharts are listed as "AutoChart <difficulty>" of their song. Every AutoChart chart plays with **AUTOCHARTED** across the middle of the screen, semi-transparent, for the whole song, whatever the options.

## JSON merging

Options → INTERFACE → **JSON merging** puts **JSON MERGING** on the main menu: a chart split into parts (as players do to get past JS Engine's 16-million-note limit) merged back into one, with no limit on its notes.

- **Picking the parts**: the system's file manager opens to pick them all at once (Windows' dialog, osascript on macOS, zenity or kdialog on Linux, the document picker on Android). The screen lists each part's notes, sections and time span, in name order (`song-1`, `song-2`, ..., `song-10`); SHIFT+UP/DOWN, the buttons or dragging reorder them.
- **Any format** (2.7.0): the parts can be Psych's JSON, `.ghx`, `.thr`, the iutk engine's `.bin` or `.raid` (and the game's old `.ghc`, `.ghb`, `.ghn`) - mixed as they come - with no JSON made from them first. `F` takes every chart in `<game folder>/merge/`.
- **The format written** (**FORMAT**, `X`): Psych's **JSON** (every engine reads it), **`.ghx`** (the game's own: loads fastest, every note a record, [past a billion](#past-a-billion-notes) too), the game's old **`.ghc`**, **`.ghb`** or **`.ghn`** (issue #122), **`.thr`**, the iutk engine's **`.bin`** or a **MIDI file** (`.mid`, 3.0.2: [at the PPQ chosen](#midi-files-mid)) - every note listed in each, up to what it holds (2.9.0: [above](#the-old-formats-ghc-ghb-ghn-ghac); past it nothing is written and the message says so). The `.ghx` is made straight from the parts, with no JSON in between: a fraction of the time and the size. The merged chart is named after the first part without its number (`bopeebo-hard-2` → `bopeebo-hard`), beside it, never over a file or beside a chart of that name in another format (then `-merged`).
- **Two shapes of split chart**, found by themselves or chosen: **overlay** (each part is the whole song with some of its notes) and **append** (each part goes on after the one before; parts whose notes start again from 0 are moved after the others, with a BPM change where a part's tempo differs).
- **MERGE** shows its progress and can be stopped. The chart is written as it is made, a big part's notes waiting in a temporary file, so any number of notes merges in the memory of one part. Events are kept once, Psych 1.0 charts stay Psych 1.0, and an existing file is never written over.
- From the command line: `godshand --merge <out> <part> ... [--merge-mode auto|overlay|append]`, the format by `<out>`'s extension.

## Events

Events come from the chart's own `events` list and from `events.json` beside it. Psych's events, JS Engine's (Set/Tween Camera Zoom, Camera Bopping, Camera Twist, Change Note Multiplier, Rainbow Eyesore...) and V-Slice's (FocusCamera, ZoomCamera, SetCameraBop) are built in. Any other event runs the mod's `custom_events/<name>.lua` (see [Callbacks](Callbacks.md#events)).

The game keeps keys of its own in a chart's `song` object (issue #102), which other engines leave alone:

| Key | What | Example |
|---|---|---|
| `ghScriptTimes` | when the song's own scripts (`data/<song>/`) run: start and end in milliseconds; an end below 0 is the song's end; a script not listed runs all song long | `{"intro.lua": [0, 12000], "drop.hx": [45000, -1]}` |
| `ghEventLengths` | which value of a custom event is how long it lasts: `v1s` / `v2s` (value 1 / 2 in seconds), `v1t` / `v2t` (in steps), `-` (at once); a name not listed takes its description's | `{"Hud Fade": "v1s", "Colored_Apple": "v2s"}` |
| `autochart` | the chart was made by [AutoChart](#autochart): it plays with the AUTOCHARTED mark, and is saved only as `.ghx` | `true` |

Dek Engine (Vs Dek V2) builds some events into its executable, so its songs use them with no script. The game plays these, unless the mod has a `custom_events` script of the same name:

| Event | Value 1 | Value 2 |
|---|---|---|
| Camera rotate on | how fast the game camera sways (radians a second, in song time) | how far it sways each way, in degrees |
| Camera rotate off | - | - (the camera goes straight again) |
| Flash | how long a white flash over everything lasts, in seconds | how strong it is (1 = full) |
