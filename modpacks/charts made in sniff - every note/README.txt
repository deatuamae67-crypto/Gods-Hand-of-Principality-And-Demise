charts made in sniff - every note
=================================

Amfoternost (Preobrazovanyi), with every one of its 3,560,023,825,730 notes
a record of its own (issue #124: "if they have trillions or quadrillions,
then the charts should also have them, no matter what the final file size
ends up being"):

  data/amfoternost/amfoternost-GHX.ghx   11,015,247,146 bytes (11.0 GB)

Pulseforge Rewrite's own chart, .ghx revision 3 (2.8.0): 91,181,776 blocks
of notes, found through a paged directory. A run of the same note (one lane,
the notes less than 1 ms apart: the game times notes to the millisecond)
fills blocks of its own, each holding the note's record once and each of its
copies as a bit, and that block is written again as many times as the run
needs: every note is there, every block with its own SHA-256.

  3,560,023,825,730 notes
    1,780,028,092,421 the player's
    1,779,995,733,309 the opponent's

It is the chart of the pack "charts made in sniff" (its GHC, GHN and FNC1
difficulties: see that pack's README), note for note, holds and all, with
the song's audio and video. A pack of its own, so that the 11 GB come only
to whoever chooses them: the zip is 149 MB, and the game unpacks it only
when the disk has the 11 GB free.

Loading: the game reads every block and checks it the first time, about
40 s on 4 cores (most of it the SHA-256 of 261 GB of notes), and keeps what
it read in its cache: after that it loads in a twentieth of a second. It
plays as no compressed spam: WR mode counts every note.

Made by Pulseforge Rewrite 2.8.0 when the pack is built (48 s, 31 MB of
memory), from the GHC chart of "charts made in sniff":
  godshand --convert amfoternost-GHC.ghc amfoternost-GHX.ghx
