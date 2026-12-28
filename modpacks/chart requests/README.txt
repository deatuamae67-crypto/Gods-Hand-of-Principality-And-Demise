chart requests
==============

Charts asked for in the game's issues, made by Pulseforge Rewrite with every
one of their notes a record of its own, as the charts of "charts made in
sniff - every note" (issue #124: "if they have trillions or quadrillions,
then the charts should also have them, no matter what the final file size
ends up being"), and the light charts of the same notes for weaker devices,
each song with its own stage, characters, scripts and shaders.


Abode of the Dead, spam at 1,000,000 and 10^12 BPM (issue #251)
---------------------------------------------------------------
  1,038,194,295,406,872 notes
    519,097,147,957,830 the player's
    519,097,147,449,042 the opponent's

One difficulty per chart format, the same notes in each:

  GHX   .ghx.zst  Pulseforge Rewrite's own chart, every note a record of
                  its own, packed
  GHC   .ghc      the game's own chart for what a .ghx cannot hold here
                  (2.8.0, issues #120 and #124): each run of notes once,
                  with its count
  GHN   .ghn      the game's old count chart (version 3, as 2.5.0 to 2.7.0
                  wrote it): the same chart as GHC

  data/abode-of-the-dead/abode-of-the-dead-GHX.ghx  565,339,668,353 bytes (565 GB)

In its zip packed with Zstandard, as abode-of-the-dead-GHX.ghx.zst:

  abode-of-the-dead-GHX.ghx.zst  67,938,417 bytes

Pulseforge Rewrite 2.9.1 and later play it as it is, packed, reading each
part where it is (zstd's seekable format: frames of 64 MiB, each checked as
it is read), so it takes 68 MB of the disk, not 565 GB. To unpack it
(where the disk has room):
  godshand --convert abode-of-the-dead-GHX.ghx.zst abode-of-the-dead-GHX.ghx

GHC and GHN are its light charts (19,256 and 19,077 bytes, each read in a
moment), for weaker devices too (phones and the like): the .ghx of every
note takes minutes to read the first time.

  GodsHand-mod-chart-requests-abode-of-the-dead.zip  89 MB

The GHX is Pulseforge Rewrite's own chart, .ghx revision 3, found through a
paged directory. A run of the same note (one lane, the notes less than 1 ms
apart: the game times notes to the millisecond) fills blocks of its own,
each with the note's record once and every one of its notes as an id of a
few bits (GHX's record dictionary, codec 35), and each block is written as
many times as the run needs, with its own SHA-256: every note is there. It
plays as no compressed spam: WR mode counts every note. The first time, the
game reads every block of it and checks it (about 6 minutes on 4 cores);
after that it knows the file by its bytes (Options > GHX notes check, 3.0.2).

GHC and GHN keep every note too: each run (the notes on one lane less than
1 ms apart, which the game plays as one note) with all of its notes and its
length, adding up to the totals above, as 2.7.0 played them. Their runs are
notes the song lists, so the game counts every one of them (issue #124).
But each run is saved as one note with how many, not every note one by one,
so WR mode and Note multipliers OFF count each run once (3.0.5, as record
lists count compressed spam), unless Options > Counts saved in a file says
Every note (as 2.8.0 to 3.0.4; WR mode then says WR Mode (counts)). For a
WR run, play the GHX: it lists every note, and WR mode counts every one.

The chart: Abode of the Dead in "JS Bambi Fansong Charts" (one of the game's
mod packs: Freeplay M), 505 BPM, 666,283 notes, with its two parts of spam
played at the tempos issue #251 asks for:
- 1:00.832 to 1:46.455 (sections 128 to 223): 1,000,000 BPM;
- 3:02.495 to 3:32.911 (sections 384 to 447): 1,000,000,000,000 BPM (10^12);
the song back at 505 BPM after each. Every section keeps its length in
time (475.25 ms): 7,920.79 beats of 1,000,000 BPM, 7,920,792,079.21 of
10^12, where it had 4 of 505, so every note is where it was.
In those parts each stack of spam (the notes of one lane less than 1 ms
apart, as the game stacks them, either side's) has its notes times the new
BPM over the song's 505, rounded to a whole note: a stack of 64 at
1,000,000 BPM would have 64 x 1,000,000 / 505 = 126,733 notes (the chart's
stacks of 3 there have 5,941); one of 18 at 10^12 has 35,643,564,356. A
note of a spam stream that the game leaves alone in its millisecond (287 of
them, most where a stream ends) is a stack of one: 1,980 notes. The notes
that are not spam (single notes and the ones with sustains, 124 in the
first part and 19 in the second) stay one note each, and so do the parts
outside the two:
  1:00.832 to 1:46.455   119,168 notes of spam in 34,941 stacks
                         -> 235,988,973 notes
  3:02.495 to 3:32.911   524,288 notes of spam in 32,768 stacks
                         -> 1,038,194,059,395,072 notes
  the other notes        22,827, as they were

The song's files are the ones it has in "JS Bambi Fansong Charts", as they
are there (song by Null_y34r, chart by Jordan Santiago, opponent sprites by
thebambob, as the song's credits say):
  songs/abode-of-the-dead/Inst.ogg     the song
  stages/respaceP2.json, .lua          its stage: images/sarvaBG/galaxy.png
                                       under the song's shader,
                                       shaders/TransparentLatticePhase2.frag,
                                       and images/nihility/platform.png
  characters/redact2.json              the opponent, with
                                       images/characters/redact2.png, .xml and
                                       images/icons/icon-redact2.png
  characters/bf.json                   the player, with
                                       images/characters/faithBF-Assets.png, .xml
  characters/bf-dead.json              the player's character in the chart's
                                       Change Character event (1:49); its
                                       picture, characters/BOYFRIEND, is the
                                       base game's and not in "JS Bambi
                                       Fansong Charts" either: the game takes
                                       it from another mod that has it, else
                                       its own player stands in
  custom_events/Cinematics,
  custom_events/Tween Camera Zoom      the chart's events (.lua and .txt)
  custom_notetypes/Break Phone Note.lua, images/PHONENOTE_assets.png, .xml
                                       its note type
  data/abode-of-the-dead/shake.lua     the screen shaking with the
                                       opponent's notes
  data/abode-of-the-dead/fadeEvents.lua, images/metalpipe.png
                                       the song's fades, credits, metal pipe
                                       and bloom
  data/abode-of-the-dead/script.lua    the opponent floating
The mod's events (its events.json: camera zooms, scroll speeds, the
characters' changes) are in each chart, so its events.json is not here (the
game would play them twice). fadeEvents.lua and script.lua count the song's
steps and beats at its 505 BPM, so each has one change: fadeEvents.lua takes
each of its steps (1024 to 7424) when the song reaches that step's time at
505 BPM, its fades lasting what they last at 505 BPM - so its bloom, on the
game and the HUD, comes on at 3:02.495 and goes off at 3:32.911, over the
spam at 10^12 BPM, as in the mod - and script.lua floats the opponent at
505 BPM. As the mod has them, at 1,000,000 BPM the game counts 66,667 steps
a second and the steps they wait for, from 2048 on, go by between two
frames: the screen, made black just before 1:00.832, would most likely stay
black to the end, and the bloom would not come on.

3,696,694,766 blocks of 8 MiB (2.9.0's big pages), 565 GB, packed in
8,425 frames of 64 MiB. Read packed, as it is, in about 6 minutes on 4
cores, in 510 MB of memory. Written by the .ghx writer of Pulseforge
Rewrite 3.0.3 (10 minutes 24 s on 4 cores) from the mod's JSON with its
tempo and stacks as above (a one-off, not something the game does to a
chart), packed as it was written, never whole on the disk that made it.
The GHN and GHC were made from it (since 2.9.0 the game itself writes no
note counting for more than one; these two were made once, at the owner's
request, as Fast boot's, by a build of Pulseforge Rewrite 3.0.3 whose .ghc
writer is 2.8.0's and whose .ghn writer writes version 3 as 2.7.0 did, each
run once with its count):
  godshand --convert abode-of-the-dead-GHX.ghx.zst abode-of-the-dead-GHN.ghn   (6 minutes, 512 MB of memory)
  godshand --convert abode-of-the-dead-GHN.ghn abode-of-the-dead-GHC.ghc       (0.02 s)
Read back by the game and compared run by run with the .ghx.zst, the GHN has
all of its 82,790 runs (1,038,194,295,406,872 notes), each at its time to the
nanosecond, with its side, lane, type, flags, count and length. The GHC has
them too, but for 16 holds a little shorter or longer (it keeps a hold's
length to under a microsecond: 0.46 of one at most) and one opponent note,
0.3 microseconds before section 288 starts, that sings with section 287's alt
animation, as Psych would sing it there.
