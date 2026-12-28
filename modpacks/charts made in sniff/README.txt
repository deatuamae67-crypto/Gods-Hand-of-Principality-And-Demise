charts made in sniff
====================

Charts made with the game for issue #36 (then God's Hand, now Pulseforge
Rewrite), and Fast boot's (issues #211 and #246). Each song has one
difficulty per chart format:

  GHC   .ghc  the game's own chart for what a .ghx cannot hold here (2.8.0,
              issues #120 and #124): every note of the song, with its holds
              - FLP accurate
  GHN   .ghn  the game's old count chart (version 3, as 2.5.0 to 2.7.0
              wrote it): the same chart as GHC
  FNC1  .bin  the iutk engine's chart: counted cells, counts up to 2^64 - 1,
              no holds (Amfoternost, Overflow Redemption and The System
              Failure Trap only)

GHC and GHN are the light charts of these songs (775 KB at most, each read
in about a fifth of a second on a PC), for weaker devices too (phones and
the like): the .ghx of every note takes minutes to read.

The .ghx of every note - Pulseforge Rewrite's own chart, each note a record
of its own - is in the pack "charts made in sniff - every note" (below) for
Amfoternost (1.80 GB), Overflow Redemption (85.0 GB), The System Failure
Trap (2.44 TB) and Fast boot (262 GB), each packed as a .ghx.zst (31 MB,
54 MB, 273 MB and 130 MB) that 2.9.1 and later play as it is;
godshand --convert <song>-GHC.ghc <song>-GHX.ghx makes any of the first
three where the disk holds it. The max-notes charts count more notes than any
.ghx can list: a .ghx lists any number (2.9.1: past 2^64 too), but theirs
would take about 10^19,724 bytes, past the 8 EiB a file can be. Until
2.8.0's test builds this pack had a GHX of each song that listed each run
once: 99.8% of the notes left out, so it is gone (issue #124).

How the notes are counted: every note of these charts is a note of the
song - in the FL Studio projects, each note a pattern clip plays; in the
max-notes charts, each note placed.

- GHC and GHN keep every one of them: each run (the notes on one lane less
  than 1 ms apart, which the game plays as one note) with all of its notes
  and its length, adding up to the totals given below, as 2.7.0 played
  them. Their runs are notes the song lists, so the game counts every one
  of them (issue #124). But each run is saved as one note with how many,
  not every note one by one, so WR mode and Note multipliers OFF count
  each run once (3.0.5, as record lists count compressed spam), unless
  Options > Counts saved in a file says Every note (as 2.8.0 to 3.0.4;
  WR mode then says WR Mode (counts)). For a WR run, play the GHX: it
  lists every note, and WR mode counts every one. The max-notes charts
  count more notes than any .ghx can list (a file of 8 EiB lists about
  2.8 x 10^22): they are compressed spam, and WR mode and Note
  multipliers OFF count each run once whatever that option says.
- FNC1 keeps the songs' totals without the holds: each cell a note worth
  all the notes of its time and lane (compressed spam, as the iutk
  engine's cells are).

Until 2.7.0 the pack also had GHB difficulties (the old .ghb): the same
chart as GHN.

Each song plays its own audio (songs/<song>/Inst.ogg) with its video as the
background (songs/<song>/Background.mpg, in time with the song): no stage
and no characters.


Amfoternost (Preobrazovanyi) - data/amfoternost
-----------------------------------------------
Made from the song's FL Studio project (FL Studio 26.1.3.5570, 295 BPM, PPQ
768 with 16 steps a beat, so 3,072 ticks a beat) by God's Hand's SNIFF
converter, through the whole playlist: 57 patterns, 168,623,461 note
records, 50,056 pattern clips.

  3,560,023,825,730 notes
    1,780,028,092,421 the player's
    1,779,995,733,309 the opponent's

- Lanes: SNIFF's keys C, C#, D and D# are left, down, up and right; the same
  keys of every octave give the same lanes (the pitch modulo 4), so no note
  is left out.
- Sides: DirectWave and DirectWave (Alt) play the player's notes,
  DirectWave #2 and DirectWave #2 (Alt) the opponent's.
- Holds, as SNIFF makes them: a note played softly (velocity under 64), or a
  beat long or more, holds for its length less a step.
- Alt Animation: the notes of the (Alt) channels, and portamento notes.
- Notes on the same lane less than 1 ms apart are one run (the game times
  notes to the millisecond): 627,826 runs, each played as one note counting
  all of its notes; the longest run, at one time on one lane, is 19,313,960
  notes.
- The notes run from 0:26 to 6:40 of the song's 7:10; nearly all of them
  are between 4:00 and 5:50.
- Audio: the instrumental of the AMFOTERNOST mod (songs/amphotercity in it);
  background: the song's animation video.

Made with:
  godshand --convert "Amfoternost (Preobrazovanyi).flp#playlist" amfoternost-GHN.ghn   (2.7.0)
  godshand --convert amfoternost-GHN.ghn amfoternost-FNC1.bin                         (2.7.0)
  godshand --convert amfoternost-GHN.ghn amfoternost-GHC.ghc                          (243,603 bytes)
  godshand --convert amfoternost-GHC.ghc amfoternost-GHX.ghx   (every note listed: 1.80 GB, 6 minutes
                                                              32 s with 2.9.1; the "every note" pack's)

Every note as a record: the .ghx of the "every note" pack (revision 3 of
the format, 11,517,207 blocks of 8 MiB: each run's record once a block, its
copies in bits); a .thr would take 57 TB (16 bytes a note), and R-Slice's .raid
stacks 65,535 notes an event at most (55,725,072 events; the game reads
.raid but does not write it).


Overflow Redemption but spam is extremely amplified - data/overflow-redemption
------------------------------------------------------------------------------
An Explodationation chart (issue #36). Made from its FL Studio project
(FL Studio 26.1.4.5589, 522 BPM, PPQ 960 with 16 steps a beat; 13.7 GB,
shared zipped as "170 trillion notes buff holy fuck.zip") by God's Hand's
SNIFF converter, through the whole playlist: 19 patterns, 561,529,946 note
records, 2,211,861 pattern clips.

  170,924,744,927,807 notes
     87,606,117,223,160 the player's
     83,318,627,704,647 the opponent's

- Lanes, holds and Alt Animation as Amfoternost's; sides: DirectWave plays
  the player's notes, DirectWave #2 the opponent's.
- The spam: patterns of 72 and 76 million notes at a single tick (and five
  more), played 2.2 million times in all, in two parts - 1:35.7 to 2:05.1
  and 3:02.1 to 3:31.5 of the song.
- Notes on the same lane less than 1 ms apart are one run: 418,704 runs;
  the longest run, at one time on one lane, is 1,476,074,878 notes (at
  3:27.9).
- Audio and background: the chart's video ("Overflow Redemption but spam is
  extremely amplified - 170 trillion notes"). The project holds no audio:
  the chart starts 14.751 s into the video (issue #52), where the singing
  does. Measured on the audio: the notes of the sung opening (0:14.8 to
  0:45) fall on the attacks of the sung notes, 70 of 87 of them within
  3.5 ms of one same delay, and so does the first note after each rest up
  to 2:07. (2.4.0 started it at 12.862 s, where the video's part titles -
  GULYGULYSHKA PART, TWIDDLEFINGER4734 PART - change with the chart's
  sections: 1.889 s before the singing.)
- The 128 beats before the first note go at 520.64 BPM, so every note stays
  on the project's 522 BPM beats.
- The notes run from 0:14.8 to 3:31.5 of the song's 3:37.

Made with (the project is read as unzip gives it, never unpacked on disk):
  unzip -p "170 trillion notes buff holy fuck.zip" "Overflow Redemption but spam is extremely amplified.flp" |
    godshand --convert "-#playlist" overflow-redemption-GHN.ghn --title "Overflow Redemption but spam is extremely amplified" --offset 14751   (2.7.0)
  godshand --convert overflow-redemption-GHN.ghn overflow-redemption-FNC1.bin   (2.7.0)
  godshand --convert overflow-redemption-GHN.ghn overflow-redemption-GHC.ghc    (228,330 bytes)
  godshand --convert overflow-redemption-GHC.ghc overflow-redemption-GHX.ghx    (every note listed: 85.0 GB,
                                                                                the "every note" pack's)


The System Failure Trap but spam is extremely amplified - data/the-system-failure-trap
--------------------------------------------------------------------------------------
An Explodationation chart (issue #36). Made from its FL Studio project
(FL Studio 26.1.4.5589, PPQ 960 with 16 steps a beat; 467.2 GiB, shared as
"The System Failure Trap but spam is extremely amplified.flp.xz", 156 MB) by
God's Hand's SNIFF converter, through the whole playlist: 20,687,372,558 note
records, 58,490,885 pattern clips.

  5,083,738,807,776,480 notes
    2,531,144,220,482,160 the player's
    2,552,594,587,294,320 the opponent's

- Lanes, holds and Alt Animation as Amfoternost's; sides: DirectWave plays
  the player's notes, DirectWave #2 the opponent's.
- Tempo: the project keeps FL Studio's own 120 BPM, but its song runs at
  346 BPM (measured on the audio: 346.00 over one bar and over 32 bars
  alike), so it is converted at 346, as SNIFF takes the song's BPM.
- Notes on the same lane less than 1 ms apart are one run: 122,698 runs;
  the longest run, at one time on one lane, is 59,722,571,650 notes (at
  0:44.4).
- Audio and background: the chart's video ("The System Failure Trap but spam
  is extremely amplified"). The project holds no audio: the chart starts
  11.088 s into the video, where the video's own part titles change exactly
  as the chart's sections do - TWIDDLEFINGER4734 PART at its 160th beat
  (0:38.87) and TWIDDLEFINGER4734 AND GULYGULYSHKA PART at its 224th
  (0:49.93), both within a frame.
- The notes run from 0:11.1 to 1:01.0 of the song's 1:12; nearly all of
  them in the spam from 0:38.8 on.

Made with (the project is read as xz unpacks it, never on disk):
  xz -dc "The System Failure Trap but spam is extremely amplified.flp.xz" |
    godshand --convert "-#playlist" the-system-failure-trap-GHN.ghn --title "The System Failure Trap but spam is extremely amplified" --bpm 346 --offset 11088   (2.7.0)
  godshand --convert the-system-failure-trap-GHN.ghn the-system-failure-trap-FNC1.bin   (2.7.0)
  godshand --convert the-system-failure-trap-GHN.ghn the-system-failure-trap-GHC.ghc    (45,286 bytes)
  godshand --convert the-system-failure-trap-GHC.ghc the-system-failure-trap-GHX.ghx    (every note listed: 2.44 TB; in "charts made in sniff - every note" as .ghx.zst)


Fast boot - data/fast-boot
--------------------------
Made from the song's FL Studio project (issue #211: FL Studio 26.1.4.5589,
its vocals project of 15.25 GiB, 327 BPM, PPQ 960 with 16 steps a beat) by
Pulseforge Rewrite 3.0.1's SNIFF converter, through the whole playlist: 38
patterns with notes, 659,555,864 note records, 5,907,310 clips - every note
FL Studio plays. Its .ghx of every note (262 GB, packed in 130 MB) is in
the "every note" pack.

  463,205,366,907,408 notes
    231,602,686,399,602 the player's
    231,602,680,507,806 the opponent's

- Notes on the same lane less than 1 ms apart are one run: 1,164,176 runs
  (592,491 the player's, 571,685 the opponent's), each played as one note
  counting all of its notes; the longest run, at one time on one lane, is
  1,237,634,496 notes (the player's down arrow, at 3:46.1). 610 of the runs
  are holds.
- The notes run from 0:11.7 to 5:39.1 of the song's 5:45.
- Audio and background: the song's animation video ("Fastboot - Vs. Mitu
  FNF ANIMATION"; Fastboot is a song of the Vs. Mitu mod), 1280x720 at 60
  fps: its audio as Inst.ogg, its picture as Background.mpg (640x360, 60
  fps). The project holds no audio: the chart's beat 0 is 5.909 s into the
  video (the video's intro comes before it), and the audio and the video
  here are both cut there, at the same point, so every Fast boot chart -
  GHC, GHN and the every note pack's .ghx.zst, all made with no offset -
  plays in time with them. Measured on the audio: its beats keep the
  project's 327 BPM from start to end (at the same point of the beat,
  within a few ms, from 0:00 to 5:49 of the video), and its sharp attacks
  (779) fall most often on the chart's eighth notes, within 1 ms.

  GHC 774,794 bytes, GHN 648,852 bytes.

Made with (since 2.9.0 the game itself writes no note counting for more
than one; these two were made once, at the owner's request, for weaker
devices - issue #246 - by a build of Pulseforge Rewrite 3.0.3 whose .ghc
writer is 2.8.0's, the one that made the other songs' GHC (that build makes
Amfoternost's, Overflow Redemption's and The System Failure Trap's GHC from
their GHN byte for byte), and whose .ghn writer writes version 3 as 2.7.0
did, each run once with its count):
  godshand --convert fast-boot-GHX.ghx.zst fast-boot-GHN.ghn   (14 minutes on 4 cores, 562 MB of memory)
  godshand --convert fast-boot-GHN.ghn fast-boot-GHC.ghc       (0.3 s)
Read back by Pulseforge Rewrite 3.0.3, the GHC, the GHN and the .ghx.zst
hold the same notes, run for run: the same times, lanes, sides, holds and
counts.


Andromeda Galaxy - data/andromeda-galaxy (the omniverse, 0:36 to 2:05)
Hopeless (Pixelified) - data/hopeless-pixelified (vs. redacted fantrack, 2:22 to 3:40)
-----------------------------------------------------------------------------------
Max-notes charts, 4 keys, the player's side alone, with each song's
instrumental and video: a note every millisecond on each of the 4 lanes,
over the song's part.

In the GHC and GHN charts each of these millisecond notes is a run, all of
them adding up to 2^65,536 - 1 notes each (a number of 19,729 digits:
2.0035... x 10^19728), each run an equal share of the total, the first with
what is left over as well, so that they add up exactly. Of the formats the
game writes, only .ghc holds that many (2.8.0, issue #120): a .ghx lists
every note, any number of them (2.9.1), but these would take about
10^19,724 bytes, past the 8 EiB a file can be; FNC1 (.bin) keeps 64-bit
counts, .raid stacks 65,535 notes an event and .thr numbers its notes in
64-bit floating point (2^53 at most). They count more notes than any .ghx
can list (a file of 8 EiB lists about 2.8 x 10^22), so they are compressed
spam: WR mode and Note multipliers OFF count each run once (356,004 and
312,004 notes).

  Andromeda Galaxy       356,004 runs   GHC 4,691 bytes, GHN 12,613
  Hopeless (Pixelified)  312,004 runs   GHC 5,748 bytes, GHN 17,076

Their tempo, 120 BPM, only places the beat lines.

Made with:
  godshand --max-notes andromeda-galaxy-GHN.ghn 36000 125000 120 "Andromeda Galaxy"   (2.7.0)
  godshand --max-notes hopeless-pixelified-GHN.ghn 142000 220000 120 "Hopeless (Pixelified)"   (2.7.0)
  godshand --convert andromeda-galaxy-GHN.ghn andromeda-galaxy-GHC.ghc
  godshand --convert hopeless-pixelified-GHN.ghn hopeless-pixelified-GHC.ghc


charts made in sniff - every note (a pack of its own)
----------------------------------------------------
Amfoternost, Overflow Redemption, The System Failure Trap and Fast boot
with every one of their notes a record of the .ghx
(data/<song>/<song>-GHX.ghx.zst: 1.80 GB, 85.0 GB, 2.44 TB and 262 GB once
unpacked, packed in 31 MB, 54 MB, 273 MB and 130 MB, a zip each), with the
songs' audio and video: issue #124 asked for
the charts' every note, "no matter what the final file size ends up
being". It is a pack of its own so that those charts come only to whoever
chooses them. The game reads every block of each chart each time it loads
it, packed as it is (there is no cache of a .ghx): minutes for each (about
5 and a half for Amfoternost, 24 for The System Failure Trap, on 4 cores);
they play as GHC does, note for note.
