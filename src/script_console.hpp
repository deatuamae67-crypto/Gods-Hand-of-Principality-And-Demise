// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
#pragma once
// The scripts' messages (issue #229, as patch.aul's console): what a song's
// scripts print (debugPrint, trace) and the errors and warnings the game
// shows for them, kept - shown on the screen or not - for the advanced
// editor's console, the last 2,000 of them.
#include <cstdint>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace gh {

struct ConsoleLine {
    std::time_t at = 0;  // when (the clock's time)
    std::string text;
    uint32_t argb = 0xFFFFFFFF;  // the script's colour (a print), red (an error) or yellow (a warning)
    int kind = 0;                // 0 a print, 1 a warning, 2 an error
};

class ScriptConsole {
public:
    static constexpr size_t kMaxLines = 2000;
    static ScriptConsole& get() {
        static ScriptConsole c;
        return c;
    }
    void add(const std::string& text, uint32_t argb, int kind) {
        std::lock_guard<std::mutex> lock(m_);
        lines_.push_back({std::time(nullptr), text, argb, kind});
        while (lines_.size() > kMaxLines) lines_.pop_front();
        ++serial_;
        if (kind == 2) ++errors_;
        else if (kind == 1) ++warnings_;
    }
    void clear() {
        std::lock_guard<std::mutex> lock(m_);
        lines_.clear();
        ++serial_;
        errors_ = warnings_ = 0;
    }
    // A copy of the lines (the console draws a few dozen of them a frame).
    std::vector<ConsoleLine> lines() const {
        std::lock_guard<std::mutex> lock(m_);
        return {lines_.begin(), lines_.end()};
    }
    size_t size() const {
        std::lock_guard<std::mutex> lock(m_);
        return lines_.size();
    }
    // Lines from..from+count, oldest first.
    std::vector<ConsoleLine> range(size_t from, size_t count) const {
        std::lock_guard<std::mutex> lock(m_);
        std::vector<ConsoleLine> out;
        for (size_t i = from; i < lines_.size() && out.size() < count; ++i) out.push_back(lines_[i]);
        return out;
    }
    uint64_t serial() const {
        std::lock_guard<std::mutex> lock(m_);
        return serial_;
    }
    void counts(uint64_t& errors, uint64_t& warnings) const {
        std::lock_guard<std::mutex> lock(m_);
        errors = errors_;
        warnings = warnings_;
    }

private:
    mutable std::mutex m_;
    std::deque<ConsoleLine> lines_;
    uint64_t serial_ = 0, errors_ = 0, warnings_ = 0;
};

}  // namespace gh
