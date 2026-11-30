charts made in sniff
====================

Charts made in God's Hand for issue #36. Each song has one difficulty per
chart format, all of them the same chart:

  GHN   .ghn  God's Hand's count chart
  GHC   .ghc  God's Hand's binary chart (version 4: counts of any size)
  GHB   .ghb  God's Hand's bigit chart (version 2: counts of any size)
  FNC1  .bin  the iutk engine's chart (counts up to 2^64 - 1, no holds)

How the notes are counted: a note of these files stands for every note at
its time on its lane (stacked notes), and the game counts and judges each of
them - combo, score and note counts include them all. Nothing is multiplied:
each count is how many notes are there, so the counts add up to exactly the
totals below.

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
- Notes on the same lane less than 1 ms apart are one note that counts as
  all of them (the game times notes to the millisecond): 627,826 notes in
  the files; the most at one time on one lane is 19,313,960.
- The notes run from 0:26 to 6:40 of the song's 7:10; nearly all of them
  are between 4:00 and 5:50.
- Audio: the instrumental of the AMFOTERNOST mod (songs/amphotercity in it);
  background: the song's animation video.

Made with:
  godshand --convert "Amfoternost (Preobrazovanyi).flp#playlist" amfoternost-GHN.ghn
  godshand --convert amfoternost-GHN.ghn amfoternost-GHC.ghc   (and .ghb, .bin)

Not as .thr: a .thr lists every note one by one, and 3.56 trillion notes
would take terabytes. Not as .raid: R-Slice's events stack 65,535 notes at
most, so this chart would be 55,725,072 events (God's Hand reads .raid but
does not write it).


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
- Notes on the same lane less than 1 ms apart are one note that counts as
  all of them: 418,704 notes in the files; the most at one time on one lane
  is 1,476,074,878 (at 3:27.9).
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
    godshand --convert "-#playlist" overflow-redemption-GHN.ghn --title "Overflow Redemption but spam is extremely amplified" --offset 14751
  godshand --convert overflow-redemption-GHN.ghn overflow-redemption-GHC.ghc   (and .ghb, .bin)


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
- Notes on the same lane less than 1 ms apart are one note that counts as
  all of them: 122,698 notes in the files; the most at one time on one lane
  is 59,722,571,650 (at 0:44.4).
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
    godshand --convert "-#playlist" the-system-failure-trap-GHN.ghn --title "The System Failure Trap but spam is extremely amplified" --bpm 346 --offset 11088
  godshand --convert the-system-failure-trap-GHN.ghn the-system-failure-trap-GHC.ghc   (and .ghb, .bin)

Andromeda Galaxy - data/andromeda-galaxy (the omniverse, 0:36 to 2:05)
Hopeless (Pixelified) - data/hopeless-pixelified (vs. redacted fantrack, 2:22 to 3:40)
-----------------------------------------------------------------------------------
Max-notes charts, 4 keys, the player's side alone, with each song's
instrumental and video:

  2^65,536 - 1 notes each (a number of 19,729 digits: 2.0035... x 10^19728),
  the most notes the game counts (God's Hand 2.4.0 and later).

A note every millisecond on each of the 4 lanes, over the song's part
(356,004 notes in the Andromeda Galaxy files, 312,004 in Hopeless's), each
counting an equal share of the total; the first counts what is left over
as well, so that they add up exactly. Their tempo, 120 BPM, only places the
beat lines. Sizes: Andromeda Galaxy 12,613 bytes as .ghn, 4,691 as .ghc,
1,995 as .ghb; Hopeless 17,076, 5,748 and 3,182.

Only .ghn, .ghc and .ghb hold counts this large: FNC1 (.bin) keeps 64-bit
counts, .raid stacks 65,535 notes an event at most, and .thr lists every
note.

Made with:
  godshand --max-notes andromeda-galaxy-GHN.ghn 36000 125000 120 "Andromeda Galaxy"
  godshand --max-notes hopeless-pixelified-GHN.ghn 142000 220000 120 "Hopeless (Pixelified)"
