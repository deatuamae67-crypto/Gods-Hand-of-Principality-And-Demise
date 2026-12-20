# Options

Every option of the Options menu, section by section (the text the game shows for each one).


## Gameplay

| Option | What it does | Values |
|---|---|---|
| Downscroll | Notes fall from the top towards receptors at the bottom. | on / off |
| Middlescroll | Centre your lanes and dim the opponent's. | on / off |
| Ghost tapping | When ON, pressing with no note to hit is not punished. | on / off |
| Auto pause | The song pauses when the game's window loses focus (Psych's Auto Pause). | on / off |
| Disable reset button | OFF: R during a song makes you lose at once, as in Psych. | on / off |
| Over health | As H-Slice+JS's (issue #104): health past the bar's ends is kept. **BF Only**: what your hits give past the top stays - the bar shows it full while that is used up first (a script's health too, and a lower `changeMaxHealth` leaves it be). **Opponent Only**: the opponent's drain (Freeplay's, or a character's `health_drain`, past its floor) goes on under an empty bar without ending the run - hit notes to climb back; a miss there ends it. **Both**: the two. Replays keep the choice they were played with. | Off / BF Only / Opponent Only / Both |
| Act as one hit for holds | As Psych 1.0's Sustains as One Note (issue #104): a held note gives health only when it is hit. **OFF** (the default): as Psych 0.6.3, a held note gives a note's health (0.023, times **Health gain** and its note multiplier) for each step of the song it is held - floor(length / step) + 1 pieces, a step apart from its start, the rest at once when it is held to its end; let go of early, it keeps what it gave. Replays play with what they were played with. | on / off (default) |
| More spammable inputs | As JS Engine's: a key pressed with more than two of its lane's notes in reach hits all of them, not only the first. Notes come in reach as in JS Engine, half the timing window early (83 ms) and the whole window late, so a key mashed through a stream hits each note near its time instead of as an early WACK that takes health. Off in WR mode. | on / off |
| Rating offset | How late or early you hit for a Sick!. Higher: you have to hit later (Psych's Rating Offset). | -30 to 30 |
| Sick! hit window | The time you have for the best rating (SICK!), either side of the note. | 15 to 45 |
| Good hit window | The time you have for a GOOD. | 15 to 90 |
| Bad hit window | The time you have for a BAD. | 15 to 135 |
| Safe frames | How many frames (of 1/60 s) early or late a note can still be hit (Psych's Safe Frames). | 2 to 10 |
| Scroll speed | 0 = use each chart's own speed. | 0 to 6 |
| Audio offset | Positive if you hear the music late. Hold SHIFT for steps of 10 ms. | -300 to 300 |
| Calibrate offset... | Tap along to a metronome to measure your offset. | - |
| Audio latency | The sound card's buffer: smaller is heard sooner (hit sounds, the song). Raise it if the sound crackles. Applied the next time the game starts. | Lowest (6 ms), Low (15 ms), Normal (30 ms), Safe (60 ms) |
| Show timing (ms) | Shows how early or late each hit was. | on / off |
| Perfect judgement | JS Engine's (issue #104): a Sick hit within the Perfect window pops up "Perfect!!!" (gold; in the simple popups too, yellow) - a mod's or the Psych copy's `perfect.png` (`images/ratings/default/` or `images/`) when it has one. It scores and counts as a Sick. | on / off (default) |
| Perfect window | How close to the note a Sick is a Perfect. | 1 to 45 ms (15, as JS Engine's) |
| Opponent notes | OFF hides the opponent's receptors and notes, as Psych's Opponent Notes. | on / off |
| Opponent strums | Light up the opponent's receptors when they sing. | on / off |
| Player strums | Light up your receptors when you hit a note, as JS Engine's Light Player Strums (issue #93). Off: they only press down while a key is held. | on (default) / off |
| Botplay strums | Light up your receptors when the bot hits a note (BOTPLAY, showcase, replays), as JS Engine's Light Botplay Strums (issue #93). | on (default) / off |
| Strum light up style | How receptors light up when the opponent or the bot hits a note, as JS Engine's Strum Light Up Style. BPM-Based: for a step and a quarter of the song's tempo, as Psych (a fast song shows only the start of the animation). Full-Anim: the whole hit animation plays, however fast the song. | BPM-Based (default), Full-Anim |
| Sustain animation | How the singer and the receptor move while a note is held (issue #99). Every step: the pose and the receptor's hit start over at each step of the hold, as Psych (JS Engine's Old Sustain Note Style). Once: they play once and stay until the note ends, as JS Engine. Each new note starts its singer's pose over either way (issue #92), however fast the notes come. | Every step (default), Once |
| Note splashes | Bursts of light on SICK! hits. | on / off |
| Splash style | How the splashes look. Auto: Psych Engine's with the Psych interface (0.6.3's when the song's mod has only the old picture), Pulseforge Rewrite's bursts otherwise. Psych 0.6.3 and Psych 0.7.3+: those versions' pictures, frame rates, places and colours, from the song's mod, the other mods or your Psych copy; the splashes scripts give note types (Hurt Note's electric one) too. See [Mods: note splashes](Mods.md#note-splashes). | Auto / Pulseforge Rewrite / Psych 0.6.3 / Psych 0.7.3+ |
| Splashes over notes | The splashes (and the hold splashes) in front of the notes, as JS Engine draws them (issue #104). OFF: under the notes, as Psych. | on (default) / off |
| Opponent note splashes | The opponent's hits splash on its receptors too, as H-Slice+JS's Opponent Note Splash: the same splash, in the colour of the note hit. | on / off (default) |
| Hold note splashes | While you hold a note, a splash on its receptor, and a burst when the hold ends, as H-Slice+JS's hold splashes: H-Slice's holdCover picture (holdCovers/holdCover-Vanilla, in the note's colours) when your Psych copy or a mod has it, else a glow that beats with the hold and sparks off it. A hold let go of early stops it with no burst. | on (default) / off |
| Opponent hold splashes | The same on the opponent's receptors while it holds its notes. | on / off (default) |
| Splash count | How many splashes a receptor shows at once, as H-Slice+JS's Note Splash Count: a skin's new splash takes the place of the oldest of its receptor's; the game's own bursts wait until one has gone. Spam stays light either way. | No limit (default), 1 to 15 |
| Extra keys | Charts made for 1 to 18 keys keep them, as in Psych Extra Keys. OFF: every chart has 4 keys, like Psych and JS Engine. | on / off |

### Freeplay modifiers

Freeplay `TAB` (**MODIFIERS** on phones and tablets; the mouse wheel moves through them), kept for the next time the game starts: playback rate, botplay, practice, play as the opponent, scroll speed and value, note multipliers, JS Engine's health drain (issues #59 and #65), and the Game Modifiers of issue #104:

- **Opponent health drain**: each note the opponent hits takes a note's health (0.023, times the level and its note multiplier), as JS Engine's Opponent Health Drain - down to an empty bar (HP 0; JS Engine stopped at 0.1), but the drain never ends the run: a miss at 0 does (#104). With **Over health** on the opponent's side it goes on past the empty bar. Your hits give their health times your note multiplier too, so a side hitting far more notes than the opponent keeps its health.
- **Health drain level**: -1 to 10, a tenth at a time (1 by default): how much the drain takes - this one's and that of characters whose JSON has `health_drain` (see [Mods](Mods.md#characters-that-drain-health)). Negative levels give health.
- **Denpa Engine health bug**: with **Opponent health drain** on, the drain takes nothing: each note the opponent hits drains the bar alone (the same amount), which then goes back to your health, as Denpa Engine's bug did. Replays keep it.

The rows with a number go from their least to their most with the arrows, finer near 1x; **ENTER types a value** (the system's keyboard on phones and tablets), which may go past the most (issue #104):

- **Playback rate**: 0.05x to 100x (typed: up to 1,000x).
- **Scroll speed** multiplied: 0.05x to 125x the chart's speed; constant: 0.5 to 50 (typed: up to 10,000).
- **Health gain** and **Health loss**: 0.1x to 100x (1x by default), as JS Engine's: what hits and held notes give, and what misses, mines and ghost taps take (not the opponent's drain).
- **Instakill on miss**: any miss, mine or ghost tap that takes health ends the song (not in practice or botplay).
- **Play both sides**: the opponent's notes are yours too, all in the middle (the opponent's receptors hidden); the opponent still sings its own notes, as JS Engine's.
- **Jack amount**: 0 to 100, each note again that many times, a step (a quarter beat) apart on its lane, as JS Engine's (a chart stops short of 16,000,000 notes).
- **Notes per hit**: 1 to 100 (typed: up to 1,000,000,000): each note becomes that many real notes at its time - a stack, as a chart listing them all is read - so 2 doubles every count; no note multiplier and no compressed spam. The chart editor's **Spam** tab has it too (**Notes per hit**, **x2 Notes**, **Multiply Notes** on the range chosen), and saving writes each of those notes.
- **Scroll speed changes**: OFF leaves the scroll speed as the song starts (scroll speed events and scripts change nothing).

Play both sides, Jack amount and Notes per hit change the chart, so they keep their own bests and are left out of WR mode (a WR run plays the chart as it is); replays play with the modifiers they were made with. Scripts read them with Psych's `getGameplaySetting` names.

## Controls  (4 keys)

| Option | What it does | Values |
|---|---|---|
| Left lane | ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear. | two keys |
| Down lane | ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear. | two keys |
| Up lane | ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear. | two keys |
| Right lane | ENTER to rebind, LEFT/RIGHT to pick a slot, BACKSPACE to clear. | two keys |
| Reset controls | Restore D F J K and the arrow keys. | - |
| Key bindings (1 to 18 keys)... | The key of every lane for charts of 1 to 18 keys, as their arrows show in a song. Works with a Bluetooth keyboard on Android too. | - |

## Adjust Delay and Combo

A tab of its own, as Psych's (issue #104; in Psych's look the category opens the screen at once). Before 2.9.0 the four Rating/Combo position rows of Interface.

| Option | What it does | Values |
|---|---|---|
| Adjust Delay and Combo... | Psych's NoteOffsetState: the rating and the combo's digits where songs pop them up (Psych's pictures with the Psych Engine interface, else the game's own), over a metronome. Drag either with the mouse or a finger, or move the rating with the arrows and the digits with W A S D (SHIFT: 10 pixels a step); **TAB** sets the **audio offset** instead (LEFT/RIGHT 1 ms, SHIFT 10 ms, -300 to 300), **R** puts back what is being set, ESC, ENTER or BACKSPACE keep it and go back. Simple rating popups move with the rating's place. | - |

## Graphics

| Option | What it does | Values |
|---|---|---|
| Fullscreen | Borderless fullscreen (F11 works anywhere). | on / off |
| VSync | Waits for the screen's refresh. OFF: the frame limit below decides (most precise input). | on / off |
| Low latency | With VSync: no frames waiting in the driver, and each one drawn just before the screen shows it while the keys are read every millisecond. What you press shows a refresh or more sooner. | on / off |
| Frame limit | Higher limits make notes smoother. Input is polled at ~1000 Hz regardless. | 60 fps, 120 fps, 144 fps, 165 fps, 240 fps, 360 fps, 500 fps, unlimited |
| Show FPS | The frame rate at the top left. | on / off |
| FPS: memory | Under the frame rate: the memory the game uses, and the most it has used. | on / off |
| FPS: frame times | How long updating and drawing take, the slowest frame of the last second, and a graph. | on / off |
| FPS: CPU, GPU and RAM | How much of the processor the game uses, how busy the graphics card is and its memory, and the system's memory in use. | on / off |
| FPS: hardware | The processor, graphics card, OpenGL version and system the game runs on. | on / off |
| Low detail | Fewer particles and effects for slower machines. | on / off |
| Characters and BG | OFF: songs draw no stage, no characters and no background video - the notes and the HUD over black, as JS Engine's Characters and BG (lighter on slow machines; scripts still run). Scripts reading `ClientPrefs.charsAndBG` see it. | on / off |
| Taunt on 'Go' | On the countdown's "Go!", the opponent, you and the girlfriend cheer for 0.6 seconds - their hey animation, else their cheer, else their up pose - as JS Engine's Taunt on 'GO' (issue #104). Not with Characters and BG off. | on / off (default) |
| Characters... | Who stands on the stage in songs without characters of their own (the game's songs): yours (right) and the opponent (left), each on show as it moves. Auto is BF from your Psych copy, else Hype; also the game's own figures and every character of the Psych copy and of the mods. F2 there writes the game's figures out as Psych characters to change. See [Characters](#characters). | - |
| Flashing lights | Screen flashes on some beats. | on / off |
| Colorblind filter | For colour blindness: the whole screen's colours, menus and songs alike, shifted so those you mix up can be told apart (daltonization: what the eye misses of each colour is put back where it can see it) - red and green for Protanopia (red-blind) and Deuteranopia (green-blind), blue and yellow for Tritanopia (blue-blind). Made from Machado, Oliveira and Fernandes' 2009 model of colour vision, the one browsers' developer tools use. Videos Render Mode records keep their own colours. | Off (default) / Protanopia / Deuteranopia / Tritanopia |
| Simulate it | With a Colorblind filter: the screen as a player with that colour blindness sees it, instead of corrected - to check that a mod's colours still read. | on / off |
| Camera zoom on beat | Only the beat bops: zoom events from charts and scripts always work. | on / off |
| Double note ghosts | When a singer hits two notes or more at once (a chord: the notes on one 1/48-beat row), it takes the first note's pose once per row while a copy of it, tinted in its health bar colour lightened by 50 per channel, sings the other note and fades from 80 % to nothing in 0.75 s - JS Engine's Double Note Ghosts (from VS Impostor). The player's ghost follows each note of the chord, the opponent's the first one; one ghost per singer, never more than 4 a frame per side. Not on the green screen. | on / off (default) |
| Ghost camera zoom | With Double note ghosts and Camera zoom on beat: each ghost bumps the game camera in by 0.0075 and the HUD by 0.015, while the game camera is under 1.35, as in JS Engine. | on (default) / off |
| CrossFade mode | JS Engine's CrossFade: a chart section with `crossFade` and the notes of the `Cross Fade` (the singer) and `GF Cross Fade` (GF) types leave a copy of the singer's pose at each hit, tinted by character (JS Engine's colours for bf, gf-pixel, pico, monster, senpai, tankman...; others their health bar colour darkened), at 30 % fading in 0.35 s. Mid-Fight Masses: 0 to 60 px to the side and up to 50 px up or down, drifting off at 60 px/s; Static: 60 px right and 50 px up, still; Eccentric: further (-20 to 90, -80 to 80) and faster (96 px/s); Off: none. | Mid-Fight Masses / Static / Eccentric / Off |
| Your CrossFade limit | How many CrossFade copies of your singer show at once (JS Engine's BF CrossFade Limit); a hit while they are all showing adds none. | 1 to 10 (1) |
| Opponent CrossFade limit | The same for the opponent and for GF. | 1 to 10 (4) |
| Shaders | Mod shaders and screen effects. OFF is faster on weak devices. | on / off |
| Anti-aliasing | Smooth scaling of mod pictures. OFF: sharp pixels and a little faster (Psych's Anti-Aliasing). | on / off |
| Motion blur | Songs: each frame keeps a little of the ones before, so fast notes leave a trail and high scroll speeds look smoother (the same at any frame rate). Rendering mode: real motion blur, each video frame the average of 2, 4 or 8 drawn between it and the next (that many times slower to record). | Off, Light, Medium, Strong |
| Note detail | Spam charts: Adaptive draws notes stacked a few pixels apart once while the frame rate is under 60 (every note is still played). Full: every pixel. | Adaptive, Full |
| Note renderer | What draws the notes. Auto: the graphics card, or the processor's assembly when OpenGL itself runs on the processor (llvmpipe, SwiftShader...), where that is faster. GPU: the graphics card. CPU (ASM): the processor, with assembly (SSE2 on x86-64, NEON on ARM64 phones and Macs; other processors use C++). CPU (C++): the processor, in C++. Turned notes and mines stay on the GPU. F3 in a song shows the time it takes. | 3, 0, 1, 2 |

## Interface

| Option | What it does | Values |
|---|---|---|
| Language | The game's language. Auto: the device's own (English when the game does not speak it). | Auto (device), English, Português, Español, Français, Deutsch, Italiano |
| Note counter | Notes hit so far, under the score: your side only, or both sides added up. | Off, Your side, Both sides |
| Note totals | With the note counter and in Showcase Mode's green screen: the chart's total after the notes hit ("Notes 8 / 425"). OFF: the count alone, shorter on charts of millions of notes. | on / off |
| Rendered notes | The notes coming on screen, every note of a stack times the note multiplier, as H-Slice and JS Engine count them. Note counter: now/most, in the note counter. Rendered/Max: the same in a line of its own over the health bar (JS Engine's). Rendered/Skipped: there, with the notes hit without being drawn (a spam chart's) and the most of each (H-Slice's). | Off / Note counter / Rendered/Max / Rendered/Skipped |
| Three digit delimiter | A comma every three digits of a number (1,839,929): note counts, combo numbers, the showcase, the chart editor (notes, steps, sections), what scripts write on screen. OFF: the digits alone. As H-Slice's Three Digits Delimiter. | on / off |
| On the score | With the delimiter: the score too (Score: 1,234,567). OFF: the score's digits alone, the rest still grouped. | on / off |
| Combo commas | The comma between the Psych combo numbers: drawn like the numbers (white, outlined, as H-Slice+JS) or a plain one. | Like the numbers, Plain |
| Count style | Counts above a trillion: **Names** writes the -illion's name, as JS Engine does (1.56 quadrillion, 5.34 octillion; past the dictionary, Conway and Wechsler's names, which go on for any count: 10^3003 is a millinillion); **Scientific** the power of ten (1.56e15); **Full** every digit, however many (a count too long for the screen goes on to more lines). The score, the note counters, the showcase and the chart editor's totals follow it. | Names, Scientific, Full |
| From a thousand | With Names or Scientific: note counts shortened from a thousand on (1.34 thousand, 7.45 billion), not only past a trillion. | on / off |
| Psych Engine interface | Psych's notes, ratings, health and time bars, fonts, pause menu and sounds, from your own copy. | on / off |
| Psych menus | With the Psych Engine interface: the title, main menu, Freeplay, Story Mode, Options and Credits laid out as Psych's too, with your copy's pictures (drawn by the game where it has none). OFF (the default from 2.8.0): Pulseforge Rewrite's own look, PulseForge's indigo panels, rails and 8x8 letters, with its menu music. | on / off |
| Download PulseForge music | In PulseForge's style the menus play PulseForge's menu tracks in a random order: those of a PulseForge copy (its `assets/menu` folder; a PulseForge folder beside the game is found by itself, and on phones the tracks copied to `pulseforge/` in the game's files). With no PulseForge copy: PulseForge's menu tracks are fetched from its GitHub page into the game's data folder, once (about 46 MB): the list from GitHub (or PulseForge's ten tracks when GitHub's hourly limit is reached), each track checked against the size and SHA-256 PulseForge's repository gives for it, and the first one plays as soon as it is in. OFF: Pulseforge Rewrite's own music plays instead. | on / off (on) |
| Show rating pop-up | The rating (Sick!!, Good...) that pops up on each hit, as H-Slice+JS's (issue #104; before 2.9.0 "Hit popups", the combo's too). | on / off |
| Show combo number pop-up | The combo's digits that pop up on each hit, as H-Slice+JS's (issue #104): on or off apart from the rating. | on / off |
| Simple rating popups | JS Engine's (issue #104): the rating's name and the combo as text in the rating's colour - "Sick!!" (cyan) over "21", Good! green, Bad. orange, Shit. red, Perfect!!! yellow, Miss.. red - 60 pixels under BOTPLAY (over it in downscroll; the rating's place in Adjust Delay and Combo moves them), the newest alone, in place of the pictures. | on / off (default) |
| Pop-up speed | How long the rating and combo popups stay (issue #104): **BPM-Based** as Psych's (the rating a beat, the digits two), **Full Animation** their whole fall off the screen, or **Slow**, **Medium** and **Fast** (the rating 1, 0.5 and 0.25 seconds, the digits twice that). | BPM-Based, Full Animation, Slow, Medium, Fast |
| Combo <-> Notes | H-Slice+JS's (issue #104): the popups count the notes both sides have hit instead of your combo, and the opponent's hits pop up too. | on / off (default) |
| Time bar | The bar at the top of the screen, as in Psych, and JS Engine's types (issue #104): **Modern Time** ("0:12 / 1:07"), **Song Name + Time** ("Song (0:12 / 1:07)"), and **Time left**, **Time elapsed** and **Modern Time** with **no bar** (the time alone). Scripts read the type's name as JS Engine's `ClientPrefs.timeBarType`. | Time left, Time elapsed, Song name, Modern Time, Song Name + Time, Time left (no bar), Time elapsed (no bar), Modern Time (no bar), Off |
| Time text precision | Decimals of the seconds in the time bar's time - every type - and in the render time, while recording and on the results screen (issue #104): cut as the seconds are, never rounded up. | 0:12, 0:12.3, 0:12.34, 0:12.345 |
| Time text bounce | The time bar's time grows on each beat of the song and goes back in a fifth of a second (half a beat when the beats come faster), as the score does on hits (issue #104). | on / off (default) |
| Song percentage | How far the song is, in percent (issue #104): **Left** or **Right** of the time bar, in the **Middle** under its time (over it in downscroll), or **Custom**, where Percentage X and Y put it; beside where the bar would be when it is off. Not with the showcase presets that hide the time bar. | Off, Left, Middle, Right, Custom |
| Percentage decimals | The song percentage's decimals, cut as the time's are. | 42%, 42.5%, 42.57%, 42.571% |
| Percentage X / Y | Custom: the middle of the song percentage, in the 1280x720 screen. | 0 to 1280 / 0 to 720 |
| Health bar opacity | The health bar and the icons. | 0 to 1 |
| Icon bounce | How the health icons bounce on each beat, as JS Engine's Icon Bounce: **New Psych** is Psych's own (1.2 times, easing back); **Old Psych** grows them 30 pixels a beat and shrinks them fast; **Swing** squashes one and stretches the other, turning them, every other beat the other way; **VS Steve** grows them, turning them every other beat; **Dave and Bambi** squashes them by your health; **Strident Crisis** squashes and turns them; **Plank Engine** squashes them, springing back, and turns them every 4 beats; H-Slice's (issue #104) - **H-Slice** grows both 1.2 times, **Horizontal** widens and flattens them, **Vertical** narrows and stretches them, **Drill** widens them 1.6 times, turning the opponent's 25 degrees one way and yours the other, **HRK Style** grows and turns one of them a lot and the other a little, every other beat the other one - easing back at the song's tempo as H-Slice does; **Golden Apple** (Dave and Bambi 2.5's) stretches yours wider the more health you have and the opponent's the less, each squashed by the other's height, easing back; **None** keeps them still. | Swing, Dave and Bambi, Old Psych, New Psych, VS Steve, Plank Engine, Strident Crisis, H-Slice, Horizontal, Vertical, Drill, HRK Style, Golden Apple, None |
| Icon strength | The icons bounce by the health, as H-Slice+JS's Icon Strength on HP: each bounce raised to the power of its side's health (0 to 2, Psych's), so yours bounces more the more health you have, the opponent's the less (its turn too). | on / off (default) |
| Smooth health bar | The health bar (and the icons on it) eases to the health, as JS Engine's Health Tweening. OFF: it goes where the health is at once, each frame. | on (default) / off |
| Multi-color health bar | Issue #104: in a song where more characters sing on a side - Girlfriend's notes (GF Sing, `gfSection`), or characters the song's scripts made (`createInstance` of a `Character`, HScript's `new Character`) that take a sing pose while a note's callbacks run - that side's part of the health bar is striped in 11-pixel bands of each one's health bar colour, its own first, as in JS Engine mods' duets. A Change Character event starts that side's stripes over. With **Note colors** on Char-Based, the side's notes and receptors take the colour of the one who sang its last note. | on (default) / off |
| Hide HUD | Hides the health bar, the icons, the score line and the ratings, as Psych's Hide HUD. | on / off |
| Showcase mode | The song plays by itself, for videos, as JS Engine's Showcase Mode (scores are not saved; a replay keeps its own presses). **AMZ** shows the notes and the health bar with its icons (issue #104): no score, BOTPLAY, time bar, ratings, combo, watermark, visualizer or song credits (the stage, the characters and the note splashes stay). **Notes Only** (issue #109) shows the notes alone - no health bar either - and **Notes and Time Only** the time bar too; their counts show only with the green screen. **JS (V1)** - JS Engine 1.39's - hides the score, the health bar and the icons and writes, where BOTPLAY goes (60 pixels further from the time bar), the opponent's hits / yours, each side's notes per second against its most and the note multipliers when an event set them; it never fades as BOTPLAY does. **JS (V1) Colored** (issue #109): the same, each side's counts in the colour of its part of the health bar (the opponent's hits, its notes per second and its multiplier in its colour, yours in yours). **JS (V2)** and **JS (V2 White Text)** (issue #98: the same, every count in white) hide the score, BOTPLAY, the health bar and the icons and writes, in vcr.ttf 24 under each side's receptors (over them in downscroll) and in the colour of that side's part of the health bar, its hits and its notes per second against its most; both sides' together go in white in the middle of the screen, on the receptors' line, and stay there however long the counts get: wider counts are drawn smaller (down to half size) to fit between the receptors - or keep their size (Options: JS (V2)'s middle shrinks, issue #104). Only when receptors sit in the middle themselves (middlescroll) do both sides' go under yours. With note multipliers, the blocks get an `NM:` line, under them (over them in downscroll): a side's block its multiplier while it is not 1, and the middle block, while either side's is not 1, the one both sides count each hit with (the left side's/the right side's when they differ, never the two added up). The counts follow the receptors when scripts move them. **HaxePixel's Version** hides the score, BOTPLAY, the time bar, the health bar and the icons and shows a row of dark boxes along the top of the screen, in downscroll too: the left character's notes per second / its most, its hits, all hits, the right character's hits, and its notes per second / its most, in pixel letters with the thousands grouped by dots (4.340.992). The row is drawn over the whole picture, as the watermark is (issue #96): the HUD camera's fades, alpha, zoom and shaders, and what scripts cover the screen with on camOther, leave it be (not during cutscenes). With note multipliers, `NM:` boxes go under the hit counts, each as wide as the box over it: the left side's and the right side's while it is not 1, and, while either is not 1, the one all hits count with (the left side's / the right side's when they differ, never the two added up). Each box keeps the widest it has been during the song, so the row never jitters. The row is centred between the FPS counter and the visualizer (a recorded video has no FPS counter). When it is too wide for that room, the visualizer is hidden; when it is still too wide, the boxes become only as wide as their counts, then the whole row is drawn smaller. It never moves from the top. **MegaOllz's Version** and **MegaOllz's Version (White Text)** (issue #109) hide what HaxePixel's does and write, in italics, over the whole picture as the watermark (a video's HUD): in the top middle `TOTAL NOTES:` (all hits), `TOTAL NPS: now / most`, `TOTAL NM:` with note multipliers and the rendered notes line (or in its usual place: Options, MegaOllz's rendered line); under it, in the top corners, each side's `NOTES:` and `NPS: now | most` (and `NM:`) - the left character's on the left, the right one's on the right - each in its health bar colour and the middle in yours (White Text: all in white). **H-Slice+JS Version** and **H-Slice+JS Version Colored** (issue #109) keep the time bar and the health bar: over the bar, the opponent's, your and both sides' notes per second against their most (right-aligned in a block centred on the screen, as H-Slice's counter), then the rendered notes; under it, in the score line's place, `Notes: the opponent's + yours = all | HP: x %` (`NM:` before HP with note multipliers); Colored draws each side's counts in its colour. The `NM:` counts show only while a multiplier is not 1 (a multiplier of 1 is none), and never in WR mode or with the note multipliers removed. Scripts read it as JS Engine's `ClientPrefs.showcaseMode` and `ClientPrefs.showcaseST` (`AMZ` for AMZ, Notes Only and Notes and Time Only, else `JS`). | Off, AMZ, JS (V1), JS (V1) Colored, JS (V2), JS (V2 White Text), HaxePixel's Version, Notes Only, Notes and Time Only, MegaOllz's Version, MegaOllz's Version (White Text), H-Slice+JS Version, H-Slice+JS Version Colored |
| Showcase green screen | In Showcase Mode: a green screen (Flixel's green, #008000) in place of the stage, the characters and the song's video, with JS Engine's counts on the left - notes hit out of the chart's, notes per second, the opponent's hits and notes per second, all hits and the video speed-up (1 / the playback rate), with every preset (issue #104: AMZ's too; Notes Only and Notes and Time Only show counts only here) - as JS Engine's showcase with Characters and BG off, to key the notes over a video. Scripts read `ClientPrefs.charsAndBG` as off. | on / off |
| HaxePixel's boxes | In HaxePixel's Version: each box as wide as its count, the middle one (all hits) held in the middle of the screen and the others beside it, as in HaxePixel's videos (the audio visualizer goes to the bottom-right corner) - growing and shrinking smoothly, or at once. | Smooth / Instant |
| HaxePixel's font | In HaxePixel's Version: the boxes' letters (issue #139) - HaxePixel's pixel ones, Psych's VCR (when the game has your Psych copy's), the game's own two fonts, or any `.ttf` or `.otf` font in the game's `fonts/` folder, your Psych copy's `assets/fonts/` or a mod's `fonts/` folder (put one there and it is listed). | Pixel (HaxePixel's) / VCR (Psych's) / Rajdhani / Luckiest Guy / each font file found |
| MegaOllz's rendered line | In MegaOllz's Version (issue #109): ON, the rendered notes line (Show rendered notes) is the last line of its top block, as in MegaOllz's videos; OFF, it goes back to its usual place over the health bar. | on (default) / off |
| JS (V2)'s middle shrinks | In JS (V2) and JS (V2 White Text) (issue #104): ON, both sides' counts in the middle get smaller letters (down to half their size) where they would cover receptors; OFF, they keep their size however big the counts and the notes per second get. | on (default) / off |
| Watermark | "Pulseforge Rewrite Engine v.(version) (system) Edition" in the bottom-left corner of songs, as JS Engine shows its own. | on / off |
| Menu background blur | Blurs the background of the main menu, Freeplay and the other menus. | on / off |
| AutoChart | *Not shown for now: AutoChart is closed (issue #114, see [AutoChart](Charts.md#autochart)).* AUTOCHART on the main menu: songs played with a chart the game makes from their audio. Its charts carry a shame watermark and play only in Pulseforge Rewrite. OFF: it is not on the menu. | on / off |
| AutoChart training | *Not shown for now, as AutoChart.* AutoChart places notes where the charts of your mods put them for sounds like those (train it on the AUTOCHART screen: TRAIN). OFF, or before it is trained: it follows the beat and the loudest sounds. | on / off |
| SNIFF | SNIFF on the main menu: a song's FL Studio projects and MIDI files made into its chart as SNIFF makes them, on a screen laid out as FL Studio (see [Charts](Charts.md#sniff-on-the-main-menu)). OFF: it is not on the menu. | on (default) / off |
| JSON merging | JSON MERGING on the main menu: a chart split into parts (as players do to get past JS Engine's 16-million-note limit) merged back into one, with no limit on its notes. OFF: it is not on the menu. | on / off |
| Auto-update | At start, the game looks on GitHub for a newer version: it downloads it, checks it and installs it the next time the game starts (UPDATE on the main menu restarts it now; on Android, UPDATE opens the new version's download in the browser, to install from there). It also looks for changes in the mod packs you installed: MOD PACKS shows them, to install or remove. Your settings, scores and mods stay. OFF: it never looks. | on / off |
| Audio visualizer | Bars in the top-right corner of songs that move with the music. Their colour follows the chart: whose turn it is, how thick the notes are, your hits and misses, and your health. | on / off |
| Visualizer bars | The bars' look (issue #108): **Modern** (glassy, glowing, with a reflection), **HaxePixel** (64 thin flat bars with sharp edges on whole pixels, in a dark box like HaxePixel's showcase boxes, the peaks as lines over them) or **VLC Spectrometer** (32 bands of lit blocks on black, green at the foot to yellow and red at the top, each peak a block hanging over its band, on a white base line). Hits, misses and low health still tint them. | Modern / HaxePixel / VLC Spectrometer |
| Visualizer scope | VLC's Scope under the bars (issue #108): the wave of what you hear now (its newest 23 ms), each pixel column from its lowest sample to its highest; the visualizer grows taller for it where there is room. | on / off (default) |
| Visualizer time | The song's time and its length ("1:07 / 3:40", issue #104) in the visualizer's top-right corner. | on (default) / off |
| Score text zoom on hit | The score line grows a little on each note hit, as in Psych, BOTPLAY's too. | on / off |
| Botplay text | BOTPLAY (or REPLAY) on screen while the game plays by itself. | on / off |
| Discord status | What you play, on your Discord profile, while Discord runs on this computer (as PulseForge and Psych Engine show it): the song, its difficulty, score and time left, or the screen you are on, under the game's own application on Discord, named Pulseforge Rewrite and with its icon. | on / off |
| WR mode | For world-record runs: every chart plays as if it had no note multipliers or compressed spam - Change Note Multiplier events (from the chart or a script) do nothing, and a note worth more than one (which iutk .bin and .raid can hold) counts once - and More spammable inputs is off. WR shows by the watermark. | on / off |
| Combo stacking | Ratings and combo numbers pile up. OFF: only the latest one, easier to read. | on / off |
| Combo stack method | With Combo stacking. **BPM Based**: hits less than 30 ms apart share one rating and combo popup, each lasting its beats (Psych: the rating fades a beat after the hit, the digits two), so spam stays light. **No Limit** (H-Slice+JS's): every hit its own, as Psych's popUpScore - on spam a pile of them, at most 120 new ones a second (each frame's fall lands where its hits are, so it looks the same as one a hit) and 512 at once. The ratings, the digits and the comma are one texture, so hundreds of popups are a few draw calls. | BPM Based (default) / No Limit |
| Note splash opacity | How see-through the bursts on your best hits are. | 0 to 1 |
| Note splash skin | Psych 0.7.3's Note Splashes skin: Psych's own, or the noteSplashes-(name) pictures of your Psych copy and the mods (Vanilla, Diamond, Electric, Sparkles...). A chart's own splashSkin goes first. | Psych, then the skins found |
| Note skin... | The note skin, with its notes on show: Default, the game's own (Bubble, Sharp, Outline, Circles, Bars, Diamonds, Pixel) and the noteSkins/ pictures of your Psych copy and of every installed mod, by the names their `list.txt` gives (as Psych lists them). With the Psych interface the skin is its notes; without it (off, or no Psych copy) songs draw the chosen skin all the same, in the note colours, and Default is the game's own notes. See [Note skins](#note-skins). | - |
| Note colors... | The Psych interface's note colours, as in Psych's Note Colors menu: R (or RESET) puts the note picked back to Psych's colours, T (or RESET ALL) all four; on a touchscreen a tap picks a note and a finger on a bar sets it. | - |
| Full opacity holds | Held notes' trails drawn whole instead of Psych's 60% (issue #91). | on / off (default) |
| Show holds behind notes | Held notes' trails drawn over the notes of their lane (issue #104): the notes go behind the holds, as some engines draw them. OFF: the notes over the trails, as Psych. | on / off (default) |
| Holds under receptors | Held notes' trails go under the receptors, which are drawn over them (hold overlap, issue #91), instead of Psych's trails over the receptors. | on / off (default) |
| Enable note colors | JS Engine's Enable Note Colors: OFF, notes keep the note skin's own colours - Psych's, not those of Note colors... (which keeps them for later) - and no Note color preset applies. | on / off |
| Note color preset | How notes are coloured in songs; receptors and splashes light up in the colour of the note hit. Normal: each direction's colours (Note colors...). Char-Based: the singer's health bar colour. Quant-Based: the beat division a note falls on since the last tempo change, in JS Engine's colours (4th red, 8th blue, 12th purple, 16th yellow, 24th pink, 32nd orange, 48th cyan, 64th green, 96th salmon, 128th lilac, 192nd mint... down to 6144ths). Grayscale: grey. Rainbow: a hue turning with the song, as JS Engine colours it: every note at one time in one colour, and each step of a hold in the colour of its own time (Rainbow shift speed). Psych note skins with fixed colours (not in noteSkins/) keep them. | Normal, Char-Based, Quant-Based, Grayscale, Rainbow |
| Rainbow shift speed | With the Rainbow preset: the seconds the colours take to go once round, as JS Engine's Rainbow Note Shift Speed. 0: once a beat. SHIFT: steps of a second. | 0 to 100 s (5 s by default, as JS Engine) |
| Pause screen song | The pause menu's music with the Psych Engine interface. | None, Breakfast, Tea Time |

## Render Mode Videos

While a song is recorded, the bar at the top shows the video's length so far, where the song is, the render time (how long recording has taken) with about how long the rest will take, and how fast it goes against real time. The results screen then shows the whole render time, the video's length and the speed.

| Option | What it does | Values |
|---|---|---|
| Video size | For RENDER MODE on the main menu: the song plays by itself and is recorded to a video in renders/, frame by frame, smooth even if the device cannot keep up. On a computer it needs ffmpeg (next to the game or installed); on Android the phone's own encoder makes it and it goes to Movies/GodsHand. | 1280x720, 1920x1080, 2560x1440, 3840x2160 |
| Video frame rate | - | 30, 60, 120, 240 |
| Video encoder | Auto: the graphics card's own encoder when this computer has one that works (much faster), else x264. x264 and x265 use the processor; the NVIDIA, AMD and Intel ones the graphics card. | Auto, H.264 (x264), H.265 (x265), VP9 (WebM), H.264 NVIDIA, H.265 NVIDIA, H.264 AMD, H.264 Intel |
| Video bitrate | Higher is sharper and bigger. Spam charts move a lot: 20 Mbps or more. **Lossless** (issue #94): every frame exactly as drawn and the sound in Apple Lossless, by the processor whatever the encoder chosen - x264 (RGB, `-qp 0`), x265 (`lossless=1`) or VP9 (`-lossless 1`, with the sound in Opus, as WebM takes no ALAC) - in files many times bigger; VLC, mpv and YouTube take them, some players and editors do not. Android has no lossless encoder: its sharpest instead. | 5 Mbps, 10 Mbps, 20 Mbps (default), 40 Mbps, 80 Mbps, Lossless |
| Video audio | The song (instrumental and voices) in the video. | on / off |

## Audio

| Option | What it does | Values |
|---|---|---|
| Master volume | - | 0 to 1 |
| Music volume | - | 0 to 1 |
| Sound effects | - | 0 to 1 |
| Hit sounds | A tick on every note you hit, on the note's own sample of the song. | 0 to 1 |
| Hit sound polyphony | Limiter: every hit plays to its end over the others, and notes on the same tick add up (louder), held under a limiter. Unlimited: the same with no limiter. One at a time: each hit cuts the last (a fast spam becomes a tone). | Limiter, Unlimited, One at a time |

## Debug

| Option | What it does | Values |
|---|---|---|
| Lua errors | Errors of mod scripts on screen. Psych shows them only for scripts that set luaDebugMode. | Always, luaDebugMode, Off |
| Lua warnings | Missing images, sounds and objects that mods ask for. Psych: only with luaDebugMode. | Always, luaDebugMode, Off |
| Lua note callbacks | Scripts hear every hit and miss (goodNoteHit, noteMiss...). OFF is faster on spam charts: plain notes are not passed on, but notes with a note type always are. | on / off |

## Note skins

Options → INTERFACE → "Note skin..." lists Default, then the skins of your Psych copy (Psych's Future and Chip, from the copy itself), of every installed mod and the game's own, by the names their `images/noteSkins/list.txt` gives (a picture no list names goes by its own name, after them). The chosen one's notes go by on the right as a song shows them.

The game's own skins need no mod pack: **Bubble** (round arrows with a shine), **Sharp** (darts), **Outline** (only the arrows' edges), **Circles** (discs with a chevron), **Bars** (flat keys), **Diamonds** and **Pixel** (squares ten pixels wide). They are in `assets/images/noteSkins/` as Psych keeps its own: `NOTE_assets-<name>.png` with its `.xml` (Psych's frame names: `purple0000`, `arrowLEFT0000`, `left press0000`, `left confirm0000`, `purple hold piece0000`, `purple hold end0000`...) and `list.txt`. They are colour templates: red is the note's colour, green its white and blue its outline, so Note colors... and the note color presets paint them; receptors at rest are grey. Change them in any paint program, or copy one (with a `list.txt` naming it) into a Psych Engine mod's `images/noteSkins/` to use it there. `python3 tools/make_noteskins.py` draws them again (it needs Pillow and numpy).

With the Psych interface, the skin is the interface's notes. Without it (turned off, or no Psych copy found), songs draw the chosen skin all the same; Default is then the game's own notes. A chart's `arrowSkin`, a character's noteskin and note types' own pictures still go first.

## Characters

Options → GRAPHICS → "Characters..." chooses who stands on the stage in the songs that have no characters of their own - the game's own songs, and charts without a stage. `LEFT`/`RIGHT` (or `TAB`, or a click on its tab) switch between **YOURS (RIGHT)** and **OPPONENT (LEFT)**; `UP`/`DOWN`, a letter or a click choose, and the choice is kept at once. The one chosen dances on the right, singing a pose every few beats.

- **Auto** (yours): BF from your Psych Engine / JS Engine copy, when the game finds one; else Hype. **The song's own** (the opponent): each song's own figure (Principal P in Principality...).
- **Hype**, **Principal P**, **DJ Hand** and **D-Mize**: the game's own figures, as drawn by the game, or from their spritesheets once written out (below).
- Every **character file** of the Psych copy and of the installed mods (`characters/*.json` and `data/characters/*.json`), by name, with where it comes from: BF, a mod's Bambi, anyone. A choice no longer found stays listed as *not found*, and the game's own figure stands in.

A character from a file stands where the game's figure would, as Psych's stages put it at BF's or Daddy Dearest's place: its file's `position` puts its feet where BF's would be (a file made for another place, as Girlfriend's, stands on the spot). It dances on the beat (`danceLeft`/`danceRight` every beat, `idle` every other), sings the notes of its side (the alt animations, holds, `hey`), misses with its miss animations and `hurt` on mines, with a shadow on the floor as the figures have; its health bar colour and icon are its file's.

**F2** (or WRITE OUT on touchscreens) writes the game's figures out as **Psych characters** into `mods/Pulseforge Cast/` (a mod of its own; a second F2 within four seconds replaces one already there): for each, `images/characters/<name>.png` and `.xml` (a Sparrow atlas of every pose: idle, the four sing poses and the four misses, 24 frames a second), `characters/<name>.json` (Psych 0.7.3's character file) and `images/icons/icon-<name>.png` (the head and the head losing). The names are `hype`, `principal-p`, `dj-hand` and `d-mize`. From then on the game's songs draw the figures from those files, so what is changed there - in any paint program, or in the Character Editor - shows; turned off in the Mods menu, they are drawn by the game again. The files are the game's own figures, free to use in any Psych Engine mod. `godshand --export-cast <folder>` writes them anywhere.

Settings live in the user folder (on Windows `%APPDATA%\GodsHand`), so a new version extracted elsewhere keeps them.
