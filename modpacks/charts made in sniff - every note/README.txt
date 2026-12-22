charts made in sniff - every note
=================================

The charts of the pack "charts made in sniff" with every one of their notes
a record of its own (issue #124: "if they have trillions or quadrillions,
then the charts should also have them, no matter what the final file size
ends up being"), each with the song's audio and video: every chart of that
pack whose notes a .ghx can list and a release file can carry.

  data/amfoternost/amfoternost-GHX.ghx                  11,015,247,146 bytes (11.0 GB)
  data/overflow-redemption/overflow-redemption-GHX.ghx  85,032,598,908 bytes (85.0 GB)

Two zips, one for each chart: Freeplay M installs both (a zip it already
has, the same as the release's, is not downloaded again), and unpacks a zip
only when the disk has room for what it holds.

  GodsHand-mod-charts-made-in-sniff-every-note.zip                      149 MB
  GodsHand-mod-charts-made-in-sniff-every-note-overflow-redemption.zip  426 MB

Both are Pulseforge Rewrite's own chart, .ghx revision 3, found through a
paged directory. A run of the same note (one lane, the notes less than 1 ms
apart: the game times notes to the millisecond) fills blocks of its own,
each with the note's record once and every one of its notes as an id of a
few bits (GHX's record dictionary, codec 35), and each block is written as
many times as the run needs, with its own SHA-256: every note is there.
They play as no compressed spam: WR mode counts every note.

Loading: the first time, the game reads every block and checks it, and
keeps what it read in its cache: after that a chart loads in a twentieth of
a second.


Amfoternost (Preobrazovanyi)
----------------------------
  3,560,023,825,730 notes
    1,780,028,092,421 the player's
    1,779,995,733,309 the opponent's

91,181,776 blocks of 1 MiB (2.8.0). Read the first time in about 40 s on 4
cores, most of it the SHA-256 of 261 GB of notes. Made by Pulseforge
Rewrite 2.8.0 when the pack was built (48 s, 31 MB of memory), from the
GHC chart of "charts made in sniff":
  godshand --convert amfoternost-GHC.ghc amfoternost-GHX.ghx


Overflow Redemption but spam is extremely amplified
---------------------------------------------------
  170,924,744,927,807 notes
     87,606,117,223,160 the player's
     83,318,627,704,647 the opponent's

546,521,970 blocks of 8 MiB (2.9.0's big pages). Read the first time in
about 9 minutes on 4 cores, in 48 MB of memory. Made by Pulseforge Rewrite
2.9.0 (20 minutes, 49 MB of memory) from the GHC chart of "charts made
in sniff", zipped as it was written, never whole on the disk that made it
(modpacks/stream_zip.py in the game's repository):
  godshand --convert overflow-redemption-GHC.ghc overflow-redemption-GHX.ghx


Not in this pack
----------------
- The System Failure Trap (5,083,738,807,776,480 notes): every note listed,
  its .ghx takes about 2.5 TB, and zipped (about 12 GB, one file) it is past
  the 2 GiB a release file can be. On a disk with 2.5 TB free,
    godshand --convert the-system-failure-trap-GHC.ghc the-system-failure-trap-GHX.ghx
  makes it, in about 9 hours.
- Andromeda Galaxy and Hopeless (Pixelified), 2^65,536 - 1 notes each (a
  number of 19,729 digits): a .ghx lists 2^64 - 1 notes at most, and no
  disk could hold that many.
