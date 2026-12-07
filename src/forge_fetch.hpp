// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// PulseForge's menu music fetched from its GitHub repository (issue #64), on
// a thread of its own, when the PulseForge style is on and no PulseForge copy
// has it: the folder's track list (GitHub's listing, or the ten tracks known
// to be there when the listing cannot be had), then each track - an LFS
// file, checked against the size and SHA-256 its pointer gives - into the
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
    void start(const std::string& gameDir, const std::string& destDir, const ForgeSource& src = pulseForgeSource());
    // Stops after the file being fetched (the option turned off).
    void cancel();
    bool started() const { return sh_ != nullptr; }
    bool cancelled() const;
    bool busy() const;
    int ready() const;  // tracks in place so far
    int total() const;  // tracks the list names (0 until it is in)
    std::string error() const;  // what went wrong last ("" when nothing did)
    void wait();

    struct Shared;

private:
    std::shared_ptr<Shared> sh_;
    std::thread thread_;
};

}  // namespace gh
