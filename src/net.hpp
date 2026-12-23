// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.

// Fetching files over HTTPS: the system's curl on desktop (Windows 10 and
// later, macOS and Linux come with it), Windows' own downloader where there
// is no curl (Vista, 7), java.net on Android. Used by the updater and the mod
// packs screen.
#pragma once

#include <cstdint>
#include <string>

#include "platform.hpp"

namespace gh::net {

// A download's stop and how far it is (platform.hpp): set `stop` from any
// thread and the download ends within a moment; `done` and `total` are its
// bytes so far and its size (0 when not known).
using Transfer = platform::Transfer;

class Http {
public:
    explicit Http(const std::string& baseDir);  // looks for curl (next to the game, then the PATH)
    bool available() const;
    // url into dest, written as dest + ".part" and renamed once complete.
    // range: "first-last" bytes, or "-n" for the last n bytes ("" = all of it;
    // GitHub's file servers take only the first kind); with curl a server
    // that ignores the range is cut off at the range's size.
    // t: its progress and its stop (a stopped download fails, err "cancelled").
    // resume: a dest + ".part" left by a download cut short is gone on from
    // where it ended (and kept when this one fails too); Windows' own
    // downloader starts again. A server that ignores the ask sends it all again.
    bool get(const std::string& url, const std::string& dest, std::string& err, const std::string& range = "",
             Transfer* t = nullptr, bool resume = false) const;
    // A big file of known size through `streams` connections at once (issue
    // #205: the whole of the Wi-Fi or mobile data): its byte ranges, a few
    // MB each, fetched side by side into dest + ".part" at their places, what
    // each has written kept in dest + ".part.map", then renamed to dest once
    // all are in. A connection cut (the Wi-Fi gone) is tried again from where
    // its range stopped, every few seconds, until `patience` seconds pass with
    // no byte coming; what came stays, and the next try goes on from there.
    // Files under 4 MB, a server that takes no ranges and Windows' own
    // downloader: one connection, which goes on after a cut the same way.
    // t: progress (t->streams, t->waiting) and its stop.
    bool getParallel(const std::string& url, const std::string& dest, uint64_t size, std::string& err, Transfer* t = nullptr,
                     int streams = 8, double patience = 180) const;
    // get(..., resume) tried again after a cut until `patience` seconds pass with no byte coming.
    bool getPatient(const std::string& url, const std::string& dest, std::string& err, Transfer* t = nullptr,
                    double patience = 180) const;
    // A small file into memory (through tmp, removed afterwards).
    bool getText(const std::string& url, const std::string& tmp, std::string& out, std::string& err,
                 const std::string& range = "") const;
    // What a download of dest left so far (dest.part, its map and pieces):
    // its bytes, and all of it gone.
    static uint64_t partBytes(const std::string& dest);
    static void removeParts(const std::string& dest);
    bool canRange() const;  // byte ranges can be asked for (not with Windows' own downloader)
    const std::string& curl() const { return curl_; }

private:
    // Bytes from-to of url into file (new); what came stays when it fails.
    bool rangeTo(const std::string& url, const std::string& file, uint64_t from, uint64_t to, std::string& err, Transfer* t) const;
    std::string curl_;
};

// An error a try again cannot mend (the server refused, the disk is full, cancelled).
bool lastingError(const std::string& err);

// Bytes of a range like "100-199" or "-65536" (0 if it is not one).
uint64_t rangeBytes(const std::string& range);

}  // namespace gh::net
