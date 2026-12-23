# Multiplayer and voice chat

From 3.0.0 (issue #206), players play the same song at the same moment, each on their own copy of the game, and talk while they do. **MULTIPLAYER** is on the main menu, under FREEPLAY.

## Rooms

- **HOST A ROOM** opens a room on this device (up to 16 players). The others need its **code** or its **address**, both shown in the room (on the SONG panel) and on the device's MULTIPLAYER screen (*This device:*). A **room password** (MULTIPLAYER → Room password) keeps others out: whoever joins types the same one first.
- **JOIN A ROOM** takes:
  - the room's **code**, ten letters such as `P0001-05EH2`: the host's address and port written in Crockford's letters, so it is easy to read out and type (no I, L, O or U; a typed O counts as 0, I and L as 1, U as V). Two bits of it catch most typos, so a wrong code is refused instead of trying a stranger's address;
  - an **address**: `192.168.1.20` (port 47630), `192.168.1.20:47700`, `my-pc.local:47630`, `[fe80::1]:47630`;
  - the last room joined is kept (Options file: `mpLastRoom`).
- **ON THIS NETWORK** lists the rooms on the same Wi-Fi or network cable by themselves (each room says it is there every second; UDP port 47631). Choosing one joins it.
- **Across the internet** the host's router has to let **TCP port 47630** through to the host (port forwarding), and the others join by the host's public address. The game opens no port in the router by itself.
- **Your name** (Options → MULTIPLAYER AND VOICE CHAT, or MULTIPLAYER → YOUR NAME): up to 24 letters. Two players with the same name are told apart as "Alice" and "Alice 2".

A room's players must have the same version of the game: another version is told *this room runs another version of Pulseforge Rewrite*.

## The room

| Key | What it does |
|---|---|
| `C` (or `/`) | Writes to the room's chat (`Enter` sends, `Esc` leaves it). At most 5 lines in 4 seconds. |
| `R` | Ready, or not ready. |
| `P` | The leader: picks the song in Freeplay (`Enter` on a song: that song, its difficulty and the Game Modifiers' speed, `Tab`). |
| `S` | The leader: starts the song for everyone; while it is played, stops it for everyone. |
| `Enter` | The leader: picks a song, then starts it; the others: ready. |
| `↑` / `↓` | Chooses a player. |
| `M` | Mutes or unmutes the player chosen. |
| `←` / `→` | The chosen player's voice quieter or louder (0% to 200%). |
| `K` | The leader: sends the player chosen out of the room. |
| `Esc` | Leaves the room (the host's own room closes for everyone). |

The players' list shows who leads the room (**LEADER**), who is **READY**, whether each copy **has the song** the leader picked (found by its id, else by its title, with that difficulty), each player's **ping**, a green light by whoever is talking, and, while a song is played, everyone's score and accuracy. On phones and tablets the buttons TALK, CHAT, READY, PICK SONG, START, KICK and MUTE do the same.

When the leader leaves, the next player to have joined leads the room.

## A room's song

- **START** starts the song **4 seconds later for everyone at once**: each copy knows how far its clock is from the room's from the pings, so the countdowns start together. Those who do not have the song stay in the room and watch the scores there.
- The song is played at the leader's speed; **botplay and practice are off** in a room's songs, and the chart editor and Options cannot be opened from them.
- Everyone's **score, accuracy and misses** are at the side of the song, best first, as they play (Options → **Room scoreboard**); the **results** show the room's ranking where the hits' timing is.
- The pause menu has **Resume** and **Back to the room**: the song goes on for the others. A game over goes back to the room too (no retry alone).
- The leader can stop the song for everyone: `S` in the room while it is played (STOP on phones and tablets). Everyone goes back to the room, and *X stopped the song* is said in the chat. While a song is played no other can be picked or started, so a player left at a pause menu keeps nobody waiting for long.

## Voice chat

Options → MULTIPLAYER AND VOICE CHAT:

| Option | What it does | Values |
|---|---|---|
| Your name | The name the rooms show for you. | up to 24 letters ("Player" when empty) |
| Voice chat | **Off**: no microphone, and the others' voices are not played. **Push-to-talk**: your voice goes to the room while you hold the talk key (TALK on phones and tablets). **Open mic**: whatever is louder than the sensitivity goes by itself (and 0.4 s after it, so words are not cut). The microphone opens only in a room. | Off, Push-to-talk, Open mic (Push-to-talk) |
| Talk key | The key held to talk. Pick one your notes do not use: it talks during songs too. | V, B, T, Left Alt, Right Alt, Right Ctrl (V) |
| Mic sensitivity | Open mic: how quiet a voice can be and still go to the room (10: the quietest). Lower it if the room hears your keyboard, fan or music. | 1 to 10 (6) |
| Voice volume | How loud the others' voices are (each player's own volume is set in the room). | 0% to 200% (100%) |
| Room scoreboard | While a room's song plays: everyone's score, accuracy and misses at its side. | on / off (on) |

The voices are recorded at 16 kHz in one channel and packed four to one (IMA ADPCM: 20 ms in 165 bytes, about 8 KB a second for each player talking), sent through the room to the others and played after a short wait that smooths the network's hiccups (60 ms, catching up when it grows past 400 ms). The room's status bar says how the voice chat is set, whether you are being heard (TALKING) and how loud your microphone is.

**Phones and tablets**: Android asks for the microphone the first time a room opens it (refused, the voice chat stays silent and says so), and keeps the Wi-Fi's broadcasts on while MULTIPLAYER looks for the rooms on the network. iOS asks for the microphone and for the local network the first time; iPhones and iPads may not list the rooms on the network by themselves (Apple lets only the apps it approves hear broadcasts): join those by their code or address.

## A room on its own

```sh
godshand --mp-server [port] [--mp-name "<room name>"] [--mp-password "<password>"]
```

opens a room with no window and no sound (on a computer that is always on, or a server), until `Ctrl+C`. It prints the addresses and codes to join it by and what happens in it (who joined, picked, left...). The first player in leads it. With no port, 47630 (or the next free one up to 47639).

## What goes over the network

Only the room's own traffic, between the players and the host: names, chat lines, the song's id, title, difficulty and speed, who is ready and has the song, the scores as digits, and the voices. Nothing goes through any server of the game's: the host's device is the room. Chat lines and names lose their control characters; a player sending more than the limits (chat, voice) is cut short, and one silent for 20 seconds leaves the room.
