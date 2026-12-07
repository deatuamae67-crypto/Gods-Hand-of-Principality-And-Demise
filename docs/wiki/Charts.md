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
| God's Hand binary | `.ghc` (below) |
| God's Hand bigits | `.ghb`, the smallest (below) |
| Count charts | God's Hand's `.ghn`, R-Slice's `.raid` and the iutk engine's `Chart.bin` (FNC1) (below) |
| Threadripper engine | `.thr`, as the strand engine reads it (below) |
| AutoChart | `.ghac`, saved by the AUTOCHART screen; God's Hand only, with a shame watermark (below) |
| Audio only | a folder with a song and no chart: AutoChart makes one for every track of 30 s or more |

Charts can have 1 to 1024 keys a side (the chart editor makes them too): `keyCount` (up to 100), or `mania` (Dave & Bambi, Kade, Andromeda, Psych Extra Keys up to `mania` 17 for 18 keys, Shaggy), or Denpa Engine's `options.mania`. The notes decide which numbering a chart uses; a chart without either has 4 keys, as in Psych. Options → GAMEPLAY → Extra keys OFF plays everything with 4 keys.

- **10 to 18 keys** use the lane widths, arrow directions and keys of the extra keys scripts of JS Engine mods (18 keys: `Q W E R A S D F V N H J K L U I O P`). Options → CONTROLS → **Key bindings** changes the key of every lane, for each key count from 1 to 18 (a Bluetooth keyboard works on Android too).
- **19 to 1024 keys**: the lanes narrow to fit and take the keyboard's keys row by row (`1`–`0`, `Q`–`]`, `A`–`'`, `Z`–`/`: 43 keys); the bot plays the lanes past them for you. The chart editor scrolls sideways through charts wider than its grid (`Ctrl` + wheel, or the bar over the lanes).
- **Leather Engine** charts can give each side its own key count: `keyCount` is the opponent's and `playerKeyCount` the player's. A note's value belongs to the side the section is on when it is under that side's key count, and to the other side otherwise; its lane is the value modulo its side's keys, as in Leather.
- **Scripts that fake extra keys** in a 4-key engine (the "Extra Keys Script" of JS Engine mods, which builds its own arrows) do not run: the game plays the chart's keys itself.

## Huge charts

Charts of millions of notes load in seconds:

- From 8 MB on, a chart is streamed: one thread reads ahead while the sections are parsed on every core, and JSON's structural characters are found 64 bytes at a time with SIMD (SSE2 or NEON). A 200 MB chart loads in about 0.3 s; 1.5 GB / 25 million notes in about 5 s, with bounded memory.
- Big charts are kept in a cache (`cache/charts/` in the user's folder, up to 4 GB), so they load faster the second time.
- Notes stacked on the same millisecond stay merged in memory, but each one counts for hits, combo, score and totals.

## Binary charts (.ghc)

A `.ghc` file holds a Psych chart in a fraction of its JSON size and loads faster. Nothing is lost: the game reads it as the chart it was made from.

- **How it is built**: the song data, sections and events stay as compressed JSON. The notes become columns: times, hold lengths, lanes, stacks and note types. Each time is stored as how much the gap from the note before changed, in nanoseconds; hold lengths are stored in microseconds. Small numbers like these pack very well. The columns are compressed with deflate in blocks of 262,144 notes, and the blocks are unpacked on every core at once. Deflate and not a stronger packer: past this point a smaller file costs more time to unpack than it saves to read.
- **Versions**: version 2 (God's Hand 1.11.0) keeps note values up to 255, for charts of up to 100 keys a side; version 3 values up to 2047 (1024 keys a side); version 4 (2.3.0) added a table of counts of any size for count charts' cells, and version 5 (2.4.1) a count that repeats the one before as one byte. **Version 6** (2.5.0) has version 5's layout, but what it holds is **notes listed one by one**: a note's stack byte (up to 255) or its number in the table (any size) is how many times that note comes, one after another — each one a note of the chart, never a note worth more (see [compressed spam](#compressed-spam)). Versions 4 and 5 held count charts' cells and are read as compressed spam. A chart with no run past 255 is still written as version 3, which every version of the game reads; versions 1 to 5 still open.
- **How much smaller**: a spam chart of 3.42 million notes went from 201.1 MB of JSON to 2.4 MB (84.6× smaller, converted in 0.31 s) and loads in 150 ms instead of 240 ms. A small chart of 1,400 notes went from 34.5 KB to 2.6 KB (13.4× smaller).
- **Making one**:
  - main menu `7` → **Chart Converter**: pick a mod, then convert one chart or all of them, from any format the game reads (see [the chart converter](Editors.md#chart-converter)). Each line shows how much smaller its file got.
  - the chart editor's Song tab, **Save as**: *Psych JSON*, *Binary .ghc* or *Both*. The `.ghc` is written straight from the notes, without writing the JSON first, so a chart too big to keep as JSON can be edited and saved as `.ghc` alone. A chart opens with the choice that matches its files (a `.ghc` alone saves as `.ghc`). Saving as Psych JSON while a `.ghc` is beside it moves the old `.ghc` aside (to `.ghc.bak`, or deletes it when the original is already kept there), because the game would otherwise go on playing the old one.
- **Which file plays**: a `.ghc` alone is a chart like any JSON. When a song has both `<chart>.json` and `<chart>.ghc`, Freeplay lists the song once and plays the `.ghc`. Keep the JSON if other engines should still read the song; they do not know `.ghc`.

The file layout is described at the top of `src/chart_binary.cpp`.

## Bigit charts (.ghb)

The smallest of the game's formats, made for issue #36's "try bigits". A *bigit* is a digit of a number too big for any machine integer, as bignum libraries call them: the whole chart's notes become one such number. An arithmetic coder narrows an interval note by note, each note taking a share as large as the chance the model gave it, and the file keeps the digits of a number inside the final interval. A note the model expected costs a fraction of a bit; a surprise costs more.

- **The models**, learnt as the notes go by (nothing is stored but the bigits): charts repeat themselves, so after the same six notes as before the note that followed them then is expected again; otherwise the gap to the note before (the same again, a chord, one of the last four gaps, or a new one), the lane from the lanes before it, the sustain, the stack and the note type. A second model mixes predictions over the `.ghc` columns (orders 0 to 3 and a match model, PAQ style). Each block of 524,288 notes keeps whichever made it smaller; blocks are decoded on every core.
- **Nothing is lost**: the game reads a `.ghb` as the chart it was made from, exactly as its `.ghc`.
- **Sizes** (`.ghc` → `.ghb`): Taimuresu Overkill 54.6 KB → **35.0 KB** (15.9 MB as JSON); the spam chart of 3.42 million notes 2.41 MB → **2.08 MB** (201.1 MB as JSON).
- **What it trades**: a model predicts slower than deflate unpacks, so the biggest charts load 0.4 to 0.8 s slower as `.ghb` than as `.ghc`.
- **Runs of any size**: **version 4** (2.5.0) lists every note as `.ghc` 6 does — a run of the same note, of any length, in a few bytes, and a run as long as the one before in one. Versions 2 (2.3.0) and 3 (2.4.1) held count charts' cells and are read as [compressed spam](#compressed-spam); a chart with no run past 255 is still written as version 1. The max-notes charts below take **2 to 3 KB** as `.ghb` for 2^65,536 − 1 notes each, and one of 2^10,000,000 − 1 notes 2 KB.
- **Making one**: `godshand --convert <chart> <out.ghb>` (any chart the game reads). When a song has both, the `.ghc` plays; a `.ghb` wins over a JSON of the same name.

The file layout is described at the top of `src/bigit_chart.hpp`.

## Threadripper charts (.thr)

The [threadripper](https://github.com/buatedz/threadripper) engine's charts (buatedz's, which [strand](https://github.com/buatedz/strand) reads too), as it writes them now:

- a zip archive (zip64 too) with `<song>-metadata.json` (its "tbl" format) and `notes/<prefix>sections.bin`, `notes-00000.bin`...; entries stored, deflated, packed with Zstandard or with **LZMA** (ZIP method 14: God's Hand decodes it itself, from the format's specification);
- 16-byte note records, with their byte planes and time differences undone ("filtered");
- **sections** as threadripper keeps them: the number of the section's first note, and Psych's `sectionBeats`, `bpm`, `changeBPM`, `mustHitSection`, `gfSection` and `altAnim` — the tempo, the sections and the camera come from them (God's Hand's own `.thr` of 2.3.0 and before, laid out otherwise, is still read);
- holds kept exactly apart (`lengths.bin`), notes too big for a record (`extras.bin`, Haxe-serialized), and events in `<song>-events.json`;
- **bundles**: a `.thr` holding several charts lists each one as a difficulty (`x.thr#2` is its second);
- `noteData` on the section's mustHit side, or the player's for `psych_v1`; note types through the same names as JSON charts (Hurt Note: a mine).

