// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// PulseForge's menu music fetched (issue #64), on a thread of its own, when
// no PulseForge copy has it: the track list (GitHub's listing of PulseForge's
// folder, or the ten tracks known to be there when the listing cannot be
// had), then, for the tracks missing, the mods list's PulseForge pack (one
// zip of them all, from the game's own mods release: each track checked
// against its CRC-32 and the SHA-256 of PulseForge's LFS pointer when that
// can be had), then PulseForge's repository for any still missing (an LFS
// file, checked against the size and SHA-256 its pointer gives) - into the
// player's folder, where findPulseForgeTracks() looks. Tracks already there
// are not fetched again.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "forge_music.hpp"

namespace gh {

class ForgeFetch {
public:
    ForgeFetch() = default;
    ForgeFetch(const ForgeFetch&) = delete;
    ForgeFetch& operator=(const ForgeFetch&) = delete;
    ~ForgeFetch();

    // Starts once (later calls do nothing, unless it was cancelled and has
    // stopped): `gameDir` is where curl may sit, `destDir` the folder the
    // tracks go to.
    // `streams`: the pack's connections at once (Options > Download connections).
    void start(const std::string& gameDir, const std::string& destDir, const ForgeSource& src = pulseForgeSource(),
               int streams = 8);
    // Stops after the file being fetched (the option turned off).
    void cancel();
    bool started() const { return sh_ != nullptr; }
    bool cancelled() const;
    bool busy() const;
    int ready() const;  // tracks in place so far
    int total() const;  // tracks the list names (0 until it is in)
    int packPercent() const;  // how far the mods list's pack has come, 0-100 (-1: not being downloaded)
    std::string error() const;  // what went wrong last ("" when nothing did)
    void wait();

    struct Shared;

private:
    std::shared_ptr<Shared> sh_;
    std::thread thread_;
};

}  // namespace gh
