// Pulseforge Rewrite. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Voice chat (issue #206): the microphone (opened on raylib's own audio,
// see cmake/raudio_capture.c.in) in 20 ms frames to the room while the
// player talks (push-to-talk, or an open microphone that sends what is
// louder than its gate), and the others' voices, each with a little buffer
// for the network's unevenness, mixed into a stream of their own.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gh::voice {

enum class Mode { Off = 0, PushToTalk = 1, OpenMic = 2 };

struct Want {
    bool inRoom = false;   // in a room: the microphone opens (unless Off)
    Mode mode = Mode::PushToTalk;
    bool talkHeld = false;  // the push-to-talk key or button is held
    float gate = 0.01f;     // open mic: a frame at least this loud (RMS, 0-1) is sent
    float volume = 1.0f;    // the others' voices, 0-2
};

// The microphone's threshold for a sensitivity of 1-10 (10: the quietest voice opens it).
float gateFor(int sensitivity);

// Called once a frame (on the game's thread): opens and closes the
// microphone and the voices' stream as asked, sends what was said, takes
// what the others said. Cheap when nothing changed.
void update(const Want& want);
// Before the audio device closes.
void shutdown();

bool micOpen();
bool micFailed();  // asked for, and it could not be opened (no microphone, or not allowed)
bool talking();    // this player's voice is going out now
float micLevel();  // the last 100 ms's loudness (RMS, 0-1), while the microphone is open

// Per player in the room (its id): its volume (0-2) and whether it is muted.
void setPeerVolume(uint32_t id, float v);
float peerVolume(uint32_t id);
void setPeerMuted(uint32_t id, bool muted);
bool peerMuted(uint32_t id);
// Someone's voice was heard in the last 0.3 s.
bool peerTalking(uint32_t id);

}  // namespace gh::voice
