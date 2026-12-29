# Mods

Pulseforge Rewrite plays Friday Night Funkin' mods made for Psych Engine (0.4 to 0.7.3 and 1.0), JS Engine, Kade and the base game, V-Slice songs and PulseForge charts. See also: [Charts](Charts.md), [Lua API](Lua-API.md), [Editors](Editors.md).

## Installing

- **Computers**: put the mod in the `mods/` folder next to the game, as a folder, a `.zip` or a `.7z`. A `.7z` is first turned into a `.zip` of the same files (7-Zip's own decoder: LZMA, LZMA2, PPMd, BCJ; encrypted archives are not read). A `.zip` moves to `mods/.installed/` when the game starts and is **read inside**, nothing of it unpacked (2.9.1): its charts, images, sounds, scripts and shaders are read where they are in it (entries stored, deflated or packed with Zstandard), its music and videos streamed from it (a video the zip stores as it is plays straight from the zip), and the few files a library needs on the disk are copied to `mods/.installed/cache` (1 GiB at most, the oldest go first). A file in the mod's folder on the disk is read before the zip's, so a file put there replaces the zip's. The mods 2.9.0 and before unpacked are turned into this the first time 2.9.1 starts: an unpacked file is freed only when it is as its zip has it, so the files you changed or added stay (and are read first).
- **Android**: the game's files are in `Android/data/com.godshand.game/files/`, with `mods/` inside. Freeplay → **IMPORT ZIP** installs a `.zip` or `.7z` picked with the system's file picker. With Options → SETTINGS FILE → **Storage type** set to **External**, the game's folders move to `.PulseforgeRewrite/` in the phone's own storage from the next start (Android asks for All files access; settings, saves and replays are copied, mods and songs stay where they were).
- **Mod packs**: Freeplay `M` downloads and installs packs from the game's `mods` release (49 packs, 803 songs from JS Engine mods among them, Vs Dave and Bambi Volume 2 - a Codename Engine mod, issue #264, from 3.0.7 - "charts made in sniff": the charts made with the game for issue #36, and "charts made in sniff - every note": AMFOTERNOST, Overflow Redemption and The System Failure Trap with every note listed, each a `.ghx.zst` played as it is, issue #124, and Fast boot's 463,205,366,907,408 notes from its FL Studio project, issue #211, with the song's audio and video; and "chart requests": Abode of the Dead with its spam at 10^12 and 10^24 BPM, issue #251, 1,038,194,059,406,176,570,297,028,926 notes in a split `.ghx` of 93,016 bytes and in light `.ghc` and `.ghn` charts, and its Googol (1.04 × 10^100 notes) and Max (1.27 × 10^308) difficulties - these with each stack's notes coded as one number, a count (issue #266) - and, with every note coded on its own (3.0.7), Every Note (1.06 × 10^16 notes in 79,266 bytes) and Every Note Max (1.04 × 10^18), with the song's audio, stage and its shader, characters, events and scripts from "JS Bambi Fansong Charts"). When a pack's zips do not all fit on the disk, only the biggest are left out, named in the report with their sizes, and the others are installed (2.9.1). While packs download (2.9.2), the file's line shows its speed and the time left ("12 MB/s, 21 s left") and, with several packs, the whole job's ("Pack 2 of 7. All of them: 1.2 GB of 4.5 GB, 6 min 10 s left"); **CANCEL** (ENTER, or a tap) stops them - with several packs **CANCEL THIS PACK** (the next one goes on) or **CANCEL ALL** (LEFT/RIGHT choose; ESC twice cancels all). A cancel loses only the download it was at: the packs installed before stay, and the pack's zips already downloaded whole are kept in `mods/.installed/dl/`, so trying again does not fetch them twice (they go after 7 days unused). A download stopped by closing the game goes on from where it was the next time, and the next start shows what it is at on a loading screen. Not all of these mods are by the game's author: they belong to their creators.
- **Changes in the packs**: with Options → INTERFACE → **Auto-update** on, the game compares the packs you installed with the `mods` release when it starts (each zip's checksum, and when one differs, its list of files, read from the end of the zip without downloading it). **MOD PACKS** on the main menu then shows the packs that **CHANGED**, with the songs and files added, changed and removed: **INSTALL CHANGES** downloads and installs them, **REMOVE CHANGES** puts back the files they replaced, and **REMOVE PACK** takes the pack off (`ENTER` twice). Files you put in a pack's folder yourself stay.

Freeplay lists every song the game finds; the mod's name comes from its `pack.json` or `mod.json` (`"name"`), else its folder.

## The Mods menu

**MODS** on the main menu is Psych Engine 1.0's Mods menu, as JS Engine and H-Slice have it, in the engine's look or in Psych's (Options → INTERFACE → Psych menus):

- The mods of `mods/` **in the order they load**, each with its picture, name and description from its `pack.json` (`name`, `description`, `color`: `[r, g, b]`, the background's tint while it is chosen, `restart`, and `iconFramerate` for a `pack.png` of 150 × 150 frames; `pack-pixel.png` is drawn without smoothing). Psych's folders of `mods/` itself (`songs`, `data`, `images`, `characters`...) are not mods and are not listed.
- `UP`/`DOWN` (`SHIFT`: four at a time, `HOME`/`END`) choose a mod, `ENTER` turns it on or off, `RIGHT` goes to the buttons: **TOP**, **UP** and **DOWN** move it in the order (past the bottom is the top, as in Psych), **SETTINGS** opens its settings and **ON/OFF** turns it on or off; under the list, **RELOAD** (the songs found again and new `.zip` mods unpacked) and **ENABLE ALL** / **DISABLE ALL**. The mouse picks a mod, drags it to another place (over the list's top or bottom it scrolls on) and clicks the buttons; the wheel scrolls.
- The order and the switches are kept in `mods/modsList.txt` as Psych keeps them (`folder|1` or `folder|0` a line). Freeplay lists the songs in that order, a mod turned off is left out, and mods not in the list yet come after those in it, by name. `ESC` (`BACKSPACE` in Psych's look) saves and leaves; with changes, the songs are found again (Psych restarts the game for it). A mod with `"restart": true` reloads the game's interface when it is moved or turned on or off.
- **SETTINGS** is Psych's Mod Settings: the options of the mod's `data/settings.json` (`bool`, `int`, `float`, `percent`, `string` with its `options`, `keybind`; `min`, `max`, `step`, `decimals` and `format` with `%v` for the value), changed with `LEFT`/`RIGHT` (`ENTER` for a switch, and for a keybind the next key pressed: `ESC` keeps it, `BACKSPACE` clears it). The values chosen are kept in `modSettings.json` beside the game's settings, never in the mod's own files, and `getModSetting` gives them to the mod's scripts.

## What a mod folder holds

The Psych Engine layout:

| Folder | What goes there |
|---|---|
| `data/<song>/` | Charts (`<song>-<difficulty>.json`), `events.json`, the song's own scripts |
| `songs/<song>/` | `Inst.ogg` and `Voices.ogg`, or separate voices for each side (`Voices-Player` / `Voices-Opponent`, `Voices-bf` / `Voices-dad`...); `.mp3`, `.wav` and `.flac` work too (FLAC from 3.0.1, as R-Slice plays it, native or in Ogg; a file is read by its first bytes, whatever its name), and from 3.0.2 (issue #219) every other format: AIFF, QOA, XM and MOD by the game itself, AAC/M4A, Opus, WMA and the rest by the phone's decoders on Android and Media Foundation on Windows, or converted once by ffmpeg on a computer that has it. `Background.mpg` (or `.mp4`, `.webm`...): the song's own background video (below) |
| `characters/` | Character JSON files (Psych or V-Slice) and their scripts; Codename Engine's character XML in `data/characters/<name>.xml` (3.0.7, issue #264), its camera offset, poses and offsets turned over for the other side as Codename turns them |
| `stages/` | Stage JSON files (with Psych 0.7.3 objects) and stage scripts; Codename Engine's stage XML in `data/stages/<name>.xml` (3.0.7): its sprites, their scroll, scale and order, the characters' places, and its `type="beat"` sprites |
| `images/` | Pictures and atlases (Sparrow `.xml`, TexturePacker's `.json` in its hash and array forms (3.0.1, read after the XML as Psych 0.7 looks for it, as R-Slice imports it), Packer `.txt`), Adobe Animate's texture atlases (3.0.7, issue #264: a folder with `Animation.json` and `spritemap1.json`/`.png` beside it, as Animate's Generate Texture Atlas writes it, long or optimised – V-Slice's `animateatlas` characters and Codename's: each frame drawn from the spritemap's pieces with the matrices and colours of its symbols' timelines), `icons/`, note skins |
| `sounds/`, `music/`, `fonts/`, `videos/`, `shaders/` | What scripts and stages load by name (sounds and music as `.ogg`, `.mp3`, `.wav` or `.flac`) |
| `scripts/` | Scripts that run in every song of the mod |
| `custom_events/`, `custom_notetypes/` | Events and note types: a `.txt` description and a script |
| `weeks/` | Psych's week files: the mod's weeks in Story Mode, after the game's own, in `weekList.txt`'s order (`weekBefore` locks a week until that one is beaten; `hideStoryMode`, `hiddenUntilUnlocked`, `difficulties`, `storyName`, `weekBackground` and `weekCharacters` as Psych's). Freeplay still lists every song of the mod. Made and changed in the Week Editor |
| `data/settings.json` | The mod's settings: chosen in MODS → SETTINGS, read with `getModSetting` |

### Characters for the game's own songs

Any character file of a mod (`characters/` or `data/characters/`) can stand in the game's own songs: Options → "Characters..." lists them for your side and the opponent's ([Options: characters](Options.md#characters)). F2 there writes the game's own figures out as a mod, `mods/Pulseforge Cast/`: their Sparrow atlases, Psych character files and icons, which the game's songs then draw them from. Change them there, or copy them into a mod of your own.

### Characters that drain health

A character JSON can carry JS Engine's health drain and screen shake (issues #59 and #65), as JS Engine's character editor writes them:

| Field | What it does | Default |
|---|---|---|
| `health_drain` | The character, as the opponent, takes health with each note it hits (not in practice mode) | `false` |
| `drain_amount` | How much each note takes (times Freeplay's Health drain level) | `0.023` |
| `drain_floor` | It stops taking once your health is down to this | `0.1` |
| `shake_screen` | Each note the character hits shakes the game camera, and the HUD half as much (off with Flashing lights off) | `false` |
| `shake_intensity` | How much (a fraction of the screen) | `0.0075` |
| `shake_duration` | How long, in seconds | `0.1` |

A Change Character event to or from such a character starts or stops the drain. Freeplay's Opponent health drain modifier takes its place while it is on.

### A song's background video

A song with `Background.mpg` (or `.mpeg`, any letter case; from 3.0.2 any video: `Background.mp4`, `.webm`, `.mkv`, `.mov`, `.avi`, `.m4v`, `.wmv`, `.flv`, `.3gp`, `.ogv`, `.ts`...) in its `songs/<song>/` or `data/<song>/` folder plays it as its background, in time with the song: the video's frame is always the one at the song's position (it seeks with the song and stops with the pause), it fills the picture (what is past its edges is cut), it has no sound of its own, and it takes the place of the stage and of every character (the game camera's sprites). The HUD, notes and scripts' HUD sprites stay over it. MPEG-1 plays on every system without help, for example `ffmpeg -i video.mp4 -an -vf scale=640:360,fps=30 -c:v mpeg1video -b:v 900k -f mpeg Background.mpg`; any other video plays through the phone's decoders on Android and Media Foundation on Windows 7 and later, and elsewhere is converted once to MPEG-1 by ffmpeg (kept in `cache/videos/`) while the song starts. The "charts made in sniff" pack's songs play this way.

The game also finds songs in other layouts: mods inside mods; full game builds with charts in `assets/preload/data/` or `assets/shared/data/` and audio in `assets/songs/` (Psych 0.4–0.7, H-Slice, Psych EK); a build's own `mods/` folder; `data/charts/<song>/`; charts loose in `data/`; compiled builds inside source trees; PulseForge projects; and folders with only audio (AutoChart charts them). Identical copies of a chart are listed once.

### Note splashes

With the Psych interface, a SICK! hit makes Psych Engine's splash on its receptor instead of Pulseforge Rewrite's burst (Options → Splash style: Auto), from the first place Psych would find it: the song's mod, the other mods, then your Psych copy. The splashes sit between the receptors and the notes (`grpNoteSplashes`: hidden with the HUD, or by scripts, as in Psych), at Note splash opacity, and play at the place of the hit.

- **Psych 0.6.3**, chosen when the song's mod has `images/noteSplashes.png` but not the new picture (or nothing else is found): its animations `note splash purple 1` to `note splash red 2`, one of the two at random, 24 frames a second give or take 2, in the picture's own colours turned round the colour wheel to the colour of the note hit, as 0.6.3's colour swap does.
- **Psych 0.7.3 and 1.0**, from `images/noteSplashes/noteSplashes.png`: the settings next to the picture, 0.7.3's `.txt` (the animation's name, the lowest and highest frame rates, then an offset for each animation) or 1.0's `.json` (each animation by its `noteData`, with its `fps`, `offsets` and `indices`, and the picture's `scale`, `allowRGB` and `rgb`; Psych 1.0 places a splash 0.95 of a note's width left of its receptor and one up, less 10 and its `offsets`, H-Slice at the receptor less its `offsets` alone - the way that centres the pictures on their receptors is the one used, so both engines' skins sit where they should); as many variants as the picture has; its red, green and blue replaced by the colours of the note hit (Note colors..., or the note type's). Options → Note splash skin adds the skin's name (`noteSplashes-vanilla`, `-diamond`, `-electric`, `-sparkles` and those the mods bring, listed in `images/noteSplashes/list.txt` or found by their file names); a chart's own `splashSkin` goes first.
- **Note types** give their notes their own splash as in Psych, through `setPropertyFromGroup('unspawnNotes', i, field, value)` (or `notes`) on their notes: 0.6.3's `noteSplashTexture`, `noteSplashDisabled`, `noteSplashHue`, `noteSplashSat`, `noteSplashBrt`; 0.7.3's and 1.0's `noteSplashData.texture`, `.disabled`, `.r`, `.g`, `.b`, `.a`, `.useRGBShader`, `.useGlobalShader`, and the note's `rgbShader.r`, `.g`, `.b`, `.enabled` (a chart's `disableNoteRGB` turns those off). Psych's own Hurt Note has its splash without a script: `HURTnoteSplashes` (0.6.3) or the red and black electric one (0.7.3 and later).

### Note types' own note skins

The notes of a note type, a character's side or a receptor can come from another picture than the note skin in use, as in Psych and JS Engine:

- **Note types**: `setPropertyFromGroup('unspawnNotes', i, 'texture', 'BREAKNOTE_assets')` on its notes (or `notes`): `images/<texture>.png` with its `.xml`, the Note skin option's version first as Psych 0.7.3 looks (`BREAKNOTE_assets-<skin>.png`). Every note of its type on its side takes it, holds too. On a colour template, `rgbShader.r`, `.g` and `.b` give the notes fixed colours (the others stay the note's own) and `rgbShader.enabled = false` shows the picture as it is; Psych 0.6.3's `colorSwap.hue`, `.saturation` and `.brightness` turn a picture with colours of its own round the colour wheel. A chart's `disableNoteRGB` shows every colour template's notes and receptors as the picture is, as Psych 0.7.3 and later do.
- **Psych's Hurt Note** looks as in the Psych its note skin comes from, without a script: `HURTNOTE_assets` (0.6.3's skins), or the skin in black and red (0.7.3 and later's colour templates).
- **JS Engine characters**: a character's `"noteskin"` (`images/noteskins/<noteskin>.png`) is its side's notes and receptors, in the picture's own colours as JS Engine shows them. A note type's texture still goes first.
- **The chart's `arrowSkin`** (Psych's; the default `NOTE_assets` changes nothing) is both sides' notes and receptors.
- **Receptors**: `setPropertyFromGroup('playerStrums', i, 'texture', 'noteskins/NOTE_assets-chip')` (`opponentStrums`, `strumLineNotes` too), lit in the colours of the notes hit when the picture is a colour template.

A picture is a colour template (its arrows take the note colours) when its four arrows are alike in pure red, green and blue; arrows of different colours are not one, and the others are when they sit in a `noteSkins/` folder, as Psych 0.7 and JS Engine keep their templates. Each picture is drawn as big as the note skin in use draws one of its size (Psych scales every note picture by the same 0.7). One with no arrows or receptors is left out: those notes keep the skin in use, and notes that hurt (Hurt, Kill, Mine... note types) without a picture of their own keep the game's mine look.

## Shared assets

A character, stage, image, sound, video, shader or font a mod uses but does not have is looked up in the rest of its own pack first, then in every other installed mod. A borrowed stage, character, note type or event brings its own script; the other mod's global scripts (`scripts/`) do not run. Some mod packs hold only assets, for this.

## What runs

- **Lua 5.4** with Psych's API ([Lua API](Lua-API.md), [Callbacks](Callbacks.md)), Kade modchart helpers, and JS Engine's extra functions.
- **HScript** (`runHaxeCode`, `.hx` files): [HScript](HScript.md).
- **Codename Engine mods** (3.0.7, issue #264): their charts, XML characters and stages and Animate atlases are read and played; Codename's own HScript (its `.hx` song, stage and character scripts, written for Codename's classes) is not run, while a song's Psych-style `modchart.lua` is.
- **Shaders** on sprites and cameras, and JS Engine's screen effects: [Shaders](Shaders.md).
- **Videos**: `startVideo` cutscenes and video sprites (`.mpg` plays as it is; `.mp4`, `.webm` and the other videos play through the system's decoders on Android and Windows, or are converted once with ffmpeg when it is installed).
- **Events and note types**: Psych's, JS Engine's and the mod's own; V-Slice's camera, zoom and scroll events and the Psych events P-Slice and H-Slice make of them (Zoom Camera, Target Camera, Set Camera Bopping, Vslice Scroll Speed); the base game's stage events (Philly Glow, Kill Henchmen, Trigger BG Ghouls, Dadbattle Spotlight, BG Freaks Expression); and the events Dek Engine, Denpa Engine and other engines have built in (Camera rotate, Flash in its colours, Invert, Glitch Shader add, Change Zoom Interval...). Events that older engines had built in and mods call without a script (Blammed Lights, Subtitle, Stage Tint, Cinematics, Hide HUD, FadeScreen, Lyrics, camera speed and zoom events...) come with the game as Lua scripts. The song's own mod's `custom_events` script of the same name always runs instead; another mod's script of that name is not borrowed for an event the game already knows.
- **Base game and Kade builds**: the week 1–6 characters, stages and stage behaviour are rebuilt from the mod's own images.

`godshand --check-scripts <folder>` reads every Lua script, HScript file, `runHaxeCode` block and shader under a folder as a song would, without playing, and lists the ones that fail and why.

Scripts run in a sandbox (no `io`, `os.execute` or `debug`; files can only be written inside `mods/`), and a script stuck in a loop is stopped with a warning instead of freezing the game. Options → DEBUG chooses when script errors and warnings show.

## Where the game keeps things

Settings, saves (`saves/`, from `initSaveData`), replays, caches and rendered videos are in the user's folder: `%APPDATA%\GodsHand` (Windows), `~/Library/Application Support/GodsHand` (macOS), `~/.local/share/GodsHand` (Linux), the app's folder on Android. A `portable.txt` next to the game keeps everything beside it instead.