Song folders list `.thr` charts, and `--convert` reads them into any other format. God's Hand **makes `.thr` again** from 2.5.0 (2.4.1 made none): `godshand --convert <chart> <out.thr>` writes threadripper's own layout (deflated, filtered, Psych's section fields, the events in `<song>-events.json` too), every note a record of its own, 4,194,304 to a file. Threadripper numbers its notes in 64-bit floating point, so a `.thr` holds up to 9,007,199,254,740,992 (2^53) notes; a chart with more says so and is kept as `.ghn`, `.ghc` or `.ghb`. A `.thr` lists notes and never one worth more, so a chart with [compressed spam](#compressed-spam) is not made into one.

Which of the two section layouts a file uses: threadripper's header (version 1 and the record's size) or any of Psych's fields say threadripper's; failing both, sections that start at the running note count say threadripper's too — unless each also ends where its own BPM and beats say (God's Hand's earlier layout), as in a chart of one note a millisecond.

KREMK, also asked for in issue #36, could not be found anywhere; a sample file would let the game read it.

## Count charts (.ghn, .raid, iutk)

Some engines store a chart as **cells**: a time, a lane and how many notes are stacked there. God's Hand plays these as its own charts: each cell is one note that counts as all of its notes (one press hits the stack, and score, combo, misses and every total count each note). Counts are exact at any size and have **no top**, in songs and in the editor alike: a number takes as many 64-bit words as it needs, as far as the memory goes (2^65,536 − 1, a number of 19,729 digits, takes 8 KB; 2^10,000,000 − 1 takes 1.2 MB); a note holds up to 4,294,967,295 itself, more go to a table of the chart, each different count kept once. A song folder with any of these files lists it as a difficulty (a `.ghn` wins over a `.json` or `.ghc` of the same name).

