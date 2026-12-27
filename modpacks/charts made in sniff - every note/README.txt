charts made in sniff - every note
=================================

The charts of the pack "charts made in sniff" with every one of their notes
a record of its own (issue #124: "if they have trillions or quadrillions,
then the charts should also have them, no matter what the final file size
ends up being"), each with the song's audio and video: every chart of that
pack whose notes a file can list and a release file can carry. And Fast
boot's (issue #211), made the same way from its own FL Studio project, with
the song's audio and video too.

  data/amfoternost/amfoternost-GHX.ghx                  1,799,875,119 bytes (1.80 GB)
  data/overflow-redemption/overflow-redemption-GHX.ghx  85,032,598,908 bytes (85.0 GB)
  data/the-system-failure-trap/the-system-failure-trap-GHX.ghx  2,436,442,610,361 bytes (2.44 TB)
  data/fast-boot/fast-boot-GHX.ghx                      261,938,657,944 bytes (262 GB)

Each is in its zip packed with Zstandard, as <chart>-GHX.ghx.zst:

  amfoternost-GHX.ghx.zst                 31,372,267 bytes
  overflow-redemption-GHX.ghx.zst         54,407,888 bytes
  the-system-failure-trap-GHX.ghx.zst    273,092,903 bytes
  fast-boot-GHX.ghx.zst                  130,418,521 bytes

Pulseforge Rewrite 2.9.1 and later play them as they are, packed, reading
each part where it is (zstd's seekable format: frames of 64 MiB, each
checked as it is read), so the four take 489 MB of the disk, not 2.79 TB.
To unpack one (where the disk has room):
  godshand --convert amfoternost-GHX.ghx.zst amfoternost-GHX.ghx
(Up to 2.9.0, Amfoternost's and Overflow Redemption's were .ghx deflated
in their zips, which those versions play: 149 MB and 426 MB.)

Four zips, one for each chart: Freeplay M installs them all (a zip it
already has, the same as the release's, is not downloaded again). From
2.9.1 the game reads a mod inside its zips, unpacking nothing, so each
takes the room of its zip only; without room for all four, it downloads
the ones there is room for, the smallest first.

  GodsHand-mod-charts-made-in-sniff-every-note.zip                      98 MB
  GodsHand-mod-charts-made-in-sniff-every-note-overflow-redemption.zip  91 MB
  GodsHand-mod-charts-made-in-sniff-every-note-the-system-failure-trap.zip  285 MB
  GodsHand-mod-charts-made-in-sniff-every-note-fast-boot.zip            204 MB

All four are Pulseforge Rewrite's own chart, .ghx revision 3, found
through a paged directory. A run of the same note (one lane, the notes less
than 1 ms apart: the game times notes to the millisecond) fills blocks of
its own, each with the note's record once and every one of its notes as an
id of a few bits (GHX's record dictionary, codec 35), and each block is
written as many times as the run needs, with its own SHA-256: every note is
there.
They play as no compressed spam: WR mode counts every note.

Loading: each time, the game reads every block of the chart and checks it
(there is no cache of a .ghx: every note is read from the chart itself).


Amfoternost (Preobrazovanyi)
----------------------------
  3,560,023,825,730 notes
    1,780,028,092,421 the player's
    1,779,995,733,309 the opponent's

11,517,207 blocks of 8 MiB (2.9.0's big pages), 1.80 GB, packed in 27
frames of 64 MiB. Read packed, as it is, in about 5 and a half minutes on
4 cores, in 500 MB of memory. Made by Pulseforge Rewrite 2.9.1 (6 minutes
32 s, 40 MB of memory) from the GHC chart of "charts made in sniff",
packed as it was written, never whole on the disk that made it
(modpacks/stream_zip.py --zst in the game's repository):
  godshand --convert amfoternost-GHC.ghc amfoternost-GHX.ghx


Overflow Redemption but spam is extremely amplified
---------------------------------------------------
  170,924,744,927,807 notes
     87,606,117,223,160 the player's
     83,318,627,704,647 the opponent's

546,521,970 blocks of 8 MiB (2.9.0's big pages), 85.0 GB, packed in
1,268 frames of 64 MiB. Read packed, as it is, in about 8 and a half
minutes on 4 cores, in 500 MB of memory. Made by Pulseforge Rewrite 2.9.1
(9 minutes 48 s, 50 MB of memory) from the GHC chart of "charts made in
sniff", packed as it was written, never whole on the disk that made it
(modpacks/stream_zip.py --zst in the game's repository):
  godshand --convert overflow-redemption-GHC.ghc overflow-redemption-GHX.ghx


The System Failure Trap but spam is extremely amplified
-------------------------------------------------------
  5,083,738,807,776,480 notes
    2,531,144,220,482,160 the player's
    2,552,594,587,294,320 the opponent's

15,690,143,050 blocks of 8 MiB (2.9.0's big pages), 2.44 TB, packed in
36,306 frames of 64 MiB. Read packed, as it is, in about 24 minutes on 4
cores, in 560 MB of memory. Made by Pulseforge Rewrite 2.9.1
(51 minutes, 91 MB of memory) from the GHC chart of "charts made in sniff",
packed as it was written, never whole on the disk that made it
(modpacks/stream_zip.py --zst in the game's repository):
  godshand --convert the-system-failure-trap-GHC.ghc the-system-failure-trap-GHX.ghx


Fast boot
---------
  463,205,366,907,408 notes
    231,602,686,399,602 the player's
    231,602,680,507,806 the opponent's

1,737,016,530 blocks of 8 MiB (2.9.0's big pages), 262 GB, packed in
3,904 frames of 64 MiB. Read packed, as it is, in about 14 minutes on 4
cores, in 550 MB of memory. Made by Pulseforge Rewrite 3.0.1 (21 minutes,
3.2 GB of memory: the project is read as it is) from the song's FL Studio
project (issue #211: FL Studio 26.1.4, 15.25 GiB, 327 BPM, PPQ 960;
659,555,864 note records in 38 patterns through 5,907,310 clips), every
note FL Studio plays, packed as it was written, never whole on the disk
that made it:
  godshand --convert "<the project>.flp#playlist" fast-boot-GHX.ghx.zst --title "Fast boot"
The project's own sheet of its count says 463,205,402,936,926: it takes
1,540 clips of each G4 pattern where the playlist has 1,520 (41,943,040
notes more), and 33,556,062 notes for the other patterns, which play
39,469,584 (5,913,522 fewer).
The project is not in the game's repository (15 GiB): the .ghx.zst is (in
Git LFS), and its zip carries it as it is. The zip has the song's audio and
video as well (songs/fast-boot, the same as in "charts made in sniff"): the
song's animation video ("Fastboot - Vs. Mitu FNF ANIMATION"; Fastboot is a
song of the Vs. Mitu mod), its audio and its picture both cut 5.909 s in,
where the chart's beat 0 is, so the chart, made with no offset, plays in
time with them (measured on the audio: "charts made in sniff"'s README).


Not in this pack
----------------
- Andromeda Galaxy and Hopeless (Pixelified), 2^65,536 - 1 notes each (a
  number of 19,729 digits): a .ghx lists any number of notes (2.9.1: past
  2^64 too, every one a record), but these, listed, would take about
  10^19,724 bytes, far past the 8 EiB a file can be (and any disk).
