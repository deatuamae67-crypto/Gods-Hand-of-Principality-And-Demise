// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Discord Rich Presence (issue #36): what the player is doing, on their
// Discord profile, as PulseForge and Psych Engine show it. Discord's local
// IPC, no library: a named pipe on Windows (\\.\pipe\discord-ipc-N), a Unix
// socket elsewhere (discord-ipc-N in the runtime or temp folder, Flatpak and
// Snap folders too), frames of [u32 opcode][u32 length][JSON]. A thread of its
// own finds Discord, says hello with the application's id and sends the
// latest activity at most every four seconds (Discord takes five in twenty);
// the game never waits on it. Phones have no Discord IPC: nothing happens.
#pragma once

#include <cstdint>
#include <string>

namespace gh::discord {

// The application God's Hand shows as on Discord (issue #81: the owner's,
// made on Discord's Developer Portal; Discord shows its name, "Gods Hand").
extern const char* const kAppId;
// The picture beside the status: the game's icon in its GitHub repository.
// Discord takes a picture's address as well as an uploaded asset's name.
extern const char* const kIconUrl;
extern const char* const kGameName;

struct Activity {
    std::string name = kGameName;            // the game's name, over the application's own
    std::string details, state;              // the two lines under the game's name
    int64_t startEpoch = 0, endEpoch = 0;    // seconds since 1970; 0: none ("elapsed" / "left")
    std::string largeImage = kIconUrl, largeText;
    bool operator==(const Activity& o) const {
        return name == o.name && details == o.details && state == o.state && startEpoch == o.startEpoch &&
               endEpoch == o.endEpoch && largeImage == o.largeImage && largeText == o.largeText;
    }
};

// Starts (or restarts with another id) the presence; an empty id stops it.
void start(const std::string& appId);
void set(const Activity& a);  // the latest wins; nothing is sent before the first
void stop();                  // the game is closing: Discord shows nothing
bool connected();             // Discord answered (for the Options' description)

// The pieces, for the tests: a frame as Discord reads it, the SET_ACTIVITY
// command, and a JSON string's escaping.
std::string frame(uint32_t opcode, const std::string& json);
std::string activityCommand(const Activity& a, long pid, const std::string& nonce);
std::string jsonString(const std::string& s, size_t maxBytes = 127);

}  // namespace gh::discord
