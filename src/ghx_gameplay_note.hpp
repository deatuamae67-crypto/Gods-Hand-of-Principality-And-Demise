#pragma once

#include "chart_stream.hpp"
#include "json.hpp"
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace gh::ghx_detail {

struct GameplayNote {
    double time = 0, length = 0;
    int lane = 0;
    std::string type;
    bool alt = false;
};

// Only called after the archive reader validates the complete note token.
// Up to 15 unsigned digits convert exactly to double. Keep decimal, typed
// and extended records on the engine parser with its usual rounding rules.
inline bool integerTriplet(std::string_view raw, GameplayNote& out) {
    if (raw.size() < 7 || raw.size() > 38 || raw.front() != '[' || raw.back() != ']') return false;
    std::uint64_t values[3]{};
    std::size_t p = 1;
    for (unsigned field = 0; field < 3; ++field) {
        const auto start = p;
        while (raw[p] >= '0' && raw[p] <= '9') {
            if (p - start == 15) return false;
            values[field] = values[field] * 10 + unsigned(raw[p++] - '0');
        }
        if (p == start || (p - start > 1 && raw[start] == '0')) return false;
        if (raw[p] != (field == 2 ? ']' : ',')) return false;
        ++p;
    }
    if (p != raw.size() || values[1] >= kNoteDataValues) return false;
    out = {double(values[0]), double(values[2]), int(values[1]), {}, false};
    return true;
}

// Three numbers and nothing else ("[1234.5678,3,0]", most charts' notes):
// read with the engine parser's own number reader, so the same values as
// below, without a document built for each note.
inline bool numberTriplet(std::string_view raw, double (&v)[3]) {
    if (raw.size() < 7 || raw.front() != '[' || raw.back() != ']') return false;
    const char* p = raw.data() + 1;
    const char* const end = raw.data() + raw.size();
    for (int i = 0; i < 3; ++i) {
        p = json::parseNumber(p, end, v[i]);
        if (!p || p == end || *p != (i == 2 ? ']' : ',')) return false;
        ++p;
    }
    return p == end;
}

inline void numericFields(GameplayNote& out, double t, double d, double l) {
    if (!std::isfinite(t) || !std::isfinite(d) || d < 0 || d >= kNoteDataValues || std::floor(d) != d)
        throw std::runtime_error("GHX note outside engine numeric range");
    // A sustain the game cannot hold is a tap: a negative one, which real
    // charts have and the JSON reader plays so (issue #187), one too short
    // for a float or past the longest.
    const bool holds = l > 0 && l <= double(std::numeric_limits<float>::max()) && float(l) != 0 &&
                       std::isfinite(t + double(float(l)));
    out.time = t;
    out.length = holds ? l : 0;
    out.lane = int(d);
}

inline GameplayNote parseRecord(std::string_view raw, json::Document& doc) {
    GameplayNote out;
    if (integerTriplet(raw, out)) return out;
    if (double v[3]; numberTriplet(raw, v)) {
        numericFields(out, v[0], v[1], v[2]);
        return out;
    }
    if (!doc.parse(raw)) throw std::runtime_error("invalid GHX note JSON");
    const auto& n = doc.root();
    if (n.type != json::Type::Array || doc.size(n) < 3 || doc.size(n) > 4)
        throw std::runtime_error("unsupported GHX note fields (gameplay supports three or four)");
    for (std::size_t i = 0; i < 3; ++i)
        if (doc.at(n, i).type != json::Type::Number) throw std::runtime_error("GHX numeric field expected");
    numericFields(out, doc.at(n, 0).num, doc.at(n, 1).num, doc.at(n, 2).num);
    if (doc.size(n) == 4) {
        const auto& v = doc.at(n, 3);
        if (v.type == json::Type::String) out.type = doc.str(v);
        else if (v.type == json::Type::Bool) out.alt = v.b;
        // (A number, Psych's old way to name a type, is none: as in the JSON.)
        else if (v.type != json::Type::Null && v.type != json::Type::Number) throw std::runtime_error("unsupported GHX note type");
    }
    return out;
}

}  // namespace gh::ghx_detail
