chart requests
==============

Charts asked for in the game's issues, made by Pulseforge Rewrite with every
one of their notes a record of its own, as the charts of "charts made in
sniff - every note" (issue #124: "if they have trillions or quadrillions,
then the charts should also have them, no matter what the final file size
ends up being"), and the light charts of the same notes for weaker devices,
each song with its own stage, characters, scripts and shaders.


Abode of the Dead, spam at 10^12 and 10^24 BPM (issue #251)
-----------------------------------------------------------
  1,038,194,059,406,176,570,297,028,926 notes (1.04 x 10^27)
    519,097,029,703,088,538,613,861,892 the player's
    519,097,029,703,088,031,683,167,034 the opponent's

One difficulty per chart format, the same notes in each, and two more with
the spam faster still:

  GHX     .ghx  Pulseforge Rewrite's own chart, every note a bit of its own
                (3.0.5's split .ghx)
  GHC     .ghc  the game's own chart for what a .ghx cannot hold here
                (2.8.0, issues #120 and #124): each run of notes once,
                with its count
  GHN     .ghn  the game's old count chart (version 3, as 2.5.0 to 2.7.0
                wrote it): the same chart as GHC
  Googol  .ghx  as GHX, its second spam at 10^97 BPM: past a googol
                (10^100) of notes
  Max     .ghx  as GHX, both spams at 10^305 BPM: 1.27 x 10^308 notes, as
                many as every count of the game holds (see below)

  data/abode-of-the-dead/abode-of-the-dead-GHX.ghx         93,016 bytes
  data/abode-of-the-dead/abode-of-the-dead-GHC.ghc         19,462 bytes
  data/abode-of-the-dead/abode-of-the-dead-GHN.ghn         19,391 bytes
  data/abode-of-the-dead/abode-of-the-dead-Googol.ghx     345,748 bytes
  data/abode-of-the-dead/abode-of-the-dead-Max.ghx      1,178,033 bytes

  GodsHand-mod-chart-requests-abode-of-the-dead.zip  23 MB

They need Pulseforge Rewrite 3.0.6 or later: at 10^24 BPM the song is past
2^53 steps (9 x 10^15) in a moment, and earlier versions close there.

The GHX is Pulseforge Rewrite's own chart as 3.0.5 writes it (Options >
GHX layout: Split, GHX notes: Bits, GHX compression: Maximum): the notes in
a file of their own, every note a bit of its own - a 1 in the matrix of 0s
and 1s of the chart's times and kinds of note - with no count, multiplier
or repeat field anywhere, packed without loss by the game's own context
mixing, which codes a run of 1s by its length, as any compressor codes a
run of the same bytes. It plays as no compressed spam: WR mode counts
every note. Unpacked, every note's bit would be there again: 1.04 x 10^27
bits for GHX, about 130 YB (yottabytes), far more than all the world's
disks together - so the game reads it packed, as it is, in under a second
(0.2 s for GHX, 0.2 s for Googol, 0.3 s for Max here).

GHC and GHN are its light charts, for other formats and weaker devices.
They keep every note too: each run (the notes on one lane less than 1 ms
apart, which the game plays as one note) with all of its notes and its
length, adding up to the totals above, as 2.7.0 played them. Their runs are
notes the song lists, so the game counts every one of them (issue #124).
But each run is saved as one note with how many, not every note one by one,
so WR mode and Note multipliers OFF count each run once (3.0.5, as record
lists count compressed spam), unless Options > Counts saved in a file says
Every note (as 2.8.0 to 3.0.4; WR mode then says WR Mode (counts)). For a
WR run, play the GHX: it lists every note, and WR mode counts every one.

The chart: Abode of the Dead in "JS Bambi Fansong Charts" (one of the game's
mod packs: Freeplay M), 505 BPM, 666,283 notes, with its two parts of spam
played at the tempos issue #251 asks for - a million millions, then a
million millions millions millions:
- 1:00.832 to 1:46.455 (sections 128 to 223): 1,000,000,000,000 BPM (10^12);
- 3:02.495 to 3:32.911 (sections 384 to 447): 10^24 BPM;
the song back at 505 BPM after each. Every section keeps its length in
time (475.25 ms): 7,920,792,079.21 beats of 10^12 BPM, 7.92 x 10^21 of
10^24, where it had 4 of 505, so every note is where it was.
In those parts each stack of spam (the notes of one lane less than 1 ms
apart, as the game stacks them, either side's) has its notes times the new
BPM over the song's 505, rounded to a whole note: a stack of 64 at 10^12
BPM would have 64 x 10^12 / 505 = 126,732,673,267 notes (the chart's
stacks of 3 there have 5,940,594,059); one of 18 at 10^24 has
35,643,564,356,435,643,564,356. A note of a spam stream that the game
leaves alone in its millisecond (287 of them, all in the first part, most
where a stream ends) is a stack of one: 1,980,198,020 notes. The notes that
are not spam (single notes and the ones with sustains, 124 in the first
part and 19 in the second) stay one note each, and so do the parts outside
the two:
  1:00.832 to 1:46.455   119,168 notes of spam in 34,941 stacks
                         -> 235,976,237,611,027 notes
  3:02.495 to 3:32.911   524,288 notes of spam in 32,768 stacks
                         -> 1,038,194,059,405,940,594,059,395,072 notes
  the other notes        22,827, as they were

Googol and Max are the same chart with its spam faster still, each stack's
notes times the new BPM over 505 again:
  Googol  1:00.832 to 1:46.455 at 10^12 BPM, as GHX: 235,976,237,611,027 notes
          3:02.495 to 3:32.911 at 10^97 BPM: 1.04 x 10^100 notes
  Max     1:00.832 to 1:46.455 at 10^305 BPM: 2.36 x 10^307 notes
          3:02.495 to 3:32.911 at 10^305 BPM: 1.04 x 10^308 notes
Googol's notes (101 digits; a googol, 10^100, has 101):
    10,381,940,594,059,405,940,594,059,405,940,594,059,405,940,594,059,405,
    940,594,059,405,940,594,059,405,940,594,059,641,916,831,682,878
Max's notes (309 digits):
    127,417,029,702,970,297,029,702,970,297,029,702,970,297,029,702,970,297,
    029,702,970,297,029,702,970,297,029,702,970,297,029,702,970,297,029,702,
    970,297,029,702,970,297,029,702,970,297,029,702,970,297,029,702,970,297,
    029,702,970,297,029,702,970,297,029,702,970,297,029,702,970,297,029,702,
    970,297,029,702,970,297,029,702,970,297,029,702,970,297,029,702,970,297,
    029,702,970,297,029,702,970,297,029,702,970,307,115
Max is as far as the counts go: the game counts notes past any size (a
place of a .ghx takes up to 2^(2^32) notes), but the scripts' numbers (Lua
numbers are doubles), the NPS and the other counts it keeps as doubles hold
at most 1.8 x 10^308; past it they would read infinity. Its tempo is a
double too, at most 1.8 x 10^308 BPM. A googolplex of notes (10^(10^100))
is out of reach of any file and any computer: only writing down how many
notes it has takes 10^100 digits, more than there are atoms in the
observable universe (about 10^80).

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
spam at 10^24 BPM, as in the mod - and script.lua floats the opponent at
505 BPM. As the mod has them, at 10^12 BPM the game counts 66,666,666,667
steps a second and the steps they wait for, from 2048 on, go by between two
frames: the screen, made black just before 1:00.832, would most likely stay
black to the end, and the bloom would not come on.

Each .ghx was written by the game's own split .ghx writer (0.3 s, 0.5 s
and 0.9 s on one core) from the mod's JSON with its tempo and stacks as
above (a one-off, not something the game does to a chart), and read back
by the game with the same notes. The GHN and GHC were made from the GHX
(since 2.9.0 the game itself writes no note counting for more than one;
these two were made once, at the owner's request, as Fast boot's, by a
build of Pulseforge Rewrite 3.0.6 whose .ghc writer is 2.8.0's and whose
.ghn writer writes version 3 as 2.7.0 did, each run once with its count):
  godshand --convert abode-of-the-dead-GHX.ghx abode-of-the-dead-GHN.ghn   (0.2 s)
  godshand --convert abode-of-the-dead-GHX.ghx abode-of-the-dead-GHC.ghc   (0.1 s)
Read back by the game and compared run by run with the GHX, the GHN has
all of its 82,790 runs (1,038,194,059,406,176,570,297,028,926 notes),
each at its time to the nanosecond, with its side, lane, type, flags, count
and length. The GHC has them too, but for 16 holds a little shorter or
longer (it keeps a hold's length to under a microsecond: 0.46 of one at
most). Played to the end by the game's botplay, each chart has every note
hit and none missed.