| Format | Engine | What it holds |
|---|---|---|
| `.bin` (`FNC1`, versions 2, 3, 4) | [iutk engine](https://codeberg.org/IAmCyklus/iutk-engine) (`data/Chart.bin`) | 8 lanes (0–3 the opponent's, 4–7 the player's), times in whole milliseconds, a 64-bit count a cell. Version 4 packs times, lane masks and counts as run-length varint streams with a CRC-32 each. The iutk engine plays at 120 BPM, and so do its charts here. |
| `.raid` (versions 1, 2) | [R-Slice](https://github.com/TofpFL/R-Slice) (RAID Engine) | microsecond events with lengths, lanes, note types and a 16-bit stack, in deflated chunks of ops: literal runs, and patterns from a table repeated, moved in time and lane, grouped and clipped, or burst; the chart's fields in a JSON section; CRC-32s on everything. Charts of up to 419 million events load (more is refused, with the count). |
| `.ghn` (versions 1 to 3) | God's Hand | everything a chart holds, every note listed, runs of any length (below) |

### .ghn, God's Hand Notes

Made to go past both: iutk's counts stop at 2^64, `.raid` stacks at 65,535, and neither keeps everything a chart has.

- **Every note listed** (version 3, 2.5.0): each note of the file says how many times it comes, one after another at its time and lane — each one a note of the chart, never a note worth more. The run is a variable-length number with no limit (2^65,536 − 1 takes 9,363 bytes), and a run as long as the one before takes a byte. The totals of each side and of the file are written as decimal numbers of any length and checked when the chart loads. Versions 1 and 2 (2.1.0 to 2.4.1) held count charts' cells, notes worth more than one, and are read as [compressed spam](#compressed-spam) when a note of theirs counts more than one.
- **Everything a chart has**: title, characters, stage, keys a side (2048 lanes), scroll speed, note types, tempo changes, camera focus, sections and Psych events; sustains and note flags; times in nanoseconds (292 years either way).
- **Blocks**: notes in blocks of 65,536 (columns of time steps, lanes, kinds, types, lengths and counts, deflated), each with a CRC-32, decoded on every core at once.
- **Repeats**: a block that is an earlier one moved in time is stored as a repeat of it — up to 2^64 − 1 copies a given shift apart. A spam chart that repeats one pattern is stored once. Copies that land in the same millisecond of a lane fold into one note counting all of them (the game judges a lane a millisecond at a time), so a trillion notes a nanosecond apart load as a million notes, each counting a million.
- **Sizes**: Taimuresu Overkill (1,059,988 notes): JSON 15.9 MB, `.ghc` 54.6 KB, `.ghn` **47.9 KB**, iutk FNC1 3.5 MB. For Hire (4,680 notes): JSON 238 KB, `.ghc` 5.6 KB, `.ghn` 5.3 KB.
- **Making one**: `godshand --convert <chart> <out.ghn>` (any chart the game reads with no compressed spam; `.ghc`, `.ghb`, `.thr` and iutk's `.bin` too, by the output's extension), or the chart editor's Song tab, **Save as: Count .ghn** (each stack is a run of that many notes; a chart that would list more than 2^31 notes one by one in JSON is saved this way).

The layouts of all three are described at the top of `src/count_charts.hpp`.

### Compressed spam

**Compressed spam** is a note of the file worth more than itself: an iutk cell counting 3 billion notes, a `.raid` event stacking 65,535, or a count in a `.ghn`, `.ghc` or `.ghb` made before 2.5.0 (issue #51). The game plays it as it always has, every note counted, but:

- **WR mode** does not play a chart with compressed spam (nor one with note multipliers);
- **God's Hand's own formats and `.thr` do not take it**: from 2.5.0 they list every note one by one (`.ghn` 3, `.ghc` 6, `.ghb` 4), so `--convert` and the editors refuse to write compressed spam into them, saying so, and write nothing. Its own format is iutk's `.bin`: the chart editor saves a chart with compressed spam as `.bin` beside its JSON (keeping the earlier file as `.bak` once).

Notes the game stacks itself — the same lane within 1 ms, listed one by one in the file, as in JSON charts, `.thr`, FL Studio projects, iutk's version 2 and every `.ghn` repeat — were each a note of the file, so they are no compressed spam: such charts convert to every format and play in WR mode. A run in a `.ghn` 3, `.ghc` 6 or `.ghb` 4 is notes listed one by one too.

## A whole FL Studio project (song.flp#playlist)

SNIFF reads one pattern of a project charted for it (its keys C3–D#3 and C4–D#4); converting the whole song from its playlist is on SNIFF's own to-do list. God's Hand does it (issue #36): `song.flp#playlist` is the whole project as one chart, every note of every channel, through every clip of the playlist.

- **Lanes**: SNIFF's keys C, C#, D and D# are left, down, up and right; the same keys of every octave give the same lanes (the pitch modulo 4), so no note is left out.
- **Sides**: a channel and its "(Alt)" twin are one instrument; the first instrument with notes in the channel rack plays the player's side, the next the opponent's.
- **Holds**, as SNIFF makes them: a note played softly (velocity under 64) or a beat long or more holds for its length less a step. **Alt Animation**: the notes of "(Alt)" channels, and portamento notes (as SNIFF's Rust version marks them).
- **The playlist**: each pattern clip plays its window of the pattern (FL Studio 20 and later keep it in whole ticks), at its place in the song. A project without a playlist plays its patterns one after another, a bar each at least (a playlist of audio clips alone plays no notes). Bars of four beats; the camera on the side with more notes in each.
- **The beat**: the tempo counts beats, and a beat is the PPQ times the time signature's *steps per beat* over 4 (Project → General settings): with FL Studio's 4 steps, a quarter note; with 16, four of them. Both FL Studio readers (one pattern, the whole song) and AutoChart time notes so.
- **Every note counted**: the project is read a piece at a time (it can be gigabytes); each pattern keeps its distinct notes with how many times each is there, and each clip adds its notes' counts to the chart's cells. Nothing is multiplied: each count is how many notes of the project are there. Notes on the same lane less than 1 ms apart are one note that counts as all of them, as in every chart the game plays. A project that ends before its data says it does (cut short while copying, say) is refused, not converted in part.
- **FL Studio 20 to 26**: playlist clips of 32, 60 and 88 bytes, and FL Studio 25's event 0xAC (a dword, then text a byte long).
- **Issue #36's song** (FL Studio 26.1.3.5570, 4.08 GB, 295 BPM, PPQ 768 with 16 steps a beat): 57 patterns, 168,623,461 note records, 50,056 clips — **3,560,023,825,730 notes** (1,780,028,092,421 the player's, 1,779,995,733,309 the opponent's) from 0:26 to 6:40 of its 7:10, in 627,826 runs of the chart, read in about 6 s. As `.ghn` 213 KB, `.ghc` 244 KB, `.ghb` 159 KB, iutk FNC1 8.2 MB; it is in the "charts made in sniff" mod pack, with the song's audio and video. Not as `.thr` (a record of 16 bytes each: terabytes) or `.raid` (65,535 notes an event: 55,725,072 events; God's Hand reads `.raid` but does not write it).
- **Projects of any size**: FL Studio keeps a project's data length in 32 bits, so one past 4 GiB says its length less a multiple of 4 GiB; the game reads such a project to its end when the sizes agree so (a project cut short is still refused). The playlist is read a piece at a time too, and the same clip stacked on several tracks counts every time, held in 128 bits a cell.
- **From a pipe**: `-#playlist` reads the project from standard input, as a decompressor gives it, so a project too big to unpack streams straight through: `xz -dc song.flp.xz | godshand --convert "-#playlist" out.ghn --title "Song"`.
- **Placed on its audio**: a project holds no audio; `--offset <ms>` moves the whole chart to where its song starts, and `--bpm <bpm>` gives the song's tempo, as SNIFF asks for it, when the project keeps FL Studio's own 120 (as The System Failure Trap's does). The beats move with the notes: the time before them gets a tempo that makes a whole number of beats, so every note stays on its beat (Quant-Based colours, the camera's beat zoom, steps and sections), in `.ghn`, `.ghc` and `.ghb` alike.
- **The Explodationation charts** (issue #36), in the "charts made in sniff" mod pack with their videos:

| Song | Project | Notes | Made with |
|---|---|---|---|
| Overflow Redemption but spam is extremely amplified | 13.7 GB (zipped), FL Studio 26.1.4, 522 BPM | **170,924,744,927,807** | `unzip -p ... \| godshand --convert "-#playlist" ... --offset 14751` |
| The System Failure Trap but spam is extremely amplified | 467.2 GiB (156 MB as `.xz`), FL Studio 26.1.4, the song at 346 BPM | **5,083,738,807,776,480** | `xz -dc ... \| godshand --convert "-#playlist" ... --bpm 346 --offset 11088` |

- **Making one**: `godshand --convert "song.flp#playlist" <out.ghn|.ghc|.ghb|.thr|.bin>`; the chart loader reads `song.flp#playlist` too. Every note of a project is a note listed (each one a clip plays), so its charts are no compressed spam.

## Max-notes charts (--max-notes)

`godshand --max-notes <out> <from ms> <to ms> [bpm] [title] [--notes <total>]` makes a chart of **2^65,536 − 1 notes** (a number of 19,729 digits: 2.0035... × 10^19728), or of any other number `--notes` gives — there is no top: digits, or a power and what is added or taken away (`--notes 10^100`, `--notes 2^10000000-1`) —, all of them the player's, 4 keys: notes every millisecond on each lane from `from` to `to`, each run an equal share of the total, one note after another (the first one also the remainder, so that they add up exactly). `.ghn`, `.ghc` and `.ghb` hold any number of notes; `.thr` up to 2^53 (a record each) and iutk's `.bin` 64-bit counts (`.raid` stacks 65,535 notes an event at most). The chart editor's counts take the same powers when typed (`2^65536-1`). The "charts made in sniff" mod pack has two, made for issue #36:

| Song | Part | Notes in the file | `.ghn` | `.ghc` | `.ghb` |
|---|---|---|---|---|---|
| Andromeda Galaxy (the omniverse) | 0:36 to 2:05 | 356,004 | 12.6 KB | 4.7 KB | 2.0 KB |
| Hopeless (Pixelified) (vs. redacted fantrack) | 2:22 to 3:40 | 312,004 | 17.1 KB | 5.7 KB | 3.2 KB |

The pack's songs play their own instrumentals with their videos as the background (no stage, no characters: see [Mods](Mods.md#a-songs-background-video)).

## SNIFF on the main menu

**SNIFF** on the main menu (on unless Options → INTERFACE → SNIFF is off) makes a song's chart from its **FL Studio projects** (`.flp`, `.fsc`) and **MIDI files** the way [SNIFF](https://github.com/JordanSantiagoYT/SNIFF) does — not AutoChart: nothing is guessed from the audio, every note comes from the files. Its song list opens a screen laid out as FL Studio, as AutoChart's is:

- the **channel rack**: the song's sounds (to listen to: LISTEN) and **every channel** of the projects and MIDI files (a MIDI file's tracks apart, named as their tracks), each with its **role** and **ALT**:
  - **SNIFF KEYS**: SNIFF's own chart — C3–D#3 the player's left, down, up and right, C4–D#4 the opponent's; F3 and F#3 point the camera at the player or the opponent from that section on, A3 and A#3 give that section's opponent or player notes their alt animation; any other key is left out (the status says how many);
  - **PLAYER** / **OPPONENT**: every note of the channel is that side's, its lane the key's place in C, C#, D, D# (every octave alike), as the [whole-song conversion](#a-whole-fl-studio-project-songflpplaylist) reads instruments;
  - **OFF**: left out; **ALT**: every note of the channel with its alt animation.

  The roles start as SNIFF would read the file: the FPC channel with SNIFF's keys (or, with no FPC, the first channel in SNIFF's keys with camera or alt marks) is SNIFF KEYS and the rest off; a MIDI file all in SNIFF's keys is SNIFF KEYS on every track; anything else by instrument (the first the player's, the second the opponent's, the others the player's, an "(Alt)" channel alt).
- the **playlist**: each sound's waveform and each channel's notes where the song plays them, and a **tempo lane** whose BPM changes go at section starts (where a Psych chart keeps them): a click adds one, the wheel over one changes it, a right click removes it (the later ones stay on their sections' starts; a project too big to keep follows them too);
- **the chart** under them, with the camera's side along its top, following every change;
- along the top: the **difficulty** it is saved as, the **pattern** read (a SNIFF chart's pattern — the one named as the difficulty — or the whole song: the playlist's clips, or - with no playlist - the patterns one after another; a playlist of audio clips alone plays no notes, so its first pattern is read), the **BPM** (SNIFF asks for the song's; FILE BPM takes the file's again) and the **scroll speed** (SNIFF's, the BPM / 50, or as set).

Several files make one chart, overlaid or one after another (FILES: AUTO tells them apart as JSON merging does). **PLAY CHART** (ENTER) plays it over the song - a run that keeps no score and no replay, as it is not one of the song's charts - and **LISTEN** (SPACE) plays the sounds alone; the arrows choose a channel and its role (the letters are the screen's shortcuts); **SAVE** writes it beside the song's charts as `<song>-sniff-<difficulty>` — **Psych's JSON** (what SNIFF makes, read by every engine), **`.ghc`** or **`.ghn`** — listed as "Sniff <difficulty>" of the song (a loose audio file in `songs/` gets a folder of its own, with its audio); **EDIT** opens it in the chart editor. No watermark: it is the song's chart, as SNIFF would make it. The song's FL Studio projects are found by themselves (its charts' projects, and the ones beside its charts or its audio, or in the mod's `data/<song>/`); **+ FLP / MIDI** adds others. A project too big to keep in memory (past 512 MB) is read as it converts, the whole song, with a progress bar. **COUNT** (C) counts the chosen project's notes as FL Studio plays them ([below](#counting-an-fl-studio-projects-notes-count)).

`godshand --sniff-studio <song id> [--diff <name>]` opens the screen for a song (ids: `--list-songs`); `--studio-count` counts its first file's notes once it is read.

## Counting an FL Studio project's notes (COUNT)

**COUNT** (C, or the COUNT button) in SNIFF counts the chosen FL Studio project's notes **as FL Studio plays its playlist**, not only those its patterns hold: the idea of twiddlefinger4734's [FLPBM Counter in Rust](https://github.com/twiddlefinger4734/FLPBM-Counter-in-RUST), written anew for God's Hand (issue #97).

- **The arrangement FL Studio has open** (the first, when the project does not say).
- **A muted clip plays nothing.**
- **A pattern plays once at a time**: a clip of it that starts while an earlier clip of it still plays sounds only from where that one ends - nothing, when that one lasts past it. So the same clip stacked on several tracks plays once.
- **Each clip plays its window** of the pattern: from where it starts in the pattern, for its length. A clip longer than its pattern plays the pattern to its end.
- **Unique notes**: a stacked copy of a note - the same channel, key and length at the same tick - sounds as the note it covers, so the unique count takes each once.

The report gives the notes in the patterns, the playlist's clips (muted ones, ones under an earlier clip of their pattern, ones past its last bar), **the notes FL Studio plays**, the unique notes, what SNIFF's [whole-song conversion](#a-whole-fl-studio-project-songflpplaylist) counts when it differs (every clip whole, muted and stacked ones too, so a chart can count a stack of clips as often as it is stacked), the length in bars, the patterns with notes that never play and those played with no notes, then each pattern's own counts. A project with no playlist counts each pattern once, one after another. Only the clips are kept in memory, so a project of any size is counted in the memory its playlist takes: issue #36's 3.80 GiB project (FL Studio 26.1.3) plays **3,560,023,825,730 notes** in 492 bars - 10,067,826 unique - counted in about 3 seconds. The count runs on its own thread; closing the report stops it, and COPY puts the report on the clipboard. MIDI files have their notes in the channel rack.

From the command line: `godshand --count-flp <project.flp> [--with-muted] [--sha256] [--no-patterns]` prints the same report: `--with-muted` counts muted clips as if they played, `--sha256` adds the file's SHA-256 and `--no-patterns` leaves each pattern's line out.

## AutoChart (.ghac)

Options → INTERFACE → **AutoChart** puts **AUTOCHART** on the main menu. Its song list opens a screen laid out as FL Studio:

- the **channel rack**: each of the song's sounds (Inst, Voices, the other stems, or an FL Studio project's channels) with its role (player, opponent, both in turns, off), its lanes (by pitch, drums, in turn, or SNIFF's keys), its amount and a mute;
- the **playlist** with the waveforms and the FL channels' notes, and a **tempo lane**: BPM changes are found in the audio or given, added, changed with the wheel and removed;
- **GENERATE**, **PLAY CHART**, **SAVE** (a `.ghac` beside the song), **TRAIN**, **+ AUDIO** and **+ FLP** (an FL Studio project's channels, where its playlist places them).

**Training** (optional; Options → **AutoChart training** uses it): a model learns from every charted song of the installed mods when a note comes, whose it is, its lane and how many notes a second a song this loud gets, from the instrumental and both voices split into bands and from the beat. Each song is learned once, it is saved as it goes and taken up again, and spam charts are skipped (`godshand --train-autochart` does the same).

AutoChart's charts are saved only as **`.ghac`** (a `.ghn` with its own magic), which no other engine reads: `--convert` refuses to make one from a real chart, and the editors keep them as `.ghac`. Saved AutoCharts are listed as "AutoChart <difficulty>" of their song. Every AutoChart chart plays with **AUTOCHARTED** across the middle of the screen, semi-transparent, for the whole song, whatever the options.

## JSON merging

Options → INTERFACE → **JSON merging** puts **JSON MERGING** on the main menu: a chart split into parts (as players do to get past JS Engine's 16-million-note limit) merged back into one, with no limit on its notes.

- **Picking the parts**: the system's file manager opens to pick them all at once (Windows' dialog, osascript on macOS, zenity or kdialog on Linux, the document picker on Android). The screen lists each part's notes, sections and time span, in name order (`song-1`, `song-2`, ..., `song-10`); SHIFT+UP/DOWN, the buttons or dragging reorder them.
- **Any format** (2.7.0): the parts can be Psych's JSON, `.ghc`, `.ghb`, `.ghn`, `.thr`, the iutk engine's `.bin` or `.raid` - mixed as they come - with no JSON made from them first. `F` takes every chart in `<game folder>/merge/`.
- **The format written** (**FORMAT**, `X`): Psych's **JSON** (every engine reads it), **`.ghc`** (loads fastest), **`.ghb`** (the smallest), **`.ghn`**, **`.thr`** or the iutk engine's **`.bin`**. God's Hand's formats are made straight from the parts, with no JSON in between: a fraction of the time and the size. The merged chart is named after the first part without its number (`bopeebo-hard-2` → `bopeebo-hard`), beside it, never over a file or beside a chart of that name in another format (then `-merged`).
- **Two shapes of split chart**, found by themselves or chosen: **overlay** (each part is the whole song with some of its notes) and **append** (each part goes on after the one before; parts whose notes start again from 0 are moved after the others, with a BPM change where a part's tempo differs).
- **MERGE** shows its progress and can be stopped. The chart is written as it is made, a big part's notes waiting in a temporary file, so any number of notes merges in the memory of one part. Events are kept once, Psych 1.0 charts stay Psych 1.0, and an existing file is never written over.
- From the command line: `godshand --merge <out> <part> ... [--merge-mode auto|overlay|append]`, the format by `<out>`'s extension.

## Events

Events come from the chart's own `events` list and from `events.json` beside it. Psych's events, JS Engine's (Set/Tween Camera Zoom, Camera Bopping, Camera Twist, Change Note Multiplier, Rainbow Eyesore...) and V-Slice's (FocusCamera, ZoomCamera, SetCameraBop) are built in. Any other event runs the mod's `custom_events/<name>.lua` (see [Callbacks](Callbacks.md#events)).

God's Hand keeps two keys of its own in a chart's `song` object (issue #102), which other engines leave alone:

| Key | What | Example |
|---|---|---|
| `ghScriptTimes` | when the song's own scripts (`data/<song>/`) run: start and end in milliseconds; an end below 0 is the song's end; a script not listed runs all song long | `{"intro.lua": [0, 12000], "drop.hx": [45000, -1]}` |
| `ghEventLengths` | which value of a custom event is how long it lasts: `v1s` / `v2s` (value 1 / 2 in seconds), `v1t` / `v2t` (in steps), `-` (at once); a name not listed takes its description's | `{"Hud Fade": "v1s", "Colored_Apple": "v2s"}` |

Dek Engine (Vs Dek V2) builds some events into its executable, so its songs use them with no script. God's Hand plays these, unless the mod has a `custom_events` script of the same name:

| Event | Value 1 | Value 2 |
|---|---|---|
| Camera rotate on | how fast the game camera sways (radians a second, in song time) | how far it sways each way, in degrees |
| Camera rotate off | - | - (the camera goes straight again) |
| Flash | how long a white flash over everything lasts, in seconds | how strong it is (1 = full) |
