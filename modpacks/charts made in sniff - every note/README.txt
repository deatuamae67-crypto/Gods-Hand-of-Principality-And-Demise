charts made in sniff - every note
=================================

The charts of the pack "charts made in sniff" with every one of their notes
a record of its own (issue #124: "if they have trillions or quadrillions,
then the charts should also have them, no matter what the final file size
ends up being"), each with the song's audio and video: every chart of that
pack whose notes a file can list and a release file can carry.

  data/amfoternost/amfoternost-GHX.ghx                  11,015,247,146 bytes (11.0 GB)
  data/overflow-redemption/overflow-redemption-GHX.ghx  85,032,598,908 bytes (85.0 GB)
  data/the-system-failure-trap/the-system-failure-trap-GHX.ghx  2,436,442,610,361 bytes (2.44 TB)

The System Failure Trap's is in its zip packed with Zstandard, as
the-system-failure-trap-GHX.ghx.zst (273,092,903 bytes): Pulseforge Rewrite
2.9.1 and later play it as it is, packed, reading each part of it where it
is (zstd's seekable format: frames of 64 MiB, each checked as it is read),
so it takes 273 MB of the disk, not 2.44 TB. To unpack it (where the disk
has room):
  godshand --convert the-system-failure-trap-GHX.ghx.zst the-system-failure-trap-GHX.ghx

Three zips, one for each chart: Freeplay M installs them all (a zip it
already has, the same as the release's, is not downloaded again), and
unpacks a zip only when the disk has room for what it holds.

  GodsHand-mod-charts-made-in-sniff-every-note.zip                      149 MB
  GodsHand-mod-charts-made-in-sniff-every-note-overflow-redemption.zip  426 MB
  GodsHand-mod-charts-made-in-sniff-every-note-the-system-failure-trap.zip  285 MB

All three are Pulseforge Rewrite's own chart, .ghx revision 3, found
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

91,181,776 blocks of 1 MiB (2.8.0). Read in about 40 s on 4 cores, most of
it the SHA-256 of 261 GB of notes. Made by Pulseforge Rewrite 2.8.0 when
the pack was built (48 s, 31 MB of memory), from the GHC chart of "charts
made in sniff":
  godshand --convert amfoternost-GHC.ghc amfoternost-GHX.ghx


Overflow Redemption but spam is extremely amplified
---------------------------------------------------
  170,924,744,927,807 notes
     87,606,117,223,160 the player's
     83,318,627,704,647 the opponent's

546,521,970 blocks of 8 MiB (2.9.0's big pages). Read in about 9 minutes
on 4 cores, in 48 MB of memory. Made by Pulseforge Rewrite
2.9.0 (20 minutes, 49 MB of memory) from the GHC chart of "charts made
in sniff", zipped as it was written, never whole on the disk that made it
(modpacks/stream_zip.py in the game's repository):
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


Not in this pack
----------------
- Andromeda Galaxy and Hopeless (Pixelified), 2^65,536 - 1 notes each (a
  number of 19,729 digits): a .ghx lists any number of notes (2.9.1: past
  2^64 too, every one a record), but these, listed, would take about
  10^19,724 bytes, far past the 8 EiB a file can be (and any disk).
