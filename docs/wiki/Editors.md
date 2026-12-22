# Editors

Main menu `7` (on a phone or tablet: **EDITORS**, top right) opens the editors, as Psych Engine's Master Editor Menu. First pick the mod they work on (files are saved into it), then the editor. Every editor keeps the fields of a file it does not know, and ESC asks twice before leaving unsaved changes. See also: [Charts](Charts.md), [Lua API](Lua-API.md).

| Editor | What it edits |
|---|---|
| [Chart Editor](#chart-editor) | A song's chart (Freeplay `7` or `7` during a song also open it) |
| [Character Editor](#character-editor) | `characters/<name>.json` |
| [Stage Editor](#stage-editor) | `stages/<name>.json` |
| [Event Editor](#event-editor) | `custom_events/<name>.txt` and `.lua` |
| [Script Editor](#script-editor) | The mod's Lua and HScript scripts and its shaders |
| [Week Editor](#week-editor) | `weeks/<file>.json`: Story Mode's weeks and their Freeplay colours |
| [Dialogue Editor](#dialogue-editor) | `data/<song>/<name>.json`: a song's dialogue |
| [Dialogue Portrait Editor](#dialogue-portrait-editor) | `images/dialogue/<name>.json`: a dialogue character |
| [Note Splash Debug](#note-splash-debug) | `images/noteSplashes/<name>.txt`: a note splash skin's animations and offsets |
| [Chart Converter](#chart-converter) | The mod's charts, in any format, to `.ghx`, Psych JSON or a format of before (`.ghc`, `.ghb`, `.ghn`, `.thr`, iutk `.bin`) |

In the editors' panels, the `-` and `+` buttons and the mouse wheel step a number (SHIFT: 10 steps). A click on the number types a value in: ENTER or a click elsewhere keeps it, ESC drops it.

The editors look as Psych Engine's (issue #114): Psych 1.0's PsychUI, as H-Slice has it — grey buttons going white under the mouse and black while held, white fields with black text, a number's `+` and `-` squares on its right, Psych's check boxes and drop-down buttons, and boxes black at 60% with the chosen tab white. Options → INTERFACE → **Editor look** (or **Buttons** on the chart editor's Charting tab) gives them the game's own purple look instead.

## Chart Editor

A Psych / JS Engine style grid: the events lane, the opponent's lanes, then the player's, with time flowing down past a fixed line. It saves Psych JSON that Pulseforge Rewrite, Psych Engine and JS Engine all read, keeping the original file as `.bak`. It stays smooth on charts of millions of notes: it draws only what is on screen, at most one note per pixel row, texture by texture. Since 2.7.0 it has the options of JS Engine's, Threadripper's and Psych Engine 1.0's chart editors (issue #86) and an [advanced event editor](#advanced-event-editor) on a timeline (issue #87). `F1` lists every key and what the mouse does.

### Keys

| Key | Does |
|---|---|
| `SPACE` | Play / pause |
| Wheel, `UP` / `DOWN`, `W` / `S` | Move by one snap (`SHIFT`: 4 snaps) |
| `A` / `D`, `PAGE UP` / `PAGE DOWN` | Previous / next section (`SHIFT`: 4 sections) |
| `HOME` / `END` | Start / end of the song (**START** / **END** on touch screens; the playback stops) |
| `LEFT` / `RIGHT` | Snap (1/4 to 1/192 of a bar) |
| `Z` / `X` | Zoom out / in |
| Click | As in Psych Engine: on an empty cell, a note there (the cell under the mouse: its top on the cell's time); on a note, remove it. A note is clicked where it is drawn, so a note off the snap is clicked too |
| `CTRL` + click (or `SHIFT` + click) | Add the note to the selection, or take it out (`CTRL` + click on an empty cell: a note added to the selection) |
| `ALT` + click | Select only that note and give it the Note tab's type (Psych's) |
| Drag down from a new note | Make it a hold |
| Right click | Remove a note (on the events lane: an event) |
| `SHIFT` + drag | Box selection (`CTRL`: add to it) |
| `CTRL+A` | Select the section's notes |
| `CTRL+C` / `CTRL+X` | Copy / cut the selection when you made one (a box, `CTRL` + click, `CTRL+A`...) and some of it is on screen; otherwise the whole section under the line. The message says which ("Copied section 5: 16 notes", "Copied the 3 selected notes") |
| `CTRL+V` | Paste: a copied section at the start of the section under the line; copied notes at the line. Pasted notes are selected (`DEL` takes them away again); a note where one already is is not doubled |
| `DELETE` | Delete the selection (or clear the section) |
| `Q` / `E` | Shorter / longer holds for the selection |
| `T` | Next note type for the selection |
| `M` | Mirror the selection's lanes |
| `TAB` | Camera on the player or the opponent for this section |
| `[` / `]` | Section BPM -1 / +1 (`SHIFT`: 0.1) |
| `-` / `=` | Scroll speed |
| `1` to `0` | With Vortex on (Charting tab): a note in lanes 1 to 10 at the line, or the one there taken away (Psych's Vortex editor) |
| `CTRL+Z` or `F3` / `CTRL+Y` | Undo / redo (undo keeps only what changed, so it is instant on huge charts) |
| `CTRL+S` or `F2` | Save |
| `ENTER` | Save and play the song |
| `F1` | Keys and mouse |
| `F6` | The advanced event editor, and back |
| `ESC` | Back to Freeplay |

### Menus

- **File**: *New chart* (Psych 1.0's: no notes, no events, one section at the song's tempo; `CTRL+Z` brings the old one back); *Open chart...* (a chart from anywhere, in any format the game reads - Psych, JS Engine, V-Slice with its metadata, Pulseforge Rewrite's own, iutk's - in place of this one: saving makes it this song's chart); *Open autosave...*; *Open events...* (Psych's Load Events: the events of an `events.json` or of any chart in place of these); *Save*; *Save and play*; *Export events.json* and *Export as V-Slice* (Friday Night Funkin' 0.5's `-chart.json` and `-metadata.json` for this difficulty; what V-Slice has no way to show is counted), both into the user folder's `exports/<song>/`; *Reload audio*; *Reload chart*; *Exit*.
- **Edit**: undo, redo, copy, cut, paste, copy the section, paste on the section, select the section or every note, unselect, delete, mirror lanes, swap sides, duet (both sides play the section's notes), clear the section, every note or every event.
- **View**: zoom; snap lines, note type names on notes, the notes-a-second graph (a click on it goes there) and Lil' Buddies (Threadripper's: the two characters singing what is played); the waveform (instrumental, player voices or opponent voices); the theme; the grid (Psych's cells or lines); the preview; keys and mouse (`F1`); the advanced editor (`F6`).

### The grid

Since 2.8.0 the grid is **Psych Engine's** (issue #113): grey cells in a checkerboard, one cell per snap, the lines being the cells' edges. A click puts the note **in the cell under the mouse** - its top on the cell's time, as Psych draws it - and the receptors sit just under the line the same way. The camera's side is the lighter one. *View > Grid* (or the Charting tab) switches to **Lines**, the grid of before 2.8.0: notes centred on the snap lines, a click going to the nearest line. *View > Theme* has the Psych colours (the default since 2.8.0), Default, Light, Dark or your own.

### Tabs

- **Song**: title, characters, stage, BPM, scroll speed, keys; Save, Save and play; **Reload audio** and **Reload chart** (from disk, without leaving; with unsaved changes, press it twice), which go by the name in the **Song** box as Psych's Reload Audio and Reload JSON do (issue #133): with another song's name (its folder's or its title, in any case, spaces or dashes) Reload audio plays that song's audio and takes the chart being made to it - saving writes it in that song's folder, what was there kept as `.bak` - and Reload chart opens that song's chart; so a song of audio alone is charted from any chart open, its name typed in Song; clear all notes or events; **Save as** Psych JSON, `.ghx`, Both, Compressed JSON, or a format of before: `.ghc`, `.ghb`, `.ghn`, `.thr` or iutk `.bin` ([the old formats](Charts.md#the-old-formats-ghc-ghb-ghn-ghac), issue #122; [.ghx](Charts.md#ghx-the-engines-own-chart): written straight from the notes, every note a record, so a chart too big for JSON can be kept as `.ghx` alone). Every format lists **every note as a note of its own** (2.9.0: no file the game writes keeps notes counting for more), up to what it holds (a `.ghc`, `.ghb` or `.ghn` 4,294,967,295; a `.thr` 2^53; iutk's `.bin` 2,147,483,647, with no holds and four lanes a side); [past a billion notes](Charts.md#past-a-billion-notes) it is written on a thread with how far it got (ESC stops it, and nothing is written), and a chart of more than the format or the disk holds is not written, and the message says why. A chart opens with the choice that matches its files (a `.raid`'s: `.ghx`; a `.ghb`'s: Psych JSON, when a JSON holds it), and saving keeps one chart a name: a file of that name that would be played instead ([which file plays](Charts.md#ghx-the-engines-own-chart)) steps aside (`.bak`, `.bak2`...: nothing is deleted); a JSON beside the `.ghx` saved with it stays. Nothing is written, and the message says why, when a save would write over a folder, save over a `.ghx` or GHXS of the name that is not the chart's own (*A GHX or GHXS chart already exists here. Choose another name.*), save a JSON that a `.ghx` of its name would be played instead of (*A GHX chart would hide this JSON*), or save a `.ghx` with no notes, with a **Change Note Multiplier** event other than 1 (its own or in an `events.json` beside it or in the song's data folder: GHX holds no note counting for more), beside an `events.json` the game cannot read or one of two `events.json` files (names differing in case), or with the chart's events written in it beside the `events.json` it read (*Enable Events in events.json to avoid playing external events twice*). As main's 2.8.0 editor, it never writes over an `events.json` or a `.ghx` changed, made or gone outside it since it read or last wrote them (*events.json changed outside this editor*, *GHX destination changed outside this editor*): reopen the chart to take the change. A chart saved in a file of another case (`Chart.GHAC`) is saved over in place, the old one kept as `.bak`. A chart made by AutoChart is saved only as `.ghx` or its own `.ghac`. A chart with [compressed spam](Charts.md#compressed-spam) (opened from iutk's `.bin`, a `.raid` or a count of before 2.5.0) is saved with each of its notes listed - no longer compressed spam; the game's old charts past a billion notes save in their own format again (the old file kept as `.bak`, a hard link; `godshand --editor <song> <difficulty> --editor-save` does it from the command line). A chart whose sections start after the song does (SNIFF's `.ghn`) opens with sections at its tempo before them, so its tempo and camera stay; drop FL Studio `.flp` / `.fsc` files or MIDI files (`.mid`: SNIFF's own input, and what FL Studio Mobile's `.flm` songs export) on the window, or **Open FL Studio files**, to import them (SNIFF: C3–D#3 player, C4–D#4 opponent, F3/F#3 camera). **Several at once** (a chart split over `1.flp`, `2.flp`... `13.flp`) make one chart: the files in their names' order (1, 2, ... 10), **overlaid** (each file the whole song with some of its notes) or **one after another** (a file starting again from 0 goes where the ones before it end), as the button beside says — Auto tells from the files, as the JSON merging does. Values have no top (BPM, scroll speed, beats, EZ Spam...), and Save as's **Compressed JSON** is JS Engine's (no spaces or line breaks).
- **Data**: what Psych Engine 1.0 and JS Engine keep in the song, saved with the chart (and every other field the chart holds is kept and listed):
  - *Game over* (Psych 1.0): the character, the death sound, the loop music and the retry music of the game over screen.
  - *Notes*: the note skin, the splash skin, *Disable note RGB* (the skin's own colours), and the **audio offset** (Psych 1.0's `offset`: the chart's time is the audio's plus this, so notes, events, the countdown and the hit sounds all move with it). The countdown ends where the music starts, or at the chart's start when a positive offset starts the music after it: the notes before the music are played too. The offset stays with the chart when it is converted or merged into JSON or `.ghx`.
  - *JS Engine*: the **credit** (a popup with it when the song starts, and the composer the Credits Popup event shows by default), its bar and icon; the **window name** (the window's title becomes "name - song (Freeplay)" or "(Story Mode)" while the song plays); the special audio and events names; **Key 7 does**: *None* (7 opens the chart editor), *Game Over*, *Go to Song* (that song of the same mod, at this difficulty), *Close Game* or *Play Video* (the music stops, the video plays, then the game closes).
- **Section**: must-hit (camera on the player), GF section, alt animation, *Cross fade* (JS Engine: singers leave ghosts); beats and time signature (7/16, 5/4...; optionally for every section after this one), section BPM; **Copy section**, **Cut section**, **Paste section** (JS Engine's: always the section under the line, whatever is selected; paste at its start, in beats, so a section copied at one BPM pastes as the same rhythm at another) and clear the section's notes and/or events; duet, swap sides, mirror lanes, **flip** (end to start), **random lanes**, **add jacks**, clear one side, set the note type of the Note tab on the section's notes. *Copying sections*: **Sections back** + *Copy notes from that section* (any distance back); **Sections to fill** + *Repeat* (each of that many sections from this one gets the one Sections back before it) or **Copy this section into the next ones** - their camera from the copied section or on the opponent, the player or girlfriend, and the copies changing sides or not; **Sections _ to _** + *Copy them* (JS Engine: their notes and events go to the clipboard, and paste puts them at the start of the section under the line), *Clear them* or *Go to the first*.
- **Note**: the selected note's type, time, hold length and stacked notes, typed exactly; delete or unselect it. **Exact time** holds the note's time to a Planck time and finer (10⁻⁴⁷ ms; a Planck time, 5.391247 × 10⁻⁴⁴ s, is 5,391,247 of those): type it with every digit (`1000.00000000000000000000000000000000000000005391247`, or `5.391247e-41`), or **Nudge** the selected notes by 1 ms, 1 µs (`1 us`), 1 ns, 1 ps, 1 fs, 1 as, 1 zs, 1 ys, 1 rs, 1 qs or a Planck time with **+** and **-**. The game plays the nearest double; the chart keeps every digit, in the JSON and the .ghx (the song's `exactTimes`, beside the notes' own times, which stay six decimals as other engines read them). A note moved some other way (dragged, pasted, the Time stepper on a note without one) is at its double again; undo brings an exact time back. Stacked notes and the stack amount take **any number** — typed as digits, or as a power and what is added or taken away (`2^65536-1`, `10^100+7`) — and the grid labels each stack in its lane (`x5.0e19725`). Spam tools: stack the selection; fill the section with one note per snap as one lane, stairs up or down, random or zigzag, on a side or both.
- **Events**: the events at the line (step through those sharing one time), their name from a list (Psych's, JS Engine's and the mod's own) and two values, and how long it lasts when the event has a duration ("Lasts until 12,400 ms"); add and remove. A click on the events lane adds or selects one; right click removes it. **Advanced editor (F6)** opens the [advanced event editor](#advanced-event-editor).
- **Charting**: playback rate; each track's volume and mute (instrumental, player voices, opponent voices) and the waveform; **hit sounds** for the player and the opponent, each with its own volume; the metronome, its volume and offset; *Placing*: **Exact placement (section starts)** (a click only picks a note in that very cell, so a note can go at a section's start right after one at the end of the section before), snap and zoom, **Free scroll** (the wheel moves smoothly, off the snap), **Vortex** (keys 1 to 0 place notes at the line), **Lock the events lane**; **Preview**: *Off*, *Notes only* (the strums and notes at the song's scroll speed) or *Full visuals* — the game's own play screen in a window, playing the chart as it is in the editor at the editor's time: the stage, the characters, the mod's Lua scripts and the chart's events (as Psych's playtest from there). It starts again by itself when the chart changes, the time goes back or downscroll is switched (very large charts wait for **Reload preview**); it has no sound of its own and never leaves the editor. Drag its title bar to move it and its bottom-right corner to resize it; **Preview downscroll** plays it in downscroll. Where it is, its size, its mode and its downscroll are kept between sessions. The grid scrolls sideways through charts wider than it (up to 1024 keys a side): `Ctrl` + wheel, or the bar over the lanes. *View*: snap lines, note type names on notes, the notes-a-second graph, Lil' Buddies, the **grid** (Psych's cells or lines) and the **theme** - Default, Light, Dark, Custom (the lanes', the camera side's and the background's colours as RRGGBB) or Psych. *Editor*: **autosave** every so many minutes (File > Open autosave... lists them; how many are kept), how many undo steps, and *No warning for unsaved changes*.
- **Spam**: JS Engine's Note Spamming: **EZ Spam Mode** with its spam count and multiplier (each note placed becomes count x multiplier notes) and scroll amount; then tools on *this section*, *the sections of the range* or *the whole chart*: **Stretch Notes**, **Shift Notes** (by steps), **Duplicate Notes**, **Shift Lanes** (each side keeping its notes) and **Remove Stacked Notes** (taps closer than so many ms on a lane go; stacks become one note). With notes selected (Ctrl+A selects them all), **Duplicate Notes** and **Multiply Notes** act on the selected notes, wherever they are, instead of the range (issue #144).
- **Echo**: Threadripper's: the section's (or the range's) notes again, a number of copies, each as long as the last one times the ratio, a gap apart; their lanes the same, mirrored, mirrored every other time or shifted; their sides the same, swapped or swapped every other time; holds scaled, kept (cut at the next) or made taps; copies on the snap; and not where a note already is.

The editor's hit sounds follow the notes: each note plays on its own sample of the song, and a fast spam becomes a tone at the rate of its notes (16 notes a step at 520 BPM sound at 555 Hz) instead of a louder, crackling pile.

### Advanced event editor

`F6` (or *Advanced editor* in the Events tab or the View menu) turns the chart editor into a video editor for the chart's events (issue #87): the game's play screen at the top (always the full visuals, playing at the editor's time, so every change shows at once), an inspector on the right, and a timeline along the bottom. `F6` or `ESC` goes back to the chart; both edit the same chart, with the same undo.

- **The timeline**: a ruler; the song (each section's camera side, the waveform, and a tick for every note - the opponent's above, the player's below); then a track for each of the song's own scripts (issue #102), then a track for each event name, with each event as a clip. An event that lasts (a zoom, a camera move, a tween...) is a bar as long as it lasts; one that happens at once is a diamond.
- **Zoom** with `CTRL` + wheel (or the wheel over the ruler, or `-` / `=`) from the whole song down to **1 microsecond a pixel**; the wheel moves in time and `SHIFT` + wheel through the tracks; `HOME` shows the whole song and `F` frames what is selected; `LEFT` / `RIGHT` move a pixel (`SHIFT`: a snap); `,` / `.` jump to the previous / next event.
- **Clips**: click to select (`SHIFT`: more; drag on empty space for a box), drag to move in time (on the snap; `ALT`: off it), drag a clip's end to change how long it lasts (a short one's end is just past its diamond), double click a track for a new event there, right click to remove. `CTRL+C` / `X` / `V` copy, cut and paste at the line, `CTRL+D` duplicates there, `CTRL+A` selects every event, `DEL` removes. On a phone or tablet the ends are wider to grab.
- **Lengths of custom events** (issue #102): a mod's own event lasts as long as the value its description (`custom_events/<name>.txt`) calls a duration - *"Value 2: Duration"*, *"Value 1: How long it takes to fade"*, *"Value 1 Seconds"*; *"duration in steps"* counts steps. The inspector's *Its length* picks another for every event of that name in the chart - at once, value 1 or 2, in seconds or in steps - saved in the chart as `ghEventLengths`. Dragging or typing a length writes only the number before the value's first comma, so the rest (an ease, a colour...) stays.
- **The song's scripts** (issue #102): each script in the song's data folder (`data/<song>/*.lua`, `.hx`) is a clip of when it runs - the whole song at first. Drag it to move it, drag its start or its end to trim it (dragging the end past the song's end makes it run to the end); `LEFT` / `RIGHT` move a selected one. In the game the script loads at its start (its `onCreate`, `onEventPushed` for the chart's events, `onCreatePost`, and `onSongStart` when the song has started) and stops at its end (hearing `onDestroy` first, so it can take away what it made); one with no length never runs, nor one whose time is all before where the editor's preview starts. Saved in the chart as `ghScriptTimes`, so each difficulty can have its own.
- **Playing**: `SPACE` plays and pauses; `P` plays what is selected, looped (`L`: loop on / off), so a moment can be tuned while it repeats.
- **The inspector**, for one event: its name; *When* (the time to the microsecond, its step, and buttons that move it a snap or a microsecond); *How long* for events that last - the length typed in milliseconds or in steps, buttons that make it a snap or a millisecond longer or shorter, *Its length* for custom events, and how far through it the line is; *What* - its values, with fields for what they mean in known events (colours, easings, targets...), and the ease curve drawn; *Where* for events with a position (Camera Follow Pos): **drag the cross** on the preview, or `CTRL` + click the preview for a new one at the line. For several: move them together, give every one that lasts the same length (typed, or a snap or a millisecond more or less each), **spread them evenly**, give them the first one's values, play or frame them, duplicate or remove them. For a script: when it starts (typed, or moved a snap or a millisecond), *Until the song ends*, its length in milliseconds or steps (and its buttons), *Start at the line* (moved there), *End at the line*, *The whole song*, *Line to it*, and play or frame it. With none selected: a new event (from the list or by name) with its values, added at the line.
- `CTRL+S` saves, as in the chart editor.

## Character Editor

A Psych character: its animations (with the image's own names), their offsets (arrow keys, over a ghost of the idle animation), image, scale, flip, anti-aliasing, health icon and bar colour (Psych's "Get Icon Color"), position, camera point and sing duration. Saves `characters/<name>.json`.

## Stage Editor

A Psych stage, drawn as in the game: its JSON objects, its Lua script's sprites and its shaders all run in the editor.

- **Stage**: zoom, camera speed, pixel stage, hide girlfriend; where the three characters stand, their layer, and where the camera looks at each. Drag a character with the left mouse button; drag the view with the right; the wheel zooms; `C` shows or hides the camera's frame; `R` resets the view.
- **Objects**: the stage JSON's objects (Psych 0.7.3). Click one in the view to pick it, then drag it to move it. Edit its position, scale, scroll factor, flip, alpha, angle, anti-aliasing and layer. Add a sprite from an image of the mod, copy one, or delete one.
- `CTRL+S` saves `stages/<name>.json`; *Save as* names a new stage.

## Event Editor

New events for charts from templates (flash, HUD fade, shake, zoom, sound, scroll speed): `custom_events/<name>.txt` (what the chart editor shows about it) and `<name>.lua` (what it does).

## Script Editor

The mod's scripts (`.lua`, `.hx`, `.hxs`, `.hscript`) and shaders (`.frag`, `.vert`) in a file list, edited in the game, with line numbers, colours for keywords, strings and comments, and undo (`CTRL+Z`). A click picks a file or places the cursor; the arrows, `HOME`, `END`, `PAGE UP` and `PAGE DOWN` move it; `TAB` puts in four spaces. `CTRL+S` saves and keeps the file as it was in `.bak`. `CTRL+N` makes a new Lua script. `CTRL+PAGE UP` / `CTRL+PAGE DOWN` switch files.

## Week Editor

JS Engine's Week Editor (issue #104): a week of Story Mode, shown as Story Mode draws it - its picture (`images/storymenu/<file>.png`, or the MISSING FILE line), the yellow band with its background (`images/menubackgrounds/menu_<name>.png`) and its three menu characters, the tracks and its name - with the week's file, difficulties, lock and the songs the game has not got under it.

- **Week**: the songs (their names with commas between them), the opponent, boyfriend and girlfriend of the menu (`images/menucharacters/<name>.json`; a name with no file shows bf in black), the background, the display name, the week name (for the Reset Score menu), the file name, and *Hide week from Story Mode*.
- **Other**: *Week starts locked* (until the *Week before* is beaten), *Hidden until unlocked*, and the difficulties (empty: Easy, Normal and Hard).
- **Freeplay**: each song's icon and background colour (red, green, blue; copy, paste, or the icon's own colour), over Freeplay's look with the week's songs (`UP`/`DOWN` choose the song), and *Hide week from Freeplay*.
- **Open** lists the mod's weeks; **New week** starts one as Psych's (Bopeebo, Fresh and Dad Battle); **Save week** or `CTRL+S` writes `weeks/<file>.json` in the mod, keeping the fields it does not know.

## Dialogue Editor

JS Engine's Dialogue Editor: a song's dialogue (`data/<song>/<name>.json`, Psych's `dialogue.json` and the like), played line by line in Psych's dialogue box as it is edited.

- `A` / `D` choose the line, `W` / `S` its character's expression (their animations), `O` removes the line and `P` adds one after it, `SPACE` types the line again, `TAB` hides the panel.
- The panel: **Open** (the mod's dialogue files), the song's folder and the file's name, **New dialogue** and **Save dialogue** (`CTRL+S`); then the line's **Character** (`images/dialogue/<name>.json`), **Speed** (seconds a letter), **Angry Textbox**, **Sound** (`sounds/<name>`; empty: `dialogue`) and **Text** (`\n` for a new line).

## Dialogue Portrait Editor

JS Engine's Dialogue Portrait Editor: a dialogue character (`images/dialogue/<name>.json`) in Psych's dialogue box, saying "Lorem ipsum dolor sit amet".

- **Type**: where it stands when it speaks - left, center or right.
- **Animations**: each expression's name and its two parts in the picture's XML (*Loop name*: its talking frames; *Idle name*: when the line is typed); **Add/Update** and **Remove**. Here the character is shown twice, its talking part in red and its idle part in blue: `W` `A` `S` `D` move the talking part's offsets, the arrows the idle part's (`SHIFT`: 10 at a time), `H` shows both, the red one or the blue one.
- **Character**: its picture (`images/dialogue/<image>`), position, scale and antialiasing; **Load** a character of the mod and **Save** it (`CTRL+S`) under the name typed, keeping the fields it does not know.
- `J` `K` `L` `I` move the view (`SHIFT`: 4 times faster), `Q` / `E` zoom, `R` puts it back; `H` (not on Animations) shows or hides the speech bubble; `SPACE` types the line again; `W` / `S` (not on Animations) change the expression shown; `TAB` hides the panel.

## Note Splash Debug

JS Engine's (Psych 0.7's) Note Splash Debug: a note splash skin (`images/noteSplashes/<name>.png` and its XML) splashing over the four receptors in your note colours.

- `A` / `D` choose the note; the arrows move its splash's offset (`SHIFT`: 10 at a time), `CTRL+C` / `CTRL+V` copy and paste it; `W` / `S` change the animation (its splash of each note), `SPACE` plays it again, `Q` / `E` hold it on one frame.
- **Image name** (or **Skins**) picks the skin, **Min framerate** and **Max framerate** the speed each splash takes at random, **Animation name** the animation's name in the XML (`note splash`: `note splash purple 1`...).
- `ENTER` twice saves Psych 0.7's `images/noteSplashes/<name>.txt` in the mod: the animation's name, the frame rates and each splash's offsets, which the game uses when it plays that skin.

## Chart Converter

Lists the mod's charts with their sizes, in any format the game reads: Psych's JSON, `.ghx` (a `.ghx.zst` too), `.thr`, the iutk engine's `.bin` and `.raid`, and the game's old `.ghc`, `.ghn` and `.ghb`. `F` chooses the format written - **`.ghx`** (the game's own: loads fastest, every note a record, the default), **`.ghx.zst`** (the `.ghx` packed with Zstandard and played as it is, made from the chart's `.ghx`, its bytes packed as they are, or from its JSON; 2.9.1), **Psych JSON** (every engine reads it), or a format of before: the game's old **`.ghc`**, **`.ghb`** or **`.ghn`**, threadripper's **`.thr`** or iutk's **`.bin`** - every note listed in each (2.9.0), beside the chart, with the same name. `ENTER` converts the one selected and `A` converts them all (on touch screens, **CONVERT ALL** and **FORMAT**), on a thread of its own. The file read is the newest of the chart's other files (the one saved last), as it is, with no JSON made from it first; past a billion notes the `.ghx` lists every one all the same ([gigabytes](Charts.md#past-a-billion-notes): the line says how far it got, and ESC stops it), and a chart of more notes than the format asked for or the disk holds is not written, and the line says so. The other files stay, and the game plays the newest of a name ([one chart a name](Charts.md#ghx-the-engines-own-chart)): an iutk `.bin` or a `.raid` gives way to any other format of that name (not a `.thr` of several charts). Each line shows how much smaller the file got and how long it took. `S` (or a click on the box at the top right) searches the list: it keeps the charts whose song, difficulty or mod have the words typed, as they are typed (ENTER keeps the search, ESC clears it; on phones and tablets the system's text box asks, and **SEARCH** opens it). The game's old `.ghc`, `.ghb`, `.ghn` and `.ghac` are played as they are ([Charts](Charts.md#the-old-formats-ghc-ghb-ghn-ghac)).
